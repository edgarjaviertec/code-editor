#include "editor/Document.hpp"

#include <gtest/gtest.h>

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
