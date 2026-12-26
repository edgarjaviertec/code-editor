#include "DragOut.h"

#include <gtest/gtest.h>

#include <algorithm>

#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

namespace remote = editor::remote;
namespace fs = std::filesystem;

namespace {

/// Solo lo que usa la carpeta virtual: listar, mirar y leer.
class FakeSession final : public remote::Session {
public:
    static remote::Entry entry(std::string name, remote::Entry::Type type, std::uint64_t size = 0)
    {
        remote::Entry result;
        result.name = std::move(name);
        result.type = type;
        result.size = size;
        return result;
    }

    remote::Status connect(const remote::CancelFlag &) override { return {}; }
    void disconnect() override {}
    std::string home() const override { return "/"; }
    std::unique_ptr<Session> another() const override { return std::make_unique<FakeSession>(); }
    remote::Status list(const std::string &, std::vector<remote::Entry> &entries, const remote::CancelFlag &) override
    {
        using Type = remote::Entry::Type;
        entries = {entry("a.txt", Type::File, 4), entry(".oculto", Type::File, 4), entry("vacia", Type::Directory),
                   entry("enlace", Type::Link), entry("corto.txt", Type::File, 99)};
        return {};
    }
    remote::Status stat(const std::string &path, remote::Entry &out, const remote::CancelFlag &) override
    {
        out = entry(remote::fileName(path), remote::Entry::Type::File, path.find("corto") != std::string::npos ? 99 : 4);
        return {};
    }
    remote::Status read(const std::string &path, const remote::Sink &sink, const remote::CancelFlag &cancel,
                        const remote::Progress &) override
    {
        if (path.find("lento") != std::string::npos) {
            // No termina hasta que lo cancelen.
            while (!cancel)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return {remote::Error::Cancelled};
        }
        if (path.find("oculto") != std::string::npos)
            return {remote::Error::Network};
        sink("hola", 4);
        return {};
    }
    remote::Status write(const std::string &, const remote::Source &, std::uint64_t, const remote::CancelFlag &,
                         const remote::Progress &) override { return {remote::Error::Unsupported}; }
    remote::Status makeDirectory(const std::string &, const remote::CancelFlag &) override { return {}; }
    remote::Status rename(const std::string &, const std::string &, bool, const remote::CancelFlag &) override { return {}; }
    remote::Status removeFile(const std::string &, const remote::CancelFlag &) override { return {}; }
    remote::Status removeDirectory(const std::string &, const remote::CancelFlag &) override { return {}; }
    remote::Status setMode(const std::string &, std::uint32_t, const remote::CancelFlag &) override { return {}; }
};

std::string content(const fs::path &path, bool &failed)
{
    std::ifstream file(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), {});
    failed = !file.is_open();
    return text;
}

}

TEST(DragOut, ServesAFolderAndNeverHandsOverACutFile)
{
    DragOut drag;
    const auto folder = drag.add(std::make_unique<FakeSession>(), "/sitio",
                                 FakeSession::entry("sitio", remote::Entry::Type::Directory), 1);
    if (!folder)
        GTEST_SKIP() << "sin FUSE";
    EXPECT_TRUE(drag.contains(*folder));
    std::vector<std::string> names;
    for (const auto &item : fs::directory_iterator(*folder))
        names.push_back(item.path().filename());
    std::sort(names.begin(), names.end());
    EXPECT_EQ(names, (std::vector<std::string>{".oculto", "a.txt", "corto.txt", "vacia"}));
    // El gestor copia estos permisos: sin escritura, lo copiado no se podría editar ni borrar.
    for (const char *name : {"a.txt", "vacia"})
        EXPECT_NE(fs::status(fs::path(*folder) / name).permissions() & fs::perms::owner_write, fs::perms::none) << name;
    bool failed = false;
    EXPECT_EQ(content(fs::path(*folder) / "a.txt", failed), "hola");
    EXPECT_FALSE(failed);
    // La descarga falla, o trae menos de lo anunciado: no se abre.
    content(fs::path(*folder) / ".oculto", failed);
    EXPECT_TRUE(failed);
    content(fs::path(*folder) / "corto.txt", failed);
    EXPECT_TRUE(failed);
    // Al cancelar se informa de lo que no llegó a copiarse.
    EXPECT_EQ(drag.cancel(1), (std::vector<std::string>{"/sitio/.oculto", "/sitio/corto.txt"}));
}

TEST(DragOut, ReportsWhatItCopiesToItsWindowAndCanCancelIt)
{
    DragOut drag;
    std::atomic<bool> announced = false;
    drag.onActivity = [&announced] { announced = true; };
    const auto file = drag.add(std::make_unique<FakeSession>(), "/lento",
                               FakeSession::entry("lento", remote::Entry::Type::File, 4), 7);
    if (!file)
        GTEST_SKIP() << "sin FUSE";
    EXPECT_FALSE(drag.active());
    bool failed = false;
    std::thread reader([&] { content(*file, failed); });
    std::optional<DragOut::Progress> shown;
    for (int i = 0; i < 300 && !shown; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        shown = drag.progress(7);
    }
    EXPECT_TRUE(announced);
    EXPECT_TRUE(drag.active());
    EXPECT_FALSE(drag.progress(8));
    EXPECT_TRUE(drag.copying(7));
    EXPECT_FALSE(drag.copying(8));
    EXPECT_TRUE(shown);
    if (shown) {
        EXPECT_EQ(shown->name, "lento");
        EXPECT_EQ(shown->file, 1u);
        EXPECT_EQ(shown->count, 1u);
        EXPECT_EQ(shown->total, 4u);
    }
    drag.cancel(7);
    reader.join();
    EXPECT_TRUE(failed);
    EXPECT_FALSE(drag.progress(7));
    EXPECT_FALSE(drag.active());
}
