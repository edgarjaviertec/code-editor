#include "editor/RemoteFile.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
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

Status OpenFile::publish(bool overwrite, FileState &state)
{
    return m_browser->run([&](Session &session, const CancelFlag &cancel) {
        state = FileState::Unchanged;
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
        Status status = upload(session, m_local + ".upload", m_path, m_stamp, cancel, {}, m_stamp.mode);
        std::error_code ignored;
        if (status)
            fs::remove(m_local + ".upload", ignored);
        return status;
    });
}

}
