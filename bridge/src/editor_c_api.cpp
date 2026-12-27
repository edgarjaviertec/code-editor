#include "editor_c_api.h"
#include "editor/RowMap.hpp"
#include "editor/ViewLine.hpp"

#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/FileIndex.hpp"
#include "editor/FileSearch.hpp"
#include "editor/Searcher.hpp"
#include "editor/TextCodec.hpp"
#include "editor/Unicode.hpp"
#include "editor/Version.hpp"
#include "editor/Workspace.hpp"

#include <algorithm>
#include <vector>
#include <unordered_map>
#include <new>
#include <string>

namespace {

/// Dónde empieza cada línea en unidades UTF-16, para una revisión del texto.
struct LineStarts {
    std::uint64_t revision = 0;
    std::vector<std::size_t> offsets;
};

}

struct CEEngine {
    editor::EditorEngine engine;
    std::string error;
    int fileError = CE_FILE_NO_ERROR;
    std::string clipboard;
    // Se rehace entera tras cada edición; bastaría rehacer desde la línea tocada.
    mutable std::unordered_map<CEDocument, LineStarts> starts;
};

struct CEWorkspace {
    editor::Workspace workspace;
    // Mensajes prestados por ce_rows.
    mutable std::vector<std::string> errors;
};

struct CEListing {
    editor::Listing listing;
};

struct CEIndex {
    editor::FileIndex index;
    // Resultados prestados por ce_index_top.
    std::vector<editor::FileHit> hits;
};

struct CEExtensions {
    std::vector<std::filesystem::path> roots;
    std::string list;
};

struct CESearch {
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    std::unique_ptr<editor::FileSearch> search;
    // Prestados por ce_search_row hasta el siguiente ce_search_take.
    std::vector<editor::ContentFile> files;
    std::vector<std::pair<std::size_t, std::size_t>> rows;
    std::vector<std::vector<CESpan>> spans;
    std::vector<std::vector<CEByteRange>> ranges;
};

struct CECountJob {
    editor::CountRequest request;
    editor::CountResult result;
    bool performed = false;
};

struct CEFileJob {
    editor::FileRequest request;
    editor::FileResult result;
    bool performed = false;
};

namespace {

template <typename Command>
int edit(CEEngine *engine, CEDocument id, Command command)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        return command(*document) ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

editor::Searcher::Options countOptions(uint32_t flags)
{
    return {
        .caseSensitive = (flags & CE_FIND_CASE_SENSITIVE) != 0,
        .wholeWords = (flags & CE_FIND_WHOLE_WORDS) != 0,
        .regularExpression = (flags & CE_FIND_REGEX) != 0,
        .wordStart = (flags & CE_FIND_WORD_START) != 0,
        .wordEnd = (flags & CE_FIND_WORD_END) != 0,
    };
}

bool readPath(CEBytes bytes, std::string &path)
{
    if (!bytes.data || bytes.size == 0)
        return false;
    path.assign(reinterpret_cast<const char *>(bytes.data), bytes.size);
    return path.find('\0') == std::string::npos;
}

static_assert(CE_FILE_NOT_REGULAR == static_cast<int>(editor::FileError::NotRegularFile)
              && CE_FILE_UNSAVED == static_cast<int>(editor::FileError::Unsaved));

void clearError(CEEngine *engine)
{
    engine->error.clear();
    engine->fileError = CE_FILE_NO_ERROR;
}

int fail(CEEngine *engine, const std::error_code &ec)
{
    engine->error = ec.message();
    const bool own = ec.category() == editor::make_error_code(editor::FileError::Binary).category();
    engine->fileError = own ? ec.value() : CE_FILE_NO_ERROR;
    return ec == editor::FileError::Conflict ? CE_CONFLICT : CE_FAILURE;
}

int save(CEEngine *engine, CEDocument id, const editor::fs::path &path, bool overwrite)
{
    std::error_code ec;
    if (engine->engine.saveAs(id, path, ec, overwrite))
        return CE_OK;
    return fail(engine, ec);
}

int saveTo(CEEngine *engine, CEDocument id, CEBytes bytes, bool overwrite)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        clearError(engine);
        std::string path;
        if (!readPath(bytes, path))
            return CE_INVALID_ARGUMENT;
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        return save(engine, id, path, overwrite);
    } catch (...) {
        return CE_FAILURE;
    }
}

}

/* Ninguna excepción puede cruzar a C o Swift: todas se convierten en código. */

CEEngine *ce_create(void)
{
    try {
        return new CEEngine;
    } catch (...) {
        return nullptr;
    }
}

void ce_destroy(CEEngine *engine)
{
    delete engine;
}

int ce_new_document(CEEngine *engine, CEBytes initial, CEDocument *out)
{
    if (!engine || !out || (!initial.data && initial.size > 0))
        return CE_INVALID_ARGUMENT;
    try {
        const std::string_view text = initial.size == 0
            ? std::string_view()
            : std::string_view(reinterpret_cast<const char *>(initial.data), initial.size);
        const CEDocument id = engine->engine.newDocument(text);
        if (id == 0)
            return CE_INVALID_ARGUMENT;
        *out = id;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_line(const CEEngine *engine, CEDocument id, int line, CEBytes *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        if (!engine->engine.contains(id, line))
            return CE_NOT_FOUND;
        const std::string_view text = engine->engine.line(id, line);
        *out = {reinterpret_cast<const uint8_t *>(text.data()), text.size()};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_type_text(CEEngine *engine, CEDocument id, CEBytes text)
{
    if (!text.data || text.size == 0)
        return CE_INVALID_ARGUMENT;
    const std::string_view view(reinterpret_cast<const char *>(text.data), text.size);
    if (!editor::Unicode::isValid(view))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [view](editor::Document &document) { return document.typeText(view); });
}

int ce_insert(CEEngine *engine, CEDocument id, CEBytes text)
{
    if (!text.data && text.size > 0)
        return CE_INVALID_ARGUMENT;
    const std::string_view view = text.size == 0
        ? std::string_view()
        : std::string_view(reinterpret_cast<const char *>(text.data), text.size);
    if (!editor::Unicode::isValid(view))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [view](editor::Document &document) { return document.insertText(view); });
}

int ce_erase(CEEngine *engine, CEDocument id, int backward, int word)
{
    return edit(engine, id, [backward, word](editor::Document &document) {
        return document.erase(backward != 0, word != 0);
    });
}

int ce_newline(CEEngine *engine, CEDocument id, int auto_indent)
{
    return edit(engine, id, [auto_indent](editor::Document &document) {
        return document.insertNewline(auto_indent != 0);
    });
}

int ce_type_closing_brace(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.typeClosingBrace(); });
}

int ce_indent(CEEngine *engine, CEDocument id, int unindent)
{
    return edit(engine, id, [unindent](editor::Document &document) {
        return document.indent(unindent != 0);
    });
}

int ce_line_target(const CEEngine *engine, CEDocument id, CEBytes query, int *status, CEPosition *position)
{
    if (!engine || !status || !position || (!query.data && query.size > 0))
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    try {
        const std::string_view view = query.size == 0
            ? std::string_view() : std::string_view(reinterpret_cast<const char *>(query.data), query.size);
        const auto target = document->lineTarget(view);
        static_assert(static_cast<int>(editor::LineTarget::Status::Ok) == CE_LINE_OK
                      && static_cast<int>(editor::LineTarget::Status::NoSuchLine) == CE_LINE_NO_SUCH_LINE);
        *status = static_cast<int>(target.status);
        *position = {target.position.line, target.position.column};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_highlighted_pair(const CEEngine *engine, CEDocument id, int *found, CERange ranges[2])
{
    if (!engine || !found || !ranges)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    try {
        const auto pair = document->highlightedPair();
        *found = pair ? 1 : 0;
        if (pair) {
            const auto range = [](const editor::TextRange &from) {
                return CERange{{from.start.line, from.start.column}, {from.end.line, from.end.column}};
            };
            ranges[0] = range(pair->open);
            ranges[1] = range(pair->close);
        }
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_indentation(const CEEngine *engine, CEDocument id, CEIndentation *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    *out = {document->indentation().insertSpaces ? 1 : 0, document->indentation().tabSize};
    return CE_OK;
}

int ce_set_indentation(CEEngine *engine, CEDocument id, CEIndentation indentation)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        document->setIndentation({indentation.insert_spaces != 0, indentation.tab_size});
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_detect_indentation(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.detectIndentation(); });
}

int ce_convert_indentation(CEEngine *engine, CEDocument id, int to_spaces)
{
    return edit(engine, id, [to_spaces](editor::Document &document) {
        return document.convertIndentation(to_spaces != 0);
    });
}

int ce_expand_abbreviation(CEEngine *engine, CEDocument id, CEBytes language, CEBytes indent, int *expanded)
{
    if ((!language.data && language.size) || (!indent.data && indent.size))
        return CE_INVALID_ARGUMENT;
    const std::string_view languageName(reinterpret_cast<const char *>(language.data), language.size);
    const std::string_view indentUnit(reinterpret_cast<const char *>(indent.data), indent.size);
    const int result = edit(engine, id, [&](editor::Document &document) {
        return document.expandAbbreviation(languageName, indentUnit);
    });
    if (expanded)
        *expanded = result == CE_OK ? 1 : 0;
    return result == CE_NO_CHANGE ? CE_OK : result;
}

int ce_undo(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.undo(); });
}

int ce_redo(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.redo(); });
}

int ce_revision(const CEEngine *engine, CEDocument id, uint64_t *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    *out = document->revision();
    return CE_OK;
}

int ce_open(CEEngine *engine, CEBytes path, CEDocument *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        clearError(engine);
        std::string name;
        if (!readPath(path, name))
            return CE_INVALID_ARGUMENT;
        std::error_code ec;
        const CEDocument id = engine->engine.openFile(name, ec);
        if (ec)
            return fail(engine, ec);
        *out = id;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_save_as(CEEngine *engine, CEDocument id, CEBytes path)
{
    return saveTo(engine, id, path, false);
}

int ce_save_overwrite(CEEngine *engine, CEDocument id, CEBytes path)
{
    return saveTo(engine, id, path, true);
}

int ce_save(CEEngine *engine, CEDocument id)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        clearError(engine);
        const editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        const editor::fs::path path = document->file().path;
        if (path.empty())
            return fail(engine, editor::FileError::NoPath);
        return save(engine, id, path, false);
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_close(CEEngine *engine, CEDocument id, int discard)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        clearError(engine);
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        engine->starts.erase(id);
        return engine->engine.close(id, discard != 0) ? CE_OK : CE_UNSAVED;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_modified(const CEEngine *engine, CEDocument id, int *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    *out = document->modified() ? 1 : 0;
    return CE_OK;
}

int ce_path(const CEEngine *engine, CEDocument id, CEBytes *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    const std::string &path = document->file().path.native();
    *out = {reinterpret_cast<const uint8_t *>(path.data()), path.size()};
    return CE_OK;
}

int ce_document_info(const CEEngine *engine, CEDocument id, CEDocumentInfo *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    const auto &file = document->file();
    const std::string_view language = document->language();
    // La codificación es siempre uno de los identificadores estáticos de la lista.
    const std::string_view encoding = editor::TextCodec::canonical(file.encoding);
    *out = {file.bom ? 1 : 0, static_cast<int>(file.lineEnding),
            {reinterpret_cast<const uint8_t *>(language.data()), language.size()},
            {reinterpret_cast<const uint8_t *>(encoding.data()), encoding.size()}};
    return CE_OK;
}

int ce_set_line_ending(CEEngine *engine, CEDocument id, int lineEnding)
{
    if (lineEnding < 0 || lineEnding > static_cast<int>(editor::LineEnding::Cr))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [lineEnding](editor::Document &document) {
        return document.setLineEnding(static_cast<editor::LineEnding>(lineEnding));
    });
}

int ce_set_bom(CEEngine *engine, CEDocument id, int bom)
{
    return edit(engine, id, [bom](editor::Document &document) { return document.setBom(bom != 0); });
}

int ce_set_language(CEEngine *engine, CEDocument id, CEBytes language)
{
    if (!language.data && language.size)
        return CE_INVALID_ARGUMENT;
    const std::string_view name(reinterpret_cast<const char *>(language.data), language.size);
    return edit(engine, id, [name](editor::Document &document) { return document.setLanguage(name); });
}

namespace {
CEBytes view(std::string_view text)
{
    return {reinterpret_cast<const uint8_t *>(text.data()), text.size()};
}
}

size_t ce_encoding_count(void)
{
    return editor::TextCodec::encodings().size();
}

int ce_encoding_at(size_t index, CEEncodingInfo *out)
{
    const auto list = editor::TextCodec::encodings();
    if (!out || index >= list.size())
        return CE_INVALID_ARGUMENT;
    *out = {view(list[index].id), view(list[index].label), view(list[index].shortName)};
    return CE_OK;
}

int ce_set_encoding(CEEngine *engine, CEDocument id, CEBytes encoding)
{
    if (!encoding.data && encoding.size)
        return CE_INVALID_ARGUMENT;
    const std::string_view name(reinterpret_cast<const char *>(encoding.data), encoding.size);
    if (!editor::TextCodec::isSupported(name))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [name](editor::Document &document) { return document.setEncoding(name); });
}

int ce_reopen_with_encoding(CEEngine *engine, CEDocument id, CEBytes encoding)
{
    if (!engine || (!encoding.data && encoding.size))
        return CE_INVALID_ARGUMENT;
    try {
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        clearError(engine);
        std::error_code ec;
        const std::string_view name(reinterpret_cast<const char *>(encoding.data), encoding.size);
        if (!engine->engine.reopen(id, name, ec))
            return fail(engine, ec);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_reload_from_disk(CEEngine *engine, CEDocument id)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        clearError(engine);
        std::error_code ec;
        if (!engine->engine.reload(id, ec))
            return fail(engine, ec);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_file_error(const CEEngine *engine)
{
    return engine ? engine->fileError : CE_FILE_NO_ERROR;
}

int ce_error_message(const CEEngine *engine, CEBytes *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    *out = {reinterpret_cast<const uint8_t *>(engine->error.data()), engine->error.size()};
    return CE_OK;
}

int ce_prepare_open(CEEngine *engine, CEBytes path, CEFileJob **out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        std::string name;
        if (!readPath(path, name))
            return CE_INVALID_ARGUMENT;
        *out = new CEFileJob{engine->engine.prepareOpen(name), {}, false};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_prepare_save(CEEngine *engine, CEDocument id, CEBytes path, int overwrite, CEFileJob **out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        std::string name;
        if (!readPath(path, name))
            return CE_INVALID_ARGUMENT;
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        *out = new CEFileJob{engine->engine.prepareSave(id, name, overwrite != 0), {}, false};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_perform_file_job(CEFileJob *job)
{
    if (!job || job->performed)
        return CE_INVALID_ARGUMENT;
    try {
        job->result = editor::EditorEngine::perform(job->request);
        job->performed = true;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_finish_file_job(CEEngine *engine, CEFileJob *job, CEDocument *out)
{
    if (!engine || !job || !out || !job->performed)
        return CE_INVALID_ARGUMENT;
    try {
        clearError(engine);
        job->performed = false;
        std::error_code ec;
        const CEDocument id = engine->engine.finish(std::move(job->result), ec);
        if (ec)
            return fail(engine, ec);
        *out = id;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

void ce_file_job_destroy(CEFileJob *job)
{
    delete job;
}

int ce_tab_owner(const CEEngine *engine, CEDocument id, uint64_t *window)
{
    if (!engine || !window)
        return CE_INVALID_ARGUMENT;
    const auto owner = engine->engine.tabs().owner(id);
    if (!owner)
        return CE_NOT_FOUND;
    *window = *owner;
    return CE_OK;
}

int ce_tab_attach(CEEngine *engine, uint64_t window, CEDocument id)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        return engine->engine.tabs().attach(window, id) ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_tab_move(CEEngine *engine, CEDocument id, uint64_t window, size_t index)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        return engine->engine.tabs().move(id, window, index) ? CE_OK : CE_NOT_FOUND;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_erase_to(CEEngine *engine, CEDocument id, CEPosition other, int backward)
{
    if (!engine)
        return CE_INVALID_ARGUMENT;
    try {
        editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        return document->eraseTo({other.line, other.column}, backward != 0) ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_erase_to_all(CEEngine *engine, CEDocument id, const CEPosition *positions, size_t count, int backward)
{
    if (!engine || !positions || !count)
        return CE_INVALID_ARGUMENT;
    try {
        auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        if (count != document->selections().items.size())
            return CE_INVALID_ARGUMENT;
        std::vector<editor::TextPosition> others;
        others.reserve(count);
        for (size_t i = 0; i < count; ++i)
            others.push_back({positions[i].line, positions[i].column});
        return document->eraseToAll(others, backward != 0) ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_toggle_caret(CEEngine *engine, CEDocument id, CEPosition position)
{
    return edit(engine, id, [position](editor::Document &document) {
        return document.toggleCaret({position.line, position.column});
    });
}

int ce_select_next(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.selectNextOccurrence(); });
}

int ce_keep_primary(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) {
        if (document.selections().items.size() == 1)
            return false;
        document.keepPrimary();
        return true;
    });
}

namespace {
std::string_view textOf(CEBytes bytes)
{
    return bytes.data ? std::string_view(reinterpret_cast<const char *>(bytes.data), bytes.size) : std::string_view();
}

int wrapStatus(editor::WrapStatus status)
{
    switch (status) {
    case editor::WrapStatus::Ok: return CE_WRAP_OK;
    case editor::WrapStatus::Invalid: return CE_WRAP_INVALID;
    default: return CE_WRAP_UNAVAILABLE;
    }
}
}

int ce_can_wrap(const CEEngine *engine, CEDocument id, int *can)
{
    if (!engine || !can)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    try {
        *can = document->canWrap() ? 1 : 0;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_check_wrap(const CEEngine *engine, CEDocument id, CEBytes abbreviation, int *status)
{
    if (!engine || !status)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    try {
        *status = wrapStatus(document->checkWrap(textOf(abbreviation)));
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_wrap(CEEngine *engine, CEDocument id, CEBytes abbreviation, int *status)
{
    if (!status || !editor::Unicode::isValid(textOf(abbreviation)))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [&](editor::Document &document) {
        *status = wrapStatus(document.wrapWithAbbreviation(textOf(abbreviation)));
        return *status == CE_WRAP_OK;
    });
}

int ce_begin_tag_wrap(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.beginTagWrap(); });
}

int ce_set_tag_wrap_name(CEEngine *engine, CEDocument id, CEBytes name)
{
    if (!editor::Unicode::isValid(textOf(name)))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [&](editor::Document &document) { return document.setTagWrapName(textOf(name)); });
}

int ce_commit_tag_wrap(CEEngine *engine, CEDocument id, int *status)
{
    if (!status)
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [&](editor::Document &document) {
        *status = wrapStatus(document.commitTagWrap());
        return *status == CE_WRAP_OK;
    });
}

int ce_cancel_tag_wrap(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) {
        const bool active = document.tagWrapActive();
        document.cancelTagWrap();
        return active;
    });
}

int ce_type_tag_end(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.typeTagEnd(); });
}

int ce_jump_to_matching_pair(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.jumpToMatchingPair(); });
}

int ce_clipboard_text(CEEngine *engine, CEDocument id, CEBytes *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        const auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        engine->clipboard = document->clipboardText();
        *out = {reinterpret_cast<const uint8_t *>(engine->clipboard.data()), engine->clipboard.size()};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_line_clipboard_text(CEEngine *engine, CEDocument id, CEBytes *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        const auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        engine->clipboard = document->lineClipboardText();
        *out = {reinterpret_cast<const uint8_t *>(engine->clipboard.data()), engine->clipboard.size()};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_erase_lines(CEEngine *engine, CEDocument id)
{
    return edit(engine, id, [](editor::Document &document) { return document.eraseLines(); });
}

int ce_paste_lines(CEEngine *engine, CEDocument id, CEBytes text)
{
    if (!text.data || text.size == 0)
        return CE_INVALID_ARGUMENT;
    const std::string_view view(reinterpret_cast<const char *>(text.data), text.size);
    if (!editor::Unicode::isValid(view))
        return CE_INVALID_ARGUMENT;
    return edit(engine, id, [view](editor::Document &document) { return document.pasteLines(view); });
}

int ce_find(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, size_t *count)
{
    return ce_find_in_range(engine, id, query, flags, nullptr, count);
}

int ce_find_in_range(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags,
                     const CERange *range, size_t *count)
{
    constexpr uint32_t known = CE_FIND_BACKWARD | CE_FIND_ALL | CE_FIND_CASE_SENSITIVE
        | CE_FIND_WHOLE_WORDS | CE_FIND_REGEX | CE_FIND_IN_SELECTION
        | CE_FIND_WORD_START | CE_FIND_WORD_END;
    if (!engine || !count || (!query.data && query.size) || (flags & ~known))
        return CE_INVALID_ARGUMENT;
    *count = 0;
    try {
        auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        if (!query.size)
            return CE_NO_CHANGE;
        const std::string_view pattern(reinterpret_cast<const char *>(query.data), query.size);
        const editor::Searcher search(pattern, {
            .caseSensitive = (flags & CE_FIND_CASE_SENSITIVE) != 0,
            .wholeWords = (flags & CE_FIND_WHOLE_WORDS) != 0,
            .regularExpression = (flags & CE_FIND_REGEX) != 0,
            .wordStart = (flags & CE_FIND_WORD_START) != 0,
            .wordEnd = (flags & CE_FIND_WORD_END) != 0,
        }, {}, editor::Searcher::kInteractiveBudget);
        if (!search.valid())
            return CE_INVALID_PATTERN;
        std::optional<editor::TextRange> scope;
        if (range)
            scope = editor::TextRange{{range->start.line, range->start.column}, {range->end.line, range->end.column}};
        else if (flags & CE_FIND_IN_SELECTION)
            scope = document->primaryRange();
        *count = flags & CE_FIND_ALL
            ? document->selectAllMatches(search, scope)
            : static_cast<size_t>(document->findNext(search, (flags & CE_FIND_BACKWARD) != 0, scope));
        return *count ? CE_OK : CE_NO_CHANGE;
    } catch (const editor::SearchCancelled &) {
        return CE_CANCELLED;
    } catch (const editor::SearchLimitExceeded &) {
        return CE_LIMIT_EXCEEDED;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_replace(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, CEBytes replacement,
               const CERange *range, size_t *replaced)
{
    constexpr uint32_t known = CE_FIND_ALL | CE_FIND_CASE_SENSITIVE | CE_FIND_WHOLE_WORDS | CE_FIND_REGEX
        | CE_FIND_IN_SELECTION | CE_FIND_WORD_START | CE_FIND_WORD_END;
    if (!engine || !replaced || (!query.data && query.size) || (!replacement.data && replacement.size)
        || (flags & ~known))
        return CE_INVALID_ARGUMENT;
    *replaced = 0;
    try {
        auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        if (!query.size)
            return CE_NO_CHANGE;
        const std::string_view pattern(reinterpret_cast<const char *>(query.data), query.size);
        const std::string_view text = replacement.size
            ? std::string_view(reinterpret_cast<const char *>(replacement.data), replacement.size)
            : std::string_view();
        const editor::Searcher search(pattern, {
            .caseSensitive = (flags & CE_FIND_CASE_SENSITIVE) != 0,
            .wholeWords = (flags & CE_FIND_WHOLE_WORDS) != 0,
            .regularExpression = (flags & CE_FIND_REGEX) != 0,
            .wordStart = (flags & CE_FIND_WORD_START) != 0,
            .wordEnd = (flags & CE_FIND_WORD_END) != 0,
        }, {}, editor::Searcher::kInteractiveBudget);
        if (!search.valid())
            return CE_INVALID_PATTERN;
        if (!editor::Unicode::isValid(text))
            return CE_INVALID_ARGUMENT;
        std::optional<editor::TextRange> scope;
        if (range)
            scope = editor::TextRange{{range->start.line, range->start.column}, {range->end.line, range->end.column}};
        else if (flags & CE_FIND_IN_SELECTION)
            scope = document->primaryRange();
        *replaced = document->replaceMatches(search, text, (flags & CE_FIND_ALL) != 0, scope);
        return *replaced ? CE_OK : CE_NO_CHANGE;
    } catch (const editor::SearchCancelled &) {
        return CE_CANCELLED;
    } catch (const editor::SearchLimitExceeded &) {
        return CE_LIMIT_EXCEEDED;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_line_matches(const CEEngine *engine, CEDocument id, int line, CEBytes query, uint32_t flags,
                    int *columns, size_t capacity, size_t *count)
{
    if (!engine || !count || (!query.data && query.size) || (!columns && capacity))
        return CE_INVALID_ARGUMENT;
    *count = 0;
    try {
        const editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        if (line < 0 || line >= document->buffer().lineCount())
            return CE_INVALID_ARGUMENT;
        if (!query.size)
            return CE_OK;
        const std::string_view pattern(reinterpret_cast<const char *>(query.data), query.size);
        const editor::Searcher search(pattern, countOptions(flags));
        if (!search.valid())
            return CE_INVALID_PATTERN;
        const auto matches = search.matchesInLine(document->buffer().line(line), line);
        *count = matches.size();
        for (size_t i = 0; i < matches.size() && i < capacity; ++i) {
            columns[2 * i] = matches[i].start.column;
            columns[2 * i + 1] = matches[i].end.column;
        }
        return CE_OK;
    } catch (const editor::SearchLimitExceeded &) {
        return CE_LIMIT_EXCEEDED;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_count_matches(const CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags,
                     const CERange *range, size_t *count)
{
    if (!engine || !count || (!query.data && query.size))
        return CE_INVALID_ARGUMENT;
    *count = 0;
    try {
        const editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        const std::string_view pattern = query.size == 0
            ? std::string_view()
            : std::string_view(reinterpret_cast<const char *>(query.data), query.size);
        const editor::Searcher search(pattern, countOptions(flags), {}, editor::Searcher::kInteractiveBudget);
        if (!search.valid())
            return CE_INVALID_PATTERN;
        std::optional<editor::TextRange> scope;
        if (range)
            scope = editor::TextRange{{range->start.line, range->start.column}, {range->end.line, range->end.column}};
        *count = document->countMatches(search, scope);
        return CE_OK;
    } catch (const editor::SearchCancelled &) {
        return CE_CANCELLED;
    } catch (const editor::SearchLimitExceeded &) {
        return CE_LIMIT_EXCEEDED;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_prepare_count(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, const CERange *range,
                     CECountJob **out)
{
    if (!engine || !out || (!query.data && query.size))
        return CE_INVALID_ARGUMENT;
    try {
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
        const std::string_view pattern = query.size == 0
            ? std::string_view()
            : std::string_view(reinterpret_cast<const char *>(query.data), query.size);
        std::optional<editor::TextRange> scope;
        if (range)
            scope = editor::TextRange{{range->start.line, range->start.column}, {range->end.line, range->end.column}};
        *out = new CECountJob{engine->engine.prepareCount(id, pattern, countOptions(flags), scope), {}, false};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_perform_count_job(CECountJob *job)
{
    if (!job || job->performed)
        return CE_INVALID_ARGUMENT;
    try {
        job->result = editor::EditorEngine::perform(job->request);
        job->performed = true;
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

void ce_cancel_count_job(CECountJob *job)
{
    if (job && job->request.cancelled)
        job->request.cancelled->store(true);
}

int ce_finish_count_job(const CEEngine *engine, const CECountJob *job, size_t *count)
{
    if (!engine || !job || !count || !job->performed)
        return CE_INVALID_ARGUMENT;
    *count = 0;
    using Status = editor::CountResult::Status;
    if (job->request.cancelled->load() || !engine->engine.accepts(job->result))
        return CE_CANCELLED;
    switch (job->result.status) {
    case Status::Done:
        *count = job->result.count;
        return CE_OK;
    case Status::InvalidPattern:
        return CE_INVALID_PATTERN;
    case Status::Cancelled:
        return CE_CANCELLED;
    case Status::LimitExceeded:
        return CE_LIMIT_EXCEEDED;
    case Status::Failed:
        break;
    }
    return CE_FAILURE;
}

size_t ce_count_job_position(const CECountJob *job)
{
    return job && job->performed ? job->result.position : 0;
}

void ce_count_job_destroy(CECountJob *job)
{
    delete job;
}

int ce_spans(CEEngine *engine, CEDocument id, int line, CESpan *out, size_t capacity, size_t *count)
{
    if (!engine || !count || (!out && capacity))
        return CE_INVALID_ARGUMENT;
    *count = 0;
    try {
        const auto *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        if (line < 0 || line >= document->buffer().lineCount())
            return CE_INVALID_ARGUMENT;
        const auto spans = document->syntaxSpans(line);
        *count = spans.size();
        for (size_t i = 0; i < std::min(*count, capacity); ++i)
            out[i] = {spans[i].start, spans[i].length, spans[i].style};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_line_count(const CEEngine *engine, CEDocument id, int *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    *out = document->buffer().lineCount();
    return CE_OK;
}

int ce_lines(const CEEngine *engine, CEDocument id, int first, size_t count, CEBytes *out)
{
    if (!engine || (!out && count))
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    const int total = document->buffer().lineCount();
    if (first < 0 || first > total || count > static_cast<size_t>(total - first))
        return CE_INVALID_ARGUMENT;
    for (size_t i = 0; i < count; ++i) {
        const std::string &line = document->buffer().line(first + static_cast<int>(i));
        out[i] = {reinterpret_cast<const uint8_t *>(line.data()), line.size()};
    }
    return CE_OK;
}

namespace {

const std::vector<std::size_t> &lineStarts(const CEEngine &engine, CEDocument id,
                                           const editor::Document &document)
{
    LineStarts &cache = engine.starts[id];
    if (cache.offsets.empty() || cache.revision != document.revision()) {
        const editor::TextBuffer &buffer = document.buffer();
        cache.offsets.clear();
        std::size_t offset = 0;
        for (int i = 0; i < buffer.lineCount(); ++i) {
            cache.offsets.push_back(offset);
            offset += editor::Unicode::utf16Length(buffer.line(i)) + 1;
        }
        cache.revision = document.revision();
    }
    return cache.offsets;
}

}

int ce_position_from_utf16(const CEEngine *engine, CEDocument id, size_t offset, CEPosition *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        const editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        const auto &starts = lineStarts(*engine, id, *document);
        const auto after = std::upper_bound(starts.begin(), starts.end(), offset);
        const int line = static_cast<int>(after - starts.begin()) - 1;
        const std::string &text = document->buffer().line(line);
        const std::size_t column = editor::Unicode::byteFromUtf16(text, offset - starts[line]);
        *out = {line, static_cast<int>(column)};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_utf16_from_position(const CEEngine *engine, CEDocument id, CEPosition position, size_t *out)
{
    if (!engine || !out)
        return CE_INVALID_ARGUMENT;
    try {
        const editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        const editor::TextPosition at = document->buffer().clamp({position.line, position.column});
        const std::string_view line = document->buffer().line(at.line);
        *out = lineStarts(*engine, id, *document)[at.line]
            + editor::Unicode::utf16Length(line.substr(0, static_cast<std::size_t>(at.column)));
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_set_selections(CEEngine *engine, CEDocument id, const CESelection *selections, size_t count,
                      size_t primary)
{
    if (!engine || !selections || primary >= count)
        return CE_INVALID_ARGUMENT;
    try {
        editor::Document *document = engine->engine.document(id);
        if (!document)
            return CE_NOT_FOUND;
        editor::Selections next{{}, primary};
        for (size_t i = 0; i < count; ++i) {
            const CESelection &s = selections[i];
            next.items.push_back({{s.cursor.line, s.cursor.column}, {s.anchor.line, s.anchor.column}});
        }
        document->setSelections(std::move(next));
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_selections(const CEEngine *engine, CEDocument id, CESelection *out, size_t capacity,
                  size_t *count, size_t *primary)
{
    if (!engine || (!out && capacity) || !count || !primary)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    const editor::Selections &current = document->selections();
    *count = current.items.size();
    *primary = current.primary;
    for (size_t i = 0; i < std::min(capacity, current.items.size()); ++i) {
        const editor::Selection &s = current.items[i];
        out[i] = {{s.cursor.line, s.cursor.column}, {s.anchor.line, s.anchor.column}};
    }
    return CE_OK;
}

const char *ce_version(void)
{
    return editor::version::display();
}

CEWorkspace *ce_workspace_create(void)
{
    try {
        return new CEWorkspace;
    } catch (...) {
        return nullptr;
    }
}

void ce_workspace_destroy(CEWorkspace *workspace)
{
    delete workspace;
}

int ce_add_root(CEWorkspace *workspace, CEBytes bytes, uint64_t *root)
{
    if (!workspace || !root)
        return CE_INVALID_ARGUMENT;
    try {
        std::string path;
        if (!readPath(bytes, path))
            return CE_INVALID_ARGUMENT;
        const std::size_t before = workspace->workspace.rows().size();
        std::error_code ec;
        const editor::NodeId id = workspace->workspace.addRoot(path, ec);
        if (id == 0)
            return CE_FAILURE;
        *root = id;
        return workspace->workspace.rows().size() == before ? CE_NO_CHANGE : CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_remove_root(CEWorkspace *workspace, uint64_t root)
{
    if (!workspace)
        return CE_INVALID_ARGUMENT;
    try {
        return workspace->workspace.removeRoot(root) ? CE_OK : CE_NOT_FOUND;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_expand(CEWorkspace *workspace, uint64_t node, uint64_t *generation)
{
    if (!workspace || !generation)
        return CE_INVALID_ARGUMENT;
    try {
        if (!workspace->workspace.contains(node))
            return CE_NOT_FOUND;
        *generation = workspace->workspace.expand(node);
        return *generation ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_collapse(CEWorkspace *workspace, uint64_t node)
{
    if (!workspace)
        return CE_INVALID_ARGUMENT;
    try {
        if (!workspace->workspace.contains(node))
            return CE_NOT_FOUND;
        workspace->workspace.collapse(node);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_refresh(CEWorkspace *workspace, uint64_t node)
{
    if (!workspace)
        return CE_INVALID_ARGUMENT;
    try {
        if (!workspace->workspace.contains(node))
            return CE_NOT_FOUND;
        workspace->workspace.refresh(node);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_read_children(CEBytes bytes, CEListing **out)
{
    if (!out)
        return CE_INVALID_ARGUMENT;
    try {
        std::string path;
        if (!readPath(bytes, path))
            return CE_INVALID_ARGUMENT;
        const std::atomic_bool cancel{false};
        *out = new CEListing{editor::Workspace::readChildren(path, cancel)};
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_accept(CEWorkspace *workspace, uint64_t node, uint64_t generation, const CEListing *listing)
{
    if (!workspace || !listing)
        return CE_INVALID_ARGUMENT;
    try {
        return workspace->workspace.accept(node, generation, listing->listing) ? CE_OK : CE_NO_CHANGE;
    } catch (...) {
        return CE_FAILURE;
    }
}

void ce_listing_destroy(CEListing *listing)
{
    delete listing;
}

int ce_rows(const CEWorkspace *workspace, CERow *out, size_t capacity, size_t *count)
{
    if (!workspace || !count || (!out && capacity > 0))
        return CE_INVALID_ARGUMENT;
    try {
        const auto &rows = workspace->workspace.rows();
        *count = rows.size();
        const std::size_t copied = std::min(capacity, rows.size());
        // Se dimensiona antes de prestar punteros a sus cadenas.
        workspace->errors.assign(copied, {});
        for (std::size_t i = 0; i < copied; ++i) {
            const editor::TreeRow &row = rows[i];
            if (row.error)
                workspace->errors[i] = row.error.message();
            const std::string &path = row.path.native();
            const std::string &error = workspace->errors[i];
            out[i] = {row.id, row.root,
                      {reinterpret_cast<const uint8_t *>(path.data()), path.size()},
                      row.depth, row.expanded, row.directory, row.empty,
                      {reinterpret_cast<const uint8_t *>(error.data()), error.size()}};
        }
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

uint64_t ce_workspace_revision(const CEWorkspace *workspace)
{
    return workspace ? workspace->workspace.revision() : 0;
}

CEIndex *ce_index_create(const CEWorkspace *workspace)
{
    if (!workspace)
        return nullptr;
    try {
        auto *created = new CEIndex;
        created->index.start(workspace->workspace.roots());
        return created;
    } catch (...) {
        return nullptr;
    }
}

int ce_index_advance(CEIndex *index, size_t directories, int *complete)
{
    if (!index || !complete)
        return CE_INVALID_ARGUMENT;
    try {
        // La cancelación la decide el cliente al no pedir más tramos.
        const std::atomic_bool cancel{false};
        *complete = index->index.advance(directories, cancel);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_index_top(CEIndex *index, CEBytes query, CEHit *out, size_t capacity, size_t *count)
{
    if (!index || !count || (!out && capacity > 0) || (!query.data && query.size > 0))
        return CE_INVALID_ARGUMENT;
    try {
        index->hits = index->index.top({reinterpret_cast<const char *>(query.data), query.size}, capacity);
        *count = index->hits.size();
        for (std::size_t i = 0; i < index->hits.size(); ++i) {
            const editor::FileHit &hit = index->hits[i];
            out[i] = {{reinterpret_cast<const uint8_t *>(hit.path.native().data()), hit.path.native().size()},
                      {reinterpret_cast<const uint8_t *>(hit.relative.data()), hit.relative.size()},
                      hit.score};
        }
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

void ce_index_destroy(CEIndex *index)
{
    delete index;
}

struct CERows {
    editor::RowMap map;
};

CERows *ce_rows_create(void)
{
    return new (std::nothrow) CERows;
}

void ce_rows_destroy(CERows *rows)
{
    delete rows;
}

void ce_rows_reset(CERows *rows)
{
    if (rows)
        rows->map.reset(rows->map.lineCount());
}

int ce_rows_sync(CERows *rows, const CEEngine *engine, CEDocument id)
{
    if (!rows || !engine)
        return CE_INVALID_ARGUMENT;
    const editor::Document *document = engine->engine.document(id);
    if (!document)
        return CE_NOT_FOUND;
    try {
        rows->map.sync(*document);
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_rows_count(const CERows *rows)
{
    return rows ? rows->map.rowCount() : 0;
}

int ce_rows_measured(const CERows *rows, int line)
{
    return rows && line >= 0 && line < rows->map.lineCount() && rows->map.measured(line);
}

void ce_rows_set(CERows *rows, int line, int count)
{
    if (rows && line >= 0 && line < rows->map.lineCount())
        rows->map.setRows(line, count);
}

int ce_rows_first(const CERows *rows, int line)
{
    return rows ? rows->map.firstRow(line) : 0;
}

void ce_rows_at(const CERows *rows, int row, int *line, int *index)
{
    if (!rows || !line || !index)
        return;
    const auto found = rows->map.rowAt(row);
    *line = found.line;
    *index = found.index;
}

int ce_wrap_columns(CEBytes line, CEFit fit, void *context, int *columns, int capacity)
{
    if (!fit || (!line.data && line.size) || (!columns && capacity))
        return 0;
    try {
        const auto starts = editor::wrapColumns(
            std::string_view(reinterpret_cast<const char *>(line.data), line.size),
            [&](int from) { return fit(context, from); });
        for (std::size_t i = 0; i < starts.size() && static_cast<int>(i) < capacity; ++i)
            columns[i] = starts[i];
        return static_cast<int>(starts.size());
    } catch (...) {
        return 0;
    }
}

int ce_view_line(const CEEngine *engine, CEDocument id, int line, CEViewPiece *pieces, CEViewMarker *markers,
                 int capacity)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    if (!document || line < 0 || line >= document->buffer().lineCount() || (capacity && (!pieces || !markers)))
        return 0;
    try {
        const editor::ViewLine view = editor::viewLine(*document, line);
        for (std::size_t i = 0; i < view.pieces.size() && static_cast<int>(i) < capacity; ++i) {
            const auto &piece = view.pieces[i];
            pieces[i] = {piece.column, piece.line, piece.from, piece.to};
        }
        for (std::size_t i = 0; i < view.markers.size() && static_cast<int>(i) < capacity; ++i) {
            const auto &marker = view.markers[i];
            markers[i] = {marker.column, {marker.anchor.line, marker.anchor.column}, {}};
            marker.label.copy(markers[i].label, sizeof markers[i].label - 1);
        }
        return static_cast<int>(view.pieces.size());
    } catch (...) {
        return 0;
    }
}

int ce_has_folds(const CEEngine *engine, CEDocument id)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document && !document->folds().empty();
}

int ce_view_start(const CEEngine *engine, CEDocument id, int line)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document ? document->viewStart(line) : line;
}

int ce_is_folded(const CEEngine *engine, CEDocument id, int line)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    if (!document)
        return 0;
    for (const editor::Fold &fold : document->folds()) {
        if (fold.anchor.line == line)
            return 1;
    }
    return 0;
}

int ce_fold_state(const CEEngine *engine, CEDocument id, int line)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    if (!document)
        return 0;
    for (const editor::Fold &fold : document->folds()) {
        if (fold.anchor.line == line)
            return 2;
    }
    return document->foldableAt(line) ? 1 : 0;
}

int ce_toggle_fold(CEEngine *engine, CEDocument id, int line)
{
    editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document && document->toggleFold(line);
}

int ce_fold_at_cursor(CEEngine *engine, CEDocument id)
{
    editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document && document->foldAtCursor();
}

int ce_unfold_at_cursor(CEEngine *engine, CEDocument id)
{
    editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document && document->unfoldAtCursor();
}

int ce_unfold(CEEngine *engine, CEDocument id, CEPosition anchor)
{
    editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    return document && document->unfold({anchor.line, anchor.column});
}

void ce_preview_reveal(CEEngine *engine, CEDocument id, CEPosition position)
{
    if (editor::Document *document = engine ? engine->engine.document(id) : nullptr)
        document->previewReveal({position.line, position.column});
}

void ce_end_fold_preview(CEEngine *engine, CEDocument id)
{
    if (editor::Document *document = engine ? engine->engine.document(id) : nullptr)
        document->endFoldPreview();
}

CEPosition ce_skip_fold(const CEEngine *engine, CEDocument id, CEPosition position, int forward)
{
    const editor::Document *document = engine ? engine->engine.document(id) : nullptr;
    if (!document)
        return position;
    const auto found = document->skipFold({position.line, position.column}, forward != 0);
    return {found.line, found.column};
}

CESearch *ce_search_create(const CEWorkspace *workspace, const CEEngine *engine, CEBytes pattern, uint32_t flags,
                           CEBytes directory, CEBytes mask)
{
    constexpr uint32_t known = CE_FIND_CASE_SENSITIVE | CE_FIND_WHOLE_WORDS | CE_FIND_REGEX | CE_SEARCH_PAUSE_AT_LIMIT;
    if (!workspace || !engine || !pattern.data || !pattern.size || (flags & ~known))
        return nullptr;
    try {
        auto created = std::make_unique<CESearch>();
        editor::FileSearch::Request request;
        if (directory.size) {
            std::string path;
            std::error_code ec;
            if (!readPath(directory, path))
                return nullptr;
            const std::filesystem::path root = std::filesystem::canonical(path, ec);
            if (ec || !std::filesystem::is_directory(root, ec))
                return nullptr;
            request.roots = {root};
        } else {
            request.roots = workspace->workspace.roots();
        }
        if (mask.size)
            request.mask.assign(reinterpret_cast<const char *>(mask.data), mask.size);
        request.pattern.assign(reinterpret_cast<const char *>(pattern.data), pattern.size);
        request.options.caseSensitive = (flags & CE_FIND_CASE_SENSITIVE) != 0;
        request.options.wholeWords = (flags & CE_FIND_WHOLE_WORDS) != 0;
        request.options.regularExpression = (flags & CE_FIND_REGEX) != 0;
        request.pauseAtMaxRows = (flags & CE_SEARCH_PAUSE_AT_LIMIT) != 0;
        request.unsaved = engine->engine.unsavedTexts();
        created->search = std::make_unique<editor::FileSearch>(std::move(request), created->cancelled);
        return created->search->valid() ? created.release() : nullptr;
    } catch (...) {
        return nullptr;
    }
}

int ce_search_advance(CESearch *search, size_t budget, int *complete)
{
    if (!search || !complete)
        return CE_INVALID_ARGUMENT;
    try {
        *complete = search->search->advance(budget);
        return search->cancelled->load() ? CE_CANCELLED : CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

void ce_search_cancel(CESearch *search)
{
    if (search)
        search->cancelled->store(true);
}

void ce_search_resume(CESearch *search)
{
    if (search)
        search->search->resume();
}

int ce_search_take(CESearch *search, size_t *count)
{
    if (!search || !count)
        return CE_INVALID_ARGUMENT;
    try {
        search->files = search->search->take();
        search->rows.clear();
        search->ranges.clear();
        search->spans.clear();
        for (std::size_t file = 0; file < search->files.size(); ++file) {
            for (std::size_t row = 0; row < search->files[file].rows.size(); ++row) {
                search->rows.emplace_back(file, row);
                auto &ranges = search->ranges.emplace_back();
                for (const auto &[start, end] : search->files[file].rows[row].ranges)
                    ranges.push_back({start, end});
                auto &spans = search->spans.emplace_back();
                for (const auto &span : search->files[file].rows[row].spans)
                    spans.push_back({span.start, span.length, span.style});
            }
        }
        *count = search->rows.size();
        return CE_OK;
    } catch (...) {
        return CE_FAILURE;
    }
}

int ce_search_row(const CESearch *search, size_t index, CESearchRow *out)
{
    if (!search || !out || index >= search->rows.size())
        return CE_INVALID_ARGUMENT;
    const auto [fileIndex, rowIndex] = search->rows[index];
    const editor::ContentFile &file = search->files[fileIndex];
    const editor::ContentRow &row = file.rows[rowIndex];
    const auto borrow = [](const std::string &text) {
        return CEBytes{reinterpret_cast<const uint8_t *>(text.data()), text.size()};
    };
    *out = {borrow(file.path.native()), borrow(file.relative), row.line, borrow(row.snippet), row.snippetStart,
            search->ranges[index].data(), search->ranges[index].size(),
            search->spans[index].data(), search->spans[index].size(), row.endLine, row.endColumn};
    return CE_OK;
}

size_t ce_search_file_count(const CESearch *search)
{
    return search ? search->files.size() : 0;
}

int ce_search_file(const CESearch *search, size_t index, CEBytes *path)
{
    if (!search || !path || index >= search->files.size())
        return CE_INVALID_ARGUMENT;
    const std::string &native = search->files[index].path.native();
    *path = {reinterpret_cast<const uint8_t *>(native.data()), native.size()};
    return CE_OK;
}

int ce_search_totals(const CESearch *search, CESearchTotals *out)
{
    if (!search || !out)
        return CE_INVALID_ARGUMENT;
    const editor::ContentTotals &totals = search->search->totals();
    *out = {totals.matches, totals.files, totals.lines, totals.rows,
            totals.binary, totals.unreadable, totals.tooExpensive, search->search->paused() ? 1 : 0};
    return CE_OK;
}

void ce_search_destroy(CESearch *search)
{
    delete search;
}

CEExtensions *ce_extensions_create(const CEWorkspace *workspace, CEBytes directory)
{
    if (!workspace)
        return nullptr;
    try {
        auto created = std::make_unique<CEExtensions>();
        if (directory.size) {
            std::string path;
            if (!readPath(directory, path))
                return nullptr;
            created->roots = {path};
        } else {
            created->roots = workspace->workspace.roots();
        }
        return created.release();
    } catch (...) {
        return nullptr;
    }
}

CEBytes ce_extensions_run(CEExtensions *job)
{
    if (!job)
        return {nullptr, 0};
    try {
        const std::atomic_bool never{false};
        job->list.clear();
        for (const std::string &extension : editor::fileExtensions(job->roots, never))
            job->list += extension + '\n';
        return {reinterpret_cast<const uint8_t *>(job->list.data()), job->list.size()};
    } catch (...) {
        return {nullptr, 0};
    }
}

void ce_extensions_destroy(CEExtensions *job)
{
    delete job;
}

