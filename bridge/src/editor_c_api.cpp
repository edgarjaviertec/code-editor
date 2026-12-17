#include "editor_c_api.h"

#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/Unicode.hpp"
#include "editor/Version.hpp"

#include <new>
#include <string>

struct CEEngine {
    editor::EditorEngine engine;
    std::string error;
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

bool readPath(CEBytes bytes, std::string &path)
{
    if (!bytes.data || bytes.size == 0)
        return false;
    path.assign(reinterpret_cast<const char *>(bytes.data), bytes.size);
    return path.find('\0') == std::string::npos;
}

int fail(CEEngine *engine, const std::error_code &ec)
{
    engine->error = ec.message();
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
        engine->error.clear();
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
        engine->error.clear();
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
        engine->error.clear();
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
        engine->error.clear();
        if (!engine->engine.document(id))
            return CE_NOT_FOUND;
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
        engine->error.clear();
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

const char *ce_version(void)
{
    return editor::version::display();
}
