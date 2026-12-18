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

TEST(SyntaxTest, CssRules)
{
    Document document("a.b:hover > #id, h1 {\n  color: #fff;\n  margin: -2.5em 10px !important;\n"
                      "  background: url(a;b.png) var(--x);\n}\n@media (min-width: 600px) {\n  p { --y: 1; }\n}\n");
    document.setFile({"estilo.css"});
    ASSERT_EQ(document.language(), "css");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 1, SyntaxStyle::Tag), span(1, 2, SyntaxStyle::Attribute), span(3, 6, SyntaxStyle::Type),
        span(12, 3, SyntaxStyle::Function), span(17, 2, SyntaxStyle::Tag),
    }));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(2, 5, SyntaxStyle::Property), span(9, 4, SyntaxStyle::Constant),
    }));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(2, 6, SyntaxStyle::Property), span(10, 6, SyntaxStyle::Number), span(17, 4, SyntaxStyle::Number),
        span(22, 10, SyntaxStyle::Keyword),
    }));
    // url(sin comillas) se toma entero: el «;» de dentro no termina la declaración.
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{
        span(2, 10, SyntaxStyle::Property), span(14, 3, SyntaxStyle::Function), span(18, 7, SyntaxStyle::String),
        span(27, 3, SyntaxStyle::Function), span(31, 3, SyntaxStyle::Variable),
    }));
    EXPECT_TRUE(spans(document, 4).empty());
    // Dentro de @media los bloques con selectores no son de propiedades; el anidado sí.
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{
        span(0, 6, SyntaxStyle::Keyword), span(19, 5, SyntaxStyle::Number),
    }));
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{
        span(2, 1, SyntaxStyle::Tag), span(6, 3, SyntaxStyle::Property), span(11, 1, SyntaxStyle::Number),
    }));
    EXPECT_TRUE(spans(document, 7).empty());
    // Tras cerrar todos los bloques se vuelve a leer como selector.
    document.setSelections({{{{8, 0}, {8, 0}}}, 0});
    ASSERT_TRUE(document.insertText("h2 { top: 0 }"));
    EXPECT_EQ(spans(document, 8), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Tag), span(5, 3, SyntaxStyle::Property), span(10, 1, SyntaxStyle::Number),
    }));
}

TEST(SyntaxTest, CssCommentsAndStrings)
{
    Document document("/* a\nb */ p { content: \"x\\\n y\"; }\n/* sin cerrar\nq { }");
    document.setLanguage("css");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Comment), span(2, 2, SyntaxStyle::Comment),
    }));
    EXPECT_EQ(spans(document, 1).front(), span(0, 4, SyntaxStyle::Comment));
    // Una cadena con «\» al final sigue en la línea siguiente.
    EXPECT_EQ(spans(document, 1).back().style, static_cast<std::uint32_t>(SyntaxStyle::Escape));
    EXPECT_EQ(spans(document, 2).front(), span(0, 3, SyntaxStyle::String));
    // Un comentario sin cerrar pinta el resto del archivo.
    EXPECT_EQ(spans(document, 3).front().style, static_cast<std::uint32_t>(SyntaxStyle::Comment));
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{span(0, 5, SyntaxStyle::Comment)}));
}

TEST(SyntaxTest, CssRecovery)
{
    Document document("body {\n  margin: 0;\n}\n/* nota */\n@media print {\n  a:hover { color: red; }\n}\n"
                      "p::after { content: 'x'; }\n");
    document.setFile({"web.css"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "css");

    // Quitar una llave cambia qué es selector y qué propiedad más abajo; ponerla lo restablece.
    select(document, {0, 5}, {0, 6});
    ASSERT_TRUE(document.insertText(""));
    compareWithFresh(document, 0, document.buffer().lineCount(), "css");
    ASSERT_TRUE(document.insertText("{"));
    compareWithFresh(document, 0, document.buffer().lineCount(), "css");

    std::mt19937 random(2028);
    constexpr std::string_view edits[] = {"", "{", "}", ";", ":", "/*", "*/", "\n", "\"", "'", "\\", "@media ", "#fff", "url(", ")"};
    for (int attempt = 0; attempt < 250; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        const int first = static_cast<int>(random() % buffer.lineCount());
        const int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        select(document, {first, static_cast<int>(random() % (buffer.line(first).size() + 1))},
                         {last, static_cast<int>(random() % (buffer.line(last).size() + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0)
            compareWithFresh(document, 0, buffer.lineCount(), "css");
    }
}

TEST(SyntaxTest, CssExtension)
{
    EXPECT_EQ(Syntax::languageForExtension(".css"), "css");
    EXPECT_EQ(Syntax::languageForExtension(".CSS"), "css");
    // SCSS y Less quedan fuera de la fase.
    EXPECT_EQ(Syntax::languageForExtension(".scss"), "");
    EXPECT_EQ(Syntax::languageForExtension(".less"), "");
}

TEST(SyntaxTest, JsTokens)
{
    Document document("const x = 10; // nota\n"
                      "function saludar(n) {\n"
                      "  return /ab+c/gi.test(n) ? \"x\" : 'y';\n"
                      "  const r = a / b / c;\n"
                      "var y = 0x1F + 1e-3 + .5 + 12n;\n"
                      "import { a as b } from \"m\";\n"
                      "x.set(1); obj.get = 2;");
    document.setFile({"app.js"});
    ASSERT_EQ(document.language(), "js");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Keyword), span(10, 2, SyntaxStyle::Number), span(14, 7, SyntaxStyle::Comment),
    }));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 8, SyntaxStyle::Keyword), span(9, 7, SyntaxStyle::Function),
    }));
    // Tras «return» el «/» abre una expresión regular; tras un identificador es una división.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(2, 6, SyntaxStyle::Keyword), span(9, 8, SyntaxStyle::Escape), span(18, 4, SyntaxStyle::Function),
        span(28, 3, SyntaxStyle::String), span(34, 3, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(2, 5, SyntaxStyle::Keyword)}));
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 3, SyntaxStyle::Keyword), span(8, 4, SyntaxStyle::Number), span(15, 4, SyntaxStyle::Number),
        span(22, 2, SyntaxStyle::Number), span(27, 3, SyntaxStyle::Number),
    }));
    // «as» y «from» son palabras clave solo donde lo piden; tras un punto son propiedades.
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{
        span(0, 6, SyntaxStyle::Keyword), span(11, 2, SyntaxStyle::Keyword), span(18, 4, SyntaxStyle::Keyword),
        span(23, 3, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{
        span(2, 3, SyntaxStyle::Function), span(6, 1, SyntaxStyle::Number), span(20, 1, SyntaxStyle::Number),
    }));
}

TEST(SyntaxTest, JsTemplatesAndStrings)
{
    Document document("  const t = `hola ${n + `!${m}`} fin`;\n"
                       "  const u = `a\nb ${x}\nc`;\n"
                       "x = 'ab\\\ncd'; y = 1;\n"
                       "/* abierto\nsigue */ z");
    document.setLanguage("js");
    // Las plantillas se anidan: el «}» que cierra cada ${ } vuelve al texto de la plantilla que la contiene.
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(2, 5, SyntaxStyle::Keyword), span(12, 6, SyntaxStyle::String), span(18, 2, SyntaxStyle::Escape),
        span(24, 2, SyntaxStyle::String), span(26, 2, SyntaxStyle::Escape), span(29, 1, SyntaxStyle::Escape),
        span(30, 1, SyntaxStyle::String), span(31, 1, SyntaxStyle::Escape), span(32, 5, SyntaxStyle::String),
    }));
    // Una plantilla abarca varias líneas.
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(2, 5, SyntaxStyle::Keyword), span(12, 2, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::String), span(2, 2, SyntaxStyle::Escape), span(5, 1, SyntaxStyle::Escape),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::String)}));
    // Una cadena con «\» al final sigue en la línea siguiente.
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(4, 3, SyntaxStyle::String), span(7, 1, SyntaxStyle::Escape),
    }));
    EXPECT_EQ(spans(document, 5).front(), span(0, 3, SyntaxStyle::String));
    EXPECT_EQ(spans(document, 6).front(), span(0, 2, SyntaxStyle::Comment));
    EXPECT_EQ(spans(document, 7).front(), span(0, 8, SyntaxStyle::Comment));
}

TEST(SyntaxTest, JsRecovery)
{
    Document document("const a = `x ${ {b: 1}.b } y`;\nfunction f() {\n  /* nota */\n  return `\n${g()}\n`;\n}\n"
                      "const r = /[/]x/.test('s');\n");
    document.setFile({"modulo.mjs"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "js");

    // Quitar y poner una comilla invertida cambia el resto del archivo; hay que volver a lo de antes.
    select(document, {0, 10}, {0, 11});
    ASSERT_TRUE(document.insertText(""));
    compareWithFresh(document, 0, document.buffer().lineCount(), "js");
    ASSERT_TRUE(document.insertText("`"));
    compareWithFresh(document, 0, document.buffer().lineCount(), "js");

    std::mt19937 random(2029);
    constexpr std::string_view edits[] = {"", "`", "${", "}", "{", "/*", "*/", "//", "\n", "\"", "'", "\\", "/", "x = 1"};
    for (int attempt = 0; attempt < 300; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        const int first = static_cast<int>(random() % buffer.lineCount());
        const int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        select(document, {first, static_cast<int>(random() % (buffer.line(first).size() + 1))},
                         {last, static_cast<int>(random() % (buffer.line(last).size() + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0)
            compareWithFresh(document, 0, buffer.lineCount(), "js");
    }
}

TEST(SyntaxTest, JsExtensions)
{
    for (const char *extension : {".js", ".mjs", ".cjs", ".jsx", ".JS"})
        EXPECT_EQ(Syntax::languageForExtension(extension), "js") << extension;
    // TypeScript queda fuera de la fase.
    EXPECT_EQ(Syntax::languageForExtension(".ts"), "");
}

TEST(SyntaxTest, JsonTokens)
{
    Document document("{\"a\": [1, -2.5e+3, true, null, \"x\\n\\u00e9\"], \"b\\\"c\": {}}\n"
                      "  \"k\"  : 1\n\"abc\n[tru, nulo, \"\"]");
    document.setFile({"datos.json"});
    ASSERT_EQ(document.language(), "json");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(1, 3, SyntaxStyle::Key), span(7, 1, SyntaxStyle::Number), span(10, 7, SyntaxStyle::Number),
        span(19, 4, SyntaxStyle::Constant), span(25, 4, SyntaxStyle::Constant),
        span(31, 2, SyntaxStyle::String), span(33, 2, SyntaxStyle::Escape), span(35, 6, SyntaxStyle::Escape),
        span(41, 1, SyntaxStyle::String), span(45, 6, SyntaxStyle::Key),
    }));
    // La clave se reconoce aunque haya espacios antes de los dos puntos.
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(2, 3, SyntaxStyle::Key), span(9, 1, SyntaxStyle::Number),
    }));
    // Una cadena sin cerrar termina con la línea; las palabras que no son literales no se destacan.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 4, SyntaxStyle::String)}));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(12, 2, SyntaxStyle::String)}));

    // Sin estado entre líneas: editar una no cambia las demás.
    select(document, {2, 0}, {2, 0});
    ASSERT_TRUE(document.insertText("\""));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::String)}));
    compareWithFresh(document, 0, document.buffer().lineCount(), "json");
}

TEST(SyntaxTest, HtmlScriptAndStyleBlocks)
{
    Document document("<script>\nconst x = 1; // c\n</script>\n<style>\na { color: #fff }\n</style>\n<p>hola</p>");
    document.setFile({"pagina.html"});
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{span(0, 7, SyntaxStyle::Tag), span(7, 1, SyntaxStyle::Tag)}));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Keyword), span(10, 1, SyntaxStyle::Number), span(13, 4, SyntaxStyle::Comment),
    }));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 8, SyntaxStyle::Tag), span(8, 1, SyntaxStyle::Tag)}));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Tag), span(6, 1, SyntaxStyle::Tag)}));
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 1, SyntaxStyle::Tag), span(4, 5, SyntaxStyle::Property), span(11, 4, SyntaxStyle::Constant),
    }));
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{span(0, 7, SyntaxStyle::Tag), span(7, 1, SyntaxStyle::Tag)}));
    // Tras el bloque vuelve a ser HTML.
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Tag), span(2, 1, SyntaxStyle::Tag), span(7, 3, SyntaxStyle::Tag), span(10, 1, SyntaxStyle::Tag),
    }));

    // El cierre corta aunque esté dentro de una cadena, como en un navegador, y el bloque puede empezar y
    // acabar en la misma línea que el resto del HTML.
    Document inline_("<script>var a = \"</script>\";</SCRIPT>");
    inline_.setLanguage("html");
    EXPECT_EQ(spans(inline_, 0), (std::vector<SyntaxSpan>{
        span(0, 7, SyntaxStyle::Tag), span(7, 1, SyntaxStyle::Tag), span(8, 3, SyntaxStyle::Keyword),
        span(16, 1, SyntaxStyle::String), span(17, 8, SyntaxStyle::Tag), span(25, 1, SyntaxStyle::Tag),
        span(28, 8, SyntaxStyle::Tag), span(36, 1, SyntaxStyle::Tag),
    }));
    // «</scripting>» no cierra: el nombre debe terminar ahí.
    Document longer("<script>\nlet a;\n</scripting>\nlet b;");
    longer.setLanguage("html");
    EXPECT_EQ(spans(longer, 3), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Keyword)}));
}

TEST(SyntaxTest, HtmlScriptTypes)
{
    Document document("<script type=\"application/ld+json\">\n{\"a\": 1}\n</script>\n"
                      "<script type='text/template'>\nconst x = 1;\n</script>\n"
                      "<script TYPE=\"module\">\nlet y;\n</script>\n"
                      "<script src=\"a.js\"></script>\n<p>x</p>");
    document.setLanguage("html");
    // application/ld+json: JSON.
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{span(1, 3, SyntaxStyle::Key), span(6, 1, SyntaxStyle::Number)}));
    // Un tipo desconocido se deja como texto.
    EXPECT_TRUE(spans(document, 4).empty());
    // module, y sin tipo, es JavaScript.
    EXPECT_EQ(spans(document, 7), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Keyword)}));
    // Un <script src> vacío cierra en la misma línea y lo siguiente es HTML.
    EXPECT_EQ(spans(document, 9).back(), span(27, 1, SyntaxStyle::Tag));
    EXPECT_EQ(spans(document, 10).front(), span(0, 2, SyntaxStyle::Tag));
    EXPECT_EQ(spans(document, 10).back(), span(7, 1, SyntaxStyle::Tag));
    // <script/> no abre un bloque.
    Document selfClosed("<script/>\nlet a;");
    selfClosed.setLanguage("html");
    EXPECT_TRUE(spans(selfClosed, 1).empty());
}

TEST(SyntaxTest, HtmlEmbeddedRecovery)
{
    Document document("<html>\n<style>\n/* a\n b */ p { color: red; }\n</style>\n<script>\nconst t = `x\n${y}`;\n"
                      "/* n */\n</script>\n<script type=\"application/json\">\n{\"k\": [1, 2]}\n</script>\n<p>fin</p>");
    document.setFile({"mezcla.html"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");

    // Un bloque sin cerrar pinta el resto del archivo como JavaScript; al cerrarlo, todo vuelve a su sitio.
    select(document, {9, 0}, {9, 9});
    ASSERT_TRUE(document.insertText(""));
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");
    EXPECT_FALSE(spans(document, 10).empty());
    ASSERT_TRUE(document.insertText("</script>"));
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, document.buffer().lineCount(), "html");

    std::mt19937 random(2030);
    constexpr std::string_view edits[] = {
        "", "<script>", "</script>", "<style>", "</style>", "<script type=\"application/json\">", "`", "${", "}",
        "/*", "*/", "\n", "\"", "'", ">", "<", "{", "type=\"x\"", "<!--", "-->",
    };
    for (int attempt = 0; attempt < 400; ++attempt) {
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

TEST(SyntaxTest, PhpTagsAndTokens)
{
    Document document(R"PHP(<h1>Hola</h1>
<?php echo $nombre; // fin ?> tras
<?PHP IF ($a) {} ?>
<?= $x ?>
<?php $a->list(); new Foo(); Foo::XY; ?>
<?php $s = "a ?> b"; ?>
<?php # nota ?> x)PHP");
    document.setFile({"index.php"});
    ASSERT_EQ(document.language(), "php");
    // Fuera de <?php … ?> el texto es HTML.
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 3, SyntaxStyle::Tag), span(3, 1, SyntaxStyle::Tag), span(8, 4, SyntaxStyle::Tag), span(12, 1, SyntaxStyle::Tag),
    }));
    // El ?> cierra también un comentario de línea; lo de después vuelve a ser texto.
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 4, SyntaxStyle::Keyword), span(11, 7, SyntaxStyle::Variable),
        span(20, 7, SyntaxStyle::Comment), span(27, 2, SyntaxStyle::Preprocessor),
    }));
    // Las palabras clave no distinguen mayúsculas.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 2, SyntaxStyle::Keyword), span(10, 2, SyntaxStyle::Variable),
        span(17, 2, SyntaxStyle::Preprocessor),
    }));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{
        span(0, 3, SyntaxStyle::Preprocessor), span(4, 2, SyntaxStyle::Variable), span(7, 2, SyntaxStyle::Preprocessor),
    }));
    // Tras -> «list» es un método; tras new, una clase; antes de :: también; en mayúsculas, una constante.
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 2, SyntaxStyle::Variable), span(10, 4, SyntaxStyle::Function),
        span(18, 3, SyntaxStyle::Keyword), span(22, 3, SyntaxStyle::Type), span(29, 3, SyntaxStyle::Type),
        span(34, 2, SyntaxStyle::Constant), span(38, 2, SyntaxStyle::Preprocessor),
    }));
    // Un ?> dentro de una cadena no cierra el bloque.
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 2, SyntaxStyle::Variable), span(11, 8, SyntaxStyle::String),
        span(21, 2, SyntaxStyle::Preprocessor),
    }));
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 7, SyntaxStyle::Comment), span(13, 2, SyntaxStyle::Preprocessor),
    }));
}

TEST(SyntaxTest, PhpCommentsFunctionsAndHeredoc)
{
    Document document(R"PHP(<?php
/**
 * Doc
 */
function sumar(int $a, $b = 0x1F): int {
    return $a + 1_000 + FOO_BAR + strlen("x{$b}\n");
}
$t = <<<EOT
Hola $n \t
EOT;
$u = <<<'RAW'
no $var
RAW;
?>)PHP");
    document.setLanguage("php");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{span(0, 5, SyntaxStyle::Preprocessor)}));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Comment)}));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Comment)}));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Comment)}));
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 8, SyntaxStyle::Keyword), span(9, 5, SyntaxStyle::Function), span(15, 3, SyntaxStyle::Type),
        span(19, 2, SyntaxStyle::Variable), span(23, 2, SyntaxStyle::Variable), span(28, 4, SyntaxStyle::Number),
        span(35, 3, SyntaxStyle::Type),
    }));
    // En una cadena entre comillas dobles se destacan la variable y el escape.
    EXPECT_EQ(spans(document, 5), (std::vector<SyntaxSpan>{
        span(4, 6, SyntaxStyle::Keyword), span(11, 2, SyntaxStyle::Variable), span(16, 5, SyntaxStyle::Number),
        span(24, 7, SyntaxStyle::Constant), span(34, 6, SyntaxStyle::Function), span(41, 3, SyntaxStyle::String),
        span(44, 2, SyntaxStyle::Variable), span(46, 1, SyntaxStyle::String), span(47, 2, SyntaxStyle::Escape),
        span(49, 1, SyntaxStyle::String),
    }));
    EXPECT_TRUE(spans(document, 6).empty());
    // Heredoc: interpola; nowdoc: todo es texto. La etiqueta sola en su línea lo cierra.
    EXPECT_EQ(spans(document, 7), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::Variable), span(5, 6, SyntaxStyle::Preprocessor)}));
    EXPECT_EQ(spans(document, 8), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::String), span(5, 2, SyntaxStyle::Variable), span(7, 1, SyntaxStyle::String),
        span(8, 2, SyntaxStyle::Escape),
    }));
    EXPECT_EQ(spans(document, 9), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Preprocessor)}));
    EXPECT_EQ(spans(document, 10), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::Variable), span(5, 8, SyntaxStyle::Preprocessor)}));
    EXPECT_EQ(spans(document, 11), (std::vector<SyntaxSpan>{span(0, 7, SyntaxStyle::String)}));
    EXPECT_EQ(spans(document, 12), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Preprocessor)}));
    EXPECT_EQ(spans(document, 13), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::Preprocessor)}));
}

TEST(SyntaxTest, PhpStringsSpanLines)
{
    Document document(R"PHP(<?php $a = 'it\'s
sigue'; $b = "a
$c";)PHP");
    document.setLanguage("php");
    EXPECT_EQ(spans(document, 0), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 2, SyntaxStyle::Variable), span(11, 3, SyntaxStyle::String),
        span(14, 2, SyntaxStyle::Escape), span(16, 1, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 6, SyntaxStyle::String), span(8, 2, SyntaxStyle::Variable), span(13, 2, SyntaxStyle::String),
    }));
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::Variable), span(2, 1, SyntaxStyle::String)}));
}

TEST(SyntaxTest, PhpRecovery)
{
    Document document(R"PHP(<p>x</p>
<?php
/* nota
 más */
$a = "uno $b
dos";
$h = <<<FIN
texto $c
FIN;
echo 'z'; // fin
?>
<p>y</p>
<?php $q = 1; ?>)PHP");
    document.setFile({"plantilla.php"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "php");

    // Quitar el cierre del heredoc o el ?> cambia el resto del archivo; ponerlo lo devuelve a su sitio.
    select(document, {8, 0}, {8, 3});
    ASSERT_TRUE(document.insertText(""));
    compareWithFresh(document, 0, document.buffer().lineCount(), "php");
    ASSERT_TRUE(document.insertText("FIN"));
    compareWithFresh(document, 0, document.buffer().lineCount(), "php");

    std::mt19937 random(2031);
    constexpr std::string_view edits[] = {
        "", "<?php", "?>", "<?=", "\"", "'", "/*", "*/", "//", "#", "\n", "$x", "<<<EOT\n", "EOT", "<<<'EOT'\n", "\\", "{", "}",
    };
    for (int attempt = 0; attempt < 400; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        const int first = static_cast<int>(random() % buffer.lineCount());
        const int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        select(document, {first, static_cast<int>(random() % (buffer.line(first).size() + 1))},
                         {last, static_cast<int>(random() % (buffer.line(last).size() + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0)
            compareWithFresh(document, 0, buffer.lineCount(), "php");
    }
}

TEST(SyntaxTest, PhpExtension)
{
    EXPECT_EQ(Syntax::languageForExtension(".php"), "php");
    EXPECT_EQ(Syntax::languageForExtension(".PHP"), "php");
    // Fuera de la fase: .phtml e .inc.
    EXPECT_EQ(Syntax::languageForExtension(".phtml"), "");
    EXPECT_EQ(Syntax::languageForExtension(".inc"), "");
}

TEST(SyntaxTest, PhpMixedWithHtmlCssAndJs)
{
    Document document(R"PHP(<!DOCTYPE html>
<html <?php language_attributes(); ?>>
<head>
<style>
  .a { color: <?php echo $color; ?>; }
</style>
<script>
  var url = "<?php echo esc_url($u); ?>"; // js
</script>
</head>
<body class="<?php echo esc_attr($c); ?> home">
<?php if ($x): ?>
  <p><?= $titulo ?></p>
<?php endif; ?>
</body>)PHP");
    document.setFile({"header.php"});
    // PHP dentro de una etiqueta: el HTML sigue donde iba al cerrar el bloque.
    EXPECT_EQ(spans(document, 1), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Tag), span(6, 5, SyntaxStyle::Preprocessor), span(12, 19, SyntaxStyle::Function),
        span(35, 2, SyntaxStyle::Preprocessor), span(37, 1, SyntaxStyle::Tag),
    }));
    // PHP en un valor de CSS: el CSS sigue en la declaración al volver.
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(2, 2, SyntaxStyle::Attribute), span(7, 5, SyntaxStyle::Property), span(14, 5, SyntaxStyle::Preprocessor),
        span(20, 4, SyntaxStyle::Keyword), span(25, 6, SyntaxStyle::Variable), span(33, 2, SyntaxStyle::Preprocessor),
    }));
    // PHP dentro de una cadena de JavaScript: la cadena se cierra tras el bloque y lo que sigue es código.
    EXPECT_EQ(spans(document, 7), (std::vector<SyntaxSpan>{
        span(2, 3, SyntaxStyle::Keyword), span(12, 1, SyntaxStyle::String), span(13, 5, SyntaxStyle::Preprocessor),
        span(19, 4, SyntaxStyle::Keyword), span(24, 7, SyntaxStyle::Function), span(32, 2, SyntaxStyle::Variable),
        span(37, 2, SyntaxStyle::Preprocessor), span(39, 1, SyntaxStyle::String), span(42, 5, SyntaxStyle::Comment),
    }));
    // PHP dentro de un atributo.
    EXPECT_EQ(spans(document, 10), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Tag), span(6, 5, SyntaxStyle::Attribute), span(12, 1, SyntaxStyle::String),
        span(13, 5, SyntaxStyle::Preprocessor), span(19, 4, SyntaxStyle::Keyword), span(24, 8, SyntaxStyle::Function),
        span(33, 2, SyntaxStyle::Variable), span(38, 2, SyntaxStyle::Preprocessor), span(40, 6, SyntaxStyle::String),
        span(46, 1, SyntaxStyle::Tag),
    }));
    // Sintaxis alternativa: if (...): ?> … <?php endif; ?>
    EXPECT_EQ(spans(document, 11), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 2, SyntaxStyle::Keyword), span(10, 2, SyntaxStyle::Variable),
        span(15, 2, SyntaxStyle::Preprocessor),
    }));
    EXPECT_EQ(spans(document, 12), (std::vector<SyntaxSpan>{
        span(2, 2, SyntaxStyle::Tag), span(4, 1, SyntaxStyle::Tag), span(5, 3, SyntaxStyle::Preprocessor),
        span(9, 7, SyntaxStyle::Variable), span(17, 2, SyntaxStyle::Preprocessor), span(19, 3, SyntaxStyle::Tag),
        span(22, 1, SyntaxStyle::Tag),
    }));
    EXPECT_EQ(spans(document, 13), (std::vector<SyntaxSpan>{
        span(0, 5, SyntaxStyle::Preprocessor), span(6, 5, SyntaxStyle::Keyword), span(13, 2, SyntaxStyle::Preprocessor),
    }));
    EXPECT_EQ(spans(document, 14), (std::vector<SyntaxSpan>{span(0, 6, SyntaxStyle::Tag), span(6, 1, SyntaxStyle::Tag)}));
}

TEST(SyntaxTest, PhpBlocksSpanLinesInsideHtml)
{
    // Un bloque PHP abierto en medio de un comentario HTML, de un bloque <script> o de un heredoc sigue en
    // la línea siguiente, y al cerrarse el HTML vuelve exactamente a su estado.
    Document document(R"PHP(<div <?php
/* nota */ $a = <<<EOT
dentro ?>
EOT;
?> class="x">
<script type="application/json">
{"a": "<?php echo $v; ?>", "b": 1}
</script>
<!-- <?php echo 1; ?> -->
<p>fin</p>)PHP");
    document.setLanguage("php");
    // El heredoc contiene un «?>» que no cierra el bloque.
    EXPECT_EQ(spans(document, 2), (std::vector<SyntaxSpan>{span(0, 9, SyntaxStyle::String)}));
    EXPECT_EQ(spans(document, 3), (std::vector<SyntaxSpan>{span(0, 3, SyntaxStyle::Preprocessor)}));
    // Tras el ?> la etiqueta <div sigue abierta: class es un atributo.
    EXPECT_EQ(spans(document, 4), (std::vector<SyntaxSpan>{
        span(0, 2, SyntaxStyle::Preprocessor), span(3, 5, SyntaxStyle::Attribute), span(9, 1, SyntaxStyle::String),
        span(10, 2, SyntaxStyle::String), span(12, 1, SyntaxStyle::Tag),
    }));
    // En un bloque de JSON, la cadena que atraviesa el PHP se cierra después de él.
    EXPECT_EQ(spans(document, 6), (std::vector<SyntaxSpan>{
        span(1, 3, SyntaxStyle::Key), span(6, 1, SyntaxStyle::String), span(7, 5, SyntaxStyle::Preprocessor),
        span(13, 4, SyntaxStyle::Keyword), span(18, 2, SyntaxStyle::Variable), span(22, 2, SyntaxStyle::Preprocessor),
        span(24, 1, SyntaxStyle::String), span(27, 3, SyntaxStyle::Key), span(32, 1, SyntaxStyle::Number),
    }));
    // El texto tras un comentario HTML que contiene PHP sigue siendo HTML.
    EXPECT_EQ(spans(document, 9).front(), span(0, 2, SyntaxStyle::Tag));
}

TEST(SyntaxTest, PhpMixedRecovery)
{
    Document document(R"PHP(<?php get_header(); ?>
<div class="<?php echo $c; ?>" data-x='<?= $d ?>'>
  <style>.a { color: <?= $e ?>; }</style>
  <script>
    var u = "<?php echo $u; ?>"; /* n */
  </script>
  <?php foreach ($l as $i): ?>
    <li><?= $i ?></li>
  <?php endforeach; ?>
  <?php
  $t = <<<TXT
    hola
  TXT;
  ?>
</div>)PHP");
    document.setFile({"plantilla.php"});
    compareWithFresh(document, 0, document.buffer().lineCount(), "php");

    std::mt19937 random(2032);
    constexpr std::string_view edits[] = {
        "", "<?php", "?>", "<?=", "\"", "'", "/*", "*/", "//", "\n", "$x", "<<<EOT\n", "EOT", "<script>", "</script>",
        "<style>", "</style>", "<!--", "-->", "`", ">", "<", "{", "}", "\\",
    };
    for (int attempt = 0; attempt < 600; ++attempt) {
        SCOPED_TRACE(attempt);
        const auto &buffer = document.buffer();
        const int first = static_cast<int>(random() % buffer.lineCount());
        const int last = std::min(buffer.lineCount() - 1, first + static_cast<int>(random() % 3));
        select(document, {first, static_cast<int>(random() % (buffer.line(first).size() + 1))},
                         {last, static_cast<int>(random() % (buffer.line(last).size() + 1))});
        document.insertText(edits[random() % std::size(edits)]);
        if (attempt % 3 == 0)
            compareWithFresh(document, 0, buffer.lineCount(), "php");
    }
}

TEST(SyntaxTest, PhpMarkersInsertedAndRemovedInTheMiddle)
{
    Document document(R"PHP(<?php get_header(); ?>
<script>
  var a = 1;
  var b = "<?php echo $x; ?>";
</script>
<div>
<?php
$a = 1;
$b = 2;
?>
</div>)PHP");
    document.setFile({"medio.php"});
    const auto lines = [&] { return document.buffer().lineCount(); };
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 2).front(), span(2, 3, SyntaxStyle::Keyword));
    EXPECT_EQ(spans(document, 8).front(), span(0, 2, SyntaxStyle::Variable));

    // </script> en medio del bloque: lo que sigue deja de ser JavaScript y vuelve a ser HTML.
    select(document, {2, 0}, {2, 0});
    ASSERT_TRUE(document.insertText("</script>"));
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 2).front(), span(0, 8, SyntaxStyle::Tag));
    EXPECT_EQ(spans(document, 3).front(), span(11, 5, SyntaxStyle::Preprocessor));
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 2).front(), span(2, 3, SyntaxStyle::Keyword));
    ASSERT_TRUE(document.redo());
    compareWithFresh(document, 0, lines(), "php");
    ASSERT_TRUE(document.undo());

    // ?> en medio de un bloque PHP: el resto del bloque pasa a ser texto HTML.
    select(document, {7, 0}, {7, 0});
    ASSERT_TRUE(document.insertText("?>"));
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 7), (std::vector<SyntaxSpan>{span(0, 2, SyntaxStyle::Preprocessor)}));
    EXPECT_TRUE(spans(document, 8).empty());
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 8).front(), span(0, 2, SyntaxStyle::Variable));

    // <?php en medio del HTML abre un bloque que se traga lo que sigue hasta el siguiente ?>.
    select(document, {5, 0}, {5, 0});
    ASSERT_TRUE(document.insertText("<?php "));
    compareWithFresh(document, 0, lines(), "php");
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 5).front(), span(0, 4, SyntaxStyle::Tag));

    // Quitar el <?php que abre el bloque de abajo: todo hasta el ?> es HTML.
    select(document, {6, 0}, {6, 5});
    ASSERT_TRUE(document.insertText(""));
    compareWithFresh(document, 0, lines(), "php");
    ASSERT_TRUE(document.undo());
    compareWithFresh(document, 0, lines(), "php");
    EXPECT_EQ(spans(document, 7).front(), span(0, 2, SyntaxStyle::Variable));
}

TEST(SyntaxTest, LongLinesKeepTheStateOfTheNextOnes)
{
    // Una línea de más de maxLineUnits no se colorea, pero su estado sigue contando para las siguientes.
    const std::string long_(Syntax::maxLineUnits + 100, 'x');
    Document javascript("`" + long_ + "\ny` + z;");
    javascript.setLanguage("js");
    EXPECT_TRUE(spans(javascript, 0).empty());
    EXPECT_EQ(spans(javascript, 1).front(), span(0, 2, SyntaxStyle::String));

    Document php("<?php $a = <<<EOT\n" + long_ + "\nEOT;\n$b = 1;");
    php.setLanguage("php");
    EXPECT_TRUE(spans(php, 1).empty());
    EXPECT_EQ(spans(php, 2).front(), span(0, 3, SyntaxStyle::Preprocessor));
    EXPECT_EQ(spans(php, 3).front(), span(0, 2, SyntaxStyle::Variable));

    Document html("<style>\n/* " + long_ + "\n*/ a { top: 0 }\n</style><p>");
    html.setLanguage("html");
    EXPECT_TRUE(spans(html, 1).empty());
    EXPECT_EQ(spans(html, 2).front(), span(0, 2, SyntaxStyle::Comment));
}

TEST(SyntaxTest, RegexLiteralsAndEntitiesHaveABoundedLookahead)
{
    // Una expresión regular de más de 512 bytes no se reconoce: sin tope, cada «/» sin cierre recorrería la
    // línea entera y una línea larga costaría tiempo cuadrático.
    Document javascript("x = /" + std::string(600, 'a') + "/g;\ny = /" + std::string(100, 'a') + "/g;");
    javascript.setLanguage("js");
    for (const auto &s : spans(javascript, 0))
        EXPECT_NE(s.style, static_cast<std::uint32_t>(SyntaxStyle::Escape));
    EXPECT_EQ(spans(javascript, 1).front(), span(4, 103, SyntaxStyle::Escape));

    // «&» sin «;» a la vista no es una entidad; una entidad normal sí.
    Document html("&" + std::string(100, 'a') + ";&amp;");
    html.setLanguage("html");
    EXPECT_EQ(spans(html, 0), (std::vector<SyntaxSpan>{span(102, 5, SyntaxStyle::Escape)}));
}

TEST(SyntaxTest, TooManyLinesAreNotHighlighted)
{
    // Cada línea guarda su estado: un archivo con más de maxLines líneas (casi todo saltos de línea) no se resalta.
    Document few("// a\n" + std::string(1000, '\n'));
    few.setLanguage("js");
    EXPECT_EQ(spans(few, 0), (std::vector<SyntaxSpan>{span(0, 4, SyntaxStyle::Comment)}));
    Document many("// a\n" + std::string(Syntax::maxLines + 1, '\n'));
    many.setLanguage("js");
    EXPECT_TRUE(spans(many, 0).empty());
    EXPECT_TRUE(spans(many, Syntax::maxLines).empty());
    // Al borrar las líneas sobrantes vuelve el resaltado.
    many.setSelections({{{{2, 0}, {many.buffer().lineCount() - 1, 0}}}, 0});
    ASSERT_TRUE(many.insertText(""));
    EXPECT_EQ(spans(many, 0), (std::vector<SyntaxSpan>{span(0, 4, SyntaxStyle::Comment)}));
}

TEST(SyntaxTest, StyleCountCoversEveryStyle)
{
    // Las vistas dimensionan su paleta con Count: cada estilo nuevo necesita su color.
    EXPECT_EQ(static_cast<int>(SyntaxStyle::Count), 15);
}
