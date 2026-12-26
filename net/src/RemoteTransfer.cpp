#include "editor/RemoteTransfer.hpp"

#include "editor/RemoteFile.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>

namespace fs = std::filesystem;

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

/// Si `path` está dentro de la carpeta `folder`.
bool inside(const std::string &path, const std::string &folder)
{
    return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/';
}

}

std::size_t Transfer::afterCurrent() const
{
    std::size_t next = m_index + 1;
    if (m_index < m_items.size() && item().folder) {
        while (next < m_items.size() && inside(m_items[next].remote, item().remote))
            ++next;
    }
    return next;
}

void Transfer::next(bool failed)
{
    std::size_t following = m_index + 1;
    if (failed && !finished()) {
        following = afterCurrent();
        const auto source = [this](const Item &each) { return m_direction == Direction::Upload ? each.local : each.remote; };
        const std::size_t before = m_failed.size();
        for (std::size_t i = m_index; i < following; ++i) {
            if (!m_items[i].folder)
                m_failed.push_back(source(m_items[i]));
        }
        // Sin archivos dentro, lo que falta es la carpeta.
        if (m_failed.size() == before)
            m_failed.push_back(source(item()));
    }
    m_index = following;
    m_copied = false;
    m_done = 0;
    m_total = 0;
}

std::size_t Transfer::shownCount() const
{
    std::size_t files = 0;
    for (const Item &each : m_items)
        files += !each.folder;
    return files ? files : m_items.size();
}

std::size_t Transfer::shownIndex() const
{
    std::size_t files = 0, before = 0;
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        files += !m_items[i].folder;
        before += !m_items[i].folder && i < m_index;
    }
    return files ? std::min(before, files - 1) : std::min(m_index, m_items.size() - 1);
}

std::vector<std::string> Transfer::missing() const
{
    std::vector<std::string> paths = m_unread;
    paths.insert(paths.end(), m_failed.begin(), m_failed.end());
    const std::size_t first = m_index + (m_copied ? 1 : 0);
    for (std::size_t i = first; i < m_items.size(); ++i) {
        // Una carpeta solo se nombra si no llevaba nada dentro.
        const bool empty = i + 1 >= m_items.size() || !inside(m_items[i + 1].remote, m_items[i].remote);
        if (!m_items[i].folder || empty)
            paths.push_back(m_direction == Direction::Upload ? m_items[i].local : m_items[i].remote);
    }
    return paths;
}

Status Transfer::list(const std::string &directory, std::vector<Entry> &entries)
{
    Status status = m_session->list(directory, entries, m_cancel);
    if (status.error == Error::Network && !m_cancel) {
        entries.clear();
        status = m_session->list(directory, entries, m_cancel);
    }
    return status;
}

/// Añade lo que hay dentro de la carpeta, cada subcarpeta antes que su contenido. Lo que no se puede leer se
/// anota y se sigue; solo la cancelación y la red detienen el recorrido.
Status Transfer::expand(const Item &folder, std::vector<Item> &items)
{
    if (m_cancel)
        return {Error::Cancelled, {}};
    // Nombre, y si es carpeta. Los enlaces no se siguen: pueden salir de la carpeta o formar un ciclo.
    std::vector<std::pair<std::string, bool>> found;
    if (m_direction == Direction::Upload) {
        std::error_code error;
        for (fs::directory_iterator entry(folder.local, error), end; !error && entry != end; entry.increment(error)) {
            const std::string name = entry->path().filename().string();
            std::error_code ignored;
            const fs::file_type type = entry->symlink_status(ignored).type();
            if (!validName(name) || (type != fs::file_type::regular && type != fs::file_type::directory))
                m_skipped.push_back(entry->path().string());
            else
                found.emplace_back(name, type == fs::file_type::directory);
        }
        if (error)
            m_unread.push_back(folder.local);
    } else {
        std::vector<Entry> entries;
        const Status status = list(folder.remote, entries);
        if (status.error == Error::Network || status.error == Error::Cancelled)
            return status;
        if (!status)
            m_unread.push_back(folder.remote);
        for (const Entry &entry : entries) {
            if (entry.name == "." || entry.name == "..")
                continue;
            // El nombre lo pone el servidor: con una barra escribiría fuera de la carpeta elegida.
            if (!validName(entry.name) || (entry.type != Entry::Type::File && entry.type != Entry::Type::Directory))
                m_skipped.push_back(joinPath(folder.remote, entry.name));
            else
                found.emplace_back(entry.name, entry.type == Entry::Type::Directory);
        }
    }
    std::sort(found.begin(), found.end());
    for (const auto &[name, directory] : found) {
        const Item child{(fs::path(folder.local) / name).string(), joinPath(folder.remote, name), directory};
        items.push_back(child);
        if (directory) {
            if (Status status = expand(child, items); !status)
                return status;
        }
    }
    return {};
}

Status Transfer::scan()
{
    m_scanned.clear();
    m_skipped.clear();
    m_unread.clear();
    m_hasFolders = false;
    for (Item root : m_items) {
        FileInfo info;
        const Status found = m_direction == Direction::Upload ? localInfo(root.local, info)
                                                              : remoteInfo(*m_session, root.remote, info, m_cancel);
        if (m_cancel)
            return {Error::Cancelled, {}};
        // Si no se puede consultar, `check` dará el fallo de ese elemento.
        root.folder = found && info.folder;
        m_scanned.push_back(root);
        if (root.folder) {
            m_hasFolders = true;
            if (Status status = expand(root, m_scanned); !status)
                return status;
        }
    }
    return {};
}

void Transfer::apply()
{
    m_items = std::move(m_scanned);
    m_scanned.clear();
}

Status Transfer::check(FileInfo &source, FileInfo &destination)
{
    const Item &current = item();
    const bool upload = m_direction == Direction::Upload;
    const auto look = [&] {
        Status status = upload ? localInfo(current.local, source)
                               : remoteInfo(*m_session, current.remote, source, m_cancel);
        if (status && (!source.exists || source.folder != current.folder))
            status = {Error::NotFound, upload ? "local" : ""};
        if (status)
            status = upload ? remoteInfo(*m_session, current.remote, destination, m_cancel)
                            : localInfo(current.local, destination);
        if (status && current.folder && destination.exists) {
            if (destination.folder)
                destination = {};
            else
                status = {Error::Exists, "not a folder"};
        }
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
    const auto makeFolder = [&]() -> Status {
        if (m_cancel)
            return {Error::Cancelled, {}};
        if (m_direction == Direction::Download) {
            std::error_code failed;
            fs::create_directory(current.local, failed);
            return failed ? Status{Error::Failed, "local"} : Status{};
        }
        FileInfo there;
        Status status = remoteInfo(*m_session, current.remote, there, m_cancel);
        if (status && !there.exists)
            status = m_session->makeDirectory(current.remote, m_cancel);
        else if (status && !there.folder)
            status = {Error::Exists, "not a folder"};
        return status;
    };
    Status status = current.folder ? makeFolder() : attempt();
    if (status.error == Error::Network && !m_cancel && m_done == 0)
        status = current.folder ? makeFolder() : attempt();
    m_copied = static_cast<bool>(status);
    return status;
}

int newerSide(const FileInfo &source, const FileInfo &destination)
{
    if (!source.modified || !destination.modified || *source.modified == *destination.modified)
        return 0;
    return *source.modified > *destination.modified ? 1 : -1;
}

}
