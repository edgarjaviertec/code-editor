#include "editor_c_api.h"

#include "editor/EditorEngine.hpp"
#include "editor/Version.hpp"

#include <new>

struct CEEngine {
    editor::EditorEngine engine;
};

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

const char *ce_version(void)
{
    return editor::version::display();
}
