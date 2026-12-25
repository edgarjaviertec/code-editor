#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Transferencias SFTP, FTPS explícito y FTP. No depende del motor de texto ni de ninguna interfaz.
/// Todas las operaciones bloquean: se llaman desde un hilo propio, como el de `Worker`.
namespace editor::remote {

enum class Protocol { Sftp, Ftps, Ftp };

/// FTP simple envía la contraseña y los archivos sin cifrar: quien lo ofrezca debe avisarlo.
constexpr bool isEncrypted(Protocol protocol) { return protocol != Protocol::Ftp; }
constexpr int defaultPort(Protocol protocol) { return protocol == Protocol::Sftp ? 22 : 21; }

struct Server {
    Protocol protocol = Protocol::Sftp;
    std::string host;
    /// 0: el del protocolo.
    int port = 0;
    std::string user;
    std::string password;
    /// FTP y FTPS: el cliente abre las conexiones de datos.
    bool passive = true;
    /// SFTP: huella de la clave ya aceptada. Vacía la primera vez.
    std::string fingerprint;
    /// FTPS: certificados en los que confiar además de los del sistema.
    std::string certificateFile;
    /// Espera máxima sin respuesta.
    int timeoutSeconds = 30;
};

enum class Error {
    None,
    NotFound,
    Denied,
    Exists,
    /// Usuario o contraseña incorrectos.
    Login,
    Certificate,
    /// El servidor no quiso cifrar la conexión.
    Encryption,
    /// Primera conexión SFTP: `Session::fingerprint` dice qué huella hay que aceptar.
    UnknownHost,
    /// La clave del servidor SFTP no es la aceptada.
    ChangedHost,
    Network,
    Cancelled,
    InvalidName,
    /// El servidor no tiene la operación.
    Unsupported,
    Failed,
};

struct Status {
    Error error = Error::None;
    /// Texto de la biblioteca o del servidor; nunca incluye la contraseña.
    std::string detail;
    explicit operator bool() const { return error == Error::None; }
};

struct Entry {
    enum class Type { File, Directory, Link, Other };
    std::string name;
    Type type = Type::File;
    std::uint64_t size = 0;
    /// Segundos desde 1970 (UTC); no todos los servidores la dan.
    std::optional<std::int64_t> modified;
    /// Permisos POSIX.
    std::optional<std::uint32_t> mode;
};

using CancelFlag = std::atomic<bool>;
/// `total` es 0 si no se conoce.
using Progress = std::function<void(std::uint64_t done, std::uint64_t total)>;
/// Recibe un bloque descargado; devolver false detiene la transferencia.
using Sink = std::function<bool(const char *data, std::size_t size)>;
/// Llena el bloque a subir: bytes puestos, 0 al terminar o negativo si falla la lectura local.
using Source = std::function<std::ptrdiff_t(char *data, std::size_t size)>;

/// Un nombre nuevo es un solo segmento de ruta, sin separadores ni saltos de línea.
bool validName(std::string_view name);
/// Ruta absoluta sin saltos de línea ni bytes nulos, que romperían las órdenes del protocolo.
bool validPath(std::string_view path);
std::string joinPath(std::string_view directory, std::string_view name);
std::string parentPath(std::string_view path);
std::string fileName(std::string_view path);

/// Una conexión con un servidor. Las rutas son absolutas. No es segura entre hilos.
/// Tras un error de red o una cancelación, la siguiente operación vuelve a conectar.
class Session {
public:
    virtual ~Session() = default;

    virtual Status connect(const CancelFlag &cancel) = 0;
    virtual void disconnect() = 0;
    /// Directorio de inicio; vacío hasta conectar.
    virtual std::string home() const = 0;
    /// Huella de la clave del servidor SFTP, desde que respondió; vacía en FTP.
    virtual std::string fingerprint() const { return {}; }
    /// Otra sesión con el mismo servidor, sin conectar. Se puede pedir desde cualquier hilo.
    virtual std::unique_ptr<Session> another() const = 0;

    virtual Status list(const std::string &directory, std::vector<Entry> &entries, const CancelFlag &cancel) = 0;
    virtual Status stat(const std::string &path, Entry &entry, const CancelFlag &cancel) = 0;
    virtual Status read(const std::string &path, const Sink &sink, const CancelFlag &cancel,
                        const Progress &progress = {}) = 0;
    /// Escribe directamente sobre `path`: si se corta, queda incompleto. Para no perder el original
    /// hay que subir a un nombre temporal y llamar a `rename`.
    virtual Status write(const std::string &path, const Source &source, std::uint64_t size,
                         const CancelFlag &cancel, const Progress &progress = {}) = 0;
    /// Con `replace`, el destino existente se sustituye. En FTP, sin `replace` se comprueba antes:
    /// el protocolo no permite impedirlo de forma atómica.
    virtual Status rename(const std::string &from, const std::string &to, bool replace,
                          const CancelFlag &cancel) = 0;
    /// Permisos POSIX. No todos los servidores FTP lo admiten.
    virtual Status setMode(const std::string &path, std::uint32_t mode, const CancelFlag &cancel) = 0;
    virtual Status makeDirectory(const std::string &path, const CancelFlag &cancel) = 0;
    virtual Status removeFile(const std::string &path, const CancelFlag &cancel) = 0;
    virtual Status removeDirectory(const std::string &path, const CancelFlag &cancel) = 0;
};

/// No abre ninguna conexión hasta la primera operación.
std::unique_ptr<Session> makeSession(Server server);

/// Una sesión con su hilo: los trabajos se ejecutan de uno en uno, en orden.
class Worker {
public:
    /// Ejecuta la función en el hilo de la interfaz.
    using Dispatch = std::function<void(std::function<void()>)>;
    /// Corre en el hilo de la sesión y devuelve lo que debe ejecutarse en el de la interfaz.
    using Job = std::function<std::function<void()>(Session &, const CancelFlag &)>;

    Worker(std::unique_ptr<Session> session, Dispatch dispatch);
    /// No espera al hilo: cancela lo pendiente, y ningún resultado posterior llega a la interfaz.
    ~Worker();
    Worker(const Worker &) = delete;
    Worker &operator=(const Worker &) = delete;

    void post(Job job);
    /// Cancela el trabajo en curso y los que esperan. Sus resultados llegan como `Error::Cancelled`.
    void cancel();

private:
    struct State;
    std::shared_ptr<State> m_state;
};

}
