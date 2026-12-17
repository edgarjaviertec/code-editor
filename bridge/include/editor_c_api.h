#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Las funciones que devuelven int dan CE_OK (0) si todo va bien. */
enum { CE_OK = 0, CE_INVALID_ARGUMENT = 1, CE_NOT_FOUND = 2, CE_FAILURE = 3 };

typedef struct CEEngine CEEngine;
/* 0 nunca identifica un documento. */
typedef uint64_t CEDocument;
/* UTF-8 con longitud; puede contener bytes nulos. */
typedef struct { const uint8_t *data; size_t size; } CEBytes;

/* NULL si no hay memoria. */
CEEngine *ce_create(void);
void ce_destroy(CEEngine *engine);
/* initial solo se usa durante la llamada. */
int ce_new_document(CEEngine *engine, CEBytes initial, CEDocument *out);
/* out es prestado: vence al modificar o destruir el documento. */
int ce_line(const CEEngine *engine, CEDocument id, int line, CEBytes *out);
const char *ce_version(void);

#ifdef __cplusplus
}
#endif
