#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using editor::EditorEngine;
using editor::FileError;
using editor::FileIO;

namespace {

/// Carpeta propia de cada prueba dentro de TMPDIR.
class Folder {
public:
    Folder()
    {
        std::string pattern = (fs::temp_directory_path() / "editor-test-XXXXXX").string();
        if (::mkdtemp(pattern.data()))
            path = fs::canonical(pattern);
    }
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    fs::path path;
};

void put(const fs::path &path, const std::string &bytes)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}

std::string get(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

int entries(const fs::path &folder)
{
    int count = 0;
    for ([[maybe_unused]] const auto &entry : fs::directory_iterator(folder))
        ++count;
    return count;
}

}

TEST(FileIOTest, AliasesBothWays)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    fs::create_directories(folder.path / "a");
    fs::create_directories(folder.path / "b");
    const fs::path real = folder.path / "a" / "main.cpp";
    const fs::path link = folder.path / "enlace.cpp";
    const fs::path other = folder.path / "b" / "main.cpp";
    put(real, "uno\n");
    put(other, "dos\n");
    fs::create_symlink(real, link);

    for (const auto &[first, second] : {std::pair{real, link}, std::pair{link, real}}) {
        EditorEngine engine;
        std::error_code ec;
        const auto id = engine.openFile(first, ec);
        ASSERT_FALSE(ec) << ec.message();
        EXPECT_EQ(engine.openFile(second, ec), id);
        EXPECT_EQ(engine.openFile(folder.path / "b" / ".." / "a" / "main.cpp", ec), id);
        EXPECT_EQ(engine.openFile(fs::relative(real), ec), id);
        EXPECT_NE(engine.openFile(other, ec), id);
    }

    // En volúmenes sin distinción de mayúsculas, la otra grafía es el mismo archivo.
    const fs::path upper = folder.path / "a" / "MAIN.cpp";
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(real, ec);
    EXPECT_EQ(engine.findOpen(upper).has_value(), fs::exists(upper));
    EXPECT_EQ(engine.findOpen(folder.path / "nuevo"), std::nullopt);

    // Guardar a través del enlace conserva el enlace.
    EditorEngine linked;
    const auto viaLink = linked.openFile(link, ec);
    ASSERT_TRUE(linked.document(viaLink)->insertText("x"));
    ASSERT_TRUE(linked.saveAs(viaLink, link, ec)) << ec.message();
    EXPECT_TRUE(fs::is_symlink(link));
    EXPECT_EQ(get(real), "xuno\n");

    // Y un enlace duro sigue compartiendo contenido.
    const fs::path hard = folder.path / "duro.cpp";
    fs::create_hard_link(real, hard);
    ASSERT_TRUE(linked.document(viaLink)->insertText("y"));
    ASSERT_TRUE(linked.saveAs(viaLink, link, ec)) << ec.message();
    EXPECT_EQ(get(hard), "xyuno\n");
    EXPECT_EQ(fs::hard_link_count(real), 2u);
    EXPECT_NE(id, 0u);
}

TEST(FileIOTest, SaveConflict)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "nota.txt";
    put(file, "original\n");

    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    editor::Document &document = *engine.document(id);
    ASSERT_TRUE(document.insertText("mío "));

    put(file, "cambio de fuera\n");
    EXPECT_FALSE(engine.saveAs(id, file, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    EXPECT_TRUE(document.modified());
    EXPECT_EQ(get(file), "cambio de fuera\n");
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(get(file), "mío original\n");

    fs::remove(file);
    EXPECT_FALSE(engine.saveAs(id, file, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    EXPECT_FALSE(fs::exists(file));
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();

    // «Guardar como» no pisa un archivo ajeno ni otro documento abierto.
    const fs::path other = folder.path / "otra.txt";
    put(other, "ajeno\n");
    EXPECT_FALSE(engine.saveAs(id, other, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    const auto second = engine.openFile(other, ec);
    EXPECT_FALSE(engine.saveAs(id, other, ec, true));
    EXPECT_EQ(ec, FileError::AlreadyOpen);
    EXPECT_EQ(get(other), "ajeno\n");
    EXPECT_TRUE(engine.close(second, false));

    ASSERT_TRUE(document.insertText("z"));
    EXPECT_FALSE(engine.close(id, false));
    // Como root los permisos no impiden nada.
    if (::geteuid() != 0) {
        ASSERT_EQ(::chmod(file.c_str(), 0400), 0);
        EXPECT_FALSE(engine.saveAs(id, file, ec));
        EXPECT_EQ(ec, std::errc::permission_denied);
        ASSERT_EQ(::chmod(file.c_str(), 0640), 0);

        ASSERT_EQ(::chmod(folder.path.c_str(), 0500), 0);
        EXPECT_FALSE(engine.saveAs(id, file, ec));
        EXPECT_EQ(ec, std::errc::permission_denied);
        ASSERT_EQ(::chmod(folder.path.c_str(), 0700), 0);
        EXPECT_TRUE(document.modified());
    }
    EXPECT_FALSE(engine.saveAs(id, folder.path / "no" / "hay.txt", ec));
    EXPECT_TRUE(ec);
    EXPECT_FALSE(engine.saveAs(id, folder.path, ec, true));
    EXPECT_EQ(ec, FileError::NotRegularFile);
    EXPECT_TRUE(engine.close(id, true));
    // No quedan temporales.
    EXPECT_EQ(entries(folder.path), 2);
}

TEST(FileIOTest, RoundTrip)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const std::string bom = "\xEF\xBB\xBF";
    const std::vector<std::string> samples = {
        "",           "a\nb\n",          "a\nb",           "a\r\nb\r\n",
        "a\r\nñ😀",   bom + "a\n",       bom + "a\r\nb",   "\n\n",
        "solo\rcr",   "a\r\nb\rc\r\n",
    };
    for (const std::string &sample : samples) {
        const fs::path in = folder.path / "entrada";
        const fs::path out = folder.path / "salida";
        put(in, sample);
        fs::remove(out);
        EditorEngine engine;
        std::error_code ec;
        const auto id = engine.openFile(in, ec);
        ASSERT_FALSE(ec) << ec.message();
        ASSERT_TRUE(engine.saveAs(id, out, ec)) << ec.message();
        EXPECT_EQ(get(out), sample);
    }

    const std::vector<std::pair<std::string, FileError>> rejected = {
        {std::string("a\0b", 3), FileError::Binary},
        {"\xC0\xAF", FileError::InvalidUtf8},
        {"a\r\nb\n", FileError::MixedLineEndings},
    };
    for (const auto &[bytes, reason] : rejected) {
        put(folder.path / "mala", bytes);
        std::error_code ec;
        FileIO::read(folder.path / "mala", ec);
        EXPECT_EQ(ec, reason);
    }
    std::error_code ec;
    FileIO::read(folder.path, ec);
    EXPECT_EQ(ec, FileError::NotRegularFile);

    // Los permisos sobreviven al reemplazo.
    const fs::path script = folder.path / "script.sh";
    put(script, "echo\n");
    ASSERT_EQ(::chmod(script.c_str(), 0751), 0);
    EditorEngine engine;
    const auto id = engine.openFile(script, ec);
    ASSERT_TRUE(engine.document(id)->insertText("#"));
    ASSERT_TRUE(engine.saveAs(id, script, ec)) << ec.message();
    struct stat info {};
    ASSERT_EQ(::stat(script.c_str(), &info), 0);
    EXPECT_EQ(info.st_mode & 07777, 0751u);
}
