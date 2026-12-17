#include "editor_c_api.h"

#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/Unicode.hpp"
#include "editor/Version.hpp"

#include <new>

struct CEEngine {
    editor::EditorEngine engine;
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

const char *ce_version(void)
{
    return editor::version::display();
}
