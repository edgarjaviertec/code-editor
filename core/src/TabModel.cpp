#include "editor/TabModel.hpp"

#include <algorithm>

namespace editor {

std::optional<WindowId> TabModel::owner(DocumentId id) const
{
    for (const auto &[window, documents] : m_windows) {
        if (std::find(documents.begin(), documents.end(), id) != documents.end())
            return window;
    }
    return std::nullopt;
}

bool TabModel::attach(WindowId window, DocumentId id)
{
    if (owner(id))
        return false;
    m_windows[window].push_back(id);
    return true;
}

bool TabModel::move(DocumentId id, WindowId target, std::size_t index)
{
    if (!owner(id))
        return false;
    remove(id);
    auto &documents = m_windows[target];
    index = std::min(index, documents.size());
    documents.insert(documents.begin() + static_cast<std::ptrdiff_t>(index), id);
    return true;
}

void TabModel::remove(DocumentId id)
{
    for (auto window = m_windows.begin(); window != m_windows.end();) {
        std::erase(window->second, id);
        window = window->second.empty() ? m_windows.erase(window) : std::next(window);
    }
}

std::vector<DocumentId> TabModel::tabs(WindowId window) const
{
    const auto found = m_windows.find(window);
    return found == m_windows.end() ? std::vector<DocumentId>() : found->second;
}

}
