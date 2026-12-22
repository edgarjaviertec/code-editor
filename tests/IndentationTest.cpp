#include "editor/Document.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

using editor::Document;
using editor::Indentation;
using editor::Selection;

namespace {

std::string content(const Document &document)
{
    const auto &buffer = document.buffer();
    const int last = buffer.lineCount() - 1;
    return buffer.text({{0, 0}, {last, static_cast<int>(buffer.line(last).size())}});
}

}

TEST(IndentationTest, DefaultsLikeSublime)
{
    Document document("uno\ndos\n");
    EXPECT_FALSE(document.indentation().insertSpaces);
    EXPECT_EQ(document.indentation().tabSize, 4);
    EXPECT_FALSE(document.detectIndentation());
}

TEST(IndentationTest, DetectsOnOpen)
{
    EXPECT_FALSE(Document("a\n\tb\n\tc\n\t\td\n").indentation().insertSpaces);

    const Document twoSpaces("a:\n  b:\n    c: 1\n    d: 2\n  e: 3\n");
    EXPECT_TRUE(twoSpaces.indentation().insertSpaces);
    EXPECT_EQ(twoSpaces.indentation().tabSize, 2);

    const Document fourSpaces("if (x) {\n    y();\n    if (z) {\n        w();\n    }\n}\n");
    EXPECT_TRUE(fourSpaces.indentation().insertSpaces);
    EXPECT_EQ(fourSpaces.indentation().tabSize, 4);

    // Con muy poca sangría no decide: queda el ajuste por defecto.
    EXPECT_EQ(Document("a\n  b\n").indentation(), Indentation{});
    // Un comentario « * » no cuenta como sangría.
    EXPECT_EQ(Document("/*\n * uno\n * dos\n * tres\n */\n").indentation(), Indentation{});
}

TEST(IndentationTest, DetectAgainKeepsSettingWhenUndecided)
{
    Document document("uno\n");
    document.setIndentation({true, 2});
    EXPECT_FALSE(document.detectIndentation());
    EXPECT_EQ(document.indentation(), (Indentation{true, 2}));
}

TEST(IndentationTest, TabSizeIsClamped)
{
    Document document("");
    document.setIndentation({true, 0});
    EXPECT_EQ(document.indentation().tabSize, 1);
    document.setIndentation({true, 99});
    EXPECT_EQ(document.indentation().tabSize, 8);
}

TEST(IndentationTest, IndentUsesTheSetting)
{
    Document document("uno\n\tdos\n    tres");
    document.setSelections({{Selection{{2, 2}, {0, 0}}}, 0});
    document.setIndentation({true, 2});
    ASSERT_TRUE(document.indent(false));
    EXPECT_EQ(content(document), "  uno\n  \tdos\n      tres");

    // Reducir quita una tabulación o hasta el ancho en espacios.
    ASSERT_TRUE(document.indent(true));
    EXPECT_EQ(content(document), "uno\n\tdos\n    tres");
    ASSERT_TRUE(document.indent(true));
    EXPECT_EQ(content(document), "uno\ndos\n  tres");

    document.setIndentation({false, 4});
    document.setSelections({{Selection{{2, 2}, {0, 0}}}, 0});
    ASSERT_TRUE(document.indent(false));
    EXPECT_EQ(content(document), "\tuno\n\tdos\n\t  tres");
}

TEST(IndentationTest, ConvertToSpacesOnlyTouchesTheIndentation)
{
    Document document("\tuno\t.\n\t\tdos\n  \ttres\nsin");
    document.setIndentation({false, 2});
    document.setSelections({{Selection{{0, 5}, {0, 5}}}, 0});
    ASSERT_TRUE(document.convertIndentation(true));
    EXPECT_EQ(content(document), "  uno\t.\n    dos\n    tres\nsin");
    EXPECT_TRUE(document.indentation().insertSpaces);
    // El cursor sigue en el mismo sitio del texto.
    EXPECT_EQ(document.selections().items[0].cursor.column, 6);

    // Una sola orden en el historial.
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "\tuno\t.\n\t\tdos\n  \ttres\nsin");
    EXPECT_EQ(document.selections().items[0].cursor.column, 5);
    EXPECT_FALSE(document.undo());
}

TEST(IndentationTest, ConvertToTabsCompressesWholeStops)
{
    Document document("        x\n      y\n  z\n\t w");
    document.setIndentation({true, 4});
    ASSERT_TRUE(document.convertIndentation(false));
    EXPECT_EQ(content(document), "\t\tx\n\t  y\n  z\n\t w");
    EXPECT_FALSE(document.indentation().insertSpaces);
    // Ya convertido: nada que hacer.
    EXPECT_FALSE(document.convertIndentation(false));
}

TEST(IndentationTest, ConvertChangesTheModeEvenWithoutTextChanges)
{
    Document document("uno\ndos");
    EXPECT_FALSE(document.convertIndentation(true));
    EXPECT_TRUE(document.indentation().insertSpaces);
    EXPECT_FALSE(document.modified());
}

namespace {

/// Pulsa Enter donde está «|» y devuelve el texto con «|» en la posición final del cursor.
std::string enter(std::string text, std::string_view language = "js", Indentation indentation = {true, 4},
                  bool autoIndent = true)
{
    const auto mark = text.find('|');
    text.erase(mark, 1);
    const auto lineStart = text.rfind('\n', mark == 0 ? 0 : mark - 1);
    const int line = static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(mark), '\n'));
    const int column = static_cast<int>(line == 0 ? mark : mark - lineStart - 1);

    Document document(text);
    document.setLanguage(language);
    document.setIndentation(indentation);
    document.setSelections({{Selection{{line, column}, {line, column}}}, 0});
    EXPECT_TRUE(document.insertNewline(autoIndent));

    const auto cursor = document.selections().items[0].cursor;
    std::string result = content(document);
    std::size_t at = 0;
    for (int i = 0; i < cursor.line; ++i)
        at = result.find('\n', at) + 1;
    result.insert(at + static_cast<std::size_t>(cursor.column), "|");
    return result;
}

}

TEST(IndentationTest, EnterAfterAnOpenerAddsALevel)
{
    EXPECT_EQ(enter("    if (ok) {|"), "    if (ok) {\n        |");
    EXPECT_EQ(enter("call(|a, b"), "call(\n    |a, b");
    EXPECT_EQ(enter("x = [|"), "x = [\n    |");
}

TEST(IndentationTest, EnterBetweenAPairOpensTheBlock)
{
    EXPECT_EQ(enter("if (ok) {|}"), "if (ok) {\n    |\n}");
    EXPECT_EQ(enter("    call(|);"), "    call(\n        |\n    );");
    EXPECT_EQ(enter("    const items = [|];"), "    const items = [\n        |\n    ];");
    // Un cierre que no corresponde no forma pareja.
    EXPECT_EQ(enter("a(|]"), "a(\n    |]");
}

TEST(IndentationTest, EnterUsesTheDocumentIndentation)
{
    EXPECT_EQ(enter("  a {|}", "js", {true, 2}), "  a {\n    |\n  }");
    EXPECT_EQ(enter("\ta {|}", "js", {false, 4}), "\ta {\n\t\t|\n\t}");
}

TEST(IndentationTest, EnterKeepsTheUsualBreakOutsideTheRules)
{
    EXPECT_EQ(enter("  a {|}", "js", {true, 4}, false), "  a {\n|}");
    EXPECT_EQ(enter("  a { |}"), "  a { \n  |}");
    EXPECT_EQ(enter("  a|"), "  a\n  |");
    EXPECT_EQ(enter("|{"), "\n|{");

    Document selected("  a {xx}");
    selected.setSelections({{Selection{{0, 7}, {0, 5}}}, 0});
    ASSERT_TRUE(selected.insertNewline(true));
    EXPECT_EQ(content(selected), "  a {\n  }");
}

TEST(IndentationTest, EnterIgnoresOpenersInCommentsAndStrings)
{
    EXPECT_EQ(enter("// if {|"), "// if {\n|");
    EXPECT_EQ(enter("/* {|} */"), "/* {\n|} */");
    EXPECT_EQ(enter("\"a{|\": 1", "json"), "\"a{\n|\": 1");
    EXPECT_EQ(enter("s = \"{|\""), "s = \"{\n|\"");
    EXPECT_EQ(enter("s = '\\{|'"), "s = '\\{\n|'");
    EXPECT_EQ(enter("# a {|", "php"), "# a {\n    |");
    EXPECT_EQ(enter("<?php # a {|", "php"), "<?php # a {\n|");
    // La interpolación de una plantilla es código.
    EXPECT_EQ(enter("s = `${|}`"), "s = `${\n    |\n}`");
    // En texto plano no hay contexto que consultar.
    EXPECT_EQ(enter("// {|", ""), "// {\n    |");
}

TEST(IndentationTest, EnterCountsColumnsInBytes)
{
    EXPECT_EQ(enter("añ😀 = {|}"), "añ😀 = {\n    |\n}");
}

TEST(IndentationTest, EnterOpensAnHtmlElement)
{
    for (const auto *language : {"html", "php"}) {
        EXPECT_EQ(enter("    <div class=\"producto\">|</div>", language),
                  "    <div class=\"producto\">\n        |\n    </div>");
        EXPECT_EQ(enter("<section>|", language), "<section>\n    |");
        EXPECT_EQ(enter("<div title=\"a > b\">|</div>", language), "<div title=\"a > b\">\n    |\n</div>");
        EXPECT_EQ(enter("<DIV>|</div >", language), "<DIV>\n    |\n</div >");
        // Un cierre que no corresponde no forma pareja.
        EXPECT_EQ(enter("<div>|</span>", language), "<div>\n    |</span>");
        EXPECT_EQ(enter("<script>|</script>", language), "<script>\n    |\n</script>");
        EXPECT_EQ(enter("<style>|</style>", language), "<style>\n    |\n</style>");
    }
}

TEST(IndentationTest, EnterKeepsTheLevelAfterTagsWithoutContent)
{
    for (const auto *text : {"  <br>|", "  <BR>|", "  <br/>|", "  <img src=\"foto.jpg\">|", "  <input>|",
                             "  <componente />|", "  </div>|", "  <!DOCTYPE html>|", "  <!-- <div>|",
                             "  a >|", "  <div title=\"a >|"}) {
        std::string expected(text);
        expected.insert(expected.size() - 1, "\n  ");
        EXPECT_EQ(enter(text, "html"), expected);
    }
}

TEST(IndentationTest, EnterFindsATagSplitAcrossLines)
{
    EXPECT_EQ(enter("  <div\n      class=\"a\">|</div>", "html"),
              "  <div\n      class=\"a\">\n      |\n  </div>");
    EXPECT_EQ(enter("  <img\n      src=\"a\">|", "html"), "  <img\n      src=\"a\">\n  |");
}

TEST(IndentationTest, EnterDistinguishesPhpFromItsTemplate)
{
    EXPECT_EQ(enter("<div class=\"<?php echo $c ?>\">|</div>", "php"),
              "<div class=\"<?php echo $c ?>\">\n    |\n</div>");
    EXPECT_EQ(enter("<?php if ($activo) {|} ?>", "php"), "<?php if ($activo) {\n    |\n} ?>");
    EXPECT_EQ(enter("<?php $s = '<div>|';", "php"), "<?php $s = '<div>\n|';");
    EXPECT_EQ(enter("<?php echo $nombre; ?>|", "php"), "<?php echo $nombre; ?>\n|");
    EXPECT_EQ(enter("<?php $a->|", "php"), "<?php $a->\n|");
}

TEST(IndentationTest, EnterAppliesTagRulesOnlyToMarkup)
{
    EXPECT_EQ(enter("<div>|", ""), "<div>\n|");
    EXPECT_EQ(enter("s = \"<div>|\"", "js"), "s = \"<div>\n|\"");
    EXPECT_EQ(enter("<script>\n  if (a >|\n</script>", "html"), "<script>\n  if (a >\n  |\n</script>");
}

namespace {

/// Teclea «}» donde está «|», como «enter».
std::string brace(std::string text, std::string_view language = "js", Indentation indentation = {true, 4})
{
    const auto mark = text.find('|');
    text.erase(mark, 1);
    const int line = static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(mark), '\n'));
    const int column = static_cast<int>(line == 0 ? mark : mark - text.rfind('\n', mark - 1) - 1);

    Document document(text);
    document.setLanguage(language);
    document.setIndentation(indentation);
    document.setSelections({{Selection{{line, column}, {line, column}}}, 0});
    EXPECT_TRUE(document.typeClosingBrace());

    const auto cursor = document.selections().items[0].cursor;
    std::string result = content(document);
    std::size_t at = 0;
    for (int i = 0; i < cursor.line; ++i)
        at = result.find('\n', at) + 1;
    result.insert(at + static_cast<std::size_t>(cursor.column), "|");
    return result;
}

}

TEST(IndentationTest, ClosingBraceRemovesOneLevel)
{
    EXPECT_EQ(brace("a {\n        |"), "a {\n    }|");
    EXPECT_EQ(brace("    |resto"), "}|resto");
    EXPECT_EQ(brace("\t\t|", "js", {false, 4}), "\t}|");
    EXPECT_EQ(brace("    |", "js", {true, 2}), "  }|");
    // Sangría parcial: se retira lo que haya, sin pasar de un nivel.
    EXPECT_EQ(brace("  |"), "}|");
    EXPECT_EQ(brace("      |"), "  }|");
    EXPECT_EQ(brace("\t  |"), "\t}|");
    // Lo que queda a la derecha del cursor no cuenta.
    EXPECT_EQ(brace("    |    x"), "}|    x");
}

TEST(IndentationTest, ClosingBraceIsLiteralOutsideTheRule)
{
    EXPECT_EQ(brace("|"), "}|");
    EXPECT_EQ(brace("    a |"), "    a }|");
    EXPECT_EQ(brace("/*\n    |"), "/*\n    }|");
    EXPECT_EQ(brace("s = `\n    |`"), "s = `\n    }|`");
    EXPECT_EQ(brace("<!--\n    |", "html"), "<!--\n    }|");
}

TEST(IndentationTest, ClosingBraceIsOneUndoStep)
{
    Document document("a {\n    ");
    document.setIndentation({true, 4});
    const editor::Selections before{{Selection{{1, 4}, {1, 4}}}, 0};
    document.setSelections(before);
    ASSERT_TRUE(document.typeClosingBrace());
    const auto after = document.selections();
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "a {\n    ");
    EXPECT_EQ(document.selections(), before);
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(content(document), "a {\n}");
    EXPECT_EQ(document.selections(), after);

    // Pegada, conserva la sangría.
    ASSERT_TRUE(document.undo());
    ASSERT_TRUE(document.insertText("}"));
    EXPECT_EQ(content(document), "a {\n    }");
}
