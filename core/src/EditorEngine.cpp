#include "editor/EditorEngine.hpp"
#include "editor/Document.hpp"
#include "editor/Unicode.hpp"

namespace editor {

EditorEngine::EditorEngine() = default;
EditorEngine::~EditorEngine() = default;

DocumentId EditorEngine::newDocument(std::string_view initial)
{
    if (!Unicode::isValid(initial))
        return 0;
    m_documents.emplace(m_lastId + 1, std::make_unique<Document>(initial));
    return ++m_lastId;
}

Document *EditorEngine::document(DocumentId id)
{
    const auto found = m_documents.find(id);
    return found == m_documents.end() ? nullptr : found->second.get();
}

const Document *EditorEngine::document(DocumentId id) const
{
    const auto found = m_documents.find(id);
    return found == m_documents.end() ? nullptr : found->second.get();
}

bool EditorEngine::contains(DocumentId id, int line) const
{
    const Document *found = document(id);
    return found && line >= 0 && line < found->buffer().lineCount();
}

std::string_view EditorEngine::line(DocumentId id, int line) const
{
    return document(id)->buffer().line(line);
}

}
