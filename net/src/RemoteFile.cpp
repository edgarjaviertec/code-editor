#include "editor/RemoteFile.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

namespace editor::remote {

namespace fs = std::filesystem;

namespace {

FileStamp stampOf(const Entry &entry)
{
    return {entry.size, entry.modified, entry.mode};
}

/// Sin el nombre del original: un «config.php.tmp» lo serviría la web como texto.
std::string temporaryName()
{
    std::random_device random;
    char name[32];
    std::snprintf(name, sizeof name, ".ce-%08x%08x.tmp", random(), random());
    return name;
}

Status writeFile(Session &session, const std::string &local, const std::string &remote, std::uint64_t size,
                 const CancelFlag &cancel, const Progress &progress)
{
    std::ifstream input(fs::path(local), std::ios::binary);
    if (!input)
        return {Error::Failed, "local"};
    return session.write(remote, [&](char *data, std::size_t capacity) -> std::ptrdiff_t {
        input.read(data, static_cast<std::streamsize>(capacity));
        return input.bad() ? -1 : static_cast<std::ptrdiff_t>(input.gcount());
    }, size, cancel, progress);
}

bool sameContent(const std::string &first, const std::string &second)
{
    std::ifstream one(fs::path(first), std::ios::binary), other(fs::path(second), std::ios::binary);
    std::error_code failed;
    return one && other && fs::file_size(first, failed) == fs::file_size(second, failed)
        && std::equal(std::istreambuf_iterator<char>(one), {}, std::istreambuf_iterator<char>(other));
}

}

Status download(Session &session, const std::string &path, const std::string &local, FileStamp &stamp,
                const CancelFlag &cancel, const Progress &progress)
{
    // Antes de leer: un cambio durante la descarga se verá como conflicto al guardar.
    Entry entry;
    if (Status status = session.stat(path, entry, cancel); !status)
        return status;
    // Nombre propio: junto al destino puede haber un «.part» de otro programa.
    const fs::path part = fs::path(local).parent_path() / temporaryName();
    std::error_code ignored;
    Status status;
    {
        std::ofstream output(part, std::ios::binary | std::ios::trunc);
        if (!output)
            return {Error::Failed, "local"};
        status = session.read(path, [&](const char *data, std::size_t size) {
            return static_cast<bool>(output.write(data, static_cast<std::streamsize>(size)));
        }, cancel, progress);
        output.close();
        if (status && !output)
            status = {Error::Failed, "local"};
    }
    if (status) {
        // Reemplazar no cambia los permisos del archivo que ya había.
        const fs::file_status previous = fs::status(local, ignored);
        if (fs::is_regular_file(previous))
            fs::permissions(part, previous.permissions(), ignored);
        std::error_code renamed;
        fs::rename(part, local, renamed);
        if (renamed)
            status = {Error::Failed, "local"};
    }
    if (!status)
        fs::remove(part, ignored);
    else
        stamp = stampOf(entry);
    return status;
}

Status inspect(Session &session, const std::string &path, const FileStamp &stamp, FileState &state,
               const CancelFlag &cancel)
{
    Entry entry;
    const Status status = session.stat(path, entry, cancel);
    if (status.error == Error::NotFound) {
        state = FileState::Missing;
        return {};
    }
    if (!status)
        return status;
    if (entry.type == Entry::Type::Link)
        state = FileState::Link;
    else if (entry.size != stamp.size || (entry.modified && stamp.modified && entry.modified != stamp.modified))
        state = FileState::Changed;
    else
        state = entry.modified && stamp.modified ? FileState::Unchanged : FileState::Unverifiable;
    return {};
}

Status upload(Session &session, const std::string &local, const std::string &path, FileStamp &after,
              const CancelFlag &cancel, const Progress &progress, std::optional<std::uint32_t> missingMode)
{
    std::error_code ignored;
    const std::uint64_t size = fs::file_size(local, ignored);
    if (ignored)
        return {Error::Failed, "local"};

    Entry original;
    const Status found = session.stat(path, original, cancel);
    if (!found && found.error != Error::NotFound)
        return found;
    if (found && original.type != Entry::Type::File)
        return {Error::Unsupported, original.type == Entry::Type::Link ? "link" : "not a file"};
    const std::optional<std::uint32_t> mode = found ? original.mode : missingMode;

    const std::string temporary = joinPath(parentPath(path), temporaryName());
    Status status;
    // Los permisos se ponen con el temporal aún vacío: el contenido nunca queda más abierto que el original.
    if (mode) {
        status = session.write(temporary, [](char *, std::size_t) -> std::ptrdiff_t { return 0; }, 0, cancel);
        if (status) {
            const Status changed = session.setMode(temporary, *mode | 0200, cancel);
            // Un archivo nuevo ya nace con 644: sin cambio de permisos, solo ese caso no pierde nada.
            if (!changed && *mode != 0644)
                status = changed;
        }
    }
    if (status)
        status = writeFile(session, local, temporary, size, cancel, progress);
    if (status && mode && !(*mode & 0200))
        status = session.setMode(temporary, *mode, cancel);
    Entry written;
    if (status)
        status = session.stat(temporary, written, cancel);
    if (status && written.size != size)
        status = {Error::Failed, "incomplete"};
    if (status)
        status = session.rename(temporary, path, true, cancel);
    if (!status) {
        // Con la conexión perdida o cancelada, la siguiente operación vuelve a conectar.
        const CancelFlag keepGoing = false;
        session.removeFile(temporary, keepGoing);
        return status;
    }
    Entry published;
    // Ya está publicado: si no se puede consultar, la próxima comprobación avisará.
    after = session.stat(path, published, cancel) ? stampOf(published) : FileStamp{size, std::nullopt, mode};
    return {};
}

Status OpenFile::fetch()
{
    return m_browser->run([this](Session &session, const CancelFlag &cancel) {
        return download(session, m_path, m_local, m_stamp, cancel);
    });
}

Status OpenFile::snapshot()
{
    std::error_code failed;
    fs::copy_file(m_local, m_local + ".upload", fs::copy_options::overwrite_existing, failed);
    return failed ? Status{Error::Failed, "local"} : Status{};
}

Status OpenFile::settle(Session &session, const CancelFlag &cancel, bool &published)
{
    published = false;
    const std::string sent = m_local + ".sent", check = m_local + ".check";
    Entry entry;
    Status status = session.stat(m_path, entry, cancel);
    std::error_code ignored;
    // El tamaño descarta la mayoría sin descargar.
    if (status && entry.type == Entry::Type::File && entry.size == fs::file_size(sent, ignored)) {
        FileStamp stamp;
        status = download(session, m_path, check, stamp, cancel);
        if (status && sameContent(sent, check)) {
            m_stamp = stamp;
            published = true;
        }
        fs::remove(check, ignored);
    }
    if (status || status.error == Error::NotFound) {
        m_uncertain = false;
        return {};
    }
    return status;
}

Status OpenFile::publish(bool overwrite, FileState &state)
{
    return m_browser->run([&](Session &session, const CancelFlag &cancel) {
        state = FileState::Unchanged;
        std::error_code ignored;
        const std::string pending = m_local + ".upload", sent = m_local + ".sent";
        if (m_uncertain) {
            bool published = false;
            Status status = settle(session, cancel, published);
            if (status.error == Error::Network && !cancel)
                status = settle(session, cancel, published);
            if (!status)
                return status;
            // Ya está publicado justo esto: no hay nada que volver a subir.
            if (published && sameContent(pending, sent)) {
                fs::remove(pending, ignored);
                fs::remove(sent, ignored);
                return Status{};
            }
        }
        if (overwrite) {
            m_unverifiedAccepted = true;
        } else {
            Status status = inspect(session, m_path, m_stamp, state, cancel);
            // El servidor pudo cerrar la sesión por inactividad. Solo se ha leído: repetir vuelve a conectar.
            if (status.error == Error::Network && !cancel)
                status = inspect(session, m_path, m_stamp, state, cancel);
            if (!status)
                return status;
            if (state == FileState::Unverifiable && m_unverifiedAccepted)
                state = FileState::Unchanged;
            if (state != FileState::Unchanged)
                return Status{};
        }
        Status status = upload(session, pending, m_path, m_stamp, cancel, {}, m_stamp.mode);
        // El corte pudo llegar después del renombrado.
        m_uncertain = (status.error == Error::Network || status.error == Error::Cancelled)
            && fs::copy_file(pending, sent, fs::copy_options::overwrite_existing, ignored);
        if (!m_uncertain)
            fs::remove(sent, ignored);
        if (status)
            fs::remove(pending, ignored);
        return status;
    });
}

}
