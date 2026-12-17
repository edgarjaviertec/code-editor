#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Las funciones que devuelven int dan CE_OK (0) si todo va bien. */
enum { CE_OK = 0, CE_INVALID_ARGUMENT = 1, CE_NOT_FOUND = 2, CE_FAILURE = 3,
       CE_NO_CHANGE = 4 /* La orden no tenía nada que hacer. */ };

typedef struct CEEngine CEEngine;
/* 0 nunca identifica un documento. */
typedef uint64_t CEDocument;
/* UTF-8 con longitud; puede contener bytes nulos. */
typedef struct { const uint8_t *data; size_t size; } CEBytes;
/* Línea desde cero y columna en bytes UTF-8. */
typedef struct { int line; int column; } CEPosition;
typedef struct { CEPosition cursor; CEPosition anchor; } CESelection;

/* NULL si no hay memoria. */
CEEngine *ce_create(void);
void ce_destroy(CEEngine *engine);
/* initial solo se usa durante la llamada. */
int ce_new_document(CEEngine *engine, CEBytes initial, CEDocument *out);
/* out es prestado: vence al modificar o destruir el documento. */
int ce_line(const CEEngine *engine, CEDocument id, int line, CEBytes *out);
/* Editan sobre la selección principal e invalidan las vistas prestadas. */
int ce_insert(CEEngine *engine, CEDocument id, CEBytes text);
int ce_erase(CEEngine *engine, CEDocument id, int backward, int word);
int ce_undo(CEEngine *engine, CEDocument id);
int ce_redo(CEEngine *engine, CEDocument id);
int ce_revision(const CEEngine *engine, CEDocument id, uint64_t *out);
const char *ce_version(void);

#ifdef __cplusplus
}
#endif
