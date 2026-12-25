#include "Backends.hpp"

#include <cstdio>
#include <curl/curl.h>

#include <algorithm>
#include <mutex>
#include <utility>

namespace editor::remote {
namespace {

struct Transfer {
    const CancelFlag *cancel = nullptr;
    const Progress *progress = nullptr;
    const Sink *sink = nullptr;
    const Source *source = nullptr;
    std::uint64_t size = 0;
    bool localFailure = false;
};

std::size_t received(char *data, std::size_t size, std::size_t count, void *user)
{
    Transfer &transfer = *static_cast<Transfer *>(user);
    if (transfer.sink && !(*transfer.sink)(data, size * count)) {
        transfer.localFailure = true;
        return 0;
    }
    return size * count;
}

std::size_t sent(char *data, std::size_t size, std::size_t count, void *user)
{
    Transfer &transfer = *static_cast<Transfer *>(user);
    const std::ptrdiff_t read = (*transfer.source)(data, size * count);
    if (read < 0) {
        transfer.localFailure = true;
        return CURL_READFUNC_ABORT;
    }
    return static_cast<std::size_t>(read);
}

int progressed(void *user, curl_off_t downloadTotal, curl_off_t downloaded, curl_off_t, curl_off_t uploaded)
{
    Transfer &transfer = *static_cast<Transfer *>(user);
    if (*transfer.cancel)
        return 1;
    if (transfer.progress && *transfer.progress) {
        if (transfer.source && uploaded > 0)
            (*transfer.progress)(static_cast<std::uint64_t>(uploaded), transfer.size);
        else if (transfer.sink && downloaded > 0)
            (*transfer.progress)(static_cast<std::uint64_t>(downloaded), static_cast<std::uint64_t>(downloadTotal));
    }
    return 0;
}

class FtpSession : public Session {
public:
    explicit FtpSession(Server server)
        : m_server(std::move(server))
    {
    }

    ~FtpSession() override { disconnect(); }

    Status connect(const CancelFlag &cancel) override
    {
        if (!m_home.empty())
            return {};
        Transfer transfer{&cancel};
        if (Status status = prepare("/", true, transfer); !status)
            return status;
        // Sin `%2F`: la raíz de la URL es el directorio en el que entra la cuenta.
        curl_easy_setopt(m_curl, CURLOPT_URL, base().c_str());
        curl_easy_setopt(m_curl, CURLOPT_NOBODY, 1L);
        if (Status status = perform(transfer); !status)
            return status;
        char *entry = nullptr;
        curl_easy_getinfo(m_curl, CURLINFO_FTP_ENTRY_PATH, &entry);
        m_home = entry && entry[0] == '/' ? entry : "/";
        return {};
    }

    void disconnect() override
    {
        if (m_curl)
            curl_easy_cleanup(m_curl);
        m_curl = nullptr;
        m_home.clear();
    }

    std::string home() const override { return m_home; }
    std::unique_ptr<Session> another() const override { return makeSession(m_server); }

    Status list(const std::string &directory, std::vector<Entry> &entries, const CancelFlag &cancel) override
    {
        entries.clear();
        if (!validPath(directory))
            return {Error::InvalidName};
        Status status = listing(directory, entries, cancel);
        return status.error == Error::Failed ? explain(directory, status, cancel) : status;
    }

    Status stat(const std::string &path, Entry &entry, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        if (path == "/") {
            entry = {"/", Entry::Type::Directory};
            return connect(cancel);
        }
        // FTP no tiene una consulta común de un solo elemento: se lista la carpeta.
        std::vector<Entry> entries;
        if (Status status = list(parentPath(path), entries, cancel); !status)
            return status;
        const std::string name = fileName(path);
        const auto found = std::find_if(entries.begin(), entries.end(),
                                        [&](const Entry &other) { return other.name == name; });
        if (found == entries.end())
            return {Error::NotFound};
        entry = *found;
        return {};
    }

    Status read(const std::string &path, const Sink &sink, const CancelFlag &cancel,
                const Progress &progress) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        Transfer transfer{&cancel, &progress, &sink};
        if (Status status = prepare(path, false, transfer); !status)
            return status;
        Status status = perform(transfer);
        return status.error == Error::Failed ? explain(path, status, cancel) : status;
    }

    Status write(const std::string &path, const Source &source, std::uint64_t size, const CancelFlag &cancel,
                 const Progress &progress) override
    {
        if (!validPath(path) || !validName(fileName(path)))
            return {Error::InvalidName};
        Transfer transfer{&cancel, &progress, nullptr, &source, size};
        if (Status status = prepare(path, false, transfer); !status)
            return status;
        curl_easy_setopt(m_curl, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(m_curl, CURLOPT_READFUNCTION, sent);
        curl_easy_setopt(m_curl, CURLOPT_READDATA, &transfer);
        curl_easy_setopt(m_curl, CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(size));
        Status status = perform(transfer);
        return status.error == Error::Failed ? explain(parentPath(path), status, cancel) : status;
    }

    Status rename(const std::string &from, const std::string &to, bool replace, const CancelFlag &cancel) override
    {
        if (!validPath(from) || !validPath(to) || !validName(fileName(to)))
            return {Error::InvalidName};
        if (!replace) {
            Entry existing;
            const Status status = stat(to, existing, cancel);
            if (status)
                return {Error::Exists};
            if (status.error != Error::NotFound)
                return status;
        }
        return command({"RNFR " + from, "RNTO " + to}, from, cancel);
    }

    Status setMode(const std::string &path, std::uint32_t mode, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        char octal[8];
        std::snprintf(octal, sizeof octal, "%o", mode & 07777);
        return command({std::string("SITE CHMOD ") + octal + " " + path}, path, cancel);
    }

    Status makeDirectory(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path) || !validName(fileName(path)))
            return {Error::InvalidName};
        return command({"MKD " + path}, parentPath(path), cancel);
    }

    Status removeFile(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        return command({"DELE " + path}, path, cancel);
    }

    Status removeDirectory(const std::string &path, const CancelFlag &cancel) override
    {
        if (!validPath(path))
            return {Error::InvalidName};
        return command({"RMD " + path}, path, cancel);
    }

private:
    std::string base() const
    {
        const bool ipv6 = m_server.host.find(':') != std::string::npos;
        return "ftp://" + (ipv6 ? "[" + m_server.host + "]" : m_server.host) + ":"
            + std::to_string(m_server.port) + "/";
    }

    /// `%2F` hace absoluta la ruta; cada nombre va escapado por separado.
    std::string url(const std::string &path, bool directory) const
    {
        std::string out = base() + "%2F";
        std::size_t from = 1;
        bool first = true;
        while (from < path.size()) {
            std::size_t end = path.find('/', from);
            if (end == std::string::npos)
                end = path.size();
            if (end > from) {
                char *escaped = curl_easy_escape(m_curl, path.data() + from, static_cast<int>(end - from));
                if (!first)
                    out += '/';
                out += escaped ? escaped : "";
                curl_free(escaped);
                first = false;
            }
            from = end + 1;
        }
        if (directory && !first)
            out += '/';
        return out;
    }

    Status prepare(const std::string &path, bool directory, Transfer &transfer)
    {
        if (*transfer.cancel)
            return {Error::Cancelled};
        static std::once_flag once;
        std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
        if (!m_curl)
            m_curl = curl_easy_init();
        if (!m_curl)
            return {Error::Failed};
        // Conserva la conexión abierta; solo borra las opciones de la orden anterior.
        curl_easy_reset(m_curl);
        const long timeout = m_server.timeoutSeconds;
        curl_easy_setopt(m_curl, CURLOPT_URL, url(path, directory).c_str());
        curl_easy_setopt(m_curl, CURLOPT_PROTOCOLS_STR, "ftp");
        curl_easy_setopt(m_curl, CURLOPT_PROXY, "");
        curl_easy_setopt(m_curl, CURLOPT_USERNAME, m_server.user.c_str());
        curl_easy_setopt(m_curl, CURLOPT_PASSWORD, m_server.password.c_str());
        if (!m_server.passive)
            curl_easy_setopt(m_curl, CURLOPT_FTPPORT, "-");
        curl_easy_setopt(m_curl, CURLOPT_FTP_FILEMETHOD, static_cast<long>(CURLFTPMETHOD_SINGLECWD));
        curl_easy_setopt(m_curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(m_curl, CURLOPT_CONNECTTIMEOUT, timeout);
        curl_easy_setopt(m_curl, CURLOPT_SERVER_RESPONSE_TIMEOUT, timeout);
        curl_easy_setopt(m_curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(m_curl, CURLOPT_LOW_SPEED_TIME, timeout);
        curl_easy_setopt(m_curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(m_curl, CURLOPT_XFERINFOFUNCTION, progressed);
        curl_easy_setopt(m_curl, CURLOPT_XFERINFODATA, &transfer);
        curl_easy_setopt(m_curl, CURLOPT_WRITEFUNCTION, received);
        curl_easy_setopt(m_curl, CURLOPT_WRITEDATA, &transfer);
        m_message[0] = '\0';
        curl_easy_setopt(m_curl, CURLOPT_ERRORBUFFER, m_message);
        if (m_server.protocol == Protocol::Ftps) {
            // Control y datos cifrados, o nada: nunca se sigue en claro.
            curl_easy_setopt(m_curl, CURLOPT_USE_SSL, static_cast<long>(CURLUSESSL_ALL));
            curl_easy_setopt(m_curl, CURLOPT_FTPSSLAUTH, static_cast<long>(CURLFTPAUTH_TLS));
            curl_easy_setopt(m_curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(m_curl, CURLOPT_SSL_VERIFYHOST, 2L);
            if (!m_server.certificateFile.empty())
                curl_easy_setopt(m_curl, CURLOPT_CAINFO, m_server.certificateFile.c_str());
#ifdef __APPLE__
            // Con TLS 1.3, la libcurl de macOS no reutiliza la sesión en el canal de datos
            // y los servidores que lo exigen cortan la transferencia.
            curl_easy_setopt(m_curl, CURLOPT_SSLVERSION,
                             static_cast<long>(CURL_SSLVERSION_DEFAULT) | static_cast<long>(CURL_SSLVERSION_MAX_TLSv1_2));
#endif
        }
        return {};
    }

    Status perform(const Transfer &transfer)
    {
        const CURLcode code = curl_easy_perform(m_curl);
        if (code == CURLE_OK)
            return {};
        const std::string detail = m_message[0] ? m_message : curl_easy_strerror(code);
        if (*transfer.cancel) {
            disconnect();
            return {Error::Cancelled, detail};
        }
        if (transfer.localFailure) {
            disconnect();
            return {Error::Failed, "local"};
        }
        switch (code) {
        case CURLE_LOGIN_DENIED:
            return {Error::Login, detail};
        case CURLE_PEER_FAILED_VERIFICATION:
        case CURLE_SSL_CACERT_BADFILE:
            return {Error::Certificate, detail};
        case CURLE_USE_SSL_FAILED:
        case CURLE_SSL_CONNECT_ERROR:
            return {Error::Encryption, detail};
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_CONNECT:
        case CURLE_OPERATION_TIMEDOUT:
        case CURLE_GOT_NOTHING:
        case CURLE_SEND_ERROR:
        case CURLE_RECV_ERROR:
        case CURLE_PARTIAL_FILE:
        case CURLE_FTP_ACCEPT_FAILED:
        case CURLE_FTP_ACCEPT_TIMEOUT:
            disconnect();
            return {Error::Network, detail};
        default:
            // Las respuestas 550 no distinguen causa: quien llama la averigua.
            return {Error::Failed, detail};
        }
    }

    /// El servidor rechazó una orden sobre `path`: ¿no existe o no hay permiso?
    Status explain(const std::string &path, const Status &failure, const CancelFlag &cancel)
    {
        if (path == "/")
            return {Error::Denied, failure.detail};
        std::vector<Entry> entries;
        const Status parent = listing(parentPath(path), entries, cancel);
        if (parent.error == Error::Network || parent.error == Error::Cancelled)
            return parent;
        if (!parent)
            return {Error::Failed, failure.detail};
        const std::string name = fileName(path);
        const bool exists = std::any_of(entries.begin(), entries.end(),
                                        [&](const Entry &entry) { return entry.name == name; });
        return {exists ? Error::Denied : Error::NotFound, failure.detail};
    }

    Status listing(const std::string &directory, std::vector<Entry> &entries, const CancelFlag &cancel)
    {
        if (Status status = connect(cancel); !status)
            return status;
        for (;;) {
            std::string text;
            const Sink collect = [&text](const char *data, std::size_t size) {
                text.append(data, size);
                return true;
            };
            Transfer transfer{&cancel, nullptr, &collect};
            if (Status status = prepare(directory, true, transfer); !status)
                return status;
            // Sin pedirlos, hay servidores que no mandan los permisos y al guardar se perderían. El «*»
            // deja seguir si el servidor no admite la orden.
            curl_slist *facts = nullptr;
            if (m_mlsd) {
                facts = curl_slist_append(nullptr, "*OPTS MLST type;size;modify;UNIX.mode;");
                curl_easy_setopt(m_curl, CURLOPT_QUOTE, facts);
                curl_easy_setopt(m_curl, CURLOPT_CUSTOMREQUEST, "MLSD");
            }
            const Status status = perform(transfer);
            curl_slist_free_all(facts);
            if (!status) {
                long reply = 0;
                if (m_curl)
                    curl_easy_getinfo(m_curl, CURLINFO_RESPONSE_CODE, &reply);
                // Servidor sin MLSD: se usa LIST desde ahora.
                if (m_mlsd && (reply == 500 || reply == 502)) {
                    m_mlsd = false;
                    continue;
                }
                return status;
            }
            std::size_t from = 0;
            while (from < text.size()) {
                std::size_t end = text.find('\n', from);
                if (end == std::string::npos)
                    end = text.size();
                const std::string_view line(text.data() + from, end - from);
                if (auto entry = m_mlsd ? parseMlsd(line) : parseList(line))
                    entries.push_back(std::move(*entry));
                from = end + 1;
            }
            return {};
        }
    }

    Status command(const std::vector<std::string> &commands, const std::string &subject, const CancelFlag &cancel)
    {
        if (Status status = connect(cancel); !status)
            return status;
        Transfer transfer{&cancel};
        if (Status status = prepare("/", true, transfer); !status)
            return status;
        curl_slist *list = nullptr;
        for (const std::string &line : commands)
            list = curl_slist_append(list, line.c_str());
        curl_easy_setopt(m_curl, CURLOPT_QUOTE, list);
        curl_easy_setopt(m_curl, CURLOPT_NOBODY, 1L);
        const Status status = perform(transfer);
        curl_slist_free_all(list);
        return status.error == Error::Failed ? explain(subject, status, cancel) : status;
    }

    Server m_server;
    CURL *m_curl = nullptr;
    std::string m_home;
    char m_message[CURL_ERROR_SIZE] = {};
    bool m_mlsd = true;
};

}

std::unique_ptr<Session> makeFtpSession(Server server)
{
    return std::make_unique<FtpSession>(std::move(server));
}

}
