#include "editor/RemoteTree.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace editor::remote {

namespace {

bool inside(const std::string &path, const std::string &folder)
{
    const std::string prefix = folder == "/" ? folder : folder + "/";
    return path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0;
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

}

void sortEntries(std::vector<Entry> &entries)
{
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        const bool first = a.type == Entry::Type::Directory, second = b.type == Entry::Type::Directory;
        if (first != second)
            return first;
        const std::string x = lower(a.name), y = lower(b.name);
        return x != y ? x < y : a.name < b.name;
    });
}

Status Browser::run(const std::function<Status(Session &, const CancelFlag &)> &work)
{
    const std::lock_guard lock(m_mutex);
    return work(*m_session, m_cancel);
}

Status Browser::list(const std::string &directory, std::vector<Entry> &entries)
{
    const std::lock_guard lock(m_mutex);
    Status status = m_session->list(directory, entries, m_cancel);
    if (status.error == Error::Network && !m_cancel) {
        entries.clear();
        status = m_session->list(directory, entries, m_cancel);
    }
    if (!status)
        return status;
    for (Entry &entry : entries) {
        // Con la barra final, el servidor sigue el enlace; si no se puede leer, se queda como archivo.
        std::vector<Entry> target;
        if (entry.type == Entry::Type::Link
            && m_session->list(joinPath(directory, entry.name), target, m_cancel))
            entry.type = Entry::Type::Directory;
    }
    return status;
}

Tree::Tree(std::shared_ptr<Browser> browser, std::string root, std::vector<Entry> entries)
    : m_browser(std::move(browser))
    , m_root(std::move(root))
{
    sortEntries(entries);
    m_listed[m_root] = std::move(entries);
}

Tree::Tree(std::shared_ptr<Browser> browser, std::string root)
    : m_browser(std::move(browser))
    , m_root(std::move(root))
    , m_owner(false)
{
}

Tree::~Tree()
{
    if (m_owner)
        m_browser->stop();
}

std::unique_ptr<Tree> Tree::branch(const std::string &folder) const
{
    std::unique_ptr<Tree> tree(new Tree(m_browser, folder));
    const auto found = m_listed.find(folder);
    if (found != m_listed.end())
        tree->m_listed.insert(*found);
    return tree;
}

const Entry *Tree::entry(const std::string &path) const
{
    const auto folder = m_listed.find(parentPath(path));
    if (folder == m_listed.end())
        return nullptr;
    const std::string name = fileName(path);
    for (const Entry &entry : folder->second) {
        if (entry.name == name)
            return &entry;
    }
    return nullptr;
}

std::vector<TreeRow> Tree::rows() const
{
    std::vector<TreeRow> rows;
    const auto add = [&](const auto &self, const std::string &folder, int depth) -> void {
        const auto found = m_listed.find(folder);
        if (found == m_listed.end())
            return;
        if (found->second.empty())
            rows.push_back({TreeRow::Kind::Empty, folder, {}, depth, false});
        for (const Entry &entry : found->second) {
            const std::string path = joinPath(folder, entry.name);
            const bool directory = entry.type == Entry::Type::Directory;
            const bool open = directory && expanded(path);
            rows.push_back({directory ? TreeRow::Kind::Directory : TreeRow::Kind::File, path, entry.name, depth, open});
            if (!open)
                continue;
            if (m_loading.count(path) != 0 && m_listed.count(path) == 0)
                rows.push_back({TreeRow::Kind::Loading, path, {}, depth + 1, false});
            else
                self(self, path, depth + 1);
        }
    };
    const std::size_t slash = m_root.find_last_of('/');
    const std::string name = m_root == "/" || slash == std::string::npos ? m_root : m_root.substr(slash + 1);
    rows.push_back({TreeRow::Kind::Directory, m_root, name, 0, m_rootExpanded});
    if (m_rootExpanded)
        add(add, m_root, 1);
    return rows;
}

bool Tree::toggle(const std::string &path)
{
    if (path == m_root) {
        m_rootExpanded = !m_rootExpanded;
        if (!m_rootExpanded)
            m_expanded.clear();
        return false;
    }
    if (expanded(path)) {
        // Al plegar, las subcarpetas quedan plegadas.
        std::erase_if(m_expanded, [&](const std::string &other) { return other == path || inside(other, path); });
        return false;
    }
    m_expanded.insert(path);
    return m_listed.count(path) == 0 && m_loading.count(path) == 0;
}

TreeLoad::TreeLoad(Tree &tree, std::string folder)
    : m_browser(tree.m_browser)
    , m_folders{std::move(folder)}
{
    for (const std::string &path : tree.m_expanded) {
        if (inside(path, m_folders.front()))
            m_folders.push_back(path);
    }
    tree.m_loading.insert(m_folders.front());
}

Status TreeLoad::run()
{
    for (const std::string &folder : m_folders) {
        std::vector<Entry> entries;
        const Status status = m_browser->list(folder, entries);
        if (status) {
            sortEntries(entries);
            m_listed[folder] = std::move(entries);
        } else if (folder == m_folders.front() || status.error == Error::Network
                   || status.error == Error::Cancelled) {
            return m_status = status;
        }
        // Una subcarpeta que ya no está o no se puede leer solo queda plegada.
    }
    return m_status = {};
}

void TreeLoad::apply(Tree &tree)
{
    const std::string &base = m_folders.front();
    tree.m_loading.erase(base);
    if (!m_status) {
        if (tree.m_listed.count(base) == 0)
            tree.m_expanded.erase(base);
        return;
    }
    std::erase_if(tree.m_listed, [&](const auto &item) { return item.first == base || inside(item.first, base); });
    tree.m_listed.merge(m_listed);
    // Lo que no se volvió a leer deja de estar desplegado.
    std::erase_if(tree.m_expanded, [&](const std::string &path) {
        return inside(path, base) && tree.m_listed.count(path) == 0 && tree.m_loading.count(path) == 0;
    });
}

}
