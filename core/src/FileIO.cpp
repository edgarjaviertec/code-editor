#include "editor/FileIO.hpp"
#include "editor/TextCodec.hpp"
#include "editor/Unicode.hpp"

#include <cerrno>
#include <string_view>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <copyfile.h>
#else
#include <sys/xattr.h>
#include <vector>
#endif

namespace editor {
namespace {

class Category : public std::error_category {
public:
    const char *name() const noexcept override { return "editor.file"; }
    std::string message(int value) const override
    {
        switch (static_cast<FileError>(value)) {
        case FileError::NotRegularFile: return "Not a regular file";
        case FileError::Binary: return "The file appears to be binary";
        case FileError::InvalidUtf8: return "The file is not valid UTF-8";
        case FileError::MixedLineEndings: return "The file mixes LF and CRLF line endings";
        case FileError::Conflict: return "The file changed on disk or already exists";
        case FileError::AlreadyOpen: return "The destination is already open in another document";
        case FileError::NoPath: return "The document has no path yet";
        case FileError::Undecodable: return "The file is not valid in that encoding";
        case FileError::Unencodable: return "Some characters cannot be represented in the chosen encoding";
        case FileError::Unsaved: return "The document has unsaved changes";
        }
        return "Unknown error";
    }
};

std::error_code systemError()
{
    return {errno, std::generic_category()};
}

// Cierra el descriptor al salir de cualquier camino.
class Descriptor {
public:
    explicit Descriptor(int fd) : m_fd(fd) {}
    ~Descriptor()
    {
        if (m_fd >= 0)
            ::close(m_fd);
    }
    Descriptor(const Descriptor &) = delete;
    int get() const { return m_fd; }
    bool close()
    {
        const int fd = m_fd;
        m_fd = -1;
        return ::close(fd) == 0;
    }

private:
    int m_fd;
};

bool writeAll(int fd, std::string_view bytes)
{
    while (!bytes.empty()) {
        const ssize_t written = ::write(fd, bytes.data(), bytes.size());
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
    return ::fsync(fd) == 0;
}

// Copia los atributos extendidos. Si falla, errno dice por qué.
bool copyAttributes(int from, int to)
{
#ifdef __APPLE__
    // Sin COPYFILE_STAT: copiaría la fecha anterior y el cambio no se notaría.
    return ::fcopyfile(from, to, nullptr, COPYFILE_XATTR) == 0;
#else
    // En Linux las ACL son también atributos extendidos.
    const ssize_t length = ::flistxattr(from, nullptr, 0);
    if (length <= 0)
        return length == 0 || errno == ENOTSUP;
    std::vector<char> names(static_cast<std::size_t>(length));
    const ssize_t listed = ::flistxattr(from, names.data(), names.size());
    if (listed < 0)
        return false;
    for (const char *name = names.data(); name < names.data() + listed;
         name += std::string_view(name).size() + 1) {
        const ssize_t size = ::fgetxattr(from, name, nullptr, 0);
        if (size < 0)
            return false;
        std::vector<char> value(static_cast<std::size_t>(size));
        const ssize_t read = ::fgetxattr(from, name, value.data(), value.size());
        if (read < 0)
            return false;
        // Los de seguridad del sistema no se pueden escribir sin privilegios.
        if (::fsetxattr(to, name, value.data(), static_cast<std::size_t>(read), 0) != 0
            && errno != EPERM && errno != ENOTSUP)
            return false;
    }
    return true;
#endif
}

// Sigue los enlaces simbólicos, también si apuntan a un archivo que aún no existe.
fs::path realTarget(fs::path path, std::error_code &ec)
{
    for (int depth = 0; depth < 32; ++depth) {
        const fs::file_status status = fs::symlink_status(path, ec);
        if (status.type() != fs::file_type::symlink) {
            if (status.type() == fs::file_type::not_found)
                ec.clear();
            return path;
        }
        const fs::path next = fs::read_symlink(path, ec);
        if (ec)
            return path;
        path = next.is_absolute() ? next : path.parent_path() / next;
    }
    ec = std::make_error_code(std::errc::too_many_symbolic_link_levels);
    return path;
}

}

std::error_code make_error_code(FileError error)
{
    static const Category category;
    return {static_cast<int>(error), category};
}

fs::path FileIO::key(const fs::path &path, std::error_code &ec)
{
    const fs::path absolute = fs::absolute(path, ec);
    if (ec)
        return {};
    return fs::weakly_canonical(absolute, ec);
}

std::optional<FileStamp> FileIO::stamp(const fs::path &path, std::error_code &ec)
{
    const fs::file_status status = fs::status(path, ec);
    if (status.type() == fs::file_type::not_found) {
        ec.clear();
        return std::nullopt;
    }
    if (ec)
        return std::nullopt;
    if (!fs::is_regular_file(status)) {
        ec = FileError::NotRegularFile;
        return std::nullopt;
    }
    FileStamp result{fs::last_write_time(path, ec), 0};
    if (!ec)
        result.size = fs::file_size(path, ec);
    if (ec)
        return std::nullopt;
    return result;
}

FileData FileIO::read(const fs::path &path, std::error_code &ec, std::string_view encoding, bool skipBinary)
{
    ec.clear();
    FileData data{path, {}, false, LineEnding::Lf};
    // O_NONBLOCK impide quedarse esperando si la ruta es una tubería.
    const Descriptor file(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    struct stat info {};
    if (file.get() < 0 || ::fstat(file.get(), &info) != 0) {
        ec = systemError();
        return data;
    }
    if (!S_ISREG(info.st_mode)) {
        ec = FileError::NotRegularFile;
        return data;
    }

    std::string bytes;
    char chunk[65536];
    while (true) {
        const ssize_t count = ::read(file.get(), chunk, sizeof chunk);
        if (count == 0)
            break;
        if (count < 0) {
            if (errno == EINTR)
                continue;
            ec = systemError();
            return data;
        }
        bytes.append(chunk, static_cast<std::size_t>(count));
        constexpr std::size_t kSniffBytes = 8192;
        if (skipBinary && encoding.empty() && bytes.size() >= kSniffBytes) {
            skipBinary = false;
            const std::string_view head = std::string_view(bytes).substr(0, kSniffBytes);
            if (head.find('\0') != std::string_view::npos && !TextCodec::detect(head).starts_with("UTF-16")) {
                ec = FileError::Binary;
                return data;
            }
        }
    }

    std::string chosen;
    if (encoding.empty()) {
        chosen = TextCodec::detect(bytes, &data.bom);
    } else {
        chosen = std::string(TextCodec::canonical(encoding));
        if (chosen.empty()) {
            ec = FileError::Undecodable;
            return data;
        }
        data.bom = bytes.starts_with(TextCodec::bomBytes(chosen)) && TextCodec::supportsBom(chosen);
    }
    data.encoding = chosen;
    std::string_view raw = bytes;
    if (data.bom)
        raw.remove_prefix(TextCodec::bomBytes(chosen).size());
    // UTF-16 tiene ceros en el texto normal: en él solo cuenta un cero ya decodificado.
    const bool wide = chosen.starts_with("UTF-16");
    if (!wide && raw.find('\0') != std::string_view::npos) {
        ec = FileError::Binary;
        return data;
    }
    std::optional<std::string> decoded = TextCodec::toUtf8(raw, chosen);
    if (!decoded) {
        ec = chosen == "UTF-8" ? FileError::InvalidUtf8 : FileError::Undecodable;
        return data;
    }
    const std::string_view text = *decoded;
    if (text.find('\0') != std::string_view::npos) {
        ec = FileError::Binary;
        return data;
    }

    std::size_t breaks = 0;
    std::size_t withReturn = 0;
    for (std::size_t i = text.find('\n'); i != std::string_view::npos; i = text.find('\n', i + 1)) {
        ++breaks;
        if (i > 0 && text[i - 1] == '\r')
            ++withReturn;
    }
    if (withReturn != 0 && withReturn != breaks) {
        ec = FileError::MixedLineEndings;
        return data;
    }
    data.lineEnding = withReturn != 0 ? LineEnding::Crlf : LineEnding::Lf;
    // Sin ningún LF, los CR son los saltos de línea del Mac clásico; con LF, un CR suelto es contenido.
    const bool classicMac = breaks == 0 && text.find('\r') != std::string_view::npos;
    if (classicMac)
        data.lineEnding = LineEnding::Cr;
    // Sin saltos que convertir no se copia.
    if (!classicMac && data.lineEnding != LineEnding::Crlf) {
        data.utf8 = std::move(*decoded);
        return data;
    }
    data.utf8.reserve(text.size());
    std::size_t from = 0;
    for (std::size_t i = text.find('\r'); i != std::string_view::npos; i = text.find('\r', i + 1)) {
        // Un CR suelto es contenido y se conserva.
        if (!classicMac && (i + 1 >= text.size() || text[i + 1] != '\n'))
            continue;
        data.utf8.append(text.substr(from, i - from));
        if (classicMac)
            data.utf8 += '\n';
        from = i + 1;
    }
    data.utf8.append(text.substr(from));
    return data;
}

bool FileIO::write(const FileData &data, std::optional<FileStamp> expected, std::error_code &ec)
{
    ec.clear();
    // Antes de tocar el disco: un carácter sin equivalente deja el archivo como estaba.
    std::string text;
    text.reserve(data.utf8.size());
    for (const char c : data.utf8) {
        if (c == '\n' && data.lineEnding == LineEnding::Cr) {
            text += '\r';
            continue;
        }
        if (c == '\n' && data.lineEnding == LineEnding::Crlf)
            text += '\r';
        text += c;
    }
    const std::optional<std::string> encoded = TextCodec::fromUtf8(text, data.encoding);
    if (!encoded) {
        ec = FileError::Unencodable;
        return false;
    }
    std::string bytes;
    if (data.bom)
        bytes = TextCodec::bomBytes(data.encoding);
    bytes += *encoded;

    const fs::path target = realTarget(data.path, ec);
    if (ec)
        return false;
    const std::optional<FileStamp> current = stamp(target, ec);
    if (ec)
        return false;
    if (current != expected) {
        ec = FileError::Conflict;
        return false;
    }

    struct stat previous {};
    const bool exists = current && ::stat(target.c_str(), &previous) == 0;
    // Reemplazar saltaría la protección de un archivo de solo lectura.
    if (exists && ::access(target.c_str(), W_OK) != 0) {
        ec = systemError();
        return false;
    }

    fs::path temporary;
    int fd = -1;
    for (int attempt = 0; fd < 0 && attempt < 100; ++attempt) {
        temporary = target.parent_path()
            / (".editor-" + std::to_string(::getpid()) + "-" + std::to_string(attempt) + ".tmp");
        fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0 && errno != EEXIST)
            break;
    }
    if (fd < 0) {
        ec = systemError();
        return false;
    }

    Descriptor file(fd);
    bool ok = true;
    if (exists) {
        // Solo root puede cambiar el dueño; el grupo y los permisos sí suelen poder copiarse.
        if (::fchown(fd, previous.st_uid, previous.st_gid) != 0)
            errno = 0;
        ok = ::fchmod(fd, previous.st_mode & 07777) == 0;
    }
    ok = ok && writeAll(fd, bytes);
    // Con enlaces duros se conserva el archivo original y no hay nada que copiar.
    const bool replaces = exists && previous.st_nlink == 1;
    // Abierto antes de renombrar para poder leer del original después.
    const Descriptor source(replaces ? ::open(target.c_str(), O_RDONLY | O_CLOEXEC) : -1);
    if (replaces)
        ok = ok && source.get() >= 0 && copyAttributes(source.get(), fd);
    ok = ok && file.close();
    if (!ok) {
        ec = systemError();
        ::unlink(temporary.c_str());
        return false;
    }

    if (exists && previous.st_nlink > 1) {
        // Renombrar separaría los enlaces duros: se reescribe en su sitio. Si falla,
        // el temporal se queda junto al destino con el contenido completo.
        Descriptor original(::open(target.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC));
        if (original.get() < 0 || !writeAll(original.get(), bytes) || !original.close()) {
            ec = systemError();
            return false;
        }
        ::unlink(temporary.c_str());
        return true;
    }
    if (::rename(temporary.c_str(), target.c_str()) != 0) {
        ec = systemError();
        ::unlink(temporary.c_str());
        return false;
    }
#ifdef __APPLE__
    // La ACL va después: con «deny delete» el temporal no se podría renombrar ni borrar.
    // El contenido ya está guardado, así que un fallo aquí no anula el guardado.
    if (replaces) {
        const Descriptor saved(::open(target.c_str(), O_RDONLY | O_CLOEXEC));
        if (saved.get() >= 0)
            ::fcopyfile(source.get(), saved.get(), nullptr, COPYFILE_ACL);
    }
#endif
    return true;
}

}
