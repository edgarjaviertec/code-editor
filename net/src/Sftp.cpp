#include "Backends.hpp"

#include <libssh2.h>
#include <libssh2_sftp.h>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>

namespace editor::remote {
namespace {

using Clock = std::chrono::steady_clock;

/// Cada cuánto se mira si se canceló mientras no llega nada.
constexpr int kSliceMs = 100;
constexpr std::size_t kReadBlock = 64 * 1024;
// libssh2 reparte cada bloque en varias peticiones sin esperar respuesta: con 64 KiB, subir 8 MiB
// tardaba un tercio más que con el cliente `sftp`.
constexpr std::size_t kWriteBlock = 256 * 1024;
/// Resultado propio de `call`; libssh2 usa códigos negativos mucho menores.
constexpr long kCancelled = -1000;

std::string base64(const unsigned char *data, std::size_t size)
{
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::uint32_t bits = 0;
    int pending = 0;
    for (std::size_t i = 0; i < size; ++i) {
        bits = (bits << 8) | data[i];
        pending += 8;
        while (pending >= 6) {
            pending -= 6;
            out += alphabet[(bits >> pending) & 0x3f];
        }
    }
    if (pending > 0)
        out += alphabet[(bits << (6 - pending)) & 0x3f];
    return out;
}

Entry entryFrom(std::string name, const LIBSSH2_SFTP_ATTRIBUTES &attributes)
{
    Entry entry;
    entry.name = std::move(name);
    entry.type = Entry::Type::Other;
    if (attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) {
        entry.mode = static_cast<std::uint32_t>(attributes.permissions & 07777);
        if (LIBSSH2_SFTP_S_ISREG(attributes.permissions))
            entry.type = Entry::Type::File;
        else if (LIBSSH2_SFTP_S_ISDIR(attributes.permissions))
            entry.type = Entry::Type::Directory;
        else if (LIBSSH2_SFTP_S_ISLNK(attributes.permissions))
            entry.type = Entry::Type::Link;
    }
    if (attributes.flags & LIBSSH2_SFTP_ATTR_SIZE)
        entry.size = attributes.filesize;
    if (attributes.flags & LIBSSH2_SFTP_ATTR_ACMODTIME)
        entry.modified = static_cast<std::int64_t>(attributes.mtime);
    return entry;
}

/// Para servidores que solo admiten la contraseña por «keyboard-interactive».
void answerPrompts(const char *, int, const char *, int, int count, const LIBSSH2_USERAUTH_KBDINT_PROMPT *,
                   LIBSSH2_USERAUTH_KBDINT_RESPONSE *responses, void **abstract)
{
    const std::string &password = *static_cast<const std::string *>(*abstract);
    // Más de una pregunta suele ser un segundo factor, que no se sabe responder.
    for (int i = 0; i < count && i < 1; ++i) {
        responses[i].text = strdup(password.c_str());
        responses[i].length = static_cast<unsigned int>(password.size());
    }
}

class SftpSession : public Session {
public:
    explicit SftpSession(Server server)
        : m_server(std::move(server))
    {
    }

    ~SftpSession() override { disconnect(); }

    Status connect(const CancelFlag &cancel) override
    {
        if (cancel)
            return {Error::Cancelled};
        if (m_sftp)
            return {};
        Status status = open(cancel);
        if (!status)
            disconnect();
        return status;
    }

    void disconnect() override
    {
        if (m_socket >= 0)
            ::shutdown(m_socket, SHUT_RDWR);
        // Con el socket cerrado, liberar en modo bloqueante falla enseguida en vez de esperar.
        if (m_session) {
            libssh2_session_set_blocking(m_session, 1);
            libssh2_session_set_timeout(m_session, 1000);
        }
        if (m_sftp)
            libssh2_sftp_shutdown(m_sftp);
        if (m_session)
            libssh2_session_free(m_session);
        if (m_socket >= 0)
            ::close(m_socket);
        m_sftp = nullptr;
        m_session = nullptr;
        m_socket = -1;
        m_home.clear();
    }

    std::string home() const override { return m_home; }
    std::unique_ptr<Session> another() const override { return makeSession(m_server); }
    std::string fingerprint() const override { return m_fingerprint; }

    Status list(const std::string &directory, std::vector<Entry> &entries, const CancelFlag &cancel) override
    {
        entries.clear();
        if (!validPath(directory))
            return {Error::InvalidName};
        if (Status status = connect(cancel); !status)
            return status;
        LIBSSH2_SFTP_HANDLE *handle = nullptr;
        if (Status status = openHandle(directory, 0, 0, LIBSSH2_SFTP_OPENDIR, handle, cancel); !status)
            return status;
        Status status;
        for (;;) {
            char name[1024];
            LIBSSH2_SFTP_ATTRIBUTES attributes{};
            const long length = call([&] {
                return libssh2_sftp_readdir_ex(handle, name, sizeof name, nullptr, 0, &attributes);
            }, cancel);
            if (length == 0)
                break;
            if (length < 0) {
                status = failure(length);
                break;
            }
            std::string entry(name, static_cast<std::size_t>(length));
            if (validName(entry))
                entries.push_back(entryFrom(std::move(entry), attributes));
        }
        return closing(handle, status, cancel);
    }

    Status stat(const std::string &path, Entry &entry, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        if (Status status = connect(cancel); !status)
            return status;
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        const long result = call([&] {
            return libssh2_sftp_stat_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()),
                                        LIBSSH2_SFTP_LSTAT, &attributes);
        }, cancel);
        if (result != 0)
            return failure(result);
        entry = entryFrom(path == "/" ? "/" : fileName(path), attributes);
        return {};
    }

    Status read(const std::string &path, const Sink &sink, const CancelFlag &cancel,
                const Progress &progress) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        if (Status status = connect(cancel); !status)
            return status;
        LIBSSH2_SFTP_HANDLE *handle = nullptr;
        if (Status status = openHandle(path, LIBSSH2_FXF_READ, 0, LIBSSH2_SFTP_OPENFILE, handle, cancel); !status)
            return status;
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        const long known = call([&] { return libssh2_sftp_fstat_ex(handle, &attributes, 0); }, cancel);
        const std::uint64_t total = known == 0 && (attributes.flags & LIBSSH2_SFTP_ATTR_SIZE)
            ? attributes.filesize : 0;
        std::vector<char> block(kReadBlock);
        std::uint64_t done = 0;
        Status status;
        for (;;) {
            const long size = call([&] { return libssh2_sftp_read(handle, block.data(), block.size()); }, cancel);
            if (size == 0)
                break;
            if (size < 0) {
                status = failure(size);
                break;
            }
            if (!sink(block.data(), static_cast<std::size_t>(size))) {
                status = {Error::Failed, "local"};
                break;
            }
            done += static_cast<std::uint64_t>(size);
            if (progress)
                progress(done, total);
        }
        return closing(handle, status, cancel);
    }

    Status write(const std::string &path, const Source &source, std::uint64_t size, const CancelFlag &cancel,
                 const Progress &progress) override
    {
        if (!validPath(path) || !validName(fileName(path)))
            return {Error::InvalidName};
        if (Status status = connect(cancel); !status)
            return status;
        LIBSSH2_SFTP_HANDLE *handle = nullptr;
        constexpr long mode = LIBSSH2_SFTP_S_IRUSR | LIBSSH2_SFTP_S_IWUSR | LIBSSH2_SFTP_S_IRGRP
            | LIBSSH2_SFTP_S_IROTH;
        if (Status status = openHandle(path, LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC, mode,
                                       LIBSSH2_SFTP_OPENFILE, handle, cancel);
            !status)
            return status;
        std::vector<char> block(kWriteBlock);
        std::uint64_t done = 0;
        Status status;
        while (status) {
            const std::ptrdiff_t read = source(block.data(), block.size());
            if (read == 0)
                break;
            if (read < 0) {
                status = {Error::Failed, "local"};
                break;
            }
            std::size_t at = 0;
            while (at < static_cast<std::size_t>(read)) {
                const long written = call([&] {
                    return libssh2_sftp_write(handle, block.data() + at, static_cast<std::size_t>(read) - at);
                }, cancel);
                if (written < 0) {
                    status = failure(written);
                    break;
                }
                at += static_cast<std::size_t>(written);
                done += static_cast<std::uint64_t>(written);
                if (progress)
                    progress(done, size);
            }
        }
        return closing(handle, status, cancel);
    }

    Status rename(const std::string &from, const std::string &to, bool replace, const CancelFlag &cancel) override
    {
        if (!validPath(from) || !validPath(to) || !validName(fileName(to)))
            return {Error::InvalidName};
        if (!replace) {
            // El renombrado clásico ya se niega a sobrescribir, pero solo responde «fallo».
            Entry existing;
            const Status status = stat(to, existing, cancel);
            if (status)
                return {Error::Exists};
            if (status.error != Error::NotFound)
                return status;
        } else if (Status status = connect(cancel); !status) {
            return status;
        }
        const long result = call([&] {
            if (replace)
                return libssh2_sftp_posix_rename_ex(m_sftp, from.data(), from.size(), to.data(), to.size());
            return libssh2_sftp_rename_ex(m_sftp, from.data(), static_cast<unsigned int>(from.size()), to.data(),
                                          static_cast<unsigned int>(to.size()), 0);
        }, cancel);
        // Sin la extensión `posix-rename@openssh.com`, libssh2 devuelve este código en positivo.
        if (result == LIBSSH2_FX_OP_UNSUPPORTED)
            return {Error::Unsupported, "posix-rename"};
        return result == 0 ? Status{} : failure(result);
    }

    Status setMode(const std::string &path, std::uint32_t mode, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        attributes.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
        attributes.permissions = mode & 07777;
        return simple(cancel, [&] {
            return libssh2_sftp_stat_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()),
                                        LIBSSH2_SFTP_SETSTAT, &attributes);
        });
    }

    Status makeDirectory(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path) || !validName(fileName(path)))
            return {Error::InvalidName};
        return simple(cancel, [&] {
            return libssh2_sftp_mkdir_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()), 0755);
        });
    }

    Status removeFile(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        return simple(cancel, [&] {
            return libssh2_sftp_unlink_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()));
        });
    }

    Status removeDirectory(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        return simple(cancel, [&] {
            return libssh2_sftp_rmdir_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()));
        });
    }

private:
    /// Espera a que el socket pueda seguir. False si se canceló o el servidor calla demasiado.
    bool wait(short events, Clock::time_point deadline, const CancelFlag &cancel) const
    {
        while (!cancel && Clock::now() < deadline) {
            pollfd descriptor{m_socket, events, 0};
            const int ready = ::poll(&descriptor, 1, kSliceMs);
            if (ready > 0 || (ready < 0 && errno != EINTR))
                return true;
        }
        return false;
    }

    short blockedOn() const
    {
        const int directions = libssh2_session_block_directions(m_session);
        short events = 0;
        if (directions & LIBSSH2_SESSION_BLOCK_INBOUND)
            events |= POLLIN;
        if (directions & LIBSSH2_SESSION_BLOCK_OUTBOUND)
            events |= POLLOUT;
        return events ? events : POLLIN;
    }

    Clock::time_point deadline() const { return Clock::now() + std::chrono::seconds(m_server.timeoutSeconds); }

    /// Repite una llamada no bloqueante de libssh2 hasta que termine.
    template<typename Call>
    long call(Call &&attempt, const CancelFlag &cancel)
    {
        const auto limit = deadline();
        for (;;) {
            if (cancel)
                return kCancelled;
            const long result = static_cast<long>(attempt());
            if (result != LIBSSH2_ERROR_EAGAIN)
                return result;
            if (!wait(blockedOn(), limit, cancel))
                return cancel ? kCancelled : static_cast<long>(LIBSSH2_ERROR_TIMEOUT);
        }
    }

    /// Lo mismo para las que devuelven un puntero.
    template<typename Pointer, typename Call>
    long obtain(Pointer *&out, Call &&attempt, const CancelFlag &cancel)
    {
        return call([&]() -> long {
            out = attempt();
            return out ? 0 : libssh2_session_last_errno(m_session);
        }, cancel);
    }

    /// Traduce el fallo y, si la conexión ya no sirve, la cierra.
    Status failure(long code)
    {
        if (code == kCancelled) {
            disconnect();
            return {Error::Cancelled};
        }
        char *message = nullptr;
        if (m_session)
            libssh2_session_last_error(m_session, &message, nullptr, 0);
        const std::string detail = message ? message : "";
        if (code == LIBSSH2_ERROR_SFTP_PROTOCOL && m_sftp) {
            switch (libssh2_sftp_last_error(m_sftp)) {
            case LIBSSH2_FX_NO_SUCH_FILE:
            case LIBSSH2_FX_NO_SUCH_PATH:
                return {Error::NotFound, detail};
            case LIBSSH2_FX_PERMISSION_DENIED:
            case LIBSSH2_FX_WRITE_PROTECT:
                return {Error::Denied, detail};
            case LIBSSH2_FX_FILE_ALREADY_EXISTS:
                return {Error::Exists, detail};
            case LIBSSH2_FX_OP_UNSUPPORTED:
                return {Error::Unsupported, detail};
            default:
                return {Error::Failed, detail};
            }
        }
        disconnect();
        return {Error::Network, detail};
    }

    Status openHandle(const std::string &path, unsigned long flags, long mode, int type,
                      LIBSSH2_SFTP_HANDLE *&handle, const CancelFlag &cancel)
    {
        const long result = obtain(handle, [&] {
            return libssh2_sftp_open_ex(m_sftp, path.data(), static_cast<unsigned int>(path.size()), flags, mode, type);
        }, cancel);
        return result == 0 ? Status{} : failure(result);
    }

    /// El cierre confirma la escritura: su fallo cuenta.
    Status closing(LIBSSH2_SFTP_HANDLE *handle, Status status, const CancelFlag &cancel)
    {
        // Tras perder la conexión, la biblioteca ya liberó el manejador con la sesión.
        if (!m_sftp)
            return status;
        const long result = call([&] { return libssh2_sftp_close_handle(handle); }, cancel);
        if (status && result != 0)
            return failure(result);
        if (result == kCancelled)
            disconnect();
        return status;
    }

    template<typename Call>
    Status simple(const CancelFlag &cancel, Call &&attempt)
    {
        if (Status status = connect(cancel); !status)
            return status;
        const long result = call(attempt, cancel);
        return result == 0 ? Status{} : failure(result);
    }

    Status reach(const CancelFlag &cancel)
    {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *found = nullptr;
        if (const int error = getaddrinfo(m_server.host.c_str(), std::to_string(m_server.port).c_str(), &hints, &found))
            return {Error::Network, gai_strerror(error)};
        std::string reason;
        const auto limit = deadline();
        for (const addrinfo *address = found; address && !cancel; address = address->ai_next) {
            m_socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (m_socket < 0)
                continue;
            fcntl(m_socket, F_SETFD, FD_CLOEXEC);
            fcntl(m_socket, F_SETFL, fcntl(m_socket, F_GETFL, 0) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
            const int on = 1;
            setsockopt(m_socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            int error = 0;
            if (::connect(m_socket, address->ai_addr, address->ai_addrlen) != 0) {
                error = errno;
                if (error == EINPROGRESS) {
                    socklen_t length = sizeof error;
                    if (!wait(POLLOUT, limit, cancel))
                        error = ETIMEDOUT;
                    else if (getsockopt(m_socket, SOL_SOCKET, SO_ERROR, &error, &length) != 0)
                        error = errno;
                }
            }
            if (error == 0)
                break;
            reason = std::strerror(error);
            ::close(m_socket);
            m_socket = -1;
        }
        freeaddrinfo(found);
        if (cancel)
            return {Error::Cancelled};
        if (m_socket < 0)
            return {Error::Network, reason};
        return {};
    }

    Status open(const CancelFlag &cancel)
    {
        static std::once_flag once;
        std::call_once(once, [] { libssh2_init(0); });
        if (Status status = reach(cancel); !status)
            return status;
        m_session = libssh2_session_init_ex(nullptr, nullptr, nullptr, &m_server.password);
        if (!m_session)
            return {Error::Failed};
        libssh2_session_set_blocking(m_session, 0);
        // La huella depende del tipo de clave elegido. Mismo orden que OpenSSH, para que coincida con la
        // que muestra `ssh` y sea igual en los dos sistemas.
        libssh2_session_method_pref(m_session, LIBSSH2_METHOD_HOSTKEY,
                                    "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,ecdsa-sha2-nistp521,"
                                    "rsa-sha2-512,rsa-sha2-256");
        if (const long result = call([&] { return libssh2_session_handshake(m_session, m_socket); }, cancel))
            return failure(result);

        const char *hash = libssh2_hostkey_hash(m_session, LIBSSH2_HOSTKEY_HASH_SHA256);
        if (!hash)
            return {Error::Failed};
        m_fingerprint = "SHA256:" + base64(reinterpret_cast<const unsigned char *>(hash), 32);
        // La contraseña solo se envía a un servidor cuya clave ya se aceptó.
        if (m_server.fingerprint.empty())
            return {Error::UnknownHost, m_fingerprint};
        if (m_server.fingerprint != m_fingerprint)
            return {Error::ChangedHost, m_fingerprint};

        if (Status status = authenticate(cancel); !status)
            return status;
        if (const long result = obtain(m_sftp, [&] { return libssh2_sftp_init(m_session); }, cancel))
            return failure(result);
        char home[4096];
        const long length = call([&] { return libssh2_sftp_realpath(m_sftp, ".", home, sizeof home - 1); }, cancel);
        if (length < 0)
            return failure(length);
        m_home.assign(home, static_cast<std::size_t>(length));
        return {};
    }

    Status authenticate(const CancelFlag &cancel)
    {
        const auto user = static_cast<unsigned int>(m_server.user.size());
        char *methods = nullptr;
        const long listed = obtain(methods, [&] {
            return libssh2_userauth_list(m_session, m_server.user.data(), user);
        }, cancel);
        if (!methods)
            return libssh2_userauth_authenticated(m_session) ? Status{} : failure(listed);
        const std::string offered = methods;
        long result = LIBSSH2_ERROR_AUTHENTICATION_FAILED;
        if (offered.find("password") != std::string::npos) {
            result = call([&] {
                return libssh2_userauth_password_ex(m_session, m_server.user.data(), user, m_server.password.data(),
                                                    static_cast<unsigned int>(m_server.password.size()), nullptr);
            }, cancel);
        }
        if (result != 0 && result != kCancelled && offered.find("keyboard-interactive") != std::string::npos) {
            result = call([&] {
                return libssh2_userauth_keyboard_interactive_ex(m_session, m_server.user.data(), user, answerPrompts);
            }, cancel);
        }
        if (result == 0)
            return {};
        if (result == LIBSSH2_ERROR_AUTHENTICATION_FAILED || result == LIBSSH2_ERROR_PASSWORD_EXPIRED
            || result == LIBSSH2_ERROR_PUBLICKEY_UNVERIFIED)
            return {Error::Login};
        return failure(result);
    }

    Server m_server;
    int m_socket = -1;
    LIBSSH2_SESSION *m_session = nullptr;
    LIBSSH2_SFTP *m_sftp = nullptr;
    std::string m_home;
    std::string m_fingerprint;
};

}

std::unique_ptr<Session> makeSftpSession(Server server)
{
    return std::make_unique<SftpSession>(std::move(server));
}

}
