#include "Backends.hpp"
#include "editor/Connections.hpp"
#include "editor/Profiles.hpp"
#include "editor/RemoteFile.hpp"
#include "editor/RemoteOperation.hpp"
#include "editor/RemoteTransfer.hpp"
#include "editor/RemoteTree.hpp"

#include <filesystem>
#include <gtest/gtest.h>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <sys/stat.h>
#include <mutex>
#include <thread>

using namespace editor::remote;

namespace {

std::string environment(const char *name)
{
    const char *value = std::getenv(name);
    return value ? value : "";
}

/// Cola que hace de hilo de la interfaz.
struct Interface {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::function<void()>> pending;

    Worker::Dispatch dispatch()
    {
        return [this](std::function<void()> task) {
            const std::lock_guard lock(mutex);
            pending.push_back(std::move(task));
            wake.notify_all();
        };
    }

    bool runNext(int milliseconds = 5000)
    {
        std::function<void()> task;
        {
            std::unique_lock lock(mutex);
            if (!wake.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] { return !pending.empty(); }))
                return false;
            task = std::move(pending.front());
            pending.pop_front();
        }
        task();
        return true;
    }
};

Server local(Protocol protocol, int port)
{
    Server server;
    server.protocol = protocol;
    server.host = "127.0.0.1";
    server.port = port;
    server.user = "prueba";
    server.password = "clave";
    server.timeoutSeconds = 10;
    return server;
}

}

TEST(Remote, NamesAndPaths)
{
    EXPECT_TRUE(validName("año nuevo.php"));
    for (const char *name : {"", ".", "..", "a/b", "a\nb", "a\rb"})
        EXPECT_FALSE(validName(name)) << name;
    EXPECT_FALSE(validName(std::string("a\0b", 3)));
    EXPECT_TRUE(validPath("/sitio/index.php"));
    EXPECT_FALSE(validPath("sitio"));
    EXPECT_FALSE(validPath("/a\r\nDELE /b"));
    EXPECT_EQ(joinPath("/", "a"), "/a");
    EXPECT_EQ(joinPath("/x", "a"), "/x/a");
    EXPECT_EQ(parentPath("/x/a"), "/x");
    EXPECT_EQ(parentPath("/x"), "/");
    EXPECT_EQ(fileName("/x/a"), "a");
}

TEST(Remote, ReadsMlsd)
{
    const auto file = parseMlsd("type=file;size=12;modify=20261224120000;UNIX.mode=0640; dos palabras.php\r");
    ASSERT_TRUE(file);
    EXPECT_EQ(file->name, "dos palabras.php");
    EXPECT_EQ(file->type, Entry::Type::File);
    EXPECT_EQ(file->size, 12u);
    EXPECT_EQ(file->mode, 0640u);
    EXPECT_EQ(file->modified, 1798113600);
    EXPECT_EQ(parseMlsd("Type=OS.unix=slink:/x; enlace")->type, Entry::Type::Link);
    EXPECT_FALSE(parseMlsd("type=cdir; ."));
    EXPECT_FALSE(parseMlsd("type=dir; a/b"));
    EXPECT_FALSE(parseMlsd("sin datos"));
}

TEST(Remote, ReadsUnixList)
{
    const auto folder = parseList("drwxr-xr-x   2 u g     4096 Dec 24 12:00 img nuevas\r");
    ASSERT_TRUE(folder);
    EXPECT_EQ(folder->name, "img nuevas");
    EXPECT_EQ(folder->type, Entry::Type::Directory);
    EXPECT_EQ(folder->mode, 0755u);
    const auto link = parseList("lrwxrwxrwx 1 u g 7 Jan  5  2025 actual -> v2.html");
    ASSERT_TRUE(link);
    EXPECT_EQ(link->name, "actual");
    EXPECT_EQ(link->type, Entry::Type::Link);
    EXPECT_FALSE(parseList("total 12"));
}

TEST(Remote, ReportsAServerThatDoesNotAnswer)
{
    for (const Protocol protocol : {Protocol::Sftp, Protocol::Ftps, Protocol::Ftp}) {
        // Puerto 1: nada escucha ahí.
        auto session = makeSession(local(protocol, 1));
        CancelFlag cancel = false;
        EXPECT_EQ(session->connect(cancel).error, Error::Network);
        cancel = true;
        EXPECT_EQ(session->connect(cancel).error, Error::Cancelled);
    }
}

TEST(Remote, GivesUpOnASilentServer)
{
    // Acepta la conexión y no dice nada.
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof address;
    ASSERT_EQ(::bind(listener, reinterpret_cast<sockaddr *>(&address), length), 0);
    ASSERT_EQ(::listen(listener, 16), 0);
    ASSERT_EQ(::getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length), 0);

    for (const Protocol protocol : {Protocol::Sftp, Protocol::Ftps, Protocol::Ftp}) {
        Server server = local(protocol, ntohs(address.sin_port));
        server.timeoutSeconds = 2;
        CancelFlag cancel = false;
        auto start = std::chrono::steady_clock::now();
        EXPECT_EQ(makeSession(server)->connect(cancel).error, Error::Network);
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(6));

        server.timeoutSeconds = 30;
        std::thread user([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            cancel = true;
        });
        start = std::chrono::steady_clock::now();
        EXPECT_EQ(makeSession(server)->connect(cancel).error, Error::Cancelled);
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));
        user.join();
    }
    ::close(listener);
}

TEST(Remote, WorkerKeepsOrderAndForgetsAClosedSession)
{
    Interface interface;
    std::vector<int> order;
    auto worker = std::make_unique<Worker>(makeSession(local(Protocol::Ftp, 1)), interface.dispatch());
    for (int i = 0; i < 3; ++i) {
        worker->post([&order, i](Session &, const CancelFlag &) {
            return [&order, i] { order.push_back(i); };
        });
    }
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(interface.runNext());
    EXPECT_EQ(order, (std::vector<int>{0, 1, 2}));

    // Un resultado que espera su turno no se publica si la sesión ya se cerró.
    worker->post([&order](Session &, const CancelFlag &) { return [&order] { order.push_back(9); }; });
    {
        std::unique_lock lock(interface.mutex);
        ASSERT_TRUE(interface.wake.wait_for(lock, std::chrono::seconds(5), [&] { return !interface.pending.empty(); }));
    }
    worker.reset();
    ASSERT_TRUE(interface.runNext());
    EXPECT_EQ(order.size(), 3u);
}

TEST(Remote, WorkerCancelsTheRunningJob)
{
    Interface interface;
    Worker worker(makeSession(local(Protocol::Ftp, 1)), interface.dispatch());
    std::atomic<bool> started = false;
    bool cancelled = false;
    worker.post([&](Session &, const CancelFlag &cancel) {
        started = true;
        while (!cancel)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return [&] { cancelled = true; };
    });
    while (!started)
        std::this_thread::yield();
    worker.cancel();
    ASSERT_TRUE(interface.runNext());
    EXPECT_TRUE(cancelled);
}

/// Contra los servidores desechables de `remote_server.py`; sin ellos se omiten.
class RemoteServer : public testing::TestWithParam<std::string> {
protected:
    void SetUp() override
    {
        const std::string kind = GetParam();
        const std::string port = environment(("EDITOR_TEST_" + kind).c_str());
        if (port.empty())
            GTEST_SKIP() << "sin servidor de ensayo";
        const Protocol protocol = kind == "SFTP" ? Protocol::Sftp : kind == "FTPS" ? Protocol::Ftps : Protocol::Ftp;
        server = local(protocol, std::stoi(port));
        if (const std::string host = environment("EDITOR_TEST_HOST"); !host.empty())
            server.host = host;
        if (const std::string user = environment("EDITOR_TEST_USER"); !user.empty())
            server.user = user;
        if (const std::string password = environment("EDITOR_TEST_PASSWORD"); !password.empty())
            server.password = password;
        server.certificateFile = environment("EDITOR_TEST_CERTIFICATE");
        server.fingerprint = environment("EDITOR_TEST_FINGERPRINT");
        if (protocol == Protocol::Sftp && server.fingerprint.empty()) {
            auto first = makeSession(server);
            ASSERT_EQ(first->connect(cancel).error, Error::UnknownHost);
            server.fingerprint = first->fingerprint();
        }
        session = makeSession(server);
        const Status connected = session->connect(cancel);
        ASSERT_TRUE(connected) << connected.detail;
        // Todo ocurre dentro de una carpeta propia, que se borra al terminar.
        folder = joinPath(session->home(), "ce-prueba-" + std::to_string(::getpid()) + " ñ");
        const Status made = session->makeDirectory(folder, cancel);
        ASSERT_TRUE(made) << made.detail;
    }

    void TearDown() override
    {
        if (!session || folder.empty())
            return;
        cancel = false;
        std::vector<Entry> entries;
        if (session->list(folder, entries, cancel)) {
            for (const Entry &entry : entries)
                session->removeFile(joinPath(folder, entry.name), cancel);
        }
        EXPECT_TRUE(session->removeDirectory(folder, cancel));
    }

    Status upload(const std::string &path, const std::string &text)
    {
        std::size_t at = 0;
        return session->write(path, [&](char *data, std::size_t size) -> std::ptrdiff_t {
            const std::size_t count = std::min(size, text.size() - at);
            std::memcpy(data, text.data() + at, count);
            at += count;
            return static_cast<std::ptrdiff_t>(count);
        }, text.size(), cancel);
    }

    std::string download(const std::string &path)
    {
        std::string text;
        const Status status = session->read(path, [&](const char *data, std::size_t size) {
            text.append(data, size);
            return true;
        }, cancel);
        EXPECT_TRUE(status) << status.detail;
        return text;
    }

    std::string at(const char *name) const { return joinPath(folder, name); }

    Server server;
    std::unique_ptr<Session> session;
    std::string folder;
    CancelFlag cancel = false;
};

namespace {

/// Archivos en memoria cuyo renombrado puede cortarse antes de hacerse, o hacerse y quedarse sin respuesta.
class CutSession final : public editor::remote::Session {
public:
    struct Files {
        std::map<std::string, std::pair<std::string, std::int64_t>> content;
        std::int64_t clock = 0;
        bool cutRename = false;
        bool cutBeforeRename = false;
        int uploads = 0;
    };
    explicit CutSession(Files &files) : m_files(files) {}

    editor::remote::Status connect(const editor::remote::CancelFlag &) override { return {}; }
    void disconnect() override {}
    std::string home() const override { return "/"; }
    std::unique_ptr<Session> another() const override { return std::make_unique<CutSession>(m_files); }
    editor::remote::Status list(const std::string &, std::vector<editor::remote::Entry> &,
                                const editor::remote::CancelFlag &) override { return {}; }
    editor::remote::Status stat(const std::string &path, editor::remote::Entry &out,
                                const editor::remote::CancelFlag &) override
    {
        const auto found = m_files.content.find(path);
        if (found == m_files.content.end())
            return {editor::remote::Error::NotFound};
        out = {};
        out.name = editor::remote::fileName(path);
        out.type = editor::remote::Entry::Type::File;
        out.size = found->second.first.size();
        out.modified = found->second.second;
        return {};
    }
    editor::remote::Status read(const std::string &path, const editor::remote::Sink &sink,
                                const editor::remote::CancelFlag &, const editor::remote::Progress &) override
    {
        const std::string &data = m_files.content[path].first;
        sink(data.data(), data.size());
        return {};
    }
    editor::remote::Status write(const std::string &path, const editor::remote::Source &source, std::uint64_t,
                                 const editor::remote::CancelFlag &, const editor::remote::Progress &) override
    {
        std::string data;
        char block[64];
        for (std::ptrdiff_t got; (got = source(block, sizeof block)) > 0;)
            data.append(block, static_cast<std::size_t>(got));
        m_files.content[path] = {data, ++m_files.clock};
        m_files.uploads += !data.empty();
        return {};
    }
    editor::remote::Status makeDirectory(const std::string &, const editor::remote::CancelFlag &) override { return {}; }
    editor::remote::Status rename(const std::string &from, const std::string &to, bool,
                                  const editor::remote::CancelFlag &) override
    {
        if (std::exchange(m_files.cutBeforeRename, false))
            return {editor::remote::Error::Network};
        m_files.content[to] = m_files.content[from];
        m_files.content.erase(from);
        if (std::exchange(m_files.cutRename, false))
            return {editor::remote::Error::Network};
        return {};
    }
    editor::remote::Status removeFile(const std::string &path, const editor::remote::CancelFlag &) override
    {
        m_files.content.erase(path);
        return {};
    }
    editor::remote::Status removeDirectory(const std::string &, const editor::remote::CancelFlag &) override { return {}; }
    editor::remote::Status setMode(const std::string &, std::uint32_t, const editor::remote::CancelFlag &) override
    {
        return {};
    }

private:
    Files &m_files;
};

}

TEST(Remote, RecognizesWhatItPublishedBeforeTheCut)
{
    using editor::remote::FileState;
    CutSession::Files files;
    files.content["/a.txt"] = {"uno", ++files.clock};
    const auto local = std::filesystem::temp_directory_path() / "ce-corte-publicado.txt";
    editor::remote::OpenFile file(
        std::make_shared<editor::remote::Browser>(std::make_shared<CutSession>(files)), "/a.txt", local.string());
    ASSERT_TRUE(file.fetch());
    const auto save = [&](const char *text) {
        std::ofstream(local, std::ios::trunc) << text;
        ASSERT_TRUE(file.snapshot());
    };
    FileState state = FileState::Unchanged;

    save("dos");
    files.cutRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    // Reintentar lo mismo: ya está, ni conflicto ni otra subida.
    EXPECT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Unchanged);
    EXPECT_EQ(files.uploads, 1);

    // Se siguió editando antes de reintentar: sube lo nuevo sin preguntar.
    save("tres");
    files.cutRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    save("cuatro");
    EXPECT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Unchanged);
    EXPECT_EQ(files.content["/a.txt"].first, "cuatro");

    // Editado tras un corte que no publicó, y cortado otra vez: el reintento conserva lo último.
    save("seis");
    files.cutBeforeRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    save("siete");
    files.cutBeforeRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    EXPECT_EQ(files.content["/a.txt"].first, "cuatro");
    EXPECT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Unchanged);
    EXPECT_EQ(files.content["/a.txt"].first, "siete");

    // Otro escribió tras un corte que no publicó.
    save("ocho");
    files.cutBeforeRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    files.content["/a.txt"] = {"ajeno", ++files.clock};
    EXPECT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Changed);
    EXPECT_EQ(files.content["/a.txt"].first, "ajeno");
    EXPECT_TRUE(file.publish(true, state));

    // Si otro escribió después del corte, sigue siendo un conflicto.
    save("cinco");
    files.cutRename = true;
    EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
    files.content["/a.txt"] = {"ajeno", ++files.clock};
    EXPECT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Changed);
    EXPECT_EQ(files.content["/a.txt"].first, "ajeno");

    std::error_code ignored;
    for (const char *suffix : {"", ".upload", ".sent"})
        std::filesystem::remove(local.string() + suffix, ignored);
}

TEST(Remote, UploadsAgainWhatTheCutKeptFromBeingPublished)
{
    using editor::remote::FileState;
    // Con la misma longitud solo los bytes distinguen el original de lo enviado.
    for (const char *edited : {"200", "1200"}) {
        SCOPED_TRACE(edited);
        CutSession::Files files;
        files.content["/a.txt"] = {"100", ++files.clock};
        const auto local = std::filesystem::temp_directory_path() / "ce-corte-sin-publicar.txt";
        editor::remote::OpenFile file(
            std::make_shared<editor::remote::Browser>(std::make_shared<CutSession>(files)), "/a.txt", local.string());
        ASSERT_TRUE(file.fetch());
        std::ofstream(local, std::ios::trunc) << edited;
        ASSERT_TRUE(file.snapshot());
        FileState state = FileState::Unchanged;

        files.cutBeforeRename = true;
        EXPECT_EQ(file.publish(false, state).error, editor::remote::Error::Network);
        EXPECT_EQ(files.content["/a.txt"].first, "100");
        // Reconectar aparta otra instantánea de lo mismo antes de reintentar.
        ASSERT_TRUE(file.snapshot());
        EXPECT_TRUE(file.publish(false, state));
        EXPECT_EQ(state, FileState::Unchanged);
        EXPECT_EQ(files.content["/a.txt"].first, edited);
        EXPECT_EQ(files.uploads, 2);

        std::error_code ignored;
        for (const char *suffix : {"", ".upload", ".sent"})
            std::filesystem::remove(local.string() + suffix, ignored);
    }
}

TEST_P(RemoteServer, TransfersListsAndRenames)
{
    std::string big(3 * 1024 * 1024 + 7, 'x');
    for (std::size_t i = 0; i < big.size(); i += 997)
        big[i] = static_cast<char>(i);
    ASSERT_TRUE(upload(at("uno dos ñ#?.bin"), big));
    ASSERT_TRUE(upload(at(".htaccess"), "deny\n"));
    ASSERT_TRUE(upload(at("vacio"), ""));
    EXPECT_EQ(download(at("uno dos ñ#?.bin")), big);
    EXPECT_EQ(download(at("vacio")), "");

    std::vector<Entry> entries;
    ASSERT_TRUE(session->list(folder, entries, cancel));
    EXPECT_EQ(entries.size(), 3u);
    Entry entry;
    ASSERT_TRUE(session->stat(at("uno dos ñ#?.bin"), entry, cancel));
    EXPECT_EQ(entry.size, big.size());
    EXPECT_EQ(entry.type, Entry::Type::File);
    ASSERT_TRUE(session->stat(folder, entry, cancel));
    EXPECT_EQ(entry.type, Entry::Type::Directory);

    EXPECT_EQ(session->rename(at(".htaccess"), at("vacio"), false, cancel).error, Error::Exists);
    const Status replaced = session->rename(at(".htaccess"), at("vacio"), true, cancel);
    ASSERT_TRUE(replaced) << replaced.detail;
    EXPECT_EQ(download(at("vacio")), "deny\n");
    ASSERT_TRUE(session->rename(at("vacio"), at("otro nombre"), false, cancel));
    ASSERT_TRUE(session->removeFile(at("otro nombre"), cancel));
    EXPECT_EQ(session->stat(at("otro nombre"), entry, cancel).error, Error::NotFound);
}

TEST_P(RemoteServer, TellsFailuresApart)
{
    const Sink ignore = [](const char *, std::size_t) { return true; };
    std::vector<Entry> entries;
    EXPECT_EQ(session->read(at("no existe"), ignore, cancel).error, Error::NotFound);
    EXPECT_EQ(session->list(at("no existe"), entries, cancel).error, Error::NotFound);
    EXPECT_EQ(session->removeFile(at("no existe"), cancel).error, Error::NotFound);
    EXPECT_EQ(upload("/a\nb", "").error, Error::InvalidName);

    Server wrong = server;
    wrong.password = "otra";
    EXPECT_EQ(makeSession(wrong)->connect(cancel).error, Error::Login);
    // La sesión sigue sirviendo después de los fallos.
    EXPECT_TRUE(session->list(folder, entries, cancel));
}

TEST_P(RemoteServer, CancelsAndReconnects)
{
    const std::string big(8 * 1024 * 1024, 'y');
    ASSERT_TRUE(upload(at("grande"), big));
    std::uint64_t seen = 0;
    const Status status = session->read(at("grande"), [&](const char *, std::size_t size) {
        seen += size;
        cancel = true;
        return true;
    }, cancel);
    EXPECT_EQ(status.error, Error::Cancelled) << status.detail;
    EXPECT_LT(seen, big.size());
    cancel = false;
    EXPECT_EQ(download(at("grande")).size(), big.size());
}

INSTANTIATE_TEST_SUITE_P(All, RemoteServer, testing::Values("SFTP", "FTPS", "FTP", "FTPLIST"),
                         [](const auto &info) { return info.param; });

TEST(RemoteSecurity, RefusesWhatItCannotTrust)
{
    CancelFlag cancel = false;
    if (const std::string port = environment("EDITOR_TEST_FTPS"); !port.empty()) {
        // Sin su certificado entre los de confianza.
        EXPECT_EQ(makeSession(local(Protocol::Ftps, std::stoi(port)))->connect(cancel).error, Error::Certificate);
        Server name = local(Protocol::Ftps, std::stoi(port));
        name.certificateFile = environment("EDITOR_TEST_CERTIFICATE");
        name.host = "localhost.localdomain";
        const Status status = makeSession(name)->connect(cancel);
        EXPECT_TRUE(status.error == Error::Certificate || status.error == Error::Network) << status.detail;
    }
    if (const std::string port = environment("EDITOR_TEST_FTP"); !port.empty()) {
        // Pedir FTPS a un servidor sin TLS no baja a FTP.
        EXPECT_EQ(makeSession(local(Protocol::Ftps, std::stoi(port)))->connect(cancel).error, Error::Encryption);
    }
    if (const std::string port = environment("EDITOR_TEST_SFTP"); !port.empty()) {
        Server changed = local(Protocol::Sftp, std::stoi(port));
        changed.fingerprint = "SHA256:otra";
        EXPECT_EQ(makeSession(changed)->connect(cancel).error, Error::ChangedHost);
    }
    if (environment("EDITOR_TEST_FTP").empty())
        GTEST_SKIP() << "sin servidores de ensayo";
}

namespace {

struct TemporaryFolder {
    std::filesystem::path path = std::filesystem::temp_directory_path()
        / ("ce-perfiles-" + std::to_string(::getpid()));
    TemporaryFolder() { std::filesystem::remove_all(path); }
    ~TemporaryFolder() { std::filesystem::remove_all(path); }
};

std::string contents(const std::filesystem::path &file)
{
    std::ifstream in(file);
    return {std::istreambuf_iterator<char>(in), {}};
}

Profile sample(const char *name, const char *user)
{
    Profile profile;
    profile.name = name;
    profile.host = "ejemplo.test";
    profile.user = user;
    return profile;
}

}

TEST(Profiles, KeepsThemAcrossRestarts)
{
    TemporaryFolder folder;
    const auto file = folder.path / "a" / "servers.ini";
    ProfileStore store(file);
    ASSERT_TRUE(store.load());
    Profile first = sample("Uno = [x]", "ana");
    first.port = 65002;
    first.path = "public_html/año";
    first.rememberPassword = true;
    const std::string one = store.save(first);
    const std::string two = store.save(sample("Dos", "beto"));
    ASSERT_FALSE(one.empty());
    EXPECT_NE(one, two);

    ProfileStore again(file);
    ASSERT_TRUE(again.load());
    ASSERT_EQ(again.profiles().size(), 2u);
    const Profile *read = again.find(one);
    ASSERT_TRUE(read);
    EXPECT_EQ(read->name, "Uno = [x]");
    EXPECT_EQ(read->port, 65002);
    EXPECT_EQ(read->path, "public_html/año");
    EXPECT_TRUE(read->rememberPassword);
    Profile edited = *read;
    edited.name = "Otro";
    EXPECT_EQ(again.save(edited), one);
    EXPECT_TRUE(again.remove(two));
    ASSERT_TRUE(again.load());
    ASSERT_EQ(again.profiles().size(), 1u);
    EXPECT_EQ(again.profiles()[0].name, "Otro");
    struct stat status{};
    ASSERT_EQ(::stat(file.c_str(), &status), 0);
    EXPECT_EQ(status.st_mode & 0777, 0600);
}

TEST(Profiles, RefusesWhatWouldChangeTheDestination)
{
    Profile profile = sample("x", "u");
    EXPECT_EQ(problemWith(profile), ProfileProblem::None);
    for (const char *host : {"", "ftp://x", "a@b", "x/y", "dos palabras"}) {
        profile.host = host;
        EXPECT_EQ(problemWith(profile), ProfileProblem::Host) << host;
    }
    profile.host = "x";
    profile.name = "a\nhost=otro";
    EXPECT_EQ(problemWith(profile), ProfileProblem::Text);
}

TEST(Profiles, IdentifiesThisMachine)
{
#ifdef __APPLE__
    EXPECT_EQ(machineId().size(), 32u);
#endif
    EXPECT_EQ(machineId(), machineId());
}

TEST(Profiles, EncryptsRememberedPasswords)
{
    TemporaryFolder folder;
    const auto file = folder.path / "passwords";
    FileSecretStore store(file, "equipo-uno");
    ASSERT_TRUE(store.set("a", "secreta ñ"));
    ASSERT_TRUE(store.set("b", ""));
    EXPECT_EQ(store.get("a"), "secreta ñ");
    EXPECT_EQ(store.get("b"), "");
    EXPECT_EQ(contents(file).find("secreta"), std::string::npos);
    struct stat status{};
    ASSERT_EQ(::stat(file.c_str(), &status), 0);
    EXPECT_EQ(status.st_mode & 0777, 0600);

    // Copiado a otro equipo, o pegado en otro perfil, no se descifra.
    EXPECT_FALSE(FileSecretStore(file, "equipo-dos").get("a"));
    std::string moved = contents(file);
    moved = "c" + moved.substr(1, moved.find('\n'));
    std::ofstream(file, std::ios::app) << moved;
    EXPECT_FALSE(store.get("c"));
    EXPECT_FALSE(FileSecretStore(file, "").set("a", "x"));
    EXPECT_TRUE(store.erase("a"));
    EXPECT_FALSE(store.get("a"));
}

TEST(Profiles, ForgetsPasswordsNotToBeRemembered)
{
    TemporaryFolder folder;
    FileSecretStore store(folder.path / "passwords", "equipo");
    Profile profile = sample("x", "u");
    profile.id = "1";
    {
        Passwords passwords(store);
        EXPECT_TRUE(passwords.set(profile, "temporal"));
        EXPECT_EQ(passwords.get(profile), "temporal");
    }
    EXPECT_FALSE(Passwords(store).get(profile));
    profile.rememberPassword = true;
    EXPECT_TRUE(Passwords(store).set(profile, "fija"));
    EXPECT_EQ(Passwords(store).get(profile), "fija");
    // Al desmarcar «Recordar», la guardada desaparece.
    profile.rememberPassword = false;
    Passwords(store).set(profile, "fija");
    EXPECT_FALSE(store.get("1"));
}

TEST_P(RemoteServer, TestsAProfile)
{
    Profile profile = sample("x", server.user.c_str());
    profile.protocol = server.protocol;
    profile.host = server.host;
    profile.port = server.port;
    profile.fingerprint = server.fingerprint;
    // La prueba de perfiles usa los certificados del sistema: el del servidor de ensayo no está.
    if (server.protocol == Protocol::Ftps)
        GTEST_SKIP();
    TestResult result = testConnection(profile, server.password, cancel);
    EXPECT_TRUE(result.status && result.connected) << result.status.detail;
    profile.path = at("no existe");
    result = testConnection(profile, server.password, cancel);
    EXPECT_TRUE(result.connected);
    EXPECT_EQ(result.status.error, Error::NotFound);
    result = testConnection(profile, "otra", cancel);
    EXPECT_FALSE(result.connected);
    EXPECT_EQ(result.status.error, Error::Login);
}

TEST(Connections, KeepsOneWindowPerProfile)
{
    editor::remote::Connections connections;
    EXPECT_TRUE(connections.reserve("a", 1));
    EXPECT_TRUE(connections.reserve("a", 1));
    EXPECT_FALSE(connections.reserve("a", 2));
    EXPECT_FALSE(connections.reserve("b", 1));
    EXPECT_TRUE(connections.reserve("b", 2));
    EXPECT_EQ(connections.windowOf("a"), 1u);
    EXPECT_EQ(connections.profileOf(2), "b");

    connections.release(1);
    EXPECT_FALSE(connections.windowOf("a").has_value());
    EXPECT_FALSE(connections.profileOf(1).has_value());
    EXPECT_EQ(connections.windowOf("b"), 2u);
    EXPECT_TRUE(connections.reserve("a", 1));
}

TEST_P(RemoteServer, EditsWithoutRiskingTheOriginal)
{
    const std::string path = joinPath(folder, "precio.php");
    const auto local = std::filesystem::temp_directory_path() / ("ce-editar-" + std::to_string(::getpid()));
    const auto content = [&] {
        std::ifstream input(local, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto put = [&](const std::string &text) { std::ofstream(local, std::ios::binary) << text; };
    const auto files = [&] {
        std::vector<Entry> entries;
        EXPECT_TRUE(session->list(folder, entries, cancel));
        return entries.size();
    };

    ASSERT_TRUE(upload(path, "10 €\r\n"));
    ASSERT_TRUE(session->setMode(path, 0640, cancel));
    FileStamp stamp;
    ASSERT_TRUE(editor::remote::download(*session, path, local.string(), stamp, cancel));
    EXPECT_EQ(content(), "10 €\r\n");
    FileState state;
    ASSERT_TRUE(inspect(*session, path, stamp, state, cancel));
    EXPECT_EQ(state, stamp.modified ? FileState::Unchanged : FileState::Unverifiable);

    put("12 € y más\r\n");
    FileStamp after;
    const Status saved = editor::remote::upload(*session, local.string(), path, after, cancel);
    ASSERT_TRUE(saved) << saved.detail;
    // Mismos permisos y ningún temporal.
    EXPECT_EQ(after.mode, stamp.mode);
    EXPECT_EQ(files(), 1u);
    ASSERT_TRUE(editor::remote::download(*session, path, local.string(), stamp, cancel));
    EXPECT_EQ(content(), "12 € y más\r\n");

    ASSERT_TRUE(upload(path, "cambiado por fuera"));
    ASSERT_TRUE(inspect(*session, path, stamp, state, cancel));
    EXPECT_EQ(state, FileState::Changed);

    // Si no se puede leer lo local, el original queda como estaba.
    std::filesystem::remove(local);
    EXPECT_FALSE(editor::remote::upload(*session, local.string(), path, after, cancel));
    EXPECT_FALSE(editor::remote::download(*session, joinPath(folder, "no-esta"), local.string(), stamp, cancel));
    EXPECT_FALSE(std::filesystem::exists(local));
    EXPECT_EQ(files(), 1u);

    ASSERT_TRUE(session->removeFile(path, cancel));
    ASSERT_TRUE(inspect(*session, path, stamp, state, cancel));
    EXPECT_EQ(state, FileState::Missing);
    put("nuevo");
    EXPECT_TRUE(editor::remote::upload(*session, local.string(), path, after, cancel));
    std::filesystem::remove(local);
}

TEST_P(RemoteServer, KeepsPermissionsWhenRecreatingADeletedFile)
{
    const std::string path = at("secreto.env");
    const auto local = std::filesystem::temp_directory_path() / ("ce-borrado-" + std::to_string(::getpid()));
    ASSERT_TRUE(upload(path, "clave"));
    ASSERT_TRUE(session->setMode(path, 0600, cancel));
    std::shared_ptr<Session> other = makeSession(server);
    ASSERT_TRUE(other->connect(cancel));
    editor::remote::OpenFile file(std::make_shared<editor::remote::Browser>(other), path, local.string());
    ASSERT_TRUE(file.fetch());
    ASSERT_TRUE(file.snapshot());
    ASSERT_TRUE(session->removeFile(path, cancel));

    FileState state;
    ASSERT_TRUE(file.publish(false, state));
    EXPECT_EQ(state, FileState::Missing);
    const Status recreated = file.publish(true, state);
    ASSERT_TRUE(recreated) << recreated.detail;
    Entry entry;
    ASSERT_TRUE(session->stat(path, entry, cancel));
    ASSERT_TRUE(entry.mode.has_value());
    EXPECT_EQ(*entry.mode & 0777, 0600u);
    std::filesystem::remove(local);
}

TEST_P(RemoteServer, LeavesTheOriginalInAReadOnlyFolder)
{
    const std::string closed = at("cerrada");
    const std::string path = joinPath(closed, "a.txt");
    const auto local = std::filesystem::temp_directory_path() / ("ce-cerrada-" + std::to_string(::getpid()));
    ASSERT_TRUE(session->makeDirectory(closed, cancel));
    ASSERT_TRUE(upload(path, "original"));
    ASSERT_TRUE(session->setMode(closed, 0500, cancel));
    std::ofstream(local, std::ios::binary) << "nuevo";

    FileStamp after;
    const Status status = editor::remote::upload(*session, local.string(), path, after, cancel);
    EXPECT_EQ(status.error, Error::Denied) << status.detail;
    EXPECT_EQ(download(path), "original");

    EXPECT_TRUE(session->setMode(closed, 0700, cancel));
    EXPECT_TRUE(session->removeFile(path, cancel));
    EXPECT_TRUE(session->removeDirectory(closed, cancel));
    std::filesystem::remove(local);
}

TEST_P(RemoteServer, TransfersInBatches)
{
    namespace fs = std::filesystem;
    const fs::path here = fs::temp_directory_path() / ("ce-lote-" + std::to_string(::getpid()));
    fs::create_directories(here / "bajada");
    std::ofstream(here / "uno.txt", std::ios::binary) << "uno";
    std::ofstream(here / "dos.txt", std::ios::binary) << "dos-dos";
    ASSERT_TRUE(upload(at("dos.txt"), "viejo"));
    FileInfo source, destination;

    Transfer up(session->another(), Transfer::Direction::Upload,
                {{(here / "uno.txt").string(), at("uno.txt")}, {(here / "dos.txt").string(), at("dos.txt")}});
    ASSERT_TRUE(up.check(source, destination));
    EXPECT_EQ(source.size, 3u);
    EXPECT_FALSE(destination.exists);
    Status status = up.copy();
    ASSERT_TRUE(status) << status.detail;
    EXPECT_EQ(up.done(), 3u);
    up.next();
    ASSERT_TRUE(up.check(source, destination));
    EXPECT_TRUE(destination.exists);
    EXPECT_EQ(destination.size, 5u);
    status = up.copy();
    ASSERT_TRUE(status) << status.detail;
    up.next();
    EXPECT_TRUE(up.finished());
    EXPECT_EQ(download(at("uno.txt")), "uno");
    EXPECT_EQ(download(at("dos.txt")), "dos-dos");

    const fs::path target = here / "bajada" / "dos.txt";
    std::ofstream(target) << "local";
    fs::permissions(target, fs::perms::owner_read | fs::perms::owner_write);
    // Un «.part» ajeno junto al destino no se toca.
    std::ofstream(target.string() + ".part") << "ajeno";
    Transfer down(session->another(), Transfer::Direction::Download, {{target.string(), at("dos.txt")}});
    ASSERT_TRUE(down.check(source, destination));
    EXPECT_TRUE(destination.exists);
    ASSERT_TRUE(down.copy());
    EXPECT_EQ(fs::file_size(target), 7u);
    EXPECT_EQ(fs::status(target).permissions(), fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_TRUE(fs::exists(target.string() + ".part"));
    EXPECT_EQ(std::distance(fs::directory_iterator(here / "bajada"), fs::directory_iterator()), 2);

    // Cancelado: ni destino a medias ni temporales, en los dos sentidos.
    const auto files = [&] {
        std::vector<Entry> entries;
        EXPECT_TRUE(session->list(folder, entries, cancel));
        return entries.size();
    };
    const std::size_t before = files();
    Transfer stopped(session->another(), Transfer::Direction::Upload, {{(here / "uno.txt").string(), at("tres")}});
    stopped.cancel();
    EXPECT_EQ(stopped.copy().error, Error::Cancelled);
    EXPECT_EQ(files(), before);

    Transfer missing(session->another(), Transfer::Direction::Download,
                     {{(here / "no").string(), at("no-esta")}});
    EXPECT_EQ(missing.check(source, destination).error, Error::NotFound);
    ASSERT_TRUE(session->makeDirectory(at("carpeta"), cancel));
    Transfer over(session->another(), Transfer::Direction::Upload, {{(here / "uno.txt").string(), at("carpeta")}});
    ASSERT_TRUE(over.check(source, destination));
    EXPECT_TRUE(destination.folder);
    EXPECT_FALSE(over.copy());
    EXPECT_TRUE(session->removeDirectory(at("carpeta"), cancel));
    fs::remove_all(here);
}

TEST_P(RemoteServer, CreatesRenamesDuplicatesAndDeletesWithoutOverwriting)
{
    using Kind = Operation::Kind;
    const std::shared_ptr<Browser> browser = std::make_shared<Browser>(std::shared_ptr<Session>(session->another()));
    const auto run = [&](Kind kind, const std::string &path, const std::string &target = {}) {
        return Operation(browser, kind, path, target).run().error;
    };
    EXPECT_EQ(run(Kind::NewFolder, at("año nuevo")), Error::None);
    EXPECT_EQ(run(Kind::NewFile, at("index.php")), Error::None);
    EXPECT_EQ(run(Kind::NewFile, at("index.php")), Error::Exists);
    EXPECT_EQ(run(Kind::NewFolder, at("año nuevo")), Error::Exists);
    ASSERT_TRUE(upload(at("index.php"), "<?php $precio = 1;"));
    EXPECT_EQ(run(Kind::Duplicate, at("index.php"), at("index_01_abril.php")), Error::None);
    EXPECT_EQ(download(at("index_01_abril.php")), "<?php $precio = 1;");
    ASSERT_TRUE(upload(at("index.php"), "otro"));
    EXPECT_EQ(run(Kind::Duplicate, at("index.php"), at("index_01_abril.php")), Error::Exists);
    EXPECT_EQ(download(at("index_01_abril.php")), "<?php $precio = 1;");
    EXPECT_EQ(run(Kind::Rename, at("index.php"), at("index_01_abril.php")), Error::Exists);
    EXPECT_EQ(run(Kind::Rename, at("index.php"), at("año nuevo/.htaccess")), Error::None);
    EXPECT_EQ(download(at("año nuevo/.htaccess")), "otro");
    EXPECT_EQ(run(Kind::Rename, at("año nuevo"), at("viejo")), Error::None);
    EXPECT_EQ(run(Kind::NewFile, at("viejo/..")), Error::InvalidName);
    EXPECT_EQ(run(Kind::Delete, at("viejo/.htaccess")), Error::None);
    EXPECT_EQ(run(Kind::Delete, at("index_01_abril.php")), Error::None);
    EXPECT_TRUE(session->removeDirectory(at("viejo"), cancel));
}

TEST(Remote, SelectsTheNameWithoutItsExtension)
{
    EXPECT_EQ(stemLength("index.php"), 5u);
    EXPECT_EQ(stemLength("copia.tar.gz"), 9u);
    EXPECT_EQ(stemLength(".htaccess"), 9u);
    EXPECT_EQ(stemLength("LICENSE"), 7u);
}

TEST_P(RemoteServer, TransfersWholeFolders)
{
    namespace fs = std::filesystem;
    const fs::path here = fs::temp_directory_path() / ("ce-carpeta-" + std::to_string(::getpid()));
    fs::remove_all(here);
    fs::create_directories(here / "sitio" / "img" / "vacia");
    fs::create_directories(here / "bajada");
    std::ofstream(here / "sitio" / ".htaccess") << "oculto";
    std::ofstream(here / "sitio" / "img" / "foto.txt") << "foto";
    fs::create_symlink(here / "sitio" / ".htaccess", here / "sitio" / "enlace");
    const auto run = [](Transfer &transfer) {
        ASSERT_TRUE(transfer.scan());
        transfer.apply();
        FileInfo source, destination;
        while (!transfer.finished()) {
            Status status = transfer.check(source, destination);
            ASSERT_TRUE(status) << transfer.item().remote << ' ' << status.detail;
            status = transfer.copy();
            ASSERT_TRUE(status) << transfer.item().remote << ' ' << status.detail;
            transfer.next();
        }
    };

    Transfer up(session->another(), Transfer::Direction::Upload, {{(here / "sitio").string(), at("sitio")}});
    run(up);
    EXPECT_TRUE(up.hasFolders());
    EXPECT_EQ(up.shownCount(), 2u);
    EXPECT_EQ(up.skipped().size(), 1u);
    EXPECT_TRUE(up.missing().empty());
    EXPECT_EQ(download(at("sitio/.htaccess")), "oculto");
    EXPECT_EQ(download(at("sitio/img/foto.txt")), "foto");

    // Sobre lo ya subido se combina: lo que solo está en el destino se queda.
    ASSERT_TRUE(upload(at("sitio/propio.txt"), "propio"));
    Transfer again(session->another(), Transfer::Direction::Upload, {{(here / "sitio").string(), at("sitio")}});
    run(again);
    EXPECT_EQ(download(at("sitio/propio.txt")), "propio");

    const fs::path target = here / "bajada" / "sitio";
    Transfer down(session->another(), Transfer::Direction::Download, {{target.string(), at("sitio")}});
    run(down);
    EXPECT_TRUE(fs::is_directory(target / "img" / "vacia"));
    EXPECT_EQ(fs::file_size(target / "img" / "foto.txt"), 4u);
    EXPECT_EQ(fs::file_size(target / "propio.txt"), 6u);

    // Si una carpeta falla, se salta lo que llevaba dentro y se nombra.
    fs::remove_all(target / "img");
    std::ofstream(target / "img") << "archivo";
    Transfer blocked(session->another(), Transfer::Direction::Download, {{target.string(), at("sitio")}});
    ASSERT_TRUE(blocked.scan());
    blocked.apply();
    FileInfo source, destination;
    while (!blocked.finished()) {
        const bool failed = !blocked.check(source, destination) || !blocked.copy();
        blocked.next(failed);
    }
    EXPECT_EQ(blocked.missing(), std::vector<std::string>{at("sitio/img/foto.txt")});

    for (const char *file : {"sitio/img/foto.txt", "sitio/.htaccess", "sitio/propio.txt"})
        EXPECT_TRUE(session->removeFile(at(file), cancel));
    for (const char *directory : {"sitio/img/vacia", "sitio/img", "sitio"})
        EXPECT_TRUE(session->removeDirectory(at(directory), cancel));
    fs::remove_all(here);
}

TEST(Remote, SaysWhichFileIsNewerOnlyWithBothDates)
{
    FileInfo old{true, false, 1, 10}, recent{true, false, 1, 20}, undated{true, false, 1, std::nullopt};
    EXPECT_EQ(newerSide(recent, old), 1);
    EXPECT_EQ(newerSide(old, recent), -1);
    EXPECT_EQ(newerSide(old, old), 0);
    EXPECT_EQ(newerSide(old, undated), 0);
}

TEST_P(RemoteServer, BrowsesAsATree)
{
    Profile profile = sample("x", server.user.c_str());
    profile.protocol = server.protocol;
    profile.host = server.host;
    profile.port = server.port;
    profile.fingerprint = server.fingerprint;
    // La prueba de perfiles usa los certificados del sistema: el del servidor de ensayo no está.
    if (server.protocol == Protocol::Ftps)
        GTEST_SKIP();
    ASSERT_TRUE(session->makeDirectory(at("arbol"), cancel));
    ASSERT_TRUE(session->makeDirectory(at("arbol/b"), cancel));
    ASSERT_TRUE(session->makeDirectory(at("arbol/b/c"), cancel));
    ASSERT_TRUE(upload(at("arbol/a.txt"), "a"));
    ASSERT_TRUE(upload(at("arbol/.oculto"), "o"));
    profile.path = at("arbol");
    TestResult result = testConnection(profile, server.password, cancel);
    ASSERT_TRUE(result.session) << result.status.detail;
    Tree tree(std::make_shared<Browser>(result.session), result.folder, result.entries);
    const auto names = [&] {
        std::string text;
        for (const TreeRow &row : tree.rows())
            text += std::to_string(row.depth) + row.name + " ";
        return text;
    };
    // La carpeta conectada encabeza el árbol, abierta; dentro, carpetas primero y con los ocultos a la vista.
    EXPECT_EQ(names(), "0arbol 1b 1.oculto 1a.txt ");

    const std::string b = at("arbol/b"), c = at("arbol/b/c");
    ASSERT_TRUE(tree.toggle(b));
    TreeLoad first(tree, b);
    EXPECT_EQ(tree.rows()[2].kind, TreeRow::Kind::Loading);
    ASSERT_TRUE(first.run());
    first.apply(tree);
    ASSERT_TRUE(tree.toggle(c));
    TreeLoad second(tree, c);
    ASSERT_TRUE(second.run());
    second.apply(tree);
    // «c» no tiene nada: lleva su fila de aviso.
    EXPECT_EQ(names(), "0arbol 1b 2c 3 1.oculto 1a.txt ");

    // Una rama trae lo ya leído, no despliega nada en el árbol y al irse no corta la conexión.
    {
        std::unique_ptr<Tree> branch = tree.branch(b);
        EXPECT_TRUE(branch->listed(b));
        ASSERT_EQ(branch->rows().size(), 2u);
        EXPECT_EQ(branch->rows()[1].name, "c");
        EXPECT_FALSE(branch->rows()[1].expanded);
        EXPECT_FALSE(tree.branch(c + "/no")->listed(c + "/no"));
    }
    std::vector<Entry> entries;
    EXPECT_TRUE(tree.browser()->list(b, entries));

    // Plegar olvida lo desplegado dentro y no vuelve a leer.
    EXPECT_FALSE(tree.toggle(b));
    EXPECT_FALSE(tree.toggle(b));
    EXPECT_FALSE(tree.expanded(c));

    // Actualizar todo ve lo nuevo y conserva lo desplegado.
    ASSERT_TRUE(upload(at("arbol/b/nuevo"), "n"));
    TreeLoad all(tree, tree.root());
    EXPECT_TRUE(tree.refreshing());
    ASSERT_TRUE(all.run());
    all.apply(tree);
    EXPECT_FALSE(tree.refreshing());
    EXPECT_EQ(names(), "0arbol 1b 2c 2nuevo 1.oculto 1a.txt ");

    // Una carpeta que ya no está se informa y queda sin desplegar.
    ASSERT_TRUE(session->removeDirectory(c, cancel));
    ASSERT_FALSE(tree.expanded(c));
    ASSERT_TRUE(tree.toggle(c));
    TreeLoad gone(tree, c);
    EXPECT_FALSE(gone.run());
    gone.apply(tree);
    EXPECT_FALSE(tree.expanded(c));

    // Plegar la carpeta conectada deja solo su fila y olvida lo desplegado dentro.
    EXPECT_FALSE(tree.toggle(tree.root()));
    EXPECT_EQ(names(), "0arbol ");
    EXPECT_FALSE(tree.expanded(b));
    EXPECT_FALSE(tree.toggle(tree.root()));
    EXPECT_EQ(names(), "0arbol 1b 1.oculto 1a.txt ");

    // La limpieza común solo quita archivos: las carpetas se quitan aquí, de dentro afuera.
    for (const char *file : {"arbol/a.txt", "arbol/.oculto", "arbol/b/nuevo"})
        EXPECT_TRUE(session->removeFile(at(file), cancel));
    for (const char *directory : {"arbol/b", "arbol"})
        EXPECT_TRUE(session->removeDirectory(at(directory), cancel));
}
