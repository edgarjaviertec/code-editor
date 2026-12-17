#include "editor/EditorEngine.hpp"
#include "editor/Unicode.hpp"

namespace editor {

DocumentId EditorEngine::newDocument(std::string_view initial)
{
    if (!Unicode::isValid(initial))
        return 0;
    TextBuffer buffer;
    buffer.setText(initial);
    m_documents.emplace(m_lastId + 1, std::move(buffer));
    return ++m_lastId;
}

bool EditorEngine::contains(DocumentId id, int line) const
{
    const auto found = m_documents.find(id);
    return found != m_documents.end() && line >= 0 && line < found->second.lineCount();
}

std::string_view EditorEngine::line(DocumentId id, int line) const
{
    return m_documents.at(id).line(line);
}

}
