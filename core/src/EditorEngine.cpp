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
    return finish(perform(prepareOpen(path)), ec);
}

bool EditorEngine::saveAs(DocumentId id, const fs::path &path, std::error_code &ec, bool overwrite)
{
    return finish(perform(prepareSave(id, path, overwrite)), ec) != 0;
}

FileRequest EditorEngine::prepareOpen(const fs::path &path)
{
    FileRequest request;
    if (const auto open = findOpen(path)) {
        request.id = *open;
        request.data.path = path;
        return request;
    }
    request.data.path = fs::absolute(path, request.error);
    return request;
}

FileRequest EditorEngine::prepareSave(DocumentId id, const fs::path &path, bool overwrite)
{
    FileRequest request;
    request.kind = FileRequest::Kind::Save;
    request.id = id;
    request.overwrite = overwrite;
    Document *target = document(id);
    if (!target || path.empty()) {
        request.error = std::make_error_code(std::errc::invalid_argument);
        return request;
    }
    const auto open = findOpen(path);
    if (open && *open != id) {
        request.error = FileError::AlreadyOpen;
        return request;
    }
    const FileInfo &file = target->file();
    // Sin «overwrite», solo el archivo propio puede existir, y sin haber cambiado.
    if (open)
        request.expected = file.stamp;

    const TextBuffer &buffer = target->buffer();
    const int last = buffer.lineCount() - 1;
    const TextRange all{{0, 0}, {last, static_cast<int>(buffer.line(last).size())}};
    request.data = {fs::absolute(path, request.error), buffer.text(all), file.bom, file.lineEnding, file.encoding};
    request.checkpoint = target->checkpoint();
    return request;
}

FileResult EditorEngine::perform(const FileRequest &request)
{
    FileResult result;
    result.request = request;
    result.error = request.error;
    if (result.error)
        return result;

    const fs::path &path = request.data.path;
    if (request.kind == FileRequest::Kind::Open) {
        if (request.id != 0)
            return result;
        // El sello se toma antes de leer: un cambio durante la lectura dará conflicto al guardar.
        result.stamp = FileIO::stamp(path, result.error);
        if (!result.error)
            result.data = FileIO::read(path, result.error, request.encoding);
        return result;
    }

    std::optional<FileStamp> expected = request.expected;
    if (request.overwrite) {
        expected = FileIO::stamp(path, result.error);
        if (result.error)
            return result;
    }
    if (FileIO::write(request.data, expected, result.error)) {
        std::error_code ignored;
        // Si no se puede sellar, el siguiente guardado pedirá confirmación.
        result.stamp = FileIO::stamp(path, ignored);
    }
    return result;
}

DocumentId EditorEngine::finish(FileResult result, std::error_code &ec)
{
    ec = result.error;
    if (ec)
        return 0;
    const FileRequest &request = result.request;

    if (request.kind == FileRequest::Kind::Open) {
        // Ya estaba abierto, o se abrió por otra ruta mientras se leía.
        if (request.id != 0 && document(request.id))
            return request.id;
        if (const auto open = findOpen(request.data.path))
            return *open;
        if (request.id != 0) {
            ec = std::make_error_code(std::errc::operation_canceled);
            return 0;
        }
        auto opened = std::make_unique<Document>(result.data.utf8);
        opened->setFile({request.data.path, result.stamp, result.data.bom, result.data.lineEnding, result.data.encoding});
        opened->markFormatSaved(result.data.bom, result.data.lineEnding, result.data.encoding);
        m_documents.emplace(m_lastId + 1, std::move(opened));
        return ++m_lastId;
    }

    Document *target = document(request.id);
    if (!target) {
        ec = std::make_error_code(std::errc::operation_canceled);
        return 0;
    }
    if (const auto open = findOpen(request.data.path); open && *open != request.id) {
        ec = FileError::AlreadyOpen;
        return 0;
    }
    FileInfo file = target->file();
    file.path = request.data.path;
    file.stamp = result.stamp;
    target->setFile(std::move(file));
    // Solo queda limpio lo que se escribió, no lo tecleado mientras tanto.
    target->markClean(request.checkpoint);
    // Solo se escribió el formato de la petición, no uno elegido mientras tanto.
    target->markFormatSaved(request.data.bom, request.data.lineEnding, request.data.encoding);
    return request.id;
}

bool EditorEngine::reopen(DocumentId id, std::string_view encoding, std::error_code &ec)
{
    return reread(id, encoding, false, ec);
}

bool EditorEngine::reload(DocumentId id, std::error_code &ec)
{
    const Document *target = document(id);
    if (!target) {
        ec = std::make_error_code(std::errc::no_such_file_or_directory);
        return false;
    }
    const std::string encoding = target->file().encoding;
    return reread(id, encoding, true, ec);
}

bool EditorEngine::reread(DocumentId id, std::string_view encoding, bool discardChanges, std::error_code &ec)
{
    ec.clear();
    Document *target = document(id);
    if (!target) {
        ec = std::make_error_code(std::errc::no_such_file_or_directory);
        return false;
    }
    const FileInfo &file = target->file();
    if (file.path.empty()) {
        ec = FileError::NoPath;
        return false;
    }
    if (target->modified() && !discardChanges) {
        ec = FileError::Unsaved;
        return false;
    }
    const fs::path path = file.path;
    const std::optional<FileStamp> stamp = FileIO::stamp(path, ec);
    if (ec)
        return false;
    FileData data = FileIO::read(path, ec, encoding);
    if (ec)
        return false;
    target->reload(data.utf8, {path, stamp, data.bom, data.lineEnding, data.encoding});
    return true;
}

bool EditorEngine::close(DocumentId id, bool discard)
{
    const Document *found = document(id);
    if (!found || (found->modified() && !discard))
        return false;
    if (const auto counting = m_counts.find(id); counting != m_counts.end()) {
        if (counting->second.cancelled)
            counting->second.cancelled->store(true);
        m_counts.erase(counting);
    }
    m_tabs.remove(id);
    m_documents.erase(id);
    return true;
}

CountRequest EditorEngine::prepareCount(DocumentId id, std::string_view pattern, Searcher::Options options,
                                        std::optional<TextRange> scope)
{
    CountRequest request;
    const Document *target = document(id);
    if (!target)
        return request;
    // Todo se prepara en locales y solo se publica al final: si la copia falla (bad_alloc), la entrada
    // anterior queda intacta y no hay una petición a medias.
    const auto found = m_counts.find(id);
    const Counting *previous = found == m_counts.end() ? nullptr : &found->second;
    if (previous && previous->cancelled)
        previous->cancelled->store(true);
    auto text = previous && previous->revision == target->revision() ? previous->text.lock() : nullptr;
    if (!text)
        text = std::make_shared<const TextBuffer>(target->buffer());
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    Counting counting{++m_lastCount, target->revision(), text, cancelled};
    request = {id, counting.revision, counting.number, std::string(pattern), options, scope, std::move(text),
               std::move(cancelled), target->primaryRange()};
    m_counts[id] = std::move(counting);
    return request;
}

CountResult EditorEngine::perform(const CountRequest &request)
{
    CountResult result{request.id, request.revision, request.number, CountResult::Status::Failed, 0};
    if (!request.text || !request.cancelled)
        return result;
    try {
        const Searcher query(request.pattern, request.options,
                             [&request] { return request.cancelled->load(); });
        query.checkCancelled();
        if (!query.valid()) {
            result.status = CountResult::Status::InvalidPattern;
            return result;
        }
        result.count = query.count(*request.text, request.scope);
        if (result.count && request.current)
            result.position = query.position(*request.text, request.scope, *request.current);
        result.status = CountResult::Status::Done;
    } catch (const SearchCancelled &) {
        result.status = CountResult::Status::Cancelled;
    } catch (const SearchLimitExceeded &) {
        result.status = CountResult::Status::LimitExceeded;
    } catch (const std::exception &) {
        result.status = CountResult::Status::Failed;
    }
    return result;
}

bool EditorEngine::accepts(const CountResult &result) const
{
    const Document *target = document(result.id);
    const auto found = m_counts.find(result.id);
    return target && found != m_counts.end() && found->second.number == result.number
        && target->revision() == result.revision;
}

std::vector<UnsavedText> EditorEngine::unsavedTexts() const
{
    std::vector<UnsavedText> result;
    for (const auto &[id, document] : m_documents) {
        if (document->modified() && !document->file().path.empty())
            result.push_back({document->file().path, document->revision(),
                              std::make_shared<const TextBuffer>(document->buffer())});
    }
    return result;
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
