#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Las funciones que devuelven int dan CE_OK (0) si todo va bien. */
enum { CE_OK = 0, CE_INVALID_ARGUMENT = 1, CE_NOT_FOUND = 2, CE_FAILURE = 3,
       CE_NO_CHANGE = 4, /* La orden no tenía nada que hacer. */
       CE_CONFLICT = 5, /* El destino cambió o ya existe: confirmar antes de pisarlo. */
       CE_UNSAVED = 6, /* Hay cambios sin guardar. */
       CE_INVALID_PATTERN = 7, CE_CANCELLED = 8,
       CE_LIMIT_EXCEEDED = 9 /* La búsqueda superó su límite de trabajo: PCRE2 o el tiempo de la operación. */ };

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
/* Editan sobre todas las selecciones e invalidan las vistas prestadas. */
int ce_insert(CEEngine *engine, CEDocument id, CEBytes text);
/* Lo que escribe una tecla: empareja paréntesis y comillas. Lo pegado o compuesto va por ce_insert. */
int ce_type_text(CEEngine *engine, CEDocument id, CEBytes text);
int ce_erase(CEEngine *engine, CEDocument id, int backward, int word);
/* Inserta un salto en cada selección. Puede copiar la sangría hasta el inicio del rango. */
int ce_newline(CEEngine *engine, CEDocument id, int auto_indent);
/* Una «}» tecleada: puede quitar un nivel de sangría. La pegada o compuesta va por ce_insert. */
int ce_type_closing_brace(CEEngine *engine, CEDocument id);
/* Sangra una vez cada línea seleccionada, conservando la orientación de los rangos. */
int ce_indent(CEEngine *engine, CEDocument id, int unindent);
/* La sangría de un documento. Por defecto, como Sublime Text: tabulaciones y ancho 4;
   al crearlo con texto sangrado se deduce del texto. El ancho es el de una tabulación al
   dibujarla y el de los espacios que inserta la sangría. */
typedef struct { int insert_spaces; int tab_size; } CEIndentation;
int ce_indentation(const CEEngine *engine, CEDocument id, CEIndentation *out);
/* Limita el ancho a 1–8. No es una edición: no entra en el historial. */
int ce_set_indentation(CEEngine *engine, CEDocument id, CEIndentation indentation);
/* Vuelve a deducirla del texto; CE_NO_CHANGE si hay muy poco texto sangrado para decidir. */
int ce_detect_indentation(CEEngine *engine, CEDocument id);
/* Reescribe la sangría inicial de todas las líneas con espacios o con tabulaciones y deja ese
   modo como ajuste. Una sola orden en el historial; CE_NO_CHANGE si el texto no cambia
   (el ajuste sí se actualiza). */
int ce_convert_indentation(CEEngine *engine, CEDocument id, int to_spaces);
/* Expande con Emmet la abreviatura que hay antes de cada cursor (o la selección, si es de una línea) y deja
   el cursor en el primer punto de escritura. «language» es el del archivo («html», «css» o «php»; con otro
   no se expande) e «indent» lo que se añade por nivel. Es una sola orden en el historial. «expanded» recibe 1 si
   algún cursor se expandió y 0 si no (las abreviaturas que no se reconocen no cambian); puede ser NULL. */
int ce_expand_abbreviation(CEEngine *engine, CEDocument id, CEBytes language, CEBytes indent, int *expanded);
int ce_undo(CEEngine *engine, CEDocument id);
int ce_redo(CEEngine *engine, CEDocument id);
/* Borra la selección principal o, si está vacía, desde su cursor hasta «other». */
int ce_erase_to(CEEngine *engine, CEDocument id, CEPosition other, int backward);
/* Cada destino corresponde a una selección, en el orden de ce_selections. */
int ce_erase_to_all(CEEngine *engine, CEDocument id, const CEPosition *positions, size_t count, int backward);
int ce_toggle_caret(CEEngine *engine, CEDocument id, CEPosition position);
int ce_select_next(CEEngine *engine, CEDocument id);
int ce_keep_primary(CEEngine *engine, CEDocument id);
/* Lleva cada cursor sin selección al otro extremo de su pareja; CE_NO_CHANGE si ninguno la tiene. */
/* Filas visibles con el ajuste de línea. CERows es de la vista, no del motor. */
typedef struct CERows CERows;
CERows *ce_rows_create(void);
void ce_rows_destroy(CERows *rows);
void ce_rows_reset(CERows *rows);
int ce_rows_sync(CERows *rows, const CEEngine *engine, CEDocument id);
int ce_rows_count(const CERows *rows);
int ce_rows_measured(const CERows *rows, int line);
void ce_rows_set(CERows *rows, int line, int count);
int ce_rows_first(const CERows *rows, int line);
void ce_rows_at(const CERows *rows, int row, int *line, int *index);
/* Columnas donde empieza cada fila: «fit» dice hasta dónde cabe la que empieza en «from». Escribe como mucho
   «capacity» y devuelve cuántas hay. */
typedef int (*CEFit)(void *context, int from);
int ce_wrap_columns(CEBytes line, CEFit fit, void *context, int *columns, int capacity);

/* Plegado. Una fila visible junta trozos de varias líneas, separados por marcadores. */
typedef struct { int column, line, from, to; } CEViewPiece;
typedef struct { int column; CEPosition anchor; char label[8]; } CEViewMarker;
/* Escribe como mucho «capacity» de cada uno y devuelve cuántos trozos hay; hay un marcador menos. */
int ce_view_line(const CEEngine *engine, CEDocument id, int line, CEViewPiece *pieces, CEViewMarker *markers,
                 int capacity);
int ce_has_folds(const CEEngine *engine, CEDocument id);
int ce_view_start(const CEEngine *engine, CEDocument id, int line);
/* 0 sin plegado, 1 se puede plegar, 2 plegado. */
int ce_fold_state(const CEEngine *engine, CEDocument id, int line);
int ce_is_folded(const CEEngine *engine, CEDocument id, int line);
int ce_toggle_fold(CEEngine *engine, CEDocument id, int line);
int ce_fold_at_cursor(CEEngine *engine, CEDocument id);
int ce_unfold_at_cursor(CEEngine *engine, CEDocument id);
int ce_unfold(CEEngine *engine, CEDocument id, CEPosition anchor);
void ce_preview_reveal(CEEngine *engine, CEDocument id, CEPosition position);
void ce_end_fold_preview(CEEngine *engine, CEDocument id);
CEPosition ce_skip_fold(const CEEngine *engine, CEDocument id, CEPosition position, int forward);

/* Envolver la selección en HTML. CE_WRAP_UNAVAILABLE: no hay una sola selección en HTML. */
enum CEWrapStatus { CE_WRAP_OK, CE_WRAP_INVALID, CE_WRAP_UNAVAILABLE };
int ce_can_wrap(const CEEngine *engine, CEDocument id, int *can);
int ce_check_wrap(const CEEngine *engine, CEDocument id, CEBytes abbreviation, int *status);
int ce_wrap(CEEngine *engine, CEDocument id, CEBytes abbreviation, int *status);
/* Envolver escribiendo el nombre de la etiqueta; CE_NO_CHANGE si no hay nada abierto. */
int ce_begin_tag_wrap(CEEngine *engine, CEDocument id);
int ce_set_tag_wrap_name(CEEngine *engine, CEDocument id, CEBytes name);
int ce_commit_tag_wrap(CEEngine *engine, CEDocument id, int *status);
int ce_cancel_tag_wrap(CEEngine *engine, CEDocument id);
/* Para un «>» tecleado; puede añadir el cierre de la etiqueta. */
int ce_type_tag_end(CEEngine *engine, CEDocument id);
int ce_jump_to_matching_pair(CEEngine *engine, CEDocument id);
/* Lee «línea» o «línea:columna», con o sin «:» delante, para «Ir a línea», sin mover el cursor. «position» solo vale con CE_LINE_OK;
   es frontera de carácter, no de grafema. */
enum { CE_LINE_INCOMPLETE = 0, CE_LINE_OK = 1, CE_LINE_BAD_FORMAT = 2, CE_LINE_NO_SUCH_LINE = 3 };
int ce_line_target(const CEEngine *engine, CEDocument id, CEBytes query, int *status, CEPosition *position);
/* Texto prestado hasta la siguiente llamada a ce_clipboard_text o la destrucción del motor. */
int ce_clipboard_text(CEEngine *engine, CEDocument id, CEBytes *out);
/* Las líneas enteras de los cursores, o vacío si hay alguna selección; mismo préstamo que ce_clipboard_text.
   ce_erase_lines las corta y ce_paste_lines pega encima de la línea del cursor lo copiado así. */
int ce_line_clipboard_text(CEEngine *engine, CEDocument id, CEBytes *out);
int ce_erase_lines(CEEngine *engine, CEDocument id);
int ce_paste_lines(CEEngine *engine, CEDocument id, CEBytes text);
enum {
    CE_FIND_BACKWARD = 1u << 0, CE_FIND_ALL = 1u << 1, CE_FIND_CASE_SENSITIVE = 1u << 2,
    CE_FIND_WHOLE_WORDS = 1u << 3, CE_FIND_REGEX = 1u << 4, CE_FIND_IN_SELECTION = 1u << 5,
    CE_FIND_WORD_START = 1u << 6, CE_FIND_WORD_END = 1u << 7,
    /* Solo para ce_search_create: parar al llenar las filas, hasta ce_search_resume. */
    CE_SEARCH_PAUSE_AT_LIMIT = 1u << 8
};
typedef struct { CEPosition start; CEPosition end; } CERange;
/* La pareja que toca el cursor principal sin selección: «ranges» recibe la apertura y el cierre (en una etiqueta,
   solo su nombre) cuando «found» queda en 1. */
int ce_highlighted_pair(const CEEngine *engine, CEDocument id, int *found, CERange ranges[2]);
/* Con CE_FIND_IN_SELECTION usa la selección principal al entrar. Cero coincidencias conserva las selecciones. */
int ce_find(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, size_t *count);
/* El alcance explícito se conserva al navegar; NULL usa el alcance normal de ce_find. */
int ce_find_in_range(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags,
                     const CERange *scope, size_t *count);
/* Reemplaza por texto literal (sin grupos de captura). Con CE_FIND_ALL reemplaza todas las coincidencias del
   alcance en un solo paso del historial. Sin él, si la selección principal es exactamente una coincidencia la
   reemplaza y selecciona la siguiente; si no, solo selecciona la siguiente. *replaced cuenta los reemplazos.
   Devuelve CE_NO_CHANGE si no hubo ninguno. range puede ser NULL. */
int ce_replace(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, CEBytes replacement,
               const CERange *range, size_t *replaced);
/* Cuenta las coincidencias sin mover las selecciones. range puede ser NULL. */
int ce_count_matches(const CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags,
                     const CERange *range, size_t *count);
/* Las coincidencias de una línea, para marcar las que se ven. Escribe en «columns» hasta «capacity» pares
   inicio-fin, en bytes, y en *count cuántos hay. Un patrón de varias líneas no tiene ninguna. */
int ce_line_matches(const CEEngine *engine, CEDocument id, int line, CEBytes query, uint32_t flags,
                    int *columns, size_t capacity, size_t *count);
/* El mismo conteo en tres pasos, para no bloquear la interfaz: preparar y terminar en el hilo del motor,
   ejecutar en cualquiera. Preparar cancela el conteo anterior del mismo documento. Cada trabajo se destruye
   siempre, se termine o no, y nunca mientras otro hilo lo ejecuta o lo cancela. */
typedef struct CECountJob CECountJob;
int ce_prepare_count(CEEngine *engine, CEDocument id, CEBytes query, uint32_t flags, const CERange *range,
                     CECountJob **out);
int ce_perform_count_job(CECountJob *job);
/* Sirve desde cualquier hilo, también con el trabajo en marcha y más de una vez. */
void ce_cancel_count_job(CECountJob *job);
/* Los mismos códigos que ce_count_matches. CE_CANCELLED si se canceló o el resultado ya no corresponde
   al texto ni a la última petición; entonces «count» queda en 0. */
int ce_finish_count_job(const CEEngine *engine, const CECountJob *job, size_t *count);
/* El lugar de la selección que había al preparar el conteo entre las coincidencias, desde 1; 0 si no era una.
   Solo vale cuando ce_finish_count_job devolvió CE_OK. */
size_t ce_count_job_position(const CECountJob *job);
void ce_count_job_destroy(CECountJob *job);
enum {
    CE_SYNTAX_KEYWORD = 1, CE_SYNTAX_TYPE, CE_SYNTAX_CONSTANT, CE_SYNTAX_STRING, CE_SYNTAX_ESCAPE,
    CE_SYNTAX_NUMBER, CE_SYNTAX_COMMENT, CE_SYNTAX_PREPROCESSOR, CE_SYNTAX_FUNCTION
};
typedef struct { int start; int length; uint32_t style; } CESpan;
/* Intervalos en bytes UTF-8. Devuelve el total aunque la capacidad sea menor o cero. */
int ce_spans(CEEngine *engine, CEDocument id, int line, CESpan *out, size_t capacity, size_t *count);
int ce_revision(const CEEngine *engine, CEDocument id, uint64_t *out);
int ce_line_count(const CEEngine *engine, CEDocument id, int *out);
/* Rellena «count» vistas prestadas desde «first»; todas deben existir. */
int ce_lines(const CEEngine *engine, CEDocument id, int first, size_t count, CEBytes *out);
/* Unidades UTF-16 del texto lógico, con LF. Dentro de un par sustituto se toma el
   inicio del carácter y más allá del final, el final. */
int ce_position_from_utf16(const CEEngine *engine, CEDocument id, size_t offset, CEPosition *out);
int ce_utf16_from_position(const CEEngine *engine, CEDocument id, CEPosition position, size_t *out);
/* Ajusta, ordena y fusiona selecciones, conservando la identidad de la principal. */
int ce_set_selections(CEEngine *engine, CEDocument id, const CESelection *selections, size_t count,
                      size_t primary);
/* Siempre da «count» y «primary»; copia hasta «capacity», que puede ser 0. */
int ce_selections(const CEEngine *engine, CEDocument id, CESelection *out, size_t capacity,
                  size_t *count, size_t *primary);
/* Las rutas son los bytes del sistema de archivos, sin nulos. */
int ce_open(CEEngine *engine, CEBytes path, CEDocument *out);
int ce_save_as(CEEngine *engine, CEDocument id, CEBytes path);
/* Como ce_save_as, pisando lo que haya: solo tras confirmarlo el usuario. */
int ce_save_overwrite(CEEngine *engine, CEDocument id, CEBytes path);
int ce_save(CEEngine *engine, CEDocument id);
int ce_close(CEEngine *engine, CEDocument id, int discard);
int ce_modified(const CEEngine *engine, CEDocument id, int *out);
/* Prestada; vacía si el documento no tiene archivo. */
int ce_path(const CEEngine *engine, CEDocument id, CEBytes *out);
/* Cómo se guarda el documento y su lenguaje de resaltado, por la extensión de su ruta:
   "" (texto plano), "c", "cpp", "html", "css", "js", "json" o "php". «language» es una vista estática, válida siempre. */
/* «line_ending»: 0 LF (Unix), 1 CRLF (Windows) o 2 CR (Mac clásico). */
typedef struct { int bom; int line_ending; CEBytes language; CEBytes encoding; } CEDocumentInfo;
int ce_document_info(const CEEngine *engine, CEDocument id, CEDocumentInfo *out);
/* Eligen cómo se guarda y cómo se resalta. No son ediciones, pero dejan el documento modificado
   (salvo el lenguaje). CE_NO_CHANGE si ya valía eso; el lenguaje desconocido es texto plano. */
int ce_set_line_ending(CEEngine *engine, CEDocument id, int line_ending);
int ce_set_bom(CEEngine *engine, CEDocument id, int bom);
int ce_set_language(CEEngine *engine, CEDocument id, CEBytes language);
/* Las codificaciones que se saben leer y escribir: UTF-8, UTF-16 LE y BE, Windows-1252, ISO-8859-1,
   ISO-8859-15 y Mac Roman. Las vistas son estáticas. «id» es el valor para las funciones de abajo. */
typedef struct { CEBytes id; CEBytes label; CEBytes short_name; } CEEncodingInfo;
size_t ce_encoding_count(void);
int ce_encoding_at(size_t index, CEEncodingInfo *out);
/* La codificación con la que se guardará; también ajusta la marca de orden de bytes. CE_INVALID_ARGUMENT si
   no se conoce, CE_NO_CHANGE si ya valía. Deja el documento modificado. */
int ce_set_encoding(CEEngine *engine, CEDocument id, CEBytes encoding);
/* Vuelve a leer el archivo del documento con esa codificación (vacía: la deduce), sin cambios sin guardar
   y con ruta. Reinicia el texto, las selecciones y el historial; detalle del fallo en ce_error_message. */
int ce_reopen_with_encoding(CEEngine *engine, CEDocument id, CEBytes encoding);
/* Descarta los cambios sin guardar y vuelve a leer el archivo con su codificación actual. Reinicia el texto,
   las selecciones y el historial. Necesita ruta; detalle del fallo en ce_error_message. */
int ce_reload_from_disk(CEEngine *engine, CEDocument id);
/* Detalle del último fallo de abrir, guardar o cerrar; vale hasta la siguiente de ellas. */
int ce_error_message(const CEEngine *engine, CEBytes *out);

/* Causa propia del último fallo de archivo; CE_FILE_NO_ERROR si no hubo o si lo redactó el sistema.
   Las interfaces traducen por este código y usan ce_error_message para el resto. */
enum { CE_FILE_NO_ERROR = 0, CE_FILE_NOT_REGULAR = 1, CE_FILE_BINARY = 2, CE_FILE_INVALID_UTF8 = 3,
       CE_FILE_MIXED_LINE_ENDINGS = 4, CE_FILE_CONFLICT = 5, CE_FILE_ALREADY_OPEN = 6, CE_FILE_NO_PATH = 7,
       CE_FILE_UNDECODABLE = 8, CE_FILE_UNENCODABLE = 9, CE_FILE_UNSAVED = 10 };
int ce_file_error(const CEEngine *engine);
/* E/S en tres pasos: preparar y terminar en el hilo del motor; ejecutar en
   cualquiera. Cada trabajo se destruye siempre, se termine o no. */
typedef struct CEFileJob CEFileJob;
int ce_prepare_open(CEEngine *engine, CEBytes path, CEFileJob **out);
int ce_prepare_save(CEEngine *engine, CEDocument id, CEBytes path, int overwrite, CEFileJob **out);
int ce_perform_file_job(CEFileJob *job);
/* out recibe el documento; el fallo de la E/S se devuelve aquí. */
int ce_finish_file_job(CEEngine *engine, CEFileJob *job, CEDocument *out);
void ce_file_job_destroy(CEFileJob *job);
/* Pestañas: una ventana lógica por identificador, elegido por el cliente. */
int ce_tab_owner(const CEEngine *engine, CEDocument id, uint64_t *window);
int ce_tab_attach(CEEngine *engine, uint64_t window, CEDocument id);
int ce_tab_move(CEEngine *engine, CEDocument id, uint64_t window, size_t index);
/* Árbol de carpetas de una ventana. */
typedef struct CEWorkspace CEWorkspace;
typedef struct CEListing CEListing;

/* Búsqueda de contenido en las carpetas de un árbol. Se crea en el hilo del motor: toma copias de las raíces y
   de los documentos sin guardar. Después la usa un solo hilo cualquiera; solo ce_search_cancel vale desde otro. */
typedef struct CESearch CESearch;
/* Columnas en bytes de la línea real. */
typedef struct { int start; int end; } CEByteRange;
typedef struct {
    CEBytes path;
    CEBytes relative;
    int line;
    /* La línea o, si es muy larga, un tramo que empieza en snippet_start. */
    CEBytes snippet;
    int snippet_start;
    const CEByteRange *ranges;
    size_t range_count;
    const CESpan *spans;
    size_t span_count;
    /* Dónde termina la primera coincidencia; con un patrón de varias líneas, en otra línea. */
    int end_line;
    int end_column;
} CESearchRow;
typedef struct {
    size_t matches, files, lines, rows;
    size_t binary, unreadable, too_expensive;
    /* 1 si se paró con las filas llenas y queda por recorrer. */
    int paused;
} CESearchTotals;
/* path y error son prestadas: vencen al cambiar el árbol o al volver a pedir las filas.
   error está vacío salvo que fallara la última lectura de la carpeta. */
typedef struct {
    uint64_t id, root;
    CEBytes path;
    int depth, expanded, directory, empty;
    CEBytes error;
} CERow;
/* NULL si no hay memoria. */
CEWorkspace *ce_workspace_create(void);
void ce_workspace_destroy(CEWorkspace *workspace);
/* CE_NO_CHANGE si la carpeta ya era una raíz; root recibe la que había. */
int ce_add_root(CEWorkspace *workspace, CEBytes path, uint64_t *root);
int ce_remove_root(CEWorkspace *workspace, uint64_t root);
/* CE_NO_CHANGE, con generation 0, si no hace falta leer nada. */
int ce_expand(CEWorkspace *workspace, uint64_t node, uint64_t *generation);
int ce_collapse(CEWorkspace *workspace, uint64_t node);
int ce_refresh(CEWorkspace *workspace, uint64_t node);
/* Sirve en cualquier hilo. Un fallo de lectura viaja dentro del listado, para ce_accept. */
int ce_read_children(CEBytes path, CEListing **out);
/* Copia lo que necesita; CE_NO_CHANGE si el resultado llega tarde. */
int ce_accept(CEWorkspace *workspace, uint64_t node, uint64_t generation, const CEListing *listing);
/* El llamador destruye siempre el listado, también si se descartó. */
void ce_listing_destroy(CEListing *listing);
/* Da siempre el total en count y copia hasta capacity, que puede ser 0. */
int ce_rows(const CEWorkspace *workspace, CERow *out, size_t capacity, size_t *count);
/* Goto Anything: índice de nombres de archivo de las raíces de una ventana. */
typedef struct CEIndex CEIndex;
/* path y relative son prestadas: vencen al llamar otra vez a ce_index_top o a ce_index_destroy. */
typedef struct { CEBytes path; CEBytes relative; int score; } CEHit;
/* Cambia al agregar o quitar una raíz y al refrescar; sirve para saber si un índice quedó viejo. */
uint64_t ce_workspace_revision(const CEWorkspace *workspace);
/* Copia las raíces actuales; el índice no depende del espacio de trabajo después.
   Llamar desde el hilo que usa el espacio de trabajo. NULL si no hay memoria. */
CEIndex *ce_index_create(const CEWorkspace *workspace);
/* Recorre hasta «directories» carpetas; complete queda en 1 al terminar. No es seguro
   entre hilos: el cliente serializa advance, top y destroy en una misma cola. */
int ce_index_advance(CEIndex *index, size_t directories, int *complete);
/* Copia los mejores resultados, hasta capacity; count dice cuántos hay. */
int ce_index_top(CEIndex *index, CEBytes query, CEHit *out, size_t capacity, size_t *count);
void ce_index_destroy(CEIndex *index);
const char *ce_version(void);

/* NULL si el patrón está vacío o no vale, o si la carpeta no existe. flags: los CE_FIND_* de opciones.
   Con «directory» se busca solo en ella en vez de en las raíces; «mask» filtra por nombre. Ambos pueden ir vacíos. */
CESearch *ce_search_create(const CEWorkspace *workspace, const CEEngine *engine, CEBytes pattern, uint32_t flags,
                           CEBytes directory, CEBytes mask);
/* Procesa hasta «budget» carpetas o archivos. CE_CANCELLED si se canceló. */
int ce_search_advance(CESearch *search, size_t budget, int *complete);
void ce_search_cancel(CESearch *search);
/* Sigue una búsqueda parada, desde donde estaba. Desde el mismo hilo que ce_search_advance. */
void ce_search_resume(CESearch *search);
/* Prepara las filas halladas desde la llamada anterior; valen hasta la siguiente. */
int ce_search_take(CESearch *search, size_t *count);
int ce_search_row(const CESearch *search, size_t index, CESearchRow *out);
/* Los archivos con coincidencias del último ce_search_take, también los que ya no tienen sitio para filas. La ruta
   vale hasta el siguiente ce_search_take. */
size_t ce_search_file_count(const CESearch *search);
int ce_search_file(const CESearch *search, size_t index, CEBytes *path);
int ce_search_totals(const CESearch *search, CESearchTotals *out);
void ce_search_destroy(CESearch *search);

/* Las extensiones de los archivos donde se buscaría. «create» captura las raíces en el hilo del espacio de
 * trabajo; «run» recorre el disco en cualquiera y devuelve las máscaras separadas por '\n', válidas hasta
 * «destroy». */
typedef struct CEExtensions CEExtensions;
CEExtensions *ce_extensions_create(const CEWorkspace *workspace, CEBytes directory);
CEBytes ce_extensions_run(CEExtensions *job);
void ce_extensions_destroy(CEExtensions *job);

#ifdef __cplusplus
}
#endif
