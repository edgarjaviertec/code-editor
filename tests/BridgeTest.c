/* Se compila como C: comprueba que la cabecera y el contrato sirven sin C++. */
#include "editor_c_api.h"

#include <stdio.h>
#include <string.h>

/* assert desaparece con NDEBUG. */
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            return 1; \
        } \
    } while (0)

static int lineEquals(const CEEngine *engine, CEDocument id, int line, const char *text, size_t size)
{
    CEBytes bytes;
    return ce_line(engine, id, line, &bytes) == CE_OK && bytes.size == size
        && (size == 0 || memcmp(bytes.data, text, size) == 0);
}

static CEBytes bytes(const char *text, size_t size)
{
    CEBytes result;
    result.data = (const uint8_t *)text;
    result.size = size;
    return result;
}

int main(void)
{
    const char first[] = "a\xF0\x9F\x98\x80\xC3\xB1\nb";
    const char zero[] = "a\0b";
    const char bad[] = "\xC0\xAF";
    CEDocument id = 0, other = 0, empty = 0;
    CEBytes out;
    CEEngine *engine = ce_create();
    CHECK(engine != NULL);

    CHECK(ce_new_document(engine, bytes(first, sizeof first - 1), &id) == CE_OK);
    CHECK(id != 0);
    CHECK(lineEquals(engine, id, 0, "a\xF0\x9F\x98\x80\xC3\xB1", 7));
    CHECK(lineEquals(engine, id, 1, "b", 1));

    CHECK(ce_new_document(engine, bytes(zero, 3), &other) == CE_OK);
    CHECK(other != id);
    CHECK(lineEquals(engine, other, 0, zero, 3));
    CHECK(ce_new_document(engine, bytes(NULL, 0), &empty) == CE_OK);
    CHECK(lineEquals(engine, empty, 0, "", 0));

    CHECK(ce_line(engine, 0, 0, &out) == CE_NOT_FOUND);
    CHECK(ce_line(engine, 999, 0, &out) == CE_NOT_FOUND);
    CHECK(ce_line(engine, id, -1, &out) == CE_NOT_FOUND);
    CHECK(ce_line(engine, id, 2, &out) == CE_NOT_FOUND);
    CHECK(ce_line(NULL, id, 0, &out) == CE_INVALID_ARGUMENT);
    CHECK(ce_line(engine, id, 0, NULL) == CE_INVALID_ARGUMENT);
    CHECK(ce_new_document(engine, bytes(NULL, 3), &other) == CE_INVALID_ARGUMENT);
    CHECK(ce_new_document(engine, bytes(bad, 2), &other) == CE_INVALID_ARGUMENT);
    CHECK(ce_new_document(engine, bytes(zero, 3), NULL) == CE_INVALID_ARGUMENT);
    CHECK(ce_new_document(NULL, bytes(zero, 3), &other) == CE_INVALID_ARGUMENT);
    CHECK(strlen(ce_version()) > 0);

    ce_destroy(engine);
    ce_destroy(NULL);
    return 0;
}
