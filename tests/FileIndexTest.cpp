#include "editor/FileIndex.hpp"
#include "editor/Workspace.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
using editor::FileHit;
using editor::FileIndex;
using editor::Workspace;

namespace {

class Folder {
public:
    Folder()
    {
        std::string pattern = (fs::temp_directory_path() / "editor-index-XXXXXX").string();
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

void makeFile(const fs::path &path)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
}

const std::atomic_bool keepGoing{false};

void runAll(FileIndex &index)
{
    while (!index.advance(8, keepGoing)) {
    }
}

std::vector<std::string> relatives(const std::vector<FileHit> &hits)
{
    std::vector<std::string> result;
    for (const FileHit &hit : hits)
        result.push_back(hit.relative);
    return result;
}

}

// La raíz nunca se expandió en el árbol: el índice la recorre por su cuenta.
TEST(FileIndexTest, CollapsedRoot)
{
    Folder folder;
    makeFile(folder.path / "a/b/c/d/e/f/deep.txt");
    Workspace workspace;
    std::error_code ec;
    workspace.addRoot(folder.path, ec);
    ASSERT_EQ(workspace.rows().size(), 1u);

    FileIndex index;
    index.start(workspace.roots());
    runAll(index);
    EXPECT_TRUE(index.complete());
    EXPECT_EQ(workspace.rows().size(), 1u);
    const auto hits = index.top("deep", 10);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0].relative, "a/b/c/d/e/f/deep.txt");
    EXPECT_EQ(hits[0].path, folder.path / "a/b/c/d/e/f/deep.txt");
}

TEST(FileIndexTest, StaleGeneration)
{
    Folder folder;
    makeFile(folder.path / "one/x.txt");
    Workspace workspace;
    std::error_code ec;
    const auto root = workspace.addRoot(folder.path, ec);
    const std::uint64_t captured = workspace.revision();
    EXPECT_EQ(workspace.revision(), captured);
    std::error_code again;
    workspace.addRoot(folder.path, again);
    EXPECT_EQ(workspace.revision(), captured) << "una raíz repetida no cambia nada";

    workspace.refresh(root);
    EXPECT_NE(workspace.revision(), captured);
    const std::uint64_t afterRefresh = workspace.revision();
    ASSERT_TRUE(workspace.removeRoot(root));
    EXPECT_NE(workspace.revision(), afterRefresh);
    EXPECT_TRUE(workspace.roots().empty());
}

TEST(FileIndexTest, Ranking)
{
    Folder folder;
    for (const char *name : {"main.cpp", "src/main.cpp", "src/domain.cpp", "src/mainly/other.txt",
                             "docs/m_a_i_n.md", "Main.h", "x/y/readme_main.txt"})
        makeFile(folder.path / name);
    FileIndex index;
    index.start({folder.path});
    runAll(index);

    const auto hits = relatives(index.top("MAIN.cpp", 10));
    ASSERT_GE(hits.size(), 2u);
    // Nombre exacto: el más corto primero y después el desempate por ruta.
    EXPECT_EQ(hits[0], "main.cpp");
    EXPECT_EQ(hits[1], "src/main.cpp");

    const auto prefix = relatives(index.top("main", 10));
    // Prefijo del nombre antes que fragmento contiguo, subsecuencia y ruta.
    ASSERT_EQ(prefix.size(), 7u);
    EXPECT_EQ(prefix[0], "Main.h");
    EXPECT_EQ(prefix[1], "main.cpp");
    EXPECT_EQ(prefix[2], "src/main.cpp");
    EXPECT_EQ(prefix[3], "src/domain.cpp");
    EXPECT_EQ(prefix[4], "x/y/readme_main.txt");
    EXPECT_EQ(prefix[5], "docs/m_a_i_n.md");
    EXPECT_EQ(prefix[6], "src/mainly/other.txt");

    EXPECT_EQ(relatives(index.top("main", 2)).size(), 2u);
    // Coincidencia en la ruta y no en el nombre.
    EXPECT_EQ(relatives(index.top("mainly/oth", 5)), std::vector<std::string>{"src/mainly/other.txt"});
    EXPECT_TRUE(index.top("zzz", 5).empty());
    EXPECT_EQ(index.top("", 3).size(), 3u);
}

TEST(FileIndexTest, SameNameInTwoFolders)
{
    Folder folder;
    makeFile(folder.path / "alpha/main.cpp");
    makeFile(folder.path / "beta/main.cpp");
    FileIndex index;
    index.start({folder.path});
    runAll(index);
    const auto hits = relatives(index.top("main.cpp", 10));
    ASSERT_EQ(hits.size(), 2u);
    // Mismo nombre: gana la ruta más corta.
    EXPECT_EQ(hits[0], "beta/main.cpp");
    EXPECT_EQ(hits[1], "alpha/main.cpp");
}

TEST(FileIndexTest, AliasesAndOverlappingRootsAreDeduplicated)
{
    Folder folder;
    makeFile(folder.path / "alpha/main.cpp");
    makeFile(folder.path / "beta/main.cpp");
    fs::create_symlink(folder.path / "alpha/main.cpp", folder.path / "alias.cpp");
    fs::create_hard_link(folder.path / "beta/main.cpp", folder.path / "beta/copy.cpp");

    FileIndex index;
    // La raíz anidada y la repetida no duplican resultados.
    index.start({folder.path, folder.path / "alpha", folder.path});
    runAll(index);
    // Gana el primer alias recorrido: los archivos de una carpeta van antes que sus subcarpetas.
    EXPECT_EQ(index.size(), 2u);
    EXPECT_EQ(relatives(index.top("cpp", 10)), (std::vector<std::string>{"alias.cpp", "beta/copy.cpp"}));
}

TEST(FileIndexTest, PartialResultsAndCancel)
{
    Folder folder;
    makeFile(folder.path / "a/one.txt");
    makeFile(folder.path / "b/two.txt");
    FileIndex index;
    index.start({folder.path});
    EXPECT_FALSE(index.advance(1, keepGoing));
    EXPECT_FALSE(index.complete());
    EXPECT_TRUE(index.top("one", 5).empty());

    const std::atomic_bool stop{true};
    EXPECT_FALSE(index.advance(10, stop));
    EXPECT_FALSE(index.complete());
    EXPECT_TRUE(index.advance(10, keepGoing));
    EXPECT_EQ(index.top("two", 5).size(), 1u);
}

TEST(FileIndexTest, RemovedFileAndRestart)
{
    Folder folder;
    makeFile(folder.path / "gone.txt");
    makeFile(folder.path / "stay.txt");
    FileIndex index;
    index.start({folder.path});
    runAll(index);
    fs::remove(folder.path / "gone.txt");
    // El índice conserva la ruta vieja: quien acepta valida el archivo antes de abrirlo.
    EXPECT_EQ(index.top("gone", 5).size(), 1u);
    index.start({folder.path});
    runAll(index);
    EXPECT_TRUE(index.top("gone", 5).empty());
    EXPECT_EQ(index.top("stay", 5).size(), 1u);
}

TEST(FileIndexTest, UnreadableFolderIsSkipped)
{
    Folder folder;
    makeFile(folder.path / "open/seen.txt");
    makeFile(folder.path / "closed/hidden.txt");
    fs::permissions(folder.path / "closed", fs::perms::none);
    FileIndex index;
    index.start({folder.path});
    runAll(index);
    fs::permissions(folder.path / "closed", fs::perms::owner_all);
    EXPECT_EQ(index.top("seen", 5).size(), 1u);
    if (::geteuid() != 0)
        EXPECT_TRUE(index.top("hidden", 5).empty());
}
