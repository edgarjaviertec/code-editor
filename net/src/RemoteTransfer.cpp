#include "editor/RemoteTransfer.hpp"

#include "editor/RemoteFile.hpp"

#include <sys/stat.h>

#include <cerrno>
#include <filesystem>

namespace editor::remote {

namespace {

Status localInfo(const std::string &path, FileInfo &info)
{
    struct stat found {};
    info = {};
    if (::stat(path.c_str(), &found) != 0)
        return errno == ENOENT ? Status{} : Status{Error::Failed, "local"};
    info = {true, S_ISDIR(found.st_mode), static_cast<std::uint64_t>(found.st_size),
            static_cast<std::int64_t>(found.st_mtime)};
    return {};
}

Status remoteInfo(Session &session, const std::string &path, FileInfo &info, const CancelFlag &cancel)
{
    Entry entry;
    info = {};
    const Status status = session.stat(path, entry, cancel);
    if (status.error == Error::NotFound)
        return {};
    if (status)
        info = {true, entry.type == Entry::Type::Directory, entry.size, entry.modified};
    return status;
}

}

void Transfer::next()
{
    ++m_index;
    m_done = 0;
    m_total = 0;
}

Status Transfer::check(FileInfo &source, FileInfo &destination)
{
    const Item &current = item();
    const bool upload = m_direction == Direction::Upload;
    const auto look = [&] {
        Status status = upload ? localInfo(current.local, source)
                               : remoteInfo(*m_session, current.remote, source, m_cancel);
        if (status && (!source.exists || source.folder))
            status = {Error::NotFound, upload ? "local" : ""};
        if (status)
            status = upload ? remoteInfo(*m_session, current.remote, destination, m_cancel)
                            : localInfo(current.local, destination);
        return status;
    };
    Status status = look();
    // El servidor pudo cerrar la conexión mientras se esperaba una respuesta del usuario.
    if (status.error == Error::Network && !m_cancel)
        status = look();
    if (status)
        m_total = source.size;
    return status;
}

Status Transfer::copy()
{
    const Item &current = item();
    const auto progress = [this](std::uint64_t done, std::uint64_t total) {
        m_done = done;
        if (total > 0)
            m_total = total;
    };
    const auto attempt = [&] {
        if (m_direction == Direction::Upload) {
            FileStamp after;
            return upload(*m_session, current.local, current.remote, after, m_cancel, progress);
        }
        FileStamp stamp;
        return download(*m_session, current.remote, current.local, stamp, m_cancel, progress);
    };
    Status status = attempt();
    if (status.error == Error::Network && !m_cancel && m_done == 0)
        status = attempt();
    return status;
}

int newerSide(const FileInfo &source, const FileInfo &destination)
{
    if (!source.modified || !destination.modified || *source.modified == *destination.modified)
        return 0;
    return *source.modified > *destination.modified ? 1 : -1;
}

}
