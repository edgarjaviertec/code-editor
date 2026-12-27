/* Se compila como C: comprueba que la cabecera y el contrato sirven sin C++. */
#include "editor_c_api.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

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
        CHECK(ce_file_error(engine) == CE_FILE_NO_PATH);
        CHECK(ce_save_as(engine, doc, path) == CE_OK);
        CHECK(ce_error_message(engine, &text) == CE_OK && text.size == 0);
        CHECK(ce_file_error(engine) == CE_FILE_NO_ERROR);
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

    {
        /* Consultas por bloque, índices UTF-16 y selecciones. */
        CEDocument doc = 0;
        CEBytes lines[2];
        CEPosition at = {0, 0};
        size_t offset = 0, count = 0, primary = 0;
        int total = 0;
        CESelection selection = {{1, 1}, {0, 0}}, copy = {{0, 0}, {0, 0}};
        /* «a», un emoji (2 unidades), salto y «ñ». */
        CHECK(ce_new_document(engine, bytes("a\xF0\x9F\x98\x80\n\xC3\xB1", 8), &doc) == CE_OK);
        CHECK(ce_line_count(engine, doc, &total) == CE_OK && total == 2);
        CHECK(ce_lines(engine, doc, 0, 2, lines) == CE_OK && lines[0].size == 5 && lines[1].size == 2);
        CHECK(ce_lines(engine, doc, 1, 2, lines) == CE_INVALID_ARGUMENT);
        CHECK(ce_position_from_utf16(engine, doc, 2, &at) == CE_OK && at.line == 0 && at.column == 1);
        CHECK(ce_position_from_utf16(engine, doc, 4, &at) == CE_OK && at.line == 1 && at.column == 0);
        CHECK(ce_position_from_utf16(engine, doc, 99, &at) == CE_OK && at.line == 1 && at.column == 2);
        at.line = 1;
        at.column = 2;
        CHECK(ce_utf16_from_position(engine, doc, at, &offset) == CE_OK && offset == 5);
        CHECK(ce_set_selections(engine, doc, &selection, 1, 1) == CE_INVALID_ARGUMENT);
        CHECK(ce_set_selections(engine, doc, &selection, 1, 0) == CE_OK);
        CHECK(ce_selections(engine, doc, NULL, 0, &count, &primary) == CE_OK && count == 1);
        CHECK(ce_selections(engine, doc, &copy, 1, &count, &primary) == CE_OK);
        /* La columna 1 cae dentro de la ñ: se ajusta a su inicio. */
        CHECK(copy.cursor.line == 1 && copy.cursor.column == 0);
        at.line = 0;
        at.column = 0;
        selection.anchor.line = selection.cursor.line = 0;
        selection.anchor.column = selection.cursor.column = 5;
        CHECK(ce_set_selections(engine, doc, &selection, 1, 0) == CE_OK);
        at.column = 1;
        CHECK(ce_erase_to(engine, doc, at, 1) == CE_OK);
        CHECK(ce_lines(engine, doc, 0, 1, lines) == CE_OK && lines[0].size == 1);
        /* La caché de posiciones sigue a la edición. */
        CHECK(ce_position_from_utf16(engine, doc, 2, &at) == CE_OK && at.line == 1 && at.column == 0);
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        enum { cursors = 1000 };
        CEDocument doc = 0;
        char original[cursors * 3];
        CESelection selections[cursors], actual[cursors];
        CEBytes line = {0};
        uint64_t revision = 0;
        size_t count = 0, primary = 0;
        for (int i = 0; i < cursors; ++i) {
            const int start = 3 * i;
            memcpy(original + start, "aa ", 3);
            selections[i] = (i % 2 == 0) ? (CESelection){{0, start}, {0, start + 2}}
                                         : (CESelection){{0, start + 2}, {0, start}};
        }
        CHECK(ce_new_document(engine, bytes(original, sizeof original), &doc) == CE_OK);
        CHECK(ce_set_selections(engine, doc, selections, cursors, 317) == CE_OK);
        CHECK(ce_insert(engine, doc, bytes("X", 1)) == CE_OK);
        CHECK(ce_revision(engine, doc, &revision) == CE_OK && revision == 1);
        CHECK(ce_line(engine, doc, 0, &line) == CE_OK && line.size == cursors * 2);
        CHECK(ce_selections(engine, doc, actual, cursors, &count, &primary) == CE_OK);
        CHECK(count == cursors && primary == 317);
        for (int i = 0; i < cursors; ++i) {
            CHECK(line.data[i * 2] == 'X' && line.data[i * 2 + 1] == ' ');
            CHECK(actual[i].cursor.column == i * 2 + 1 && actual[i].anchor.column == i * 2 + 1);
        }
        CHECK(ce_undo(engine, doc) == CE_OK);
        CHECK(ce_line(engine, doc, 0, &line) == CE_OK && line.size == sizeof original);
        CHECK(memcmp(line.data, original, sizeof original) == 0);
        CHECK(ce_selections(engine, doc, actual, cursors, &count, &primary) == CE_OK);
        CHECK(count == cursors && primary == 317);
        for (int i = 0; i < cursors; ++i) {
            CHECK(actual[i].cursor.line == 0 && actual[i].anchor.line == 0);
            CHECK(actual[i].cursor.column == selections[i].cursor.column);
            CHECK(actual[i].anchor.column == selections[i].anchor.column);
        }
        CHECK(ce_undo(engine, doc) == CE_NO_CHANGE);
        CHECK(ce_redo(engine, doc) == CE_OK);
        CHECK(ce_close(engine, doc, 1) == CE_OK);

        CHECK(ce_new_document(engine, bytes("  a", 3), &doc) == CE_OK);
        selections[0] = (CESelection){{0, 3}, {0, 3}};
        CHECK(ce_set_selections(engine, doc, selections, 1, 0) == CE_OK);
        CHECK(ce_newline(engine, doc, 1) == CE_OK);
        CHECK(ce_line(engine, doc, 1, &line) == CE_OK && line.size == 2);
        CHECK(ce_indent(engine, doc, 1) == CE_OK);
        CHECK(ce_line(engine, doc, 1, &line) == CE_OK && line.size == 0);
        CHECK(ce_undo(engine, doc) == CE_OK);
        CHECK(ce_line(engine, doc, 1, &line) == CE_OK && line.size == 2);
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        /* Sangría como Sublime: por defecto tabulaciones y ancho 4; se deduce, se ajusta y se convierte. */
        CEDocument doc = 0;
        CEIndentation indentation = {0};
        CEBytes line = {0};
        CHECK(ce_new_document(engine, bytes("a\n\tb\n\tc\n\td\n", 13), &doc) == CE_OK);
        CHECK(ce_indentation(engine, doc, &indentation) == CE_OK);
        CHECK(indentation.insert_spaces == 0 && indentation.tab_size == 4);
        CHECK(ce_detect_indentation(engine, doc) == CE_OK);
        CHECK(ce_set_indentation(engine, doc, (CEIndentation){1, 99}) == CE_OK);
        CHECK(ce_indentation(engine, doc, &indentation) == CE_OK);
        CHECK(indentation.insert_spaces == 1 && indentation.tab_size == 8);
        CHECK(ce_set_indentation(engine, doc, (CEIndentation){1, 2}) == CE_OK);
        CHECK(ce_convert_indentation(engine, doc, 1) == CE_OK);
        CHECK(ce_line(engine, doc, 1, &line) == CE_OK && line.size == 3 && line.data[0] == ' ' && line.data[1] == ' ');
        CHECK(ce_convert_indentation(engine, doc, 1) == CE_NO_CHANGE);
        CHECK(ce_convert_indentation(engine, doc, 0) == CE_OK);
        CHECK(ce_line(engine, doc, 1, &line) == CE_OK && line.size == 2 && line.data[0] == '\t');
        CHECK(ce_indentation(engine, doc, NULL) == CE_INVALID_ARGUMENT);
        {
            /* Emmet: paridad con la API C++ (ver EmmetTest) */
            CEDocument emmet = 0;
            const char *source = "ul>li*2";
            CEBytes none = {NULL, 0};
            CEBytes html = {(const uint8_t *)"html", 4};
            CEBytes tab = {(const uint8_t *)"\t", 1};
            CESelection end = {{0, 7}, {0, 7}};
            CEBytes row = {NULL, 0};
            int expanded = -1;
            int lines = 0;
            CHECK(ce_new_document(engine, (CEBytes){(const uint8_t *)source, 7}, &emmet) == CE_OK);
            CHECK(ce_set_selections(engine, emmet, &end, 1, 0) == CE_OK);
            CHECK(ce_expand_abbreviation(engine, emmet, none, tab, &expanded) == CE_OK && expanded == 0);
            CHECK(ce_expand_abbreviation(engine, emmet, html, tab, &expanded) == CE_OK && expanded == 1);
            CHECK(ce_line_count(engine, emmet, &lines) == CE_OK && lines == 4);
            CHECK(ce_line(engine, emmet, 1, &row) == CE_OK && row.size == 10 && memcmp(row.data, "\t<li></li>", 10) == 0);
            CHECK(ce_expand_abbreviation(engine, emmet, html, tab, &expanded) == CE_OK && expanded == 0);
            CHECK(ce_expand_abbreviation(engine, emmet, html, tab, NULL) == CE_OK);
            CHECK(ce_expand_abbreviation(NULL, emmet, html, tab, &expanded) == CE_INVALID_ARGUMENT);
            CHECK(ce_expand_abbreviation(engine, emmet, (CEBytes){NULL, 4}, tab, &expanded) == CE_INVALID_ARGUMENT);
            CHECK(ce_expand_abbreviation(engine, 999999, html, tab, &expanded) == CE_NOT_FOUND);
            CHECK(ce_undo(engine, emmet) == CE_OK);
            CHECK(ce_line_count(engine, emmet, &lines) == CE_OK && lines == 1);
        }
        {
            CEDocumentInfo info = {0};
            CHECK(ce_document_info(engine, doc, &info) == CE_OK);
            CHECK(info.bom == 0 && info.line_ending == 0 && info.language.size == 0);
            CHECK(ce_document_info(engine, doc, NULL) == CE_INVALID_ARGUMENT);
            CHECK(ce_set_line_ending(engine, doc, 1) == CE_OK && ce_set_line_ending(engine, doc, 1) == CE_NO_CHANGE);
            CHECK(ce_set_line_ending(engine, doc, 2) == CE_OK && ce_set_line_ending(engine, doc, 3) == CE_INVALID_ARGUMENT);
            CHECK(ce_set_line_ending(engine, doc, -1) == CE_INVALID_ARGUMENT);
            CHECK(ce_set_line_ending(engine, doc, 1) == CE_OK);
            CHECK(ce_set_bom(engine, doc, 1) == CE_OK && ce_set_bom(engine, doc, 1) == CE_NO_CHANGE);
            CHECK(ce_set_language(engine, doc, bytes("cpp", 3)) == CE_OK);
            CHECK(ce_set_language(engine, doc, bytes("cpp", 3)) == CE_NO_CHANGE);
            CHECK(ce_document_info(engine, doc, &info) == CE_OK);
            CHECK(info.bom == 1 && info.line_ending == 1 && info.language.size == 3);
            CHECK(ce_set_language(engine, doc, bytes(NULL, 3)) == CE_INVALID_ARGUMENT);
            /* Codificaciones: la lista, elegir una, y recargar solo con ruta y sin cambios. */
            {
                CEEncodingInfo encoding = {{0}};
                CHECK(ce_encoding_count() == 7);
                CHECK(ce_encoding_at(0, &encoding) == CE_OK && encoding.id.size == 5 && encoding.id.data[0] == 'U');
                CHECK(ce_encoding_at(7, &encoding) == CE_INVALID_ARGUMENT);
                CHECK(ce_document_info(engine, doc, &info) == CE_OK && info.encoding.size == 5);
                CHECK(ce_set_encoding(engine, doc, bytes("UTF-16LE", 8)) == CE_OK);
                CHECK(ce_set_encoding(engine, doc, bytes("UTF-16LE", 8)) == CE_NO_CHANGE);
                CHECK(ce_set_encoding(engine, doc, bytes("GB18030", 7)) == CE_INVALID_ARGUMENT);
                CHECK(ce_document_info(engine, doc, &info) == CE_OK && info.encoding.size == 8 && info.bom == 1);
                CHECK(ce_reopen_with_encoding(engine, doc, bytes("UTF-8", 5)) != CE_OK);
                CHECK(ce_reopen_with_encoding(engine, 12345, bytes("UTF-8", 5)) == CE_NOT_FOUND);
                CHECK(ce_reload_from_disk(engine, 12345) == CE_NOT_FOUND);
                CHECK(ce_reload_from_disk(engine, doc) != CE_OK);
            }
            CHECK(ce_document_info(engine, 12345, &info) == CE_NOT_FOUND);
        }
        CHECK(ce_set_indentation(engine, 12345, indentation) == CE_NOT_FOUND);
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        CEDocument doc = 0;
        CEBytes text = {0};
        size_t count = 0, primary = 0;
        CHECK(ce_new_document(engine, bytes("sol sol sol", 11), &doc) == CE_OK);
        CHECK(ce_select_next(engine, doc) == CE_OK);
        CHECK(ce_select_next(engine, doc) == CE_OK);
        CHECK(ce_select_next(engine, doc) == CE_OK);
        CHECK(ce_select_next(engine, doc) == CE_NO_CHANGE);
        CHECK(ce_clipboard_text(engine, doc, &text) == CE_OK);
        CHECK(text.size == 11 && memcmp(text.data, "sol\nsol\nsol", 11) == 0);
        CHECK(ce_selections(engine, doc, NULL, 0, &count, &primary) == CE_OK);
        CHECK(count == 3 && primary == 2);
        CHECK(ce_keep_primary(engine, doc) == CE_OK);
        CHECK(ce_keep_primary(engine, doc) == CE_NO_CHANGE);
        CHECK(ce_toggle_caret(engine, doc, (CEPosition){0, 0}) == CE_OK);
        const CEPosition points[] = {{0, 0}, {0, 8}};
        CHECK(ce_erase_to_all(engine, doc, points, 1, 1) == CE_INVALID_ARGUMENT);
        CHECK(ce_erase_to_all(engine, doc, points, 2, 1) == CE_OK);
        CHECK(lineEquals(engine, doc, 0, "sol sol ", 8));
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        CEDocument doc = 0;
        size_t count = 0, selected = 0, primary = 0;
        CESelection matches[3];
        CHECK(ce_new_document(engine, bytes("Apple apple\napple", 17), &doc) == CE_OK);
        CHECK(ce_find(engine, doc, bytes("apple", 5), CE_FIND_ALL, &count) == CE_OK && count == 3);
        CHECK(ce_find(engine, doc, bytes("(", 1), CE_FIND_REGEX, &count) == CE_INVALID_PATTERN);
        CHECK(ce_find(engine, doc, bytes("z", 1), CE_FIND_ALL, &count) == CE_NO_CHANGE && count == 0);
        CHECK(ce_selections(engine, doc, matches, 3, &selected, &primary) == CE_OK && selected == 3);
        CHECK(matches[2].cursor.line == 1 && matches[2].cursor.column == 5);
        const CERange scope = {{0, 6}, {1, 0}};
        CHECK(ce_count_matches(engine, doc, bytes("apple", 5), 0, NULL, &count) == CE_OK && count == 3);
        CHECK(ce_count_matches(engine, doc, bytes("apple", 5), 0, &scope, &count) == CE_OK && count == 1);
        CHECK(ce_count_matches(engine, doc, bytes("pple", 4), CE_FIND_WORD_START, NULL, &count) == CE_OK && count == 0);
        CHECK(ce_count_matches(engine, doc, bytes("pple", 4), CE_FIND_WORD_END, NULL, &count) == CE_OK && count == 3);
        CHECK(ce_count_matches(engine, doc, bytes("(", 1), CE_FIND_REGEX, NULL, &count) == CE_INVALID_PATTERN);

        /* El conteo por pasos da lo mismo que el directo. */
        CECountJob *first = NULL, *second = NULL;
        CHECK(ce_prepare_count(engine, doc, bytes("apple", 5), 0, &scope, &first) == CE_OK);
        CHECK(ce_finish_count_job(engine, first, &count) == CE_INVALID_ARGUMENT);
        CHECK(ce_perform_count_job(first) == CE_OK && ce_perform_count_job(first) == CE_INVALID_ARGUMENT);
        CHECK(ce_finish_count_job(engine, first, &count) == CE_OK && count == 1);
        CHECK(ce_prepare_count(engine, doc, bytes("apple", 5), 0, NULL, &second) == CE_OK);
        CHECK(ce_finish_count_job(engine, first, &count) == CE_CANCELLED && count == 0);
        ce_cancel_count_job(second);
        ce_cancel_count_job(second);
        CHECK(ce_perform_count_job(second) == CE_OK);
        CHECK(ce_finish_count_job(engine, second, &count) == CE_CANCELLED && count == 0);
        ce_count_job_destroy(first);
        ce_count_job_destroy(second);
        ce_count_job_destroy(NULL);
        CHECK(ce_prepare_count(engine, 999999, bytes("a", 1), 0, NULL, &first) == CE_NOT_FOUND);
        CHECK(ce_find_in_range(engine, doc, bytes("apple", 5), 0, &scope, &count) == CE_OK && count == 1);
        CHECK(ce_find_in_range(engine, doc, bytes("apple", 5), CE_FIND_ALL, &scope, &count) == CE_OK && count == 1);
        CHECK(ce_selections(engine, doc, matches, 1, &selected, &primary) == CE_OK);
        CHECK(selected == 1 && matches[0].anchor.line == 0 && matches[0].anchor.column == 6);
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        /* El límite de trabajo de PCRE2 tiene su propio código y no deja cambios a medias. */
        CEDocument doc = 0;
        size_t replaced = 0, count = 0;
        const char costly[] = "aaa\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab";
        CHECK(ce_new_document(engine, bytes(costly, sizeof costly - 1), &doc) == CE_OK);
        CHECK(ce_find(engine, doc, bytes("(a+)+$", 6), CE_FIND_REGEX | CE_FIND_ALL, &count) == CE_LIMIT_EXCEEDED);
        CHECK(ce_replace(engine, doc, bytes("(a+)+$", 6), CE_FIND_REGEX | CE_FIND_ALL, bytes("x", 1), NULL, &replaced)
              == CE_LIMIT_EXCEEDED);
        CHECK(ce_count_matches(engine, doc, bytes("(a+)+$", 6), CE_FIND_REGEX, NULL, &count) == CE_LIMIT_EXCEEDED);
        CHECK(lineEquals(engine, doc, 0, "aaa", 3));
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        CEDocument doc = 0;
        size_t replaced = 0;
        CHECK(ce_new_document(engine, bytes("Apple apple\napple", 17), &doc) == CE_OK);
        CHECK(ce_replace(engine, doc, bytes("(", 1), CE_FIND_REGEX, bytes("x", 1), NULL, &replaced) == CE_INVALID_PATTERN);
        CHECK(ce_replace(engine, doc, bytes("z", 1), CE_FIND_ALL, bytes("x", 1), NULL, &replaced) == CE_NO_CHANGE && replaced == 0);
        CHECK(ce_replace(engine, doc, bytes("apple", 5), CE_FIND_ALL | CE_FIND_BACKWARD, bytes("x", 1), NULL, &replaced)
              == CE_INVALID_ARGUMENT);
        CHECK(ce_replace(engine, doc, bytes("apple", 5), CE_FIND_ALL, bytes("kiwi", 4), NULL, &replaced) == CE_OK && replaced == 3);
        CHECK(lineEquals(engine, doc, 0, "kiwi kiwi", 9) && lineEquals(engine, doc, 1, "kiwi", 4));
        CHECK(ce_undo(engine, doc) == CE_OK);
        CHECK(lineEquals(engine, doc, 0, "Apple apple", 11) && lineEquals(engine, doc, 1, "apple", 5));
        CHECK(ce_close(engine, doc, 1) == CE_OK);
    }

    {
        CEDocument doc = 0;
        size_t count = 0;
        CESpan span = {0};
        const char filename[] = "bridge-syntax.cpp";
        const char contents[] = "/* a\n*/ int x;\n";
        remove(filename);
        CHECK(ce_new_document(engine, bytes(contents, sizeof contents - 1), &doc) == CE_OK);
        CHECK(ce_spans(engine, doc, 1, NULL, 0, &count) == CE_OK && count == 0);
        CHECK(ce_save_as(engine, doc, bytes(filename, sizeof filename - 1)) == CE_OK);
        CHECK(ce_spans(engine, doc, 1, NULL, 0, &count) == CE_OK && count == 2);
        CHECK(ce_spans(engine, doc, 1, &span, 1, &count) == CE_OK && count == 2);
        CHECK(span.start == 0 && span.length == 2 && span.style == CE_SYNTAX_COMMENT);
        CHECK(ce_spans(engine, doc, 7, &span, 1, &count) == CE_INVALID_ARGUMENT);
        CHECK(ce_spans(engine, doc, 1, NULL, 1, &count) == CE_INVALID_ARGUMENT);
        CHECK(ce_close(engine, doc, 1) == CE_OK);
        CHECK(remove(filename) == 0);
    }

    {
        CEWorkspace *workspace = ce_workspace_create();
        CEListing *listing = NULL;
        CERow rows[2];
        uint64_t root = 0, again = 0, generation = 0;
        size_t count = 0;
        const char folder[] = "bridge-tree";
        const char file[] = "bridge-tree/file";
        FILE *created = NULL;
        remove(file);
        remove(folder);
        CHECK(workspace != NULL);
        CHECK(mkdir(folder, 0700) == 0);
        created = fopen(file, "w");
        CHECK(created != NULL && fclose(created) == 0);
        CHECK(ce_add_root(workspace, bytes(folder, sizeof folder - 1), &root) == CE_OK && root != 0);
        CHECK(ce_add_root(workspace, bytes(folder, sizeof folder - 1), &again) == CE_NO_CHANGE && again == root);
        CHECK(ce_add_root(workspace, bytes(file, sizeof file - 1), &again) == CE_FAILURE);
        CHECK(ce_rows(workspace, NULL, 0, &count) == CE_OK && count == 1);
        CHECK(ce_rows(workspace, NULL, 1, &count) == CE_INVALID_ARGUMENT);
        CHECK(ce_expand(workspace, root, &generation) == CE_OK && generation != 0);
        CHECK(ce_rows(workspace, rows, 2, &count) == CE_OK && count == 1 && rows[0].expanded);
        CHECK(ce_read_children(rows[0].path, &listing) == CE_OK);
        CHECK(ce_accept(workspace, root, generation, listing) == CE_OK);
        CHECK(ce_accept(workspace, root, generation, listing) == CE_NO_CHANGE);
        ce_listing_destroy(listing);
        CHECK(ce_rows(workspace, rows, 2, &count) == CE_OK && count == 2);
        CHECK(rows[1].root == root && rows[1].depth == 1 && !rows[1].directory && rows[1].error.size == 0);
        CHECK(ce_collapse(workspace, root) == CE_OK);
        CHECK(ce_expand(workspace, root, &generation) == CE_NO_CHANGE && generation == 0);
        {
            CEIndex *index = NULL;
            CEHit hit;
            const char query[] = "FIL";
            const uint64_t revision = ce_workspace_revision(workspace);
            int complete = 0;
            CHECK(revision != 0 && ce_index_create(NULL) == NULL);
            index = ce_index_create(workspace);
            CHECK(index != NULL);
            CHECK(ce_index_advance(index, 0, &complete) == CE_OK && !complete);
            CHECK(ce_index_advance(index, 8, &complete) == CE_OK && complete);
            CHECK(ce_index_top(index, bytes(query, sizeof query - 1), NULL, 1, &count) == CE_INVALID_ARGUMENT);
            CHECK(ce_index_top(index, bytes(query, sizeof query - 1), &hit, 1, &count) == CE_OK && count == 1);
            CHECK(hit.score > 0 && hit.relative.size == 4 && memcmp(hit.relative.data, "file", 4) == 0);
            CHECK(hit.path.size > hit.relative.size);
            CHECK(ce_index_top(index, bytes(query, 0), &hit, 1, &count) == CE_OK && count == 1);
            CHECK(ce_index_top(index, bytes("zz", 2), &hit, 1, &count) == CE_OK && count == 0);
            /* El índice sigue vivo aunque cambie el árbol, y la revisión avisa de que quedó viejo. */
            CHECK(ce_refresh(workspace, root) == CE_OK && ce_workspace_revision(workspace) != revision);
            CHECK(ce_expand(workspace, root, &generation) == CE_OK);
            CHECK(ce_read_children(bytes(folder, sizeof folder - 1), &listing) == CE_OK);
            CHECK(ce_accept(workspace, root, generation, listing) == CE_OK);
            ce_listing_destroy(listing);
            ce_index_destroy(index);
            ce_index_destroy(NULL);
        }
        {
            FILE *out = fopen(file, "wb");
            CESearch *search;
            CESearchRow row;
            CESearchTotals totals;
            size_t count = 0;
            int complete = 0;
            CHECK(out != NULL && fputs("uno\ndos uno uno\n", out) >= 0 && fclose(out) == 0);
            CHECK(ce_search_create(workspace, engine, bytes("", 0), 0, bytes("", 0), bytes("", 0)) == NULL);
            CHECK(ce_search_create(workspace, engine, bytes("uno", 3), CE_FIND_BACKWARD, bytes("", 0), bytes("", 0)) == NULL);
            CHECK(ce_search_create(workspace, engine, bytes("uno", 3), 0, bytes("/no-existe", 10), bytes("", 0)) == NULL);
            search = ce_search_create(workspace, engine, bytes("uno", 3), 0, bytes(folder, sizeof folder - 1),
                                      bytes("fi*", 3));
            CHECK(search != NULL);
            CHECK(ce_search_advance(search, 100, &complete) == CE_OK && complete);
            CHECK(ce_search_take(search, &count) == CE_OK && count == 2);
            CHECK(ce_search_row(search, 2, &row) == CE_INVALID_ARGUMENT);
            CHECK(ce_search_row(search, 1, &row) == CE_OK && row.line == 1 && row.range_count == 2);
            CHECK(row.ranges[0].start == 4 && row.ranges[0].end == 7 && row.relative.size == 4);
            CHECK(ce_search_totals(search, &totals) == CE_OK && totals.matches == 3 && totals.files == 1);
            CHECK(ce_search_take(search, &count) == CE_OK && count == 0);
            ce_search_cancel(search);
            CHECK(ce_search_advance(search, 1, &complete) == CE_CANCELLED);
            ce_search_destroy(search);
            ce_search_destroy(NULL);
        }
        CHECK(remove(file) == 0 && remove(folder) == 0);
        CHECK(ce_refresh(workspace, root) == CE_OK);
        CHECK(ce_expand(workspace, root, &generation) == CE_OK);
        CHECK(ce_read_children(bytes(folder, sizeof folder - 1), &listing) == CE_OK);
        CHECK(ce_accept(workspace, root, generation, listing) == CE_OK);
        ce_listing_destroy(listing);
        CHECK(ce_rows(workspace, rows, 2, &count) == CE_OK && count == 1 && rows[0].error.size > 0);
        CHECK(ce_remove_root(workspace, root) == CE_OK);
        CHECK(ce_remove_root(workspace, root) == CE_NOT_FOUND);
        CHECK(ce_expand(workspace, root, &generation) == CE_NOT_FOUND);
        ce_workspace_destroy(workspace);
        ce_workspace_destroy(NULL);
        ce_listing_destroy(NULL);
    }

    {
        CEDocument doc = 0;
        int columns[2] = {0, 0};
        size_t found = 0;
        CHECK(ce_new_document(engine, bytes("Uno dos uno", 11), &doc) == CE_OK);
        /* Cuenta todas aunque solo quepa una. */
        CHECK(ce_line_matches(engine, doc, 0, bytes("uno", 3), 0, columns, 1, &found) == CE_OK);
        CHECK(found == 2 && columns[0] == 0 && columns[1] == 3);
        CHECK(ce_line_matches(engine, doc, 0, bytes("uno", 3), CE_FIND_CASE_SENSITIVE, columns, 1, &found) == CE_OK);
        CHECK(found == 1 && columns[0] == 8 && columns[1] == 11);
        CHECK(ce_line_matches(engine, doc, 0, bytes("(", 1), CE_FIND_REGEX, columns, 1, &found) == CE_INVALID_PATTERN);
        CHECK(ce_line_matches(engine, doc, 1, bytes("uno", 3), 0, columns, 1, &found) == CE_INVALID_ARGUMENT);
    }

    ce_destroy(engine);
    ce_destroy(NULL);
    return 0;
}
