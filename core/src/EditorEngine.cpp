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

std::optional<DocumentId> EditorEngine::findOpen(const fs::path &path) const
{
    std::error_code ec;
    const fs::path key = FileIO::key(path, ec);
    if (ec)
        return std::nullopt;
    for (const auto &[id, document] : m_documents) {
        const fs::path &open = document->file().path;
        if (open.empty())
            continue;
        // equivalent() cubre lo que la ruta no delata, como mayúsculas o enlaces duros.
        std::error_code ignored;
        if (FileIO::key(open, ignored) == key || fs::equivalent(open, path, ignored))
            return id;
    }
    return std::nullopt;
}

DocumentId EditorEngine::openFile(const fs::path &path, std::error_code &ec)
{
    ec.clear();
    if (const auto open = findOpen(path))
        return *open;
    const fs::path absolute = fs::absolute(path, ec);
    if (ec)
        return 0;
    // El sello se toma antes de leer: un cambio durante la lectura dará conflicto al guardar.
    const auto stamp = FileIO::stamp(absolute, ec);
    if (ec)
        return 0;
    const FileData data = FileIO::read(absolute, ec);
    if (ec)
        return 0;
    auto document = std::make_unique<Document>(data.utf8);
    document->setFile({absolute, stamp, data.bom, data.crlf});
    m_documents.emplace(m_lastId + 1, std::move(document));
    return ++m_lastId;
}

bool EditorEngine::saveAs(DocumentId id, const fs::path &path, std::error_code &ec, bool overwrite)
{
    ec.clear();
    Document *target = document(id);
    if (!target || path.empty()) {
        ec = std::make_error_code(std::errc::invalid_argument);
        return false;
    }
    if (const auto open = findOpen(path); open && *open != id) {
        ec = FileError::AlreadyOpen;
        return false;
    }
    FileInfo file = target->file();
    const fs::path absolute = fs::absolute(path, ec);
    if (ec)
        return false;

    std::optional<FileStamp> expected;
    if (overwrite) {
        expected = FileIO::stamp(absolute, ec);
        if (ec)
            return false;
    } else if (const auto open = findOpen(path); open && *open == id) {
        expected = file.stamp;
    }

    const TextBuffer &buffer = target->buffer();
    const int last = buffer.lineCount() - 1;
    const TextRange all{{0, 0}, {last, static_cast<int>(buffer.line(last).size())}};
    if (!FileIO::write({absolute, buffer.text(all), file.bom, file.crlf}, expected, ec))
        return false;

    file.path = absolute;
    std::error_code ignored;
    // Si no se puede sellar, el siguiente guardado pedirá confirmación.
    file.stamp = FileIO::stamp(absolute, ignored);
    target->setFile(std::move(file));
    target->markClean();
    return true;
}

bool EditorEngine::close(DocumentId id, bool discard)
{
    const Document *found = document(id);
    if (!found || (found->modified() && !discard))
        return false;
    m_documents.erase(id);
    return true;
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
