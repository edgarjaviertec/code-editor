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

void compareWithFresh(const Document &document, int first, int last, std::string_view language = "cpp")
{
    Syntax fresh;
    fresh.setLanguage(language);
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

TEST(SyntaxTest, HtmlTags)
{
    Document document("<a href=\"x\">hola &amp; <!-- c --></a>\n<!DOCTYPE html>\n<p>\xF0\x9F\x98\x80 &lt;</p>\n<![CDATA[ x ]]>");
    document.setFile({"index.html"});
    ASSERT_EQ(document.language(), "html");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Tag), span(3, 4, SyntaxStyle::Attribute), span(8, 1, SyntaxStyle::String),
        span(9, 2, SyntaxStyle::String), span(11, 1, SyntaxStyle::Tag), span(17, 5, SyntaxStyle::Escape),
        span(23, 4, SyntaxStyle::Comment), span(27, 6, SyntaxStyle::Comment), span(33, 3, SyntaxStyle::Tag),
        span(36, 1, SyntaxStyle::Tag),
    }));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 9, SyntaxStyle::Tag), span(10, 4, SyntaxStyle::Attribute), span(14, 1, SyntaxStyle::Tag),
    }));
    // Las posiciones son bytes UTF-8: el emoji ocupa cuatro.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Tag), span(2, 1, SyntaxStyle::Tag), span(8, 4, SyntaxStyle::Escape),
        span(12, 3, SyntaxStyle::Tag), span(15, 1, SyntaxStyle::Tag),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{
        span(0, 9, SyntaxStyle::String), span(9, 6, SyntaxStyle::String),
    }));
    // Un & sin ; cercano no es una entidad.
    Document loose("a & b &no-semicolon");
    loose.setLanguage("html");
    EXPECT_TRUE(spans(loose, 0).empty());
}

TEST(SyntaxTest, HtmlSpansSeveralLines)
{
    Document document("<div\n  class=\"a\n b\"\n>texto\n<!-- a\nb\n-->x");
    document.setLanguage("html");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{span(0, 4, SyntaxStyle::Tag)}));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(2, 5, SyntaxStyle::Attribute), span(8, 1, SyntaxStyle::String), span(9, 1, SyntaxStyle::String),
    }));
    // La cadena del atributo sigue abierta en la línea siguiente.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::String)}));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 1, SyntaxStyle::Tag)}));
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 4, SyntaxStyle::Comment), span(4, 2, SyntaxStyle::Comment),
    }));
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{span(0, 1, SyntaxStyle::Comment)}));
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Comment)}));
}

TEST(SyntaxTest, HtmlRecovery)
{
    Document document("<p>uno</p>\n<!-- a\nb -->\n<div class=\"x\">\n  <span>y</span>\n</div>");
    document.setFile({"pagina.htm"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");

    // Quitar el cierre del comentario pinta el resto como comentario; ponerlo lo deja como estaba.
    select(document, {2, 2}, {2, 5});
    ASSERT_TRUE(document.insertText(""));
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Comment)}));
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");
    ASSERT_TRUE(document.insertText("-->"));
    EXPECT_EQ(spans(document, 5).front().style, static_cast<std::uint32_t>(SyntaxStyle::Tag));
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");

    std::mt19937 random(2027);
    constexpr std::string_view edits[] = {"", "<!--", "-->", "\n", "<p>", "</p>", "\"", "'", ">", "<![CDATA[", "]]>", "&amp;"};
    for (int attempt = 0; attempt < 200; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        const int first = static_cast<int>(random() % buffer.lineCount());
        const int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        select(document, {first, static_cast<int>(random() % (buffer.line(first).size() + 1))},
                         {last, static_cast<int>(random() % (buffer.line(last).size() + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0)
            compareWithFresh(document, 0, buffer.lineCount(), "html");
    }
}

TEST(SyntaxTest, HtmlExtensionsAndLanguageChange)
{
    EXPECT_EQ(Syntax::languageForExtension(".html"), "html");
    EXPECT_EQ(Syntax::languageForExtension(".HTM"), "html");
    EXPECT_EQ(Syntax::languageForExtension(".htm"), "html");
    // Fuera de lo previsto: .phtml e .inc no se reconocen.
    EXPECT_EQ(Syntax::languageForExtension(".phtml"), "");
    EXPECT_EQ(Syntax::languageForExtension(".inc"), "");

    // Cambiar de HTML a C++ en el mismo texto vuelve a resaltar desde cero con el otro lenguaje.
    Document document("<p>/* x */</p>");
    document.setLanguage("html");
    EXPECT_EQ(spans(document, 0).front().style, static_cast<std::uint32_t>(SyntaxStyle::Tag));
    ASSERT_TRUE(document.setLanguage("cpp"));
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{span(3, 7, SyntaxStyle::Comment)}));
    ASSERT_TRUE(document.setLanguage(""));
    EXPECT_TRUE(spans(document, 0).empty());
}

TEST(SyntaxTest, StyleCountCoversEveryStyle)
{
    // Las vistas dimensionan su paleta con Count: cada estilo nuevo necesita su color.
    EXPECT_EQ(static_cast<int>(SyntaxStyle::Count), 15);
}
