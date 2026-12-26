#include "editor/RemoteOperation.hpp"

#include "editor/RemoteFile.hpp"

#include <cstdio>
#include <filesystem>
#include <random>

namespace editor::remote {

namespace fs = std::filesystem;

namespace {

Status requireFree(Session &session, const std::string &path, const CancelFlag &cancel)
{
    Entry entry;
    const Status status = session.stat(path, entry, cancel);
    if (status.error == Error::NotFound)
        return {};
    return status ? Status{Error::Exists, {}} : status;
}

/// La copia pasa por este equipo: ni SFTP ni FTP copian dentro del servidor.
Status duplicate(Session &session, const std::string &path, const std::string &target, const CancelFlag &cancel)
{
    Entry original;
    if (Status status = session.stat(path, original, cancel); !status)
        return status;
    if (Status status = requireFree(session, target, cancel); !status)
        return status;
    std::random_device random;
    char name[40];
    std::snprintf(name, sizeof name, "code-editor-copy-%08x%08x", random(), random());
    std::error_code failed;
    const fs::path folder = fs::temp_directory_path(failed) / name;
    // Privada: puede llevar contraseñas de un config.php.
    if (failed || !fs::create_directory(folder, failed))
        return {Error::Failed, "local"};
    fs::permissions(folder, fs::perms::owner_all, failed);
    const std::string local = (folder / "copy").string();
    FileStamp stamp;
    Status status = download(session, path, local, stamp, cancel);
    if (status)
        status = requireFree(session, target, cancel);
    if (status)
        status = upload(session, local, target, stamp, cancel, {}, original.mode);
    fs::remove_all(folder, failed);
    return status;
}

}

std::size_t stemLength(std::string_view name)
{
    const std::size_t dot = name.find_last_of('.');
    return dot == std::string_view::npos || dot == 0 ? name.size() : dot;
}

Status Operation::run()
{
    const std::string &named = m_kind == Kind::Rename || m_kind == Kind::Duplicate ? m_target : m_path;
    if (!validName(fileName(named)) || !validPath(named))
        return {Error::InvalidName, {}};
    if (m_kind == Kind::Duplicate) {
        // Con su propia conexión, para que un archivo grande no detenga el árbol ni los guardados.
        const std::unique_ptr<Session> session = m_browser->another();
        const CancelFlag cancel = false;
        return duplicate(*session, m_path, m_target, cancel);
    }
    return m_browser->run([this](Session &session, const CancelFlag &cancel) -> Status {
        const auto work = [&]() -> Status {
            if (m_kind == Kind::Delete)
                return session.removeFile(m_path, cancel);
            if (Status status = requireFree(session, m_kind == Kind::Rename ? m_target : m_path, cancel); !status)
                return status;
            if (m_kind == Kind::NewFolder)
                return session.makeDirectory(m_path, cancel);
            if (m_kind == Kind::Rename)
                return session.rename(m_path, m_target, false, cancel);
            return session.write(m_path, [](char *, std::size_t) -> std::ptrdiff_t { return 0; }, 0, cancel);
        };
        Status status = work();
        // El servidor pudo cerrar la conexión por inactividad. Solo se repite lo que no llegó a cambiar nada.
        Entry entry;
        if (status.error == Error::Network && !cancel && session.stat(m_path, entry, cancel).error != Error::Network
            && (m_kind == Kind::NewFile || m_kind == Kind::NewFolder))
            status = work();
        return status;
    });
}

}
