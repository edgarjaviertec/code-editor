#include "editor/Document.hpp"
#include "editor/Syntax.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>

using editor::Document;
using editor::Syntax;
using editor::SyntaxSpan;
using editor::SyntaxStyle;
using editor::TextPosition;

namespace {

SyntaxSpan span(int start, int length, SyntaxStyle style)
{
    return {start, length, static_cast<std::uint32_t>(style)};
}

std::vector<SyntaxSpan> spans(const Document &document, int line)
{
    const auto view = document.syntaxSpans(line);
    return {view.begin(), view.end()};
}

void select(Document &document, TextPosition start, TextPosition end)
{
    document.setSelections({{{end, start}}, 0});
}

void compareWithFresh(const Document &document, int first, int last)
{
    Syntax fresh;
    fresh.setLanguage("cpp");
    for (int i = first; i < last; ++i)
        EXPECT_EQ(spans(document, i), fresh.spans(document.buffer(), i)) << "Línea " << i;
}

}

TEST(SyntaxTest, MultilineComment)
{
    Document document("int x; /* inicio\ntexto\n*/ int y;\nreturn y;");
    document.setFile({"ejemplo.cpp"});
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{span(0, 5, SyntaxStyle::Comment)}));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Comment), span(3, 3, SyntaxStyle::Type),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Keyword)}));

    select(document, {2, 0}, {2, 2});
    ASSERT_TRUE(document.insertText(""));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 9, SyntaxStyle::Comment)}));
    compareWithFresh(document, 0, document.buffer().lineCount());

    ASSERT_TRUE(document.insertText("*/"));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Keyword)}));
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 9, SyntaxStyle::Comment)}));
    ASSERT_TRUE(document.redo());
    compareWithFresh(document, 0, document.buffer().lineCount());
}

TEST(SyntaxTest, Recovery)
{
    Document partial("int a;\nint b;\nint c;\nint d;");
    partial.setFile({"parcial.cpp"});
    ASSERT_FALSE(spans(partial, 3).empty());
    select(partial, {1, 0}, {1, 0});
    ASSERT_TRUE(partial.insertText("/*"));
    EXPECT_EQ(spans(partial, 1), (std::vector<SyntaxSpan>{span(0, 8, SyntaxStyle::Comment)}));
    // Una edición anterior no puede hacer converger un recorrido que aún está a medias.
    select(partial, {0, 0}, {0, 0});
    ASSERT_TRUE(partial.insertText(" "));
    EXPECT_EQ(spans(partial, 3), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Comment)}));

    Document document("/*\na\n*/ int b;\nint c;\n/*\nd\n*/ return;\nint e;");
    document.setFile({"ejemplo.hpp"});
    compareWithFresh(document, 0, document.buffer().lineCount());

    // Dos ediciones estructurales en el mismo lote, con líneas conocidas entre ambas.
    document.setSelections({{{{2, 2}, {2, 0}}, {{6, 2}, {6, 0}}}, 1});
    ASSERT_TRUE(document.insertText("*/\n/*"));
    compareWithFresh(document, 6, document.buffer().lineCount());
    compareWithFresh(document, 0, document.buffer().lineCount());
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, document.buffer().lineCount());
    ASSERT_TRUE(document.redo());
    compareWithFresh(document, 0, document.buffer().lineCount());

    // Buscar primero fuera de la zona editada también descubre las líneas sin estado previo.
    std::mt19937 random(2026);
    constexpr std::string_view edits[] = {"", "/*", "*/", "\n", "int x;\n", "/*\n*/", "\"a\\\"b\""};
    for (int attempt = 0; attempt < 160; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        int first = static_cast<int>(random() % buffer.lineCount());
        int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        const auto firstSize = buffer.line(first).size();
        const auto lastSize = buffer.line(last).size();
        select(document, {first, static_cast<int>(random() % (firstSize + 1))},
                         {last, static_cast<int>(random() % (lastSize + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0) {
            const int end = buffer.lineCount();
            compareWithFresh(document, end - 1, end);
            compareWithFresh(document, 0, end);
        }
    }
}

TEST(SyntaxTest, StylesAndFileExtension)
{
    Document document("😀int f() { return 42; }\nñint TRUE nullptr\n# include <stdio.h>\n\"a\\n\"");
    EXPECT_TRUE(spans(document, 0).empty());
    document.setFile({"ejemplo.CPP"});
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(4, 3, SyntaxStyle::Type), span(8, 1, SyntaxStyle::Function),
        span(14, 6, SyntaxStyle::Keyword), span(21, 2, SyntaxStyle::Number),
    }));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{span(11, 7, SyntaxStyle::Constant)}));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(0, 9, SyntaxStyle::Preprocessor), span(10, 9, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::String), span(2, 2, SyntaxStyle::Escape), span(4, 1, SyntaxStyle::String),
    }));
    document.setFile({"ejemplo.txt"});
    EXPECT_TRUE(spans(document, 0).empty());
    document.setFile({"ejemplo.c"});
    EXPECT_FALSE(spans(document, 0).empty());
    EXPECT_EQ(document.revision(), 0u);
    EXPECT_FALSE(document.modified());
    EXPECT_FALSE(document.undo());
}

TEST(SyntaxTest, LimitsKeepTextEditable)
{
    std::string longLine;
    for (std::size_t i = 0; i < Syntax::maxLineUnits - 4; ++i)
        longLine += "é";
    Document document("int " + longLine + "\n/*\n" + std::string(Syntax::maxLineUnits, ' ') + "*/\nint x;");
    document.setFile({"límites.c"});
    EXPECT_FALSE(spans(document, 0).empty()); // Exactamente 20 000 unidades, más bytes UTF-8.
    EXPECT_TRUE(spans(document, 2).empty());
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Type)}));
    select(document, {0, 4}, {0, 4});
    ASSERT_TRUE(document.insertText("x"));
    EXPECT_TRUE(spans(document, 0).empty());
    ASSERT_TRUE(document.undo());
    EXPECT_FALSE(spans(document, 0).empty());

    const std::string initial = "int x;\n" + std::string(Syntax::maxBytes - 7, ' ');
    Document large(initial);
    large.setFile({"grande.cpp"});
    EXPECT_EQ(large.buffer().byteSize(), Syntax::maxBytes);
    EXPECT_FALSE(spans(large, 0).empty());
    ASSERT_TRUE(large.insertText(" "));
    EXPECT_EQ(large.buffer().byteSize(), Syntax::maxBytes + 1);
    EXPECT_TRUE(spans(large, 0).empty());
    ASSERT_TRUE(large.undo());
    EXPECT_EQ(large.buffer().byteSize(), Syntax::maxBytes);
    EXPECT_FALSE(spans(large, 0).empty());
}
