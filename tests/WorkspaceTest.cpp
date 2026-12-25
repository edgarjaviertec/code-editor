#include "editor/Workspace.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
using editor::Listing;
using editor::NodeId;
using editor::Workspace;

namespace {

/// Carpeta propia de cada prueba dentro de TMPDIR.
class Folder {
public:
    Folder()
    {
        std::string pattern = (fs::temp_directory_path() / "editor-tree-XXXXXX").string();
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
    std::ofstream(path) << "x";
}

const std::atomic_bool keepGoing{false};

bool load(Workspace &workspace, NodeId node, std::uint64_t generation)
{
    for (const auto &row : workspace.rows()) {
        if (row.id == node)
            return workspace.accept(node, generation, Workspace::readChildren(row.path, keepGoing));
    }
    return false;
}

std::vector<std::string> names(const Workspace &workspace)
{
    std::vector<std::string> result;
    for (const auto &row : workspace.rows())
        result.push_back(std::string(static_cast<std::size_t>(row.depth), ' ') + row.path.filename().string());
    return result;
}

}

TEST(WorkspaceTest, LazyRoots)
{
    Folder folder;
    fs::create_directories(folder.path / "A/sub");
    fs::create_directory(folder.path / "B");
    makeFile(folder.path / "A/sub/deep");
    makeFile(folder.path / "A/b");
    makeFile(folder.path / "A/a");

    Workspace workspace;
    std::error_code ec;
    const NodeId a = workspace.addRoot(folder.path / "A", ec);
    const NodeId b = workspace.addRoot(folder.path / "B", ec);
    ASSERT_FALSE(ec);
    ASSERT_NE(a, 0u);
    ASSERT_NE(b, 0u);
    EXPECT_EQ(names(workspace), (std::vector<std::string>{"A", "B"}));

    const auto generation = workspace.expand(a);
    ASSERT_NE(generation, 0u);
    EXPECT_EQ(workspace.expand(a), 0u) << "en curso";
    ASSERT_TRUE(load(workspace, a, generation));
    // Carpetas primero; la subcarpeta queda sin leer.
    EXPECT_EQ(names(workspace), (std::vector<std::string>{"A", " sub", " a", " b", "B"}));

    // Vacía solo se sabe tras leerla.
    const auto nothing = workspace.expand(b);
    EXPECT_FALSE(workspace.rows().back().empty);
    ASSERT_TRUE(load(workspace, b, nothing));
    EXPECT_TRUE(workspace.rows().back().empty);
    EXPECT_FALSE(workspace.rows().front().empty);
    workspace.collapse(b);
    EXPECT_FALSE(workspace.rows().back().empty);

    workspace.collapse(a);
    EXPECT_EQ(names(workspace), (std::vector<std::string>{"A", "B"}));
    EXPECT_EQ(workspace.expand(a), 0u) << "ya estaba leída";
    EXPECT_EQ(workspace.rows().size(), 5u);
}

TEST(WorkspaceTest, StaleResult)
{
    Folder folder;
    makeFile(folder.path / "file");
    Workspace workspace;
    std::error_code ec;
    const NodeId old = workspace.addRoot(folder.path, ec);
    const auto oldGeneration = workspace.expand(old);
    const Listing late = Workspace::readChildren(folder.path, keepGoing);

    ASSERT_TRUE(workspace.removeRoot(old));
    EXPECT_FALSE(workspace.removeRoot(old));
    const NodeId again = workspace.addRoot(folder.path, ec);
    EXPECT_NE(again, old);
    const auto generation = workspace.expand(again);
    EXPECT_FALSE(workspace.accept(old, oldGeneration, late));
    EXPECT_FALSE(workspace.accept(again, oldGeneration, late));
    EXPECT_EQ(workspace.rows().size(), 1u);
    EXPECT_TRUE(workspace.accept(again, generation, late));
    EXPECT_EQ(workspace.rows().size(), 2u);
}

TEST(WorkspaceTest, CollapseAndRefreshInvalidatePendingReads)
{
    Folder folder;
    makeFile(folder.path / "one");
    Workspace workspace;
    std::error_code ec;
    const NodeId root = workspace.addRoot(folder.path, ec);
    const Listing listing = Workspace::readChildren(folder.path, keepGoing);

    auto generation = workspace.expand(root);
    workspace.collapse(root);
    EXPECT_FALSE(workspace.accept(root, generation, listing));
    generation = workspace.expand(root);
    workspace.refresh(root);
    EXPECT_FALSE(workspace.accept(root, generation, listing));
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    const NodeId child = workspace.rows().back().id;
    EXPECT_EQ(workspace.expand(child), 0u) << "un archivo no se expande";

    makeFile(folder.path / "two");
    workspace.refresh(root);
    EXPECT_FALSE(workspace.contains(child));
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    EXPECT_EQ(workspace.rows().size(), 3u);
}

TEST(WorkspaceTest, RootsAreCanonicalAndMayNest)
{
    Folder folder;
    fs::create_directory(folder.path / "inner");
    fs::create_directory_symlink(folder.path, folder.path / "inner/loop");
    makeFile(folder.path / "file");
    fs::create_symlink(folder.path / "file", folder.path / "link");
    fs::create_symlink(folder.path / "missing", folder.path / "broken");

    Workspace workspace;
    std::error_code ec;
    const NodeId outer = workspace.addRoot(folder.path, ec);
    EXPECT_EQ(workspace.addRoot(folder.path / "inner/loop", ec), outer);
    const NodeId inner = workspace.addRoot(folder.path / "inner", ec);
    EXPECT_NE(inner, outer);
    EXPECT_EQ(workspace.addRoot(folder.path / "file", ec), 0u);
    EXPECT_EQ(ec, std::errc::not_a_directory);
    EXPECT_EQ(workspace.addRoot(folder.path / "missing", ec), 0u);
    EXPECT_EQ(ec, std::errc::no_such_file_or_directory);

    ASSERT_TRUE(load(workspace, outer, workspace.expand(outer)));
    // El enlace a carpeta y el roto no se listan.
    EXPECT_EQ(names(workspace),
              (std::vector<std::string>{folder.path.filename().string(), " inner", " file", " link", "inner"}));
    // La carpeta anidada se expande por separado en cada raíz; vacía, no añade filas.
    const NodeId nested = workspace.rows()[1].id;
    ASSERT_TRUE(load(workspace, nested, workspace.expand(nested)));
    EXPECT_EQ(workspace.rows().size(), 5u);
    EXPECT_FALSE(workspace.rows().back().expanded);
    EXPECT_FALSE(workspace.removeRoot(nested)) << "no es una raíz";
}

TEST(WorkspaceTest, ReadFailuresAllowRetry)
{
    Folder folder;
    fs::create_directory(folder.path / "gone");
    Workspace workspace;
    std::error_code ec;
    const NodeId root = workspace.addRoot(folder.path / "gone", ec);
    fs::remove(folder.path / "gone");
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    EXPECT_EQ(workspace.rows().front().error, std::errc::no_such_file_or_directory);

    fs::create_directory(folder.path / "gone");
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    EXPECT_FALSE(workspace.rows().front().error);

    const std::atomic_bool cancelled{true};
    makeFile(folder.path / "gone/file");
    workspace.refresh(root);
    const auto generation = workspace.expand(root);
    ASSERT_TRUE(workspace.accept(root, generation,
                                 Workspace::readChildren(folder.path / "gone", cancelled)));
    EXPECT_FALSE(workspace.rows().front().error);
    EXPECT_NE(workspace.expand(root), 0u) << "cancelada: se puede volver a leer";
}

TEST(WorkspaceTest, PermissionDenied)
{
    if (::geteuid() == 0)
        GTEST_SKIP() << "root lee cualquier carpeta";
    Folder folder;
    fs::create_directory(folder.path / "closed");
    Workspace workspace;
    std::error_code ec;
    const NodeId root = workspace.addRoot(folder.path / "closed", ec);
    fs::permissions(folder.path / "closed", fs::perms::none);
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    EXPECT_EQ(workspace.rows().front().error, std::errc::permission_denied);
    fs::permissions(folder.path / "closed", fs::perms::owner_all);
    ASSERT_TRUE(load(workspace, root, workspace.expand(root)));
    EXPECT_FALSE(workspace.rows().front().error);
}
