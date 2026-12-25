#include "editor/Profiles.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <uuid/uuid.h>
#endif

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <utility>

namespace editor::remote {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kNonce = 12;
constexpr std::size_t kTag = 16;

/// Escribe en un temporal y lo renombra: un corte no deja el archivo a medias. Solo lo lee su dueño.
bool replaceFile(const fs::path &file, const std::string &text)
{
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::string temporary = file.string() + ".XXXXXX";
    const int out = ::mkstemp(temporary.data());
    if (out < 0)
        return false;
    bool ok = ::fchmod(out, S_IRUSR | S_IWUSR) == 0;
    std::size_t at = 0;
    while (ok && at < text.size()) {
        const ssize_t written = ::write(out, text.data() + at, text.size() - at);
        ok = written > 0;
        at += ok ? static_cast<std::size_t>(written) : 0;
    }
    ok = ::fsync(out) == 0 && ok;
    ok = ::close(out) == 0 && ok;
    ok = ok && std::rename(temporary.c_str(), file.c_str()) == 0;
    if (!ok)
        ::unlink(temporary.c_str());
    return ok;
}

/// Líneas del archivo; vacío si no existe, y nada si no se puede leer.
std::optional<std::vector<std::string>> linesOf(const fs::path &file)
{
    std::error_code ec;
    if (!fs::exists(file, ec))
        return ec ? std::nullopt : std::make_optional(std::vector<std::string>{});
    std::ifstream in(file);
    if (!in)
        return std::nullopt;
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);)
        lines.push_back(std::move(line));
    if (in.bad())
        return std::nullopt;
    return lines;
}

std::string hex(const unsigned char *data, std::size_t size)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 0x0f];
    }
    return out;
}

std::optional<std::vector<unsigned char>> bytes(std::string_view text)
{
    if (text.size() % 2 != 0)
        return std::nullopt;
    std::vector<unsigned char> out;
    for (std::size_t i = 0; i < text.size(); i += 2) {
        unsigned value = 0;
        const auto [end, error] = std::from_chars(text.data() + i, text.data() + i + 2, value, 16);
        if (error != std::errc() || end != text.data() + i + 2)
            return std::nullopt;
        out.push_back(static_cast<unsigned char>(value));
    }
    return out;
}

std::string randomHex(std::size_t size)
{
    std::vector<unsigned char> data(size);
    return RAND_bytes(data.data(), static_cast<int>(size)) == 1 ? hex(data.data(), size) : std::string();
}

struct Cipher {
    EVP_CIPHER_CTX *context = EVP_CIPHER_CTX_new();
    ~Cipher() { EVP_CIPHER_CTX_free(context); }
};

bool keyFor(const std::string &machine, unsigned char (&key)[32])
{
    const std::string material = "code-editor/passwords/v1\n" + machine;
    unsigned int size = 0;
    return EVP_Digest(material.data(), material.size(), key, &size, EVP_sha256(), nullptr) == 1 && size == 32;
}

/// nonce + cifrado + etiqueta, en hexadecimal. El identificador va autenticado: no vale en otro perfil.
std::string seal(const std::string &machine, const std::string &id, const std::string &secret)
{
    unsigned char key[32], nonce[kNonce], tag[kTag];
    Cipher cipher;
    std::vector<unsigned char> out(secret.size() + kTag);
    int length = 0, final = 0;
    if (!keyFor(machine, key) || !cipher.context || RAND_bytes(nonce, kNonce) != 1
        || EVP_EncryptInit_ex(cipher.context, EVP_aes_256_gcm(), nullptr, key, nonce) != 1
        || EVP_EncryptUpdate(cipher.context, nullptr, &length, reinterpret_cast<const unsigned char *>(id.data()),
                             static_cast<int>(id.size())) != 1
        || EVP_EncryptUpdate(cipher.context, out.data(), &length,
                             reinterpret_cast<const unsigned char *>(secret.data()),
                             static_cast<int>(secret.size())) != 1
        || EVP_EncryptFinal_ex(cipher.context, out.data() + length, &final) != 1
        || EVP_CIPHER_CTX_ctrl(cipher.context, EVP_CTRL_GCM_GET_TAG, kTag, tag) != 1)
        return {};
    return hex(nonce, kNonce) + hex(out.data(), static_cast<std::size_t>(length + final)) + hex(tag, kTag);
}

std::optional<std::string> open(const std::string &machine, const std::string &id, std::string_view sealed)
{
    auto data = bytes(sealed);
    unsigned char key[32];
    Cipher cipher;
    if (!data || data->size() < kNonce + kTag || !keyFor(machine, key) || !cipher.context)
        return std::nullopt;
    const std::size_t size = data->size() - kNonce - kTag;
    std::vector<unsigned char> out(size + 1);
    int length = 0, final = 0;
    if (EVP_DecryptInit_ex(cipher.context, EVP_aes_256_gcm(), nullptr, key, data->data()) != 1
        || EVP_DecryptUpdate(cipher.context, nullptr, &length, reinterpret_cast<const unsigned char *>(id.data()),
                             static_cast<int>(id.size())) != 1
        || EVP_DecryptUpdate(cipher.context, out.data(), &length, data->data() + kNonce, static_cast<int>(size)) != 1
        || EVP_CIPHER_CTX_ctrl(cipher.context, EVP_CTRL_GCM_SET_TAG, kTag, data->data() + kNonce + size) != 1
        || EVP_DecryptFinal_ex(cipher.context, out.data() + length, &final) != 1)
        return std::nullopt;
    return std::string(reinterpret_cast<const char *>(out.data()), static_cast<std::size_t>(length + final));
}

const char *protocolName(Protocol protocol)
{
    return protocol == Protocol::Sftp ? "sftp" : protocol == Protocol::Ftps ? "ftps" : "ftp";
}

bool oneLine(std::string_view text)
{
    return text.find_first_of(std::string_view("\r\n\0", 3)) == std::string_view::npos;
}

}

ProfileProblem problemWith(const Profile &profile)
{
    for (const std::string *text : {&profile.id, &profile.name, &profile.host, &profile.user, &profile.path,
                                    &profile.fingerprint}) {
        if (!oneLine(*text))
            return ProfileProblem::Text;
    }
    if (profile.name.empty())
        return ProfileProblem::Name;
    // Un esquema o una ruta pegados en el servidor cambiarían el destino.
    if (profile.host.empty() || profile.host.find_first_of("/@?# ") != std::string::npos)
        return ProfileProblem::Host;
    if (profile.user.empty())
        return ProfileProblem::User;
    if (profile.port < 0 || profile.port > 65535)
        return ProfileProblem::Port;
    return ProfileProblem::None;
}

Server serverFor(const Profile &profile, std::string password)
{
    Server server;
    server.protocol = profile.protocol;
    server.host = profile.host;
    server.port = profile.port;
    server.user = profile.user;
    server.password = std::move(password);
    server.fingerprint = profile.fingerprint;
    server.passive = profile.passive;
    return server;
}

ProfileStore::ProfileStore(fs::path file)
    : m_file(std::move(file))
{
}

bool ProfileStore::load()
{
    const auto lines = linesOf(m_file);
    m_readable = lines.has_value();
    m_profiles.clear();
    if (!lines)
        return false;
    for (const std::string &line : *lines) {
        if (line.size() > 2 && line.front() == '[' && line.back() == ']') {
            m_profiles.push_back({});
            m_profiles.back().id = line.substr(1, line.size() - 2);
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos || m_profiles.empty())
            continue;
        Profile &profile = m_profiles.back();
        const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (key == "name")
            profile.name = value;
        else if (key == "protocol")
            profile.protocol = value == "ftp" ? Protocol::Ftp : value == "ftps" ? Protocol::Ftps : Protocol::Sftp;
        else if (key == "host")
            profile.host = value;
        else if (key == "port")
            std::from_chars(value.data(), value.data() + value.size(), profile.port);
        else if (key == "user")
            profile.user = value;
        else if (key == "path")
            profile.path = value;
        else if (key == "fingerprint")
            profile.fingerprint = value;
        else if (key == "passive")
            profile.passive = value != "0";
        else if (key == "remember")
            profile.rememberPassword = value == "1";
    }
    return true;
}

const Profile *ProfileStore::find(std::string_view id) const
{
    const auto found = std::find_if(m_profiles.begin(), m_profiles.end(),
                                    [&](const Profile &profile) { return profile.id == id; });
    return found == m_profiles.end() ? nullptr : &*found;
}

std::string ProfileStore::save(Profile profile)
{
    if (!m_readable || problemWith(profile) != ProfileProblem::None)
        return {};
    if (profile.id.empty())
        profile.id = randomHex(8);
    if (profile.id.empty())
        return {};
    std::vector<Profile> next = m_profiles;
    const auto found = std::find_if(next.begin(), next.end(),
                                    [&](const Profile &other) { return other.id == profile.id; });
    const std::string id = profile.id;
    if (found == next.end())
        next.push_back(std::move(profile));
    else
        *found = std::move(profile);
    if (!write(next))
        return {};
    m_profiles = std::move(next);
    return id;
}

bool ProfileStore::remove(std::string_view id)
{
    if (!m_readable)
        return false;
    std::vector<Profile> next = m_profiles;
    std::erase_if(next, [&](const Profile &profile) { return profile.id == id; });
    if (!write(next))
        return false;
    m_profiles = std::move(next);
    return true;
}

bool ProfileStore::write(const std::vector<Profile> &profiles) const
{
    std::string text;
    for (const Profile &profile : profiles) {
        text += "[" + profile.id + "]\nname=" + profile.name + "\nprotocol=" + protocolName(profile.protocol)
            + "\nhost=" + profile.host + "\nport=" + std::to_string(profile.port) + "\nuser=" + profile.user
            + "\npath=" + profile.path + "\nfingerprint=" + profile.fingerprint
            + "\npassive=" + (profile.passive ? "1" : "0")
            + "\nremember=" + (profile.rememberPassword ? "1" : "0") + "\n";
    }
    return replaceFile(m_file, text);
}

FileSecretStore::FileSecretStore(fs::path file, std::string machineId)
    : m_file(std::move(file))
    , m_machineId(std::move(machineId))
{
}

std::optional<std::map<std::string, std::string>> FileSecretStore::entries() const
{
    const auto lines = linesOf(m_file);
    if (!lines)
        return std::nullopt;
    std::map<std::string, std::string> out;
    for (const std::string &line : *lines) {
        const std::size_t equals = line.find('=');
        if (equals != std::string::npos)
            out[line.substr(0, equals)] = line.substr(equals + 1);
    }
    return out;
}

bool FileSecretStore::write(const std::map<std::string, std::string> &entries) const
{
    std::string text;
    for (const auto &[id, sealed] : entries)
        text += id + "=" + sealed + "\n";
    return replaceFile(m_file, text);
}

std::optional<std::string> FileSecretStore::get(const std::string &id)
{
    const auto all = entries();
    if (m_machineId.empty() || !all)
        return std::nullopt;
    const auto found = all->find(id);
    return found == all->end() ? std::nullopt : open(m_machineId, id, found->second);
}

bool FileSecretStore::set(const std::string &id, const std::string &secret)
{
    auto all = entries();
    if (m_machineId.empty() || !all)
        return false;
    const std::string sealed = seal(m_machineId, id, secret);
    if (sealed.empty())
        return false;
    (*all)[id] = sealed;
    return write(*all);
}

bool FileSecretStore::erase(const std::string &id)
{
    auto all = entries();
    if (!all)
        return false;
    return all->erase(id) == 0 || write(*all);
}

std::string machineId()
{
#ifdef __APPLE__
    uuid_t uuid{};
    const timespec wait{1, 0};
    if (gethostuuid(uuid, &wait) == 0)
        return hex(uuid, sizeof uuid);
#endif
    for (const char *file : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
        std::ifstream in(file);
        std::string id;
        if (in && std::getline(in, id) && !id.empty())
            return id;
    }
    return {};
}

std::optional<std::string> Passwords::get(const Profile &profile)
{
    if (const auto found = m_memory.find(profile.id); found != m_memory.end())
        return found->second;
    if (!profile.rememberPassword)
        return std::nullopt;
    auto stored = m_store.get(profile.id);
    if (stored)
        m_memory[profile.id] = *stored;
    return stored;
}

bool Passwords::set(const Profile &profile, const std::string &password)
{
    m_memory[profile.id] = password;
    return profile.rememberPassword ? m_store.set(profile.id, password) : m_store.erase(profile.id);
}

bool Passwords::forget(const std::string &id)
{
    m_memory.erase(id);
    return m_store.erase(id);
}

TestResult testConnection(const Profile &profile, const std::string &password, const CancelFlag &cancel)
{
    TestResult result;
    std::shared_ptr<Session> session = makeSession(serverFor(profile, password));
    result.status = session->connect(cancel);
    result.fingerprint = session->fingerprint();
    if (!result.status)
        return result;
    result.connected = true;
    std::string folder = profile.path.empty() ? session->home() : profile.path;
    // Una ruta relativa parte de la carpeta de inicio.
    if (folder.front() != '/')
        folder = joinPath(session->home(), folder);
    std::vector<Entry> entries;
    result.status = session->list(folder, entries, cancel);
    if (result.status) {
        result.session = std::move(session);
        result.folder = std::move(folder);
        result.entries = std::move(entries);
    }
    return result;
}

}
