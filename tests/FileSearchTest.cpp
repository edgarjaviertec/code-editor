#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/FileSearch.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
using editor::ContentFile;
using editor::EditorEngine;
using editor::FileSearch;
using editor::Searcher;

namespace {

class Folder {
public:
    Folder()
    {
        std::string pattern = (fs::temp_directory_path() / "editor-search-XXXXXX").string();
        if (::mkdtemp(pattern.data()))
            path = fs::canonical(pattern);
    }
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    void add(const std::string &name, const std::string &content) const
    {
        fs::create_directories((path / name).parent_path());
        std::ofstream(path / name, std::ios::binary) << content;
    }
    fs::path path;
};

void addSample(const Folder &folder)
{
    folder.add("app/profile.php", "<?php\n// user activo\n$user = getUser($userId);\necho \"user\";\n");
    folder.add("notes.md", "# Directorio\n\nLa variable `$user` identifica la cuenta.\n"
                           "La función `getUsers` devuelve una colección `UserList`.\n");
    folder.add("public/app.js", "// USER\nconst user = getUser();\n");
    folder.add("public/index.html", "<!doctype html>\n<!-- user -->\n<p data-role=\"user\">User</p>\n");
    folder.add("vendor/demo/list.php",
               "<?php\nfunction getUsers(array $items) {\n    return array_column($items, 'username', 'userId');\n}\n");
    folder.add("views/card.php", "<!-- User profile -->\n<div class=\"user-card\"><?= $userName ?></div>\n");
}

struct Outcome {
    std::vector<ContentFile> files;
    editor::ContentTotals totals;
};

Outcome run(FileSearch::Request request)
{
    FileSearch search(std::move(request), std::make_shared<std::atomic_bool>(false));
    Outcome outcome;
    while (!search.advance(3)) {
        if (!search.valid())
            break;
        for (auto &file : search.take())
            outcome.files.push_back(std::move(file));
    }
    for (auto &file : search.take())
        outcome.files.push_back(std::move(file));
    outcome.totals = search.totals();
    return outcome;
}

Outcome run(const fs::path &root, const std::string &pattern, Searcher::Options options = {})
{
    return run({{root}, pattern, options, {}, FileSearch::kDefaultRows});
}

void expectTotals(const Outcome &outcome, std::size_t matches, std::size_t files, std::size_t lines)
{
    EXPECT_EQ(outcome.totals.matches, matches);
    EXPECT_EQ(outcome.totals.files, files);
    EXPECT_EQ(outcome.totals.lines, lines);
}

}

TEST(FileSearchTest, CountsMatchesFilesAndLinesInTheSample)
{
    Folder folder;
    addSample(folder);
    expectTotals(run(folder.path, "user"), 20, 6, 13);
    Searcher::Options options;
    options.caseSensitive = true;
    expectTotals(run(folder.path, "user", options), 12, 6, 9);
    options = {};
    options.wholeWords = true;
    expectTotals(run(folder.path, "user", options), 11, 5, 10);
    options = {};
    options.regularExpression = true;
    expectTotals(run(folder.path, R"(\$(user)(\w*))", options), 4, 3, 3);
    expectTotals(run(folder.path / "public", "user"), 6, 2, 4);
    expectTotals(run(folder.path / "vendor", "user"), 3, 1, 2);
}

TEST(FileSearchTest, ReportsOneRowPerLineWithEveryRange)
{
    Folder folder;
    folder.add("app/profile.php", "<?php\n// otro\n$user = getUser($userId);\n");
    const Outcome outcome = run(folder.path, "user");
    ASSERT_EQ(outcome.files.size(), 1u);
    EXPECT_EQ(outcome.files[0].relative, "app/profile.php");
    ASSERT_EQ(outcome.files[0].rows.size(), 1u);
    const auto &row = outcome.files[0].rows[0];
    EXPECT_EQ(row.line, 2);
    EXPECT_EQ(row.ranges, (std::vector<std::pair<int, int>>{{1, 5}, {11, 15}, {17, 21}}));
}

TEST(FileSearchTest, HighlightsRowsWithWhatComesBefore)
{
    Folder folder;
    folder.add("a.php", "<?php\n/*\nreturn user\n*/\nreturn user;\n");
    const Outcome outcome = run(folder.path, "user");
    ASSERT_EQ(outcome.files.size(), 1u);
    ASSERT_EQ(outcome.files[0].rows.size(), 2u);
    const auto style = [](const editor::ContentRow &row, int column) {
        for (const editor::SyntaxSpan &span : row.spans) {
            if (span.start <= column && column < span.start + span.length)
                return span.style;
        }
        return std::uint32_t{0};
    };
    EXPECT_EQ(style(outcome.files[0].rows[0], 0), static_cast<std::uint32_t>(editor::SyntaxStyle::Comment));
    EXPECT_EQ(style(outcome.files[0].rows[1], 0), static_cast<std::uint32_t>(editor::SyntaxStyle::Keyword));
}

TEST(FileSearchTest, RejectsAnInvalidPattern)
{
    Folder folder;
    addSample(folder);
    Searcher::Options options;
    options.regularExpression = true;
    FileSearch search({{folder.path}, "(user", options, {}, 200}, nullptr);
    EXPECT_FALSE(search.valid());
    EXPECT_TRUE(search.advance(100));
    EXPECT_TRUE(search.take().empty());
}

TEST(FileSearchTest, FindsAMatchPastTheHundredthFile)
{
    Folder folder;
    for (int i = 0; i < 150; ++i)
        folder.add("f" + std::to_string(1000 + i) + ".txt", i == 149 ? "aguja\n" : "paja\n");
    expectTotals(run(folder.path, "aguja"), 1, 1, 1);
}

TEST(FileSearchTest, SkipsGitNodeModulesAndBinaries)
{
    Folder folder;
    folder.add("a.txt", "user\n");
    folder.add(".git/config", "user\n");
    folder.add("node_modules/lib/index.js", "user\n");
    folder.add("image.bin", std::string("user\0user", 9));
    folder.add(".env", "user\n");
    const Outcome outcome = run(folder.path, "user");
    expectTotals(outcome, 2, 2, 2);
    EXPECT_EQ(outcome.totals.binary, 1u);
    // Pedida expresamente, la carpeta se recorre.
    expectTotals(run(folder.path / "node_modules" / "lib", "user"), 1, 1, 1);
}

TEST(FileSearchTest, VisitsOverlappingRootsAndLinksOnlyOnce)
{
    Folder folder;
    Folder outside;
    folder.add("sub/a.txt", "user\n");
    outside.add("b.txt", "user\n");
    fs::create_symlink(folder.path / "sub" / "a.txt", folder.path / "again.txt");
    fs::create_symlink(outside.path / "b.txt", folder.path / "outside.txt");
    fs::create_directory_symlink(outside.path, folder.path / "elsewhere");
    expectTotals(run({{folder.path, folder.path / "sub"}, "user", {}, {}, 200}), 1, 1, 1);
}

TEST(FileSearchTest, ReadsUtf16CrlfAndEmoji)
{
    Folder folder;
    folder.add("wide.txt", std::string("\xFF\xFEu\0s\0e\0r\0\r\0\n\0", 14));
    folder.add("emoji.txt", "\xF0\x9F\x99\x82 user\r\nfin\r\n");
    const Outcome outcome = run(folder.path, "user");
    expectTotals(outcome, 2, 2, 2);
    for (const ContentFile &file : outcome.files) {
        if (file.relative == "emoji.txt")
            EXPECT_EQ(file.rows[0].ranges[0].first, 5);
    }
}

TEST(FileSearchTest, CountsWhatItCannotRead)
{
    Folder folder;
    folder.add("mixed.txt", "user\r\nuser\n");
    folder.add("locked.txt", "user\n");
    fs::permissions(folder.path / "locked.txt", fs::perms::none);
    const Outcome outcome = run(folder.path, "user");
    fs::permissions(folder.path / "locked.txt", fs::perms::owner_all);
    if (::geteuid() != 0)
        EXPECT_EQ(outcome.totals.unreadable, 2u);
}

TEST(FileSearchTest, KeepsAFragmentOfAMinifiedLine)
{
    Folder folder;
    std::string line;
    for (int i = 0; i < 200; ++i)
        line += "ñ";
    line += "user";
    line += std::string(1000, 'x') + "user";
    folder.add("min.js", line);
    const Outcome outcome = run(folder.path, "user");
    expectTotals(outcome, 2, 1, 1);
    const auto &row = outcome.files[0].rows[0];
    EXPECT_LE(row.snippet.size(), 240u);
    ASSERT_EQ(row.ranges.size(), 1u);
    EXPECT_EQ(row.ranges[0].first, 400);
    EXPECT_EQ(row.snippet.substr(static_cast<std::size_t>(400 - row.snippetStart), 4), "user");
    // El tramo empieza en una frontera de carácter.
    EXPECT_EQ(row.snippet.substr(0, 2), "ñ");
}

TEST(FileSearchTest, LimitsRowsButCountsEverything)
{
    Folder folder;
    std::string content;
    for (int i = 0; i < 250; ++i)
        content += "user user\n";
    folder.add("dense.txt", content);
    const Outcome outcome = run(folder.path, "user");
    expectTotals(outcome, 500, 1, 250);
    EXPECT_EQ(outcome.totals.rows, 200u);
}

TEST(FileSearchTest, PausesWhenTheRowsAreFullAndResumesWithoutRepeating)
{
    Folder folder;
    for (int file = 0; file < 5; ++file)
        folder.add(std::to_string(file) + ".txt", "zeta\nzeta\n");
    FileSearch::Request request;
    request.roots = {folder.path};
    request.pattern = "zeta";
    request.maxRows = 4;
    request.pauseAtMaxRows = true;
    FileSearch search(std::move(request), std::make_shared<std::atomic_bool>(false));
    EXPECT_FALSE(search.advance(1000));
    EXPECT_TRUE(search.paused());
    EXPECT_EQ(search.totals().matches, 4u);
    EXPECT_EQ(search.totals().files, 2u);
    search.resume();
    EXPECT_TRUE(search.advance(1000));
    EXPECT_FALSE(search.paused());
    EXPECT_EQ(search.totals().matches, 10u);
    EXPECT_EQ(search.totals().files, 5u);
    EXPECT_EQ(search.totals().rows, 4u);
}

TEST(FileSearchTest, TheQuickDiscardKeepsCaseAndWordOptions)
{
    Folder folder;
    folder.add("a.txt", "Árbol arbolado\n");
    const auto matches = [&folder](const std::string &pattern, Searcher::Options options) {
        FileSearch::Request request;
        request.roots = {folder.path};
        request.pattern = pattern;
        request.options = options;
        return run(std::move(request)).totals.matches;
    };
    Searcher::Options caseless, exact, words, regex;
    exact.caseSensitive = true;
    words.wholeWords = true;
    regex.regularExpression = true;
    EXPECT_EQ(matches("árbol", caseless), 1u);
    EXPECT_EQ(matches("árbol", exact), 0u);
    EXPECT_EQ(matches("ARBOLADO", words), 1u);
    EXPECT_EQ(matches("arbol", words), 0u);
    EXPECT_EQ(matches("^árbol", regex), 1u);
}

TEST(FileSearchTest, PrefersUnsavedTextAndSurvivesClosingTheTab)
{
    Folder folder;
    addSample(folder);
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(folder.path / "app/profile.php", ec);
    ASSERT_NE(id, 0u) << ec.message();
    EXPECT_TRUE(engine.unsavedTexts().empty());
    auto *document = engine.document(id);
    document->setSelections({{{{3, 10}, {3, 6}}}, 0});
    ASSERT_TRUE(document->insertText("perfil"));

    FileSearch search({{folder.path}, "user", {}, engine.unsavedTexts(), 200},
                      std::make_shared<std::atomic_bool>(false));
    search.advance(1);
    ASSERT_TRUE(engine.close(id, true));
    while (!search.advance(4)) {
    }
    EXPECT_EQ(search.totals().matches, 19u);
    EXPECT_EQ(search.totals().files, 6u);
    EXPECT_EQ(search.totals().lines, 12u);
}

TEST(FileSearchTest, SearchesAnUnsavedDocumentWhoseFileWasDeleted)
{
    Folder folder;
    folder.add("a.txt", "nada\n");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(folder.path / "a.txt", ec);
    ASSERT_TRUE(engine.document(id)->insertText("user "));
    fs::remove(folder.path / "a.txt");
    expectTotals(run({{folder.path}, "user", {}, engine.unsavedTexts(), 200}), 1, 1, 1);
}

TEST(FileSearchTest, StopsWhenCancelled)
{
    Folder folder;
    addSample(folder);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    FileSearch search({{folder.path}, "user", {}, {}, 200}, cancelled);
    search.advance(1);
    cancelled->store(true);
    EXPECT_FALSE(search.advance(1000));
    EXPECT_TRUE(search.take().empty());
}

TEST(FileSearchTest, FiltersByFileNameMask)
{
    Folder folder;
    addSample(folder);
    const auto masked = [&folder](const std::string &mask) {
        FileSearch::Request request{{folder.path}, "user", {}, {}, FileSearch::kDefaultRows};
        request.mask = mask;
        return run(std::move(request));
    };
    expectTotals(masked("*.php"), 11, 3, 7);
    expectTotals(masked(" *.md , *.js "), 6, 2, 4);
    expectTotals(masked("!*.php"), 9, 3, 6);
    expectTotals(masked("*.php,!list.php"), 8, 2, 5);
    expectTotals(masked("*.css"), 0, 0, 0);
    expectTotals(masked(" , ! "), 20, 6, 13);
    expectTotals(masked("car?.php"), 3, 1, 2);
    expectTotals(masked("[c]ard.php"), 0, 0, 0);
    // Como en PhpStorm: la máscara no distingue mayúsculas.
    expectTotals(masked("*.PHP"), 11, 3, 7);
    expectTotals(masked("*.php,!LIST.php"), 8, 2, 5);
}

TEST(FileSearchTest, ListsExtensionsByFrequency)
{
    Folder folder;
    addSample(folder);
    const std::atomic_bool never{false};
    const auto found = editor::fileExtensions({folder.path}, never);
    ASSERT_GE(found.size(), 2u);
    EXPECT_EQ(found.front(), "*.php");
    EXPECT_EQ(std::count(found.begin(), found.end(), "*.md"), 1);
    EXPECT_TRUE(editor::fileExtensions({}, never).empty());
}
