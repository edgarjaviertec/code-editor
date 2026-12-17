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

    {
        /* Insertar, borrar el emoji, deshacer y rehacer, mirando texto y revisión. */
        const char typed[] = "x\xF0\x9F\x98\x80";
        CEDocument doc = 0;
        uint64_t revision = 99;
#define EXPECT_STATE(text, count) \
    CHECK(lineEquals(engine, doc, 0, text, sizeof(text) - 1)); \
    CHECK(ce_revision(engine, doc, &revision) == CE_OK && revision == (count))
        CHECK(ce_new_document(engine, bytes("", 0), &doc) == CE_OK);
        EXPECT_STATE("", 0);
        CHECK(ce_undo(engine, doc) == CE_NO_CHANGE);
        CHECK(ce_erase(engine, doc, 1, 0) == CE_NO_CHANGE);
        CHECK(ce_insert(engine, doc, bytes(typed, sizeof typed - 1)) == CE_OK);
        EXPECT_STATE("x\xF0\x9F\x98\x80", 1);
        CHECK(ce_erase(engine, doc, 1, 0) == CE_OK);
        EXPECT_STATE("x", 2);
        CHECK(ce_undo(engine, doc) == CE_OK);
        EXPECT_STATE("x\xF0\x9F\x98\x80", 3);
        CHECK(ce_redo(engine, doc) == CE_OK);
        EXPECT_STATE("x", 4);
        CHECK(ce_redo(engine, doc) == CE_NO_CHANGE);
        CHECK(ce_insert(engine, doc, bytes(bad, 2)) == CE_INVALID_ARGUMENT);
        CHECK(ce_insert(engine, doc, bytes(NULL, 1)) == CE_INVALID_ARGUMENT);
        CHECK(ce_insert(engine, 999, bytes("a", 1)) == CE_NOT_FOUND);
        CHECK(ce_undo(NULL, doc) == CE_INVALID_ARGUMENT);
        CHECK(ce_revision(engine, doc, NULL) == CE_INVALID_ARGUMENT);
        EXPECT_STATE("x", 4);
#undef EXPECT_STATE
    }

    {
        /* Guardar, reabrir, detectar un cambio externo y cerrar. La ruta es relativa. */
        const char name[] = "bridge_test.txt";
        const CEBytes path = bytes(name, sizeof name - 1);
        CEDocument doc = 0, again = 0;
        CEBytes text;
        FILE *external;
        int modified = -1;
        remove(name);
        CHECK(ce_new_document(engine, bytes("uno\ndos\n", 8), &doc) == CE_OK);
        CHECK(ce_save(engine, doc) == CE_FAILURE);
        CHECK(ce_error_message(engine, &text) == CE_OK && text.size > 0);
        CHECK(ce_save_as(engine, doc, path) == CE_OK);
        CHECK(ce_error_message(engine, &text) == CE_OK && text.size == 0);
        CHECK(ce_path(engine, doc, &text) == CE_OK && text.size >= sizeof name - 1);
        CHECK(ce_open(engine, path, &again) == CE_OK && again == doc);

        CHECK(ce_insert(engine, doc, bytes("x", 1)) == CE_OK);
        CHECK(ce_modified(engine, doc, &modified) == CE_OK && modified == 1);
        CHECK(ce_close(engine, doc, 0) == CE_UNSAVED);
        external = fopen(name, "wb");
        CHECK(external != NULL);
        fputs("otro contenido\r\n", external);
        CHECK(fclose(external) == 0);
        CHECK(ce_save(engine, doc) == CE_CONFLICT);
        CHECK(ce_modified(engine, doc, &modified) == CE_OK && modified == 1);
        CHECK(ce_save_overwrite(engine, doc, path) == CE_OK);
        CHECK(ce_modified(engine, doc, &modified) == CE_OK && modified == 0);
        CHECK(ce_close(engine, doc, 0) == CE_OK);
        CHECK(ce_close(engine, doc, 0) == CE_NOT_FOUND);

        CHECK(ce_open(engine, path, &doc) == CE_OK);
        CHECK(lineEquals(engine, doc, 0, "xuno", 4));
        CHECK(lineEquals(engine, doc, 1, "dos", 3));
        CHECK(ce_open(engine, bytes("no-existe", 9), &again) == CE_FAILURE);
        CHECK(ce_open(engine, bytes("a\0b", 3), &again) == CE_INVALID_ARGUMENT);
        CHECK(remove(name) == 0);
    }

    {
        /* Trabajos de archivo y pestañas. */
        const char name[] = "bridge_job.txt";
        const CEBytes path = bytes(name, sizeof name - 1);
        CEDocument doc = 0, out = 0;
        CEFileJob *job = NULL;
        uint64_t window = 0;
        remove(name);
        CHECK(ce_new_document(engine, bytes("uno", 3), &doc) == CE_OK);
        CHECK(ce_prepare_save(engine, doc, path, 0, &job) == CE_OK);
        CHECK(ce_finish_file_job(engine, job, &out) == CE_INVALID_ARGUMENT);
        CHECK(ce_perform_file_job(job) == CE_OK);
        CHECK(ce_perform_file_job(job) == CE_INVALID_ARGUMENT);
        CHECK(ce_finish_file_job(engine, job, &out) == CE_OK && out == doc);
        ce_file_job_destroy(job);
        CHECK(ce_prepare_open(engine, path, &job) == CE_OK);
        CHECK(ce_perform_file_job(job) == CE_OK);
        CHECK(ce_finish_file_job(engine, job, &out) == CE_OK && out == doc);
        ce_file_job_destroy(job);
        /* Un trabajo cancelado solo se destruye. */
        CHECK(ce_prepare_open(engine, path, &job) == CE_OK);
        ce_file_job_destroy(job);
        ce_file_job_destroy(NULL);

        CHECK(ce_tab_owner(engine, doc, &window) == CE_NOT_FOUND);
        CHECK(ce_tab_move(engine, doc, 2, 0) == CE_NOT_FOUND);
        CHECK(ce_tab_attach(engine, 1, doc) == CE_OK);
        CHECK(ce_tab_attach(engine, 2, doc) == CE_NO_CHANGE);
        CHECK(ce_tab_attach(engine, 1, 999) == CE_NOT_FOUND);
        CHECK(ce_tab_move(engine, doc, 2, 9) == CE_OK);
        CHECK(ce_tab_owner(engine, doc, &window) == CE_OK && window == 2);
        CHECK(ce_close(engine, doc, 0) == CE_OK);
        CHECK(ce_tab_owner(engine, doc, &window) == CE_NOT_FOUND);
        CHECK(remove(name) == 0);
    }

    ce_destroy(engine);
    ce_destroy(NULL);
    return 0;
}
