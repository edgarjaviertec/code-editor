#include "editor/Workspace.hpp"

#include <algorithm>

namespace editor {

NodeId Workspace::addRoot(const fs::path &path, std::error_code &ec)
{
    const fs::path canonical = fs::canonical(path, ec);
    if (ec)
        return 0;
    const bool directory = fs::is_directory(canonical, ec);
    if (ec)
        return 0;
    if (!directory) {
        ec = std::make_error_code(std::errc::not_a_directory);
        return 0;
    }
    for (const NodeId root : m_roots) {
        if (m_nodes.at(root).path == canonical)
            return root;
    }
    const NodeId id = ++m_lastNode;
    m_nodes.emplace(id, Node{.root = id, .path = canonical, .depth = 0, .directory = true});
    m_roots.push_back(id);
    ++m_revision;
    rebuildRows();
    return id;
}

bool Workspace::removeRoot(NodeId root)
{
    const auto position = std::find(m_roots.begin(), m_roots.end(), root);
    if (position == m_roots.end())
        return false;
    discardChildren(m_nodes.at(root));
    m_nodes.erase(root);
    m_roots.erase(position);
    ++m_revision;
    rebuildRows();
    return true;
}

bool Workspace::contains(NodeId node) const
{
    return m_nodes.contains(node);
}

std::vector<fs::path> Workspace::roots() const
{
    std::vector<fs::path> paths;
    for (const NodeId root : m_roots)
        paths.push_back(m_nodes.at(root).path);
    return paths;
}

std::uint64_t Workspace::expand(NodeId id)
{
    const auto found = m_nodes.find(id);
    if (found == m_nodes.end() || !found->second.directory)
        return 0;
    Node &node = found->second;
    node.expanded = true;
    std::uint64_t generation = 0;
    if (node.state == State::Unloaded || node.state == State::Failed) {
        node.state = State::Loading;
        node.error.clear();
        node.generation = generation = ++m_lastGeneration;
    }
    rebuildRows();
    return generation;
}

void Workspace::collapse(NodeId id)
{
    const auto found = m_nodes.find(id);
    if (found == m_nodes.end())
        return;
    Node &node = found->second;
    node.expanded = false;
    if (node.state == State::Loading)
        node.state = State::Unloaded;
    rebuildRows();
}

void Workspace::refresh(NodeId id)
{
    const auto found = m_nodes.find(id);
    if (found == m_nodes.end() || !found->second.directory)
        return;
    Node &node = found->second;
    discardChildren(node);
    node.state = State::Unloaded;
    node.error.clear();
    ++m_revision;
    rebuildRows();
}

Listing Workspace::readChildren(const fs::path &path, const std::atomic_bool &cancel)
{
    Listing listing;
    // Una subcarpeta pudo cambiarse por un enlace después de listarla.
    if (fs::is_symlink(fs::symlink_status(path, listing.error))) {
        listing.error = std::make_error_code(std::errc::not_a_directory);
        return listing;
    }
    if (listing.error)
        return listing;

    fs::directory_iterator entry(path, listing.error);
    for (; !listing.error && entry != fs::directory_iterator(); entry.increment(listing.error)) {
        if (cancel) {
            listing.error = std::make_error_code(std::errc::operation_canceled);
            break;
        }
        // Un hijo que desaparece o no se puede consultar se omite sin perder el resto.
        std::error_code ignored;
        const fs::file_status own = entry->symlink_status(ignored);
        if (fs::is_directory(own))
            listing.entries.push_back({entry->path(), true});
        // status sigue el enlace: solo se admiten los que acaban en un archivo normal.
        else if (fs::is_regular_file(own)
                 || (fs::is_symlink(own) && fs::is_regular_file(entry->status(ignored))))
            listing.entries.push_back({entry->path(), false});
    }
    if (listing.error) {
        listing.entries.clear();
        return listing;
    }
    std::sort(listing.entries.begin(), listing.entries.end(), [](const Entry &a, const Entry &b) {
        if (a.directory != b.directory)
            return a.directory;
        return a.path.native() < b.path.native();
    });
    return listing;
}

bool Workspace::accept(NodeId id, std::uint64_t generation, Listing result)
{
    const auto found = m_nodes.find(id);
    if (found == m_nodes.end())
        return false;
    Node &node = found->second;
    if (node.state != State::Loading || node.generation != generation)
        return false;

    if (result.error == std::errc::operation_canceled) {
        node.state = State::Unloaded;
    } else if (result.error) {
        node.state = State::Failed;
        node.error = result.error;
    } else {
        node.state = State::Ready;
        // Insertar en el mapa no invalida «node»: las referencias sobreviven al rehash.
        for (Entry &entry : result.entries) {
            const NodeId child = ++m_lastNode;
            m_nodes.emplace(child, Node{.root = node.root, .path = std::move(entry.path),
                                        .depth = node.depth + 1, .directory = entry.directory});
            node.children.push_back(child);
        }
    }
    rebuildRows();
    return true;
}

void Workspace::discardChildren(Node &node)
{
    for (const NodeId child : node.children) {
        discardChildren(m_nodes.at(child));
        m_nodes.erase(child);
    }
    node.children.clear();
}

void Workspace::rebuildRows()
{
    m_rows.clear();
    for (const NodeId root : m_roots)
        appendRows(root);
}

void Workspace::appendRows(NodeId id)
{
    const Node &node = m_nodes.at(id);
    m_rows.push_back({id, node.root, node.path, node.depth, node.expanded, node.directory, node.error,
                      node.expanded && node.state == State::Ready && node.children.empty()});
    if (!node.expanded)
        return;
    for (const NodeId child : node.children)
        appendRows(child);
}

}
