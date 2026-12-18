#include "editor/FileIndex.hpp"

#include "editor/Workspace.hpp"

#include <algorithm>

#include <sys/stat.h>

namespace editor {

namespace {

bool keyOf(const fs::path &path, std::pair<std::uint64_t, std::uint64_t> &key)
{
    struct stat info;
    if (::stat(path.c_str(), &info) != 0)
        return false;
    key = {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino)};
    return true;
}

std::string lowered(std::string_view text)
{
    std::string result(text);
    for (char &c : result) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return result;
}

bool isSubsequence(std::string_view query, std::string_view text)
{
    std::size_t next = 0;
    for (const char c : text) {
        if (next < query.size() && c == query[next])
            ++next;
    }
    return next == query.size();
}

// Prioridad de mayor a menor: nombre exacto, prefijo del nombre, fragmento contiguo del
// nombre, subsecuencia del nombre, fragmento contiguo de la ruta y subsecuencia de la ruta.
int scoreOf(std::string_view query, std::string_view lower, std::size_t nameStart)
{
    const std::string_view name = lower.substr(nameStart);
    if (name == query)
        return 1000;
    if (name.starts_with(query))
        return 800;
    if (name.find(query) != std::string_view::npos)
        return 600;
    if (isSubsequence(query, name))
        return 400;
    if (lower.find(query) != std::string_view::npos)
        return 300;
    if (isSubsequence(query, lower))
        return 200;
    return 0;
}

}

void FileIndex::start(std::vector<fs::path> roots)
{
    m_roots = std::move(roots);
    m_pending.clear();
    m_files.clear();
    m_seenFiles.clear();
    m_seenDirectories.clear();
    for (std::size_t i = 0; i < m_roots.size(); ++i) {
        Key key;
        // Una raíz anidada en otra ya se recorre desde la primera.
        if (keyOf(m_roots[i], key) && m_seenDirectories.insert(key).second)
            m_pending.push_back({m_roots[i], i});
    }
}

bool FileIndex::advance(std::size_t directoryBudget, const std::atomic_bool &cancel)
{
    for (std::size_t done = 0; done < directoryBudget && !m_pending.empty(); ++done) {
        if (cancel)
            return false;
        Pending current = std::move(m_pending.front());
        m_pending.pop_front();
        const Listing listing = Workspace::readChildren(current.path, cancel);
        // Una carpeta ilegible se omite: no se reintenta durante este recorrido.
        if (listing.error)
            continue;
        for (const Entry &entry : listing.entries) {
            Key key;
            if (!keyOf(entry.path, key))
                continue;
            if (entry.directory) {
                if (m_seenDirectories.insert(key).second)
                    m_pending.push_back({entry.path, current.root});
                continue;
            }
            if (!m_seenFiles.insert(key).second)
                continue;
            std::string relative = entry.path.lexically_relative(m_roots[current.root]).string();
            const std::size_t slash = relative.rfind('/');
            File file{entry.path, std::move(relative), {}, 0};
            file.nameStart = slash == std::string::npos ? 0 : slash + 1;
            file.lower = lowered(file.relative);
            m_files.push_back(std::move(file));
        }
    }
    return m_pending.empty();
}

std::vector<FileHit> FileIndex::top(std::string_view query, std::size_t limit) const
{
    const std::string needle = lowered(query);
    struct Scored {
        int score;
        const File *file;
    };
    std::vector<Scored> found;
    for (const File &file : m_files) {
        const int score = needle.empty() ? 1 : scoreOf(needle, file.lower, file.nameStart);
        if (score > 0)
            found.push_back({score, &file});
    }
    const auto better = [](const Scored &a, const Scored &b) {
        if (a.score != b.score)
            return a.score > b.score;
        if (a.file->relative.size() != b.file->relative.size())
            return a.file->relative.size() < b.file->relative.size();
        return a.file->relative < b.file->relative;
    };
    const std::size_t count = std::min(limit, found.size());
    std::partial_sort(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(count), found.end(), better);
    std::vector<FileHit> hits;
    hits.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        hits.push_back({found[i].file->path, found[i].file->relative, found[i].score});
    return hits;
}

}
