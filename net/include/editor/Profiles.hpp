#pragma once

#include "editor/Remote.hpp"

#include <filesystem>
#include <map>

/// Servidores guardados y sus contraseñas. Se usa desde un solo hilo.
namespace editor::remote {

struct Profile {
    /// Estable: se asigna al crear y une el perfil con su contraseña.
    std::string id;
    std::string name;
    Protocol protocol = Protocol::Sftp;
    std::string host;
    /// 0: el del protocolo.
    int port = 0;
    std::string user;
    /// Carpeta en la que empezar; vacía, la de inicio de la cuenta.
    std::string path;
    /// SFTP: huella de la clave que el usuario aceptó.
    std::string fingerprint;
    bool passive = true;
    bool rememberPassword = false;
};

enum class ProfileProblem { None, Name, Host, User, Port, Text };
/// Lo que impide guardar un perfil. `Text` es un salto de línea o un byte nulo en algún campo.
ProfileProblem problemWith(const Profile &profile);
Server serverFor(const Profile &profile, std::string password);

/// Los perfiles, en un archivo de texto sin contraseñas.
class ProfileStore {
public:
    explicit ProfileStore(std::filesystem::path file);

    /// Un archivo que no existe es una lista vacía. False si existe y no se pudo leer.
    bool load();
    const std::vector<Profile> &profiles() const { return m_profiles; }
    const Profile *find(std::string_view id) const;
    /// Añade o sustituye el de ese identificador, o uno nuevo si viene vacío, y lo escribe.
    /// Devuelve el identificador; vacío si no se pudo guardar.
    std::string save(Profile profile);
    bool remove(std::string_view id);

private:
    bool write(const std::vector<Profile> &profiles) const;

    std::filesystem::path m_file;
    std::vector<Profile> m_profiles;
    /// Con un archivo ilegible no se escribe: se perderían los perfiles que tiene.
    bool m_readable = true;
};

/// Donde quedan las contraseñas que se piden recordar.
class SecretStore {
public:
    virtual ~SecretStore() = default;
    virtual std::optional<std::string> get(const std::string &id) = 0;
    virtual bool set(const std::string &id, const std::string &secret) = 0;
    /// True si ya no queda, también cuando no había.
    virtual bool erase(const std::string &id) = 0;
};

/// Archivo cifrado (AES-256-GCM) con una clave derivada del identificador del equipo. Protege copias y
/// respaldos del archivo, no frente a un programa que corra como el mismo usuario.
class FileSecretStore : public SecretStore {
public:
    /// Con `machineId` vacío no guarda ni lee nada.
    FileSecretStore(std::filesystem::path file, std::string machineId);

    std::optional<std::string> get(const std::string &id) override;
    bool set(const std::string &id, const std::string &secret) override;
    bool erase(const std::string &id) override;

private:
    std::optional<std::map<std::string, std::string>> entries() const;
    bool write(const std::map<std::string, std::string> &entries) const;

    std::filesystem::path m_file;
    std::string m_machineId;
};

/// En Mac, el UUID del equipo. En Linux, `/etc/machine-id` o, donde no existe (Devuan), el de D-Bus.
/// Vacío si no hay ninguno.
std::string machineId();

/// Contraseñas en uso: las recordadas van además al almacén; las otras solo viven en memoria.
class Passwords {
public:
    explicit Passwords(SecretStore &store)
        : m_store(store)
    {
    }

    std::optional<std::string> get(const Profile &profile);
    /// False si había que recordarla y el almacén no pudo; en memoria queda de todos modos.
    bool set(const Profile &profile, const std::string &password);
    bool forget(const std::string &id);

private:
    SecretStore &m_store;
    std::map<std::string, std::string> m_memory;
};

/// Conecta y lista la carpeta del perfil. `connected` separa un fallo de acceso de uno de la carpeta.
struct TestResult {
    Status status;
    bool connected = false;
    std::string fingerprint;
    /// La conexión abierta, si todo fue bien: se mantiene mientras se conserve.
    std::shared_ptr<Session> session;
    /// Con `session`: la carpeta leída y su contenido, con los que empieza el árbol.
    std::string folder;
    std::vector<Entry> entries;
};
TestResult testConnection(const Profile &profile, const std::string &password, const CancelFlag &cancel);

}
