#pragma once

/* Servidores guardados y prueba de conexión, para interfaces que no usan C++. */

#ifdef __cplusplus
extern "C" {
#endif

enum { CE_SFTP = 0, CE_FTPS = 1, CE_FTP = 2 };
/* Lo que impide guardar un perfil. */
enum { CE_PROFILE_OK = 0, CE_PROFILE_NAME = 1, CE_PROFILE_HOST = 2, CE_PROFILE_USER = 3, CE_PROFILE_PORT = 4,
       CE_PROFILE_TEXT = 5 };
enum { CE_SAVE_OK = 0, CE_SAVE_FAILED = 1, CE_SAVE_PASSWORD_FAILED = 2 /* El perfil sí se guardó. */ };
enum { CE_REMOTE_OK = 0, CE_REMOTE_NOT_FOUND, CE_REMOTE_DENIED, CE_REMOTE_EXISTS, CE_REMOTE_LOGIN,
       CE_REMOTE_CERTIFICATE, CE_REMOTE_ENCRYPTION, CE_REMOTE_UNKNOWN_HOST, CE_REMOTE_CHANGED_HOST,
       CE_REMOTE_NETWORK, CE_REMOTE_CANCELLED, CE_REMOTE_INVALID_NAME, CE_REMOTE_UNSUPPORTED, CE_REMOTE_FAILED };

/* Las cadenas son UTF-8 y ninguna puede ser NULL. */
typedef struct {
    const char *id;
    const char *name;
    int protocol;
    const char *host;
    int port; /* 0: el del protocolo. */
    const char *user;
    const char *path;
    const char *fingerprint;
    int passive;
    int remember;
} CEServerProfile;

typedef struct CEServers CEServers;
typedef struct CEServerTest CEServerTest;

/* Las contraseñas recordadas van cifradas a passwords_file. NULL si falta memoria. Se usa desde un solo hilo.
   No se usa el Llavero de macOS: sin firma de Apple pide permiso tras cada compilación. */
CEServers *ce_servers_open(const char *profiles_file, const char *passwords_file);
void ce_servers_free(CEServers *servers);
/* 0 si el archivo de perfiles existe y no se pudo leer. */
int ce_servers_readable(const CEServers *servers);
int ce_servers_count(const CEServers *servers);
/* out es prestado: vence al guardar o eliminar. Devuelve 0 si no hay tal índice. */
int ce_servers_get(const CEServers *servers, int index, CEServerProfile *out);
int ce_server_problem(const CEServerProfile *profile);
/* Con id vacío crea uno. id_out recibe el identificador. Una contraseña vacía olvida
   la que hubiera; NULL la deja como está, salvo que el perfil ya no la recuerde. */
int ce_servers_save(CEServers *servers, const CEServerProfile *profile, const char *password, char *id_out,
                    int id_size);
int ce_servers_remove(CEServers *servers, const char *id);
/* La recordada o la de esta sesión; NULL si no hay. Vence en la siguiente llamada. */
const char *ce_servers_password(CEServers *servers, const char *id);
int ce_server_default_port(int protocol);

/* Copia el perfil y la contraseña. */
CEServerTest *ce_server_test_new(const CEServerProfile *profile, const char *password);
/* Bloquea: se llama desde otro hilo. Devuelve CE_REMOTE_OK o el fallo. */
int ce_server_test_run(CEServerTest *test);
/* Desde cualquier hilo mientras run sigue. */
void ce_server_test_cancel(CEServerTest *test);
/* Tras run. connected: 1 si el fallo es de la carpeta y no del acceso. */
int ce_server_test_connected(const CEServerTest *test);
const char *ce_server_test_fingerprint(const CEServerTest *test);
const char *ce_server_test_detail(const CEServerTest *test);
void ce_server_test_free(CEServerTest *test);

/* El árbol de una conexión. Todo se llama desde un hilo salvo ce_remote_load_run. */
typedef struct CERemoteTree CERemoteTree;
typedef struct CERemoteLoad CERemoteLoad;
enum { CE_ROW_FILE = 0, CE_ROW_DIRECTORY = 1, CE_ROW_LOADING = 2, CE_ROW_EMPTY = 3 };
typedef struct {
    int kind;
    const char *path;
    const char *name;
    int depth;
    int expanded;
} CERemoteRow;

/* Tras una prueba con éxito, con su conexión; NULL si no la hay. */
CERemoteTree *ce_remote_tree_new(const CEServerTest *test);
void ce_remote_tree_free(CERemoteTree *tree);
/* Otro árbol de la misma conexión con raíz en folder. Si no está leída, se pide con ce_remote_load_new. */
CERemoteTree *ce_remote_tree_branch(const CERemoteTree *tree, const char *folder);
int ce_remote_tree_listed(const CERemoteTree *tree, const char *path);
const char *ce_remote_tree_root(const CERemoteTree *tree);
/* Vuelve a calcular las filas: lo que presta get vale hasta la siguiente llamada a count. */
int ce_remote_tree_count(CERemoteTree *tree);
int ce_remote_tree_get(const CERemoteTree *tree, int index, CERemoteRow *out);
int ce_remote_tree_expanded(const CERemoteTree *tree, const char *path);
int ce_remote_tree_refreshing(const CERemoteTree *tree);
/* Despliega o pliega; 1 si hay que leer la carpeta. */
int ce_remote_tree_toggle(CERemoteTree *tree, const char *path);
/* Con la raíz, actualiza todo. */
CERemoteLoad *ce_remote_load_new(CERemoteTree *tree, const char *folder);
/* Bloquea y no toca el árbol. Devuelve CE_REMOTE_OK o el fallo. */
int ce_remote_load_run(CERemoteLoad *load);
void ce_remote_load_apply(CERemoteLoad *load, CERemoteTree *tree);
const char *ce_remote_load_detail(const CERemoteLoad *load);
void ce_remote_load_free(CERemoteLoad *load);

/* Cambios en el servidor, sin sobrescribir nada. new, en el hilo de la interfaz; run bloquea y va en otro.
   target solo cuenta al renombrar y duplicar. */
typedef struct CERemoteOperation CERemoteOperation;
enum { CE_OPERATION_NEW_FILE, CE_OPERATION_NEW_FOLDER, CE_OPERATION_RENAME, CE_OPERATION_DUPLICATE,
       CE_OPERATION_DELETE };
CERemoteOperation *ce_remote_operation_new(CERemoteTree *tree, int kind, const char *path, const char *target);
int ce_remote_operation_run(CERemoteOperation *operation);
const char *ce_remote_operation_detail(const CERemoteOperation *operation);
void ce_remote_operation_free(CERemoteOperation *operation);
/* Si es un solo segmento de ruta válido. */
int ce_remote_valid_name(const char *name);
/* Los bytes del nombre sin la extensión. */
int ce_remote_stem_length(const char *name);

/* Un archivo remoto abierto. fetch y publish bloquean; lo demás, en el hilo de la interfaz. */
typedef struct CERemoteFile CERemoteFile;
enum { CE_FILE_UNCHANGED, CE_FILE_CHANGED, CE_FILE_UNVERIFIABLE, CE_FILE_MISSING, CE_FILE_LINK };
CERemoteFile *ce_remote_file_new(CERemoteTree *tree, const char *path, const char *local);
void ce_remote_file_free(CERemoteFile *file);
void ce_remote_file_attach(CERemoteFile *file, CERemoteTree *tree);
/* Devuelven CE_REMOTE_OK o el fallo. */
int ce_remote_file_fetch(CERemoteFile *file);
int ce_remote_file_snapshot(CERemoteFile *file);
/* Con CE_REMOTE_OK y state distinto de CE_FILE_UNCHANGED no se subió nada. */
int ce_remote_file_publish(CERemoteFile *file, int overwrite, int *state);
const char *ce_remote_file_detail(const CERemoteFile *file);

/* Un lote de archivos en una dirección, con su propia conexión. check y copy bloquean y no se solapan; cancel
   y progress valen desde cualquier hilo. */
typedef struct CERemoteTransfer CERemoteTransfer;
typedef struct {
    int exists;
    int folder;
    unsigned long long size;
    int dated; /* 0: no hay fecha y modified no vale. */
    long long modified;
} CEFileInfo;
CERemoteTransfer *ce_remote_transfer_new(CERemoteTree *tree, int upload);
void ce_remote_transfer_free(CERemoteTransfer *transfer);
/* Antes de scan. */
void ce_remote_transfer_add(CERemoteTransfer *transfer, const char *local, const char *remote);
int ce_remote_transfer_count(const CERemoteTransfer *transfer);
int ce_remote_transfer_index(const CERemoteTransfer *transfer);
void ce_remote_transfer_next(CERemoteTransfer *transfer, int failed);
int ce_remote_transfer_has_more(const CERemoteTransfer *transfer);
/* Para el indicador: cuentan los archivos. */
int ce_remote_transfer_shown_count(const CERemoteTransfer *transfer);
int ce_remote_transfer_shown_index(const CERemoteTransfer *transfer);
/* Recorre las carpetas, antes del primer check; bloquea. apply, después y en el hilo de la interfaz. */
int ce_remote_transfer_scan(CERemoteTransfer *transfer);
void ce_remote_transfer_apply(CERemoteTransfer *transfer);
int ce_remote_transfer_has_folders(const CERemoteTransfer *transfer);
/* Enlaces y nombres no válidos que no se copian, y lo que quedó sin copiar. Las rutas de missing valen hasta
   la siguiente llamada a missing_count. */
int ce_remote_transfer_skipped_count(const CERemoteTransfer *transfer);
const char *ce_remote_transfer_skipped(const CERemoteTransfer *transfer, int index);
int ce_remote_transfer_missing_count(CERemoteTransfer *transfer);
const char *ce_remote_transfer_missing(const CERemoteTransfer *transfer, int index);
/* Del elemento actual; NULL al terminar. */
const char *ce_remote_transfer_local(const CERemoteTransfer *transfer);
const char *ce_remote_transfer_remote(const CERemoteTransfer *transfer);
/* Devuelven CE_REMOTE_OK o el fallo. */
int ce_remote_transfer_check(CERemoteTransfer *transfer, CEFileInfo *source, CEFileInfo *destination);
int ce_remote_transfer_copy(CERemoteTransfer *transfer);
const char *ce_remote_transfer_detail(const CERemoteTransfer *transfer);
void ce_remote_transfer_cancel(CERemoteTransfer *transfer);
void ce_remote_transfer_progress(const CERemoteTransfer *transfer, unsigned long long *done,
                                 unsigned long long *total);
/* 1: es más nuevo el origen; -1: el destino; 0: no se puede saber. */
int ce_file_newer_side(const CEFileInfo *source, const CEFileInfo *destination);

#ifdef __cplusplus
}
#endif
