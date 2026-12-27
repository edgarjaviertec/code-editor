#include "editor/Document.hpp"
#include "editor/RowMap.hpp"
#include "editor/ViewLine.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <string>

using editor::Document;
using editor::Selections;
using editor::TextPosition;

namespace {

std::string content(const Document &document)
{
    std::string result;
    for (int i = 0; i < document.buffer().lineCount(); ++i)
        result += (i ? "\n" : "") + document.buffer().line(i);
    return result;
}

TextPosition cursor(const Document &document)
{
    return document.selections().items[document.selections().primary].cursor;
}

void select(Document &document, TextPosition caret, TextPosition anchor)
{
    document.setSelections({{{caret, anchor}}, 0});
}

void type(Document &document, const std::string &text)
{
    for (const char c : text)
        document.insertText(std::string(1, c));
}

}

TEST(DocumentTest, UndoRedo)
{
    Document document("");
    EXPECT_FALSE(document.undo());
    EXPECT_FALSE(document.erase(true, false));
    EXPECT_FALSE(document.erase(false, false));
    EXPECT_FALSE(document.insertText(""));
    EXPECT_EQ(document.revision(), 0u);

    // La escritura se agrupa por palabras.
    type(document, "hola mundo");
    EXPECT_EQ(document.revision(), 10u);
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola ");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "");
    // Un intento sin efecto no borra la rama de rehacer.
    EXPECT_FALSE(document.erase(true, false));
    ASSERT_TRUE(document.redo());
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(content(document), "hola mundo");
    EXPECT_FALSE(document.redo());

    // Mover el cursor corta el grupo.
    select(document, {0, 0}, {0, 0});
    select(document, {0, 10}, {0, 10});
    type(document, "s");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola mundo");

    // Deshacer devuelve la selección, con su orientación.
    select(document, {0, 0}, {0, 4});
    ASSERT_TRUE(document.insertText("adiós\r\nal\r"));
    EXPECT_EQ(content(document), "adiós\nal\n mundo");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola mundo");
    EXPECT_EQ(document.selections(), (Selections{{{{0, 0}, {0, 4}}}, 0}));

    // Sustituir por lo mismo no es una edición.
    const auto revision = document.revision();
    EXPECT_FALSE(document.insertText("hola"));
    EXPECT_EQ(document.revision(), revision);
    EXPECT_EQ(cursor(document), (TextPosition{0, 4}));
}

TEST(DocumentTest, CleanPoint)
{
    Document document("base");
    EXPECT_FALSE(document.modified());
    select(document, {0, 4}, {0, 4});
    EXPECT_FALSE(document.modified());

    type(document, "ab");
    document.markClean();
    // Guardar corta el grupo: deshacer vuelve justo a lo guardado.
    type(document, "cd");
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "baseab");
    EXPECT_FALSE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_TRUE(document.modified());
    // Al editar desde aquí, lo guardado deja de ser alcanzable.
    type(document, "z");
    ASSERT_TRUE(document.undo());
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.redo());
    EXPECT_TRUE(document.modified());
}

TEST(DocumentTest, Utf8Boundary)
{
    Document document("a😀ñ");
    select(document, {0, 3}, {0, 3});
    EXPECT_EQ(cursor(document), (TextPosition{0, 1}));
    ASSERT_TRUE(document.erase(false, false));
    EXPECT_EQ(content(document), "añ");
    ASSERT_TRUE(document.undo());
    select(document, {0, 5}, {0, 5});
    ASSERT_TRUE(document.erase(true, false));
    EXPECT_EQ(content(document), "añ");

    // Principio, final, líneas vacías y último salto.
    Document lines("uno\n\n");
    EXPECT_FALSE(lines.erase(true, false));
    select(lines, {2, 0}, {2, 0});
    EXPECT_FALSE(lines.erase(false, false));
    ASSERT_TRUE(lines.erase(true, false));
    EXPECT_EQ(content(lines), "uno\n");
    ASSERT_TRUE(lines.erase(true, false));
    EXPECT_EQ(content(lines), "uno");
    select(lines, {0, 0}, {0, 0});
    ASSERT_TRUE(lines.insertText("\n"));
    EXPECT_EQ(content(lines), "\nuno");
    ASSERT_TRUE(lines.undo());
    ASSERT_TRUE(lines.undo());
    ASSERT_TRUE(lines.undo());
    EXPECT_EQ(content(lines), "uno\n\n");

    // Por palabras, sin partir caracteres.
    Document words("año, café 😀");
    select(words, {0, static_cast<int>(words.buffer().line(0).size())},
           {0, static_cast<int>(words.buffer().line(0).size())});
    ASSERT_TRUE(words.erase(true, true));
    EXPECT_EQ(content(words), "año, café ");
    ASSERT_TRUE(words.erase(true, true));
    EXPECT_EQ(content(words), "año, ");
    select(words, {0, 0}, {0, 0});
    ASSERT_TRUE(words.erase(false, true));
    EXPECT_EQ(content(words), ", ");
}

TEST(DocumentTest, EngineAccess)
{
    editor::EditorEngine engine;
    EXPECT_EQ(engine.document(1), nullptr);
    const auto id = engine.newDocument("x");
    ASSERT_NE(engine.document(id), nullptr);
    ASSERT_TRUE(engine.document(id)->insertText("y"));
    EXPECT_EQ(engine.line(id, 0), "yx");
}

TEST(DocumentTest, LineTarget)
{
    using Status = editor::LineTarget::Status;
    // La segunda línea: tabulación, ñ, un emoji de cuatro bytes y una «e» con acento combinado.
    editor::Document document("uno\n\tñ😀e\xCC\x81z\ntres");
    document.setIndentation({false, 4});
    const auto selections = document.selections();
    const auto column = [&](const char *query) {
        const auto target = document.lineTarget(query);
        EXPECT_EQ(target.status, Status::Ok) << query;
        return target.position.column;
    };
    EXPECT_EQ(document.lineTarget(":2").position, (editor::TextPosition{1, 0}));
    EXPECT_EQ(column(":2:1"), 0);
    EXPECT_EQ(column("2:5"), 1) << "sin el «:» delante";
    EXPECT_EQ(column(":2:3"), 0) << "dentro de la tabulación queda antes de ella";
    EXPECT_EQ(column(":2:5"), 1);
    EXPECT_EQ(column(":2:6"), 3);
    EXPECT_EQ(column(":2:7"), 7);
    EXPECT_EQ(column(":2:999"), 11) << "más allá, el final de la línea";
    for (const char *query : {"", ":", ":2:", "2:"})
        EXPECT_EQ(document.lineTarget(query).status, Status::Incomplete) << query;
    for (const char *query : {"::2", ":0", ":abc", ":-1", ":2:0", ":2:x", ":2:3:4", ": 2", ":9999999999"})
        EXPECT_EQ(document.lineTarget(query).status, Status::BadFormat) << query;
    EXPECT_EQ(document.lineTarget(":4").status, Status::NoSuchLine);
    EXPECT_EQ(document.lineTarget(":4:").status, Status::NoSuchLine);
    EXPECT_EQ(document.selections(), selections) << "preguntar no mueve el cursor";
}

namespace {

/// La pareja como «línea:columna línea:columna» de su apertura y su cierre, o «-».
std::string pairAt(const editor::Document &document, int line, int column)
{
    const auto pair = document.matchingPair({line, column});
    if (!pair)
        return "-";
    const auto text = [](editor::TextPosition p) { return std::to_string(p.line) + ':' + std::to_string(p.column); };
    return text(pair->open.start) + ' ' + text(pair->close.start);
}

}

TEST(DocumentTest, MatchingDelimiters)
{
    editor::Document document("f(a) {\n  if (x) {\n    [1]\n  }\n}");
    EXPECT_EQ(pairAt(document, 0, 5), "0:5 4:0") << "la llave exterior va con la última";
    EXPECT_EQ(pairAt(document, 4, 1), "0:5 4:0") << "también desde el cierre";
    EXPECT_EQ(pairAt(document, 3, 2), "1:9 3:2");
    EXPECT_EQ(pairAt(document, 2, 4), "2:4 2:6");
    EXPECT_EQ(pairAt(document, 0, 4), "0:1 0:3") << "a la derecha no hay nada: cuenta el de la izquierda";
    editor::Document both("()[]");
    EXPECT_EQ(pairAt(both, 0, 2), "0:2 0:3") << "entre dos, el de la derecha";
    editor::Document alone("{ (");
    EXPECT_EQ(pairAt(alone, 0, 0), "-");
    EXPECT_EQ(pairAt(alone, 0, 2), "-");
}

TEST(DocumentTest, MatchingSkipsLiteralText)
{
    editor::Document code("{ // }\n  \"}\" /* } */\n}");
    ASSERT_TRUE(code.setLanguage("cpp"));
    EXPECT_EQ(pairAt(code, 0, 0), "0:0 2:0");
    EXPECT_EQ(pairAt(code, 0, 5), "-");
    editor::Document script("a = `x ${b} }`; r = /[${}]/g;");
    ASSERT_TRUE(script.setLanguage("js"));
    EXPECT_EQ(pairAt(script, 0, 8), "0:8 0:10") << "la interpolación es código";
    EXPECT_EQ(pairAt(script, 0, 10), "0:8 0:10");
    EXPECT_EQ(pairAt(script, 0, 23), "-") << "dentro de una expresión regular no hay parejas";
}

TEST(DocumentTest, MatchingTagNames)
{
    editor::Document html("<div><div>texto</div></div>\n<DIV\n  class=\"a>b\"\n><br><div /><!-- </div> -->\n</div>\n<p>sin cierre");
    ASSERT_TRUE(html.setLanguage("html"));
    EXPECT_EQ(pairAt(html, 0, 1), "0:1 0:23") << "el exterior va con el último cierre";
    EXPECT_EQ(pairAt(html, 0, 9), "0:6 0:17") << "con el cursor al final del nombre";
    EXPECT_EQ(pairAt(html, 0, 24), "0:1 0:23");
    EXPECT_EQ(pairAt(html, 1, 2), "1:1 4:2") << "apertura en varias líneas, mayúsculas, autocerrada y comentario";
    EXPECT_EQ(pairAt(html, 4, 3), "1:1 4:2");
    EXPECT_EQ(pairAt(html, 3, 3), "-") << "br es un elemento vacío";
    EXPECT_EQ(pairAt(html, 3, 7), "-") << "autocerrada";
    EXPECT_EQ(pairAt(html, 5, 1), "-") << "sin cierre";
    EXPECT_EQ(pairAt(html, 2, 4), "-") << "en un atributo no se marca";

    editor::Document php("<ul>\n<?php if ($a) { echo \"</ul>\"; } ?>\n<li><?= $x ?></li>\n</ul>");
    ASSERT_TRUE(php.setLanguage("php"));
    EXPECT_EQ(pairAt(php, 0, 1), "0:1 3:2");
    EXPECT_EQ(pairAt(php, 1, 14), "1:14 1:30");
    EXPECT_EQ(pairAt(php, 2, 1), "2:1 2:15");
}

TEST(DocumentTest, HighlightedPairFollowsTheCaretAndTheText)
{
    editor::Document document("()");
    ASSERT_TRUE(document.highlightedPair());
    document.setSelections({{{{0, 2}, {0, 0}}}, 0});
    EXPECT_FALSE(document.highlightedPair()) << "con selección no se marca";
    document.setSelections({{{{0, 1}, {0, 1}}}, 0});
    ASSERT_TRUE(document.highlightedPair());
    ASSERT_TRUE(document.insertText("\n"));
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    ASSERT_TRUE(document.highlightedPair());
    EXPECT_EQ(document.highlightedPair()->close.start, (editor::TextPosition{1, 0}));
}

TEST(DocumentTest, JumpToMatchingPair)
{
    editor::Document html("<div>\n  f(a)(b)\n</div>");
    ASSERT_TRUE(html.setLanguage("html"));
    const auto jumpFrom = [&](int line, int column) {
        html.setSelections({{{{line, column}, {line, column}}}, 0});
        html.jumpToMatchingPair();
        return html.selections().items[0].cursor;
    };
    using P = editor::TextPosition;
    EXPECT_EQ(jumpFrom(0, 2), (P{2, 3})) << "mismo punto del nombre";
    EXPECT_EQ(jumpFrom(2, 3), (P{0, 2}));
    EXPECT_EQ(jumpFrom(1, 3), (P{1, 5})) << "antes del paréntesis";
    EXPECT_EQ(jumpFrom(1, 5), (P{1, 3}));
    EXPECT_EQ(jumpFrom(1, 4), (P{1, 5})) << "detrás de «(» empieza «a»: detrás de «)» abriría otra pareja";
    EXPECT_EQ(jumpFrom(1, 5), (P{1, 3}));
    EXPECT_EQ(jumpFrom(1, 0), (P{1, 0})) << "sin pareja no se mueve";

    // Cada cursor por su cuenta; la selección activa no cambia.
    editor::Document code("{}\n[]\nx\n()");
    code.setSelections({{{{0, 0}, {0, 0}}, {{1, 1}, {1, 0}}, {{2, 0}, {2, 0}}, {{3, 0}, {3, 0}}}, 3});
    ASSERT_TRUE(code.jumpToMatchingPair());
    const auto &items = code.selections().items;
    ASSERT_EQ(items.size(), 4u);
    EXPECT_EQ(items[0].cursor, (P{0, 1}));
    EXPECT_EQ(items[1].cursor, (P{1, 1}));
    EXPECT_EQ(items[1].anchor, (P{1, 0}));
    EXPECT_EQ(items[2].cursor, (P{2, 0}));
    EXPECT_EQ(items[3].cursor, (P{3, 1}));
    EXPECT_EQ(code.selections().primary, 3u);
    EXPECT_EQ(code.revision(), 0u);
}

namespace {

std::string contents(const editor::Document &document)
{
    std::string text = document.buffer().line(0);
    for (int line = 1; line < document.buffer().lineCount(); ++line)
        text += '\n' + document.buffer().line(line);
    return text;
}

/// El texto tras teclear «>» donde está «|» (uno o varios); «|» marca después cada cursor.
std::string typedTagEnd(std::string marked, const char *language = "html")
{
    std::vector<editor::Selection> carets;
    std::string text;
    int line = 0, column = 0;
    for (const char c : marked) {
        if (c == '|') {
            carets.push_back({{line, column}, {line, column}});
            continue;
        }
        text += c;
        column = c == '\n' ? 0 : column + 1;
        line += c == '\n';
    }
    editor::Document document(text);
    document.setLanguage(language);
    document.setSelections({carets, 0});
    document.typeTagEnd();
    std::string result = contents(document);
    auto items = document.selections().items;
    for (auto item = items.rbegin(); item != items.rend(); ++item) {
        std::size_t offset = 0;
        for (int i = 0; i < item->cursor.line; ++i)
            offset = result.find('\n', offset) + 1;
        result.insert(offset + static_cast<std::size_t>(item->cursor.column), "|");
    }
    return result;
}

}

TEST(DocumentTest, TypedTagEndAddsTheClosingTag)
{
    EXPECT_EQ(typedTagEnd("<section class=\"hero\"|"), "<section class=\"hero\">|</section>");
    EXPECT_EQ(typedTagEnd("<Mi-Tarjeta\n  título=\"canción\"|"), "<Mi-Tarjeta\n  título=\"canción\">|</Mi-Tarjeta>");
    EXPECT_EQ(typedTagEnd("<script|"), "<script>|</script>");
    EXPECT_EQ(typedTagEnd("<div class=\"<?= $clase ?>\"|", "php"), "<div class=\"<?= $clase ?>\">|</div>");
}

TEST(DocumentTest, TypedTagEndStaysLiteral)
{
    for (const char *text : {"<br|", "<IMG src=\"foto.jpg\"|", "<input|", "<componente /|", "</div|", "<!DOCTYPE html|",
                             "<!-- <div| -->", "<a title=\"x|\">", "a |", "<p>1 |", "<script>if (a<b|</script>",
                             "<style>a::after { content: \"<p| }</style>"}) {
        std::string expected = text;
        expected.insert(expected.find('|'), ">");
        EXPECT_EQ(typedTagEnd(text), expected) << text;
    }
    for (const char *text : {"<?php $obj-| ?>", "<?php if ($a | $b) {} ?>", "<?php echo \"<div|\"; ?>",
                             "<div class=\"<?= $c ?|"}) {
        std::string expected = text;
        expected.insert(expected.find('|'), ">");
        EXPECT_EQ(typedTagEnd(text, "php"), expected) << text;
    }
    EXPECT_EQ(typedTagEnd("<div|", "js"), "<div>|") << "solo HTML y PHP";
}

TEST(DocumentTest, TypedTagEndOutdentsTheClosingTagLine)
{
    EXPECT_EQ(typedTagEnd("<div>\n\t<p>a</p>\n\t</div|"), "<div>\n\t<p>a</p>\n</div>|");
    EXPECT_EQ(typedTagEnd("  <ul>\n    <li>x</li>\n        </UL|\n"), "  <ul>\n    <li>x</li>\n  </UL>|\n");
    EXPECT_EQ(typedTagEnd("<div>\n  <div>\n  </div>\n    </div|", "php"), "<div>\n  <div>\n  </div>\n</div>|");
    // Dos cursores, cada uno con su apertura.
    EXPECT_EQ(typedTagEnd("<a>\n\t</a|\n <b>\n\t\t</b|"), "<a>\n</a>|\n <b>\n </b>|");
    // Sin apertura, con texto delante, ya alineada o más a la izquierda, se escribe el «>» sin mover nada.
    for (const char *text : {"<p>\n\t</div|", "<div>\n\ttexto </div|", "  <div>\n  </div|", "  <div>\n</div|",
                             "<div>\n<!--\n\t</div| -->"}) {
        std::string expected = text;
        expected.insert(expected.find('|'), ">");
        EXPECT_EQ(typedTagEnd(text), expected) << text;
    }
}

TEST(DocumentTest, TypedTagEndDoesNotDuplicateTheClosingTag)
{
    EXPECT_EQ(typedTagEnd("<div|</div>"), "<div>|</div>");
    EXPECT_EQ(typedTagEnd("<div><div|</div>"), "<div><div>|</div></div>");
    EXPECT_EQ(typedTagEnd("<div|\n  <div></div>\n</div>"), "<div>|\n  <div></div>\n</div>");
    EXPECT_EQ(typedTagEnd("<div>\n  <div|\n</div>"), "<div>\n  <div>|</div>\n</div>");
    EXPECT_EQ(typedTagEnd("<p>uno</p>\n<p|"), "<p>uno</p>\n<p>|</p>");
}

TEST(DocumentTest, TypedTagEndWithSeveralCursorsAndUndo)
{
    EXPECT_EQ(typedTagEnd("<section|\n<img|"), "<section>|</section>\n<img>|");

    editor::Document document("");
    document.setLanguage("html");
    for (const char *key : {"<", "p"})
        document.insertText(key);
    ASSERT_TRUE(document.typeTagEnd());
    EXPECT_EQ(contents(document), "<p></p>");
    document.undo();
    EXPECT_EQ(contents(document), "<p") << "un solo deshacer quita lo que puso la tecla";
    document.redo();
    EXPECT_EQ(contents(document), "<p></p>");
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{0, 3}));

    editor::Document selected("<p x");
    selected.setLanguage("html");
    selected.setSelections({{{{0, 3}, {0, 4}}}, 0});
    selected.typeTagEnd();
    EXPECT_EQ(contents(selected), "<p >") << "con selección solo se reemplaza";
}

namespace {

/// Un documento HTML con «[» y «]» marcando la selección.
editor::Document selected(std::string marked, const char *language = "html")
{
    editor::TextPosition ends[2];
    std::string text;
    int line = 0, column = 0;
    for (const char c : marked) {
        if (c == '[' || c == ']') {
            ends[c == ']'] = {line, column};
            continue;
        }
        text += c;
        column = c == '\n' ? 0 : column + 1;
        line += c == '\n';
    }
    editor::Document document(text);
    document.setLanguage(language);
    document.setSelections({{{ends[1], ends[0]}}, 0});
    document.setIndentation({true, 4});
    return document;
}

}

namespace {

/// El resultado de envolver, con «|» donde queda el cursor.
std::string wrapped(const char *marked, const char *abbreviation)
{
    auto document = selected(marked);
    if (document.wrapWithAbbreviation(abbreviation) != editor::WrapStatus::Ok)
        return "-";
    std::string text = contents(document);
    const auto cursor = document.selections().items[0].cursor;
    std::size_t offset = 0;
    for (int line = 0; line < cursor.line; ++line)
        offset = text.find('\n', offset) + 1;
    return text.insert(offset + static_cast<std::size_t>(cursor.column), "|");
}

}

TEST(DocumentTest, WrapWithAbbreviation)
{
    const char *one = "<div>\n    [algo]\n</div>";
    EXPECT_EQ(wrapped(one, "strong"), "<div>\n    <strong>|algo</strong>\n</div>");
    EXPECT_EQ(wrapped(one, "ul>li"), "<div>\n    <ul>\n        <li>|algo</li>\n    </ul>\n</div>");
    EXPECT_EQ(wrapped("[algo]", ".padre>.hijo"),
              "<div class=\"padre\">\n    <div class=\"hijo\">|algo</div>\n</div>");
    EXPECT_EQ(wrapped("[algo]", "a"), "<a href=\"|\">algo</a>");
    EXPECT_EQ(wrapped("[algo]", "br"), "<br>algo|");
    EXPECT_EQ(wrapped("[algo]", "li*3"), "<li>|algo</li>\n<li>algo</li>\n<li>algo</li>");
    EXPECT_EQ(wrapped("[algo]", "ul>li*2"), "<ul>\n    <li>|algo</li>\n    <li>algo</li>\n</ul>");
    EXPECT_EQ(wrapped("[algo]", "p+p"), "<p>|</p>\n<p>algo</p>");
    EXPECT_EQ(wrapped("[algo]", "div>"), "<div>|algo</div>");
    EXPECT_EQ(wrapped("[algo]", "kajsdk"), "<kajsdk>|algo</kajsdk>");

    auto undone = selected("a [algo] b");
    ASSERT_EQ(undone.wrapWithAbbreviation("ul>li"), editor::WrapStatus::Ok);
    undone.undo();
    EXPECT_EQ(contents(undone), "a algo b");
}

TEST(DocumentTest, WrapABlock)
{
    const char *block = "<main>\n    [<p>uno</p>\n    <p>dos</p>]\n</main>";
    EXPECT_EQ(wrapped(block, "ul>li"),
              "<main>\n    <ul>\n        <li>|<p>uno</p>\n            <p>dos</p></li>\n    </ul>\n</main>");
    EXPECT_EQ(wrapped("<main>\n[    <p>$a {x}</p>\n\n      <?= $b ?>\n]</main>", "div"),
              "<main>\n    <div>|<p>$a {x}</p>\n\n          <?= $b ?></div>\n</main>");
}

TEST(DocumentTest, WrapRejectsWhatIsNotAnAbbreviation)
{
    auto document = selected("[algo]");
    for (const char *abbreviation : {"((", "", ">", "div[", "a b<"}) {
        EXPECT_EQ(document.wrapWithAbbreviation(abbreviation), editor::WrapStatus::Invalid) << abbreviation;
        EXPECT_EQ(contents(document), "algo");
    }
    EXPECT_FALSE(selected("[a]", "js").canWrap());
    EXPECT_FALSE(selected("[]a").canWrap());
    EXPECT_FALSE(selected("<?php [$a] ?>", "php").canWrap());
    EXPECT_FALSE(selected("<script>[a]</script>").canWrap());
    EXPECT_TRUE(selected("<?php x() ?> [a]", "php").canWrap());
}

TEST(DocumentTest, TagWrapShowsTheNameOnBothEnds)
{
    auto document = selected("[TEXTO]");
    const auto before = document.selections();
    ASSERT_TRUE(document.beginTagWrap());
    EXPECT_EQ(contents(document), "<>TEXTO</>");
    EXPECT_EQ(document.commitTagWrap(), editor::WrapStatus::Invalid);
    ASSERT_TRUE(document.setTagWrapName("span class=\"x\""));
    EXPECT_EQ(contents(document), "<span class=\"x\">TEXTO</span>");
    ASSERT_TRUE(document.setTagWrapName("strong"));
    EXPECT_EQ(contents(document), "<strong>TEXTO</strong>");
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{0, 7}));
    document.cancelTagWrap();
    EXPECT_EQ(contents(document), "TEXTO");
    EXPECT_EQ(document.selections(), before);
    EXPECT_FALSE(document.undo()) << "el historial queda como estaba";

    ASSERT_TRUE(document.beginTagWrap());
    document.setTagWrapName("em");
    ASSERT_EQ(document.commitTagWrap(), editor::WrapStatus::Ok);
    EXPECT_FALSE(document.tagWrapActive());
    document.undo();
    EXPECT_EQ(contents(document), "TEXTO") << "todo el envoltorio es un solo paso";

    ASSERT_TRUE(document.beginTagWrap());
    document.cancelTagWrap();
    ASSERT_TRUE(document.redo()) << "cancelar no pierde lo que se podía rehacer";
    EXPECT_EQ(contents(document), "<em>TEXTO</em>");
}

TEST(RowMapTest, WrapsAfterSpacesAndCutsLongWords)
{
    // Cada byte mide uno y caben ocho.
    const auto rows = [](std::string_view line) {
        return editor::wrapColumns(line, [&](int from) { return from + 8; });
    };
    using V = std::vector<int>;
    EXPECT_EQ(rows(""), V{0});
    EXPECT_EQ(rows("corto"), V{0});
    EXPECT_EQ(rows("uno dos tres"), (V{0, 8}));
    EXPECT_EQ(rows("uno cuatrocientos"), (V{0, 4, 12})) << "sin espacio, corta la palabra";
    EXPECT_EQ(rows("ocho1234     fin"), (V{0, 13})) << "los espacios que no caben se quedan arriba";
    EXPECT_EQ(rows("ocho1234     "), V{0});
    EXPECT_EQ(rows("    cuatrocientos"), (V{0, 8, 16})) << "la sangría no queda sola en su fila";
    EXPECT_EQ(editor::wrapColumns("ññ", [](int from) { return from; }), (V{0, 2})) << "avanza por caracteres";
}

TEST(RowMapTest, ConvertsBetweenLinesAndRows)
{
    editor::Document document("a\nb\nc\nd\ne");
    editor::RowMap map;
    map.sync(document);
    EXPECT_EQ(map.rowCount(), 5);
    map.setRows(1, 3);
    map.setRows(3, 2);
    EXPECT_EQ(map.rowCount(), 8);
    EXPECT_EQ(map.firstRow(2), 4);
    EXPECT_EQ(map.rowAt(3).line, 1);
    EXPECT_EQ(map.rowAt(3).index, 2);
    EXPECT_EQ(map.rowAt(4).line, 2);
    EXPECT_EQ(map.rowAt(99).line, 4);
    EXPECT_EQ(map.rowAt(-1).line, 0);

    // Una línea nueva arriba: las medidas de abajo se desplazan con su línea.
    document.setSelections({{{{0, 1}, {0, 1}}}, 0});
    document.insertText("\nx");
    map.sync(document);
    EXPECT_EQ(map.lineCount(), 6);
    EXPECT_FALSE(map.measured(0));
    EXPECT_EQ(map.rows(2), 3);
    EXPECT_EQ(map.rows(4), 2);
    EXPECT_EQ(map.rowCount(), 9);
    document.undo();
    map.sync(document);
    EXPECT_EQ(map.firstRow(2), 4);

    document.reload("otro\ntexto", {});
    map.sync(document);
    EXPECT_EQ(map.rowCount(), 2) << "al recargar se mide de nuevo";
}

namespace {

const char *const webp = "function f(a) {\n    if (!a) {\n        return \"\";\n    }\n    return a;\n}\nfin";

void caretAt(editor::Document &document, editor::TextPosition at)
{
    document.setSelections({{{at, at}}, 0});
}

}

TEST(FoldingTest, FoldsBlocksAndKeepsTheInnerState)
{
    editor::Document document(webp);
    document.setLanguage("js");
    caretAt(document, {6, 0});
    ASSERT_TRUE(document.foldableAt(0));
    EXPECT_FALSE(document.foldableAt(2));
    ASSERT_TRUE(document.toggleFold(1));
    ASSERT_TRUE(document.toggleFold(0));
    ASSERT_EQ(document.folds().size(), 1u);
    EXPECT_EQ(editor::viewLine(document, 0).text, "function f(a) {...}");
    EXPECT_EQ(document.viewStart(4), 0);
    EXPECT_EQ(document.viewEnd(0), 5);
    ASSERT_TRUE(document.toggleFold(0));
    EXPECT_EQ(editor::viewLine(document, 1).text, "    if (!a) {...}") << "lo de dentro sigue plegado";
}

TEST(FoldingTest, MapsColumnsAroundTheMarker)
{
    editor::Document document("if (a) {\n    b();\n} else {\n    c();\n}");
    document.setLanguage("js");
    ASSERT_TRUE(document.toggleFold(0));
    ASSERT_TRUE(document.toggleFold(2));
    const auto view = editor::viewLine(document, 0);
    EXPECT_EQ(view.text, "if (a) {...} else {...}");
    EXPECT_EQ(view.column({2, 1}), 12);
    EXPECT_EQ(view.column({1, 2}), 7) << "lo escondido cae en el marcador";
    EXPECT_EQ(view.position(12), (editor::TextPosition{2, 1}));
    EXPECT_EQ(view.position(9), (editor::TextPosition{0, 7}));
    EXPECT_EQ(view.position(11), (editor::TextPosition{2, 1}));
    EXPECT_EQ(document.skipFold({1, 0}, true), (editor::TextPosition{2, 1}));
}

TEST(FoldingTest, FoldsTagsAndComments)
{
    editor::Document document("<header class=\"a\">\n    <p>x</p>\n</header>\n<!-- uno\n dos -->");
    document.setLanguage("html");
    caretAt(document, {4, 8});
    ASSERT_TRUE(document.toggleFold(0));
    ASSERT_TRUE(document.toggleFold(3));
    EXPECT_EQ(editor::viewLine(document, 0).text, "<header class=\"a\">...</header>");
    EXPECT_EQ(editor::viewLine(document, 3).text, "<!--...-->");
}

TEST(FoldingTest, NeverHidesTheCursorNorDeletesWhatIsNotSeen)
{
    editor::Document document(webp);
    document.setLanguage("js");
    caretAt(document, {2, 8});
    ASSERT_TRUE(document.foldAtCursor()) << "el más interior";
    EXPECT_EQ(document.folds().front().anchor.line, 1);
    EXPECT_EQ(document.selections().items[0].cursor.line, 1);
    ASSERT_TRUE(document.foldAtCursor());
    EXPECT_EQ(document.folds().front().anchor.line, 0);

    // Retroceso tras el marcador: primero se abre; no se borra la llave escondida.
    caretAt(document, {5, 1});
    ASSERT_EQ(document.folds().size(), 1u);
    EXPECT_FALSE(document.erase(true, false));
    EXPECT_EQ(document.buffer().line(5), "}");
    EXPECT_TRUE(document.folds().front().anchor.line == 1) << "solo se abre la que se iba a tocar";
    EXPECT_TRUE(document.erase(true, false));

    document.undo();
    caretAt(document, {6, 0});
    ASSERT_TRUE(document.toggleFold(0));
    caretAt(document, {2, 8});
    EXPECT_TRUE(document.folds().empty()) << "ir a una línea escondida abre lo necesario";
}

TEST(FoldingTest, ArrowsSkipWhatClosesOnItsLine)
{
    // La flecha es la del primer abridor de la línea que se puede plegar, igual que probándolos todos.
    const std::pair<const char *, const char *> cases[] = {
        {"js", "a({b: [1]}, (2), {\nc\n})\n"},
        {"js", "f(\"{\", /[(]/, x => { // {\n[\n1]\n})\n"},
        {"js", "} else {\n x\n}\n) (\n)\n"},
        {"js", "`${a}` + { b: `\n${c}` }\n"},
        {"html", "<ul><li>a</li><li><br><img/><x a=\">\"/></li><li>\nb\n</li></ul>\n"},
        {"html", "<div></div><DIV><div/><!-- a --><!--\n-->\n</div>\n"},
        {"html", "<p a=\"<b>\"\n  c=\"d\">\ne\n</p><span></p></span>\n"},
        {"php", "<?php if (a) { ?><div>\n<?= f([1]) ?>\n</div><?php } ?>\n"},
    };
    for (const auto &[language, source] : cases) {
        editor::Document document(source);
        document.setLanguage(language);
        for (int line = 0; line < document.buffer().lineCount(); ++line) {
            std::optional<editor::Fold> expected;
            const std::string &text = document.buffer().line(line);
            for (std::size_t column = 0; column < text.size() && !expected; ++column)
                expected = document.foldFrom({line, static_cast<int>(column)});
            const auto found = document.foldableAt(line);
            ASSERT_EQ(found.has_value(), expected.has_value()) << source << " línea " << line;
            if (found)
                EXPECT_EQ(found->anchor, expected->anchor) << source << " línea " << line;
        }
    }
}

TEST(FoldingTest, ArrowsFollowTheText)
{
    editor::Document document("a {\nb\n}\n");
    document.setLanguage("js");
    ASSERT_TRUE(document.foldableAt(0));
    caretAt(document, {2, 0});
    document.insertText("x");
    EXPECT_TRUE(document.foldableAt(0));
    caretAt(document, {0, 3});
    document.insertText("}");
    EXPECT_FALSE(document.foldableAt(0));
    document.undo();
    EXPECT_TRUE(document.foldableAt(0));
}

TEST(FoldingTest, KeepsIntactFoldsOnReload)
{
    editor::Document document(webp);
    document.setLanguage("js");
    caretAt(document, {6, 0});
    ASSERT_TRUE(document.toggleFold(1));
    ASSERT_TRUE(document.toggleFold(0));
    document.reload("// a\n" + std::string(webp), {});
    ASSERT_EQ(document.folds().size(), 1u);
    EXPECT_EQ(document.folds().front().anchor.line, 1);
    ASSERT_TRUE(document.unfold(document.folds().front().anchor));
    ASSERT_EQ(document.folds().size(), 1u) << "el interior sigue plegado";
    EXPECT_EQ(document.folds().front().anchor.line, 2);
    document.reload("nada\n", {});
    EXPECT_TRUE(document.folds().empty());
}

TEST(FoldingTest, FollowsEditsAndRestoresAPreview)
{
    editor::Document document(webp);
    document.setLanguage("js");
    caretAt(document, {6, 0});
    ASSERT_TRUE(document.toggleFold(0));
    caretAt(document, {0, 0});
    document.insertText("// a\n");
    ASSERT_EQ(document.folds().size(), 1u);
    EXPECT_EQ(document.folds().front().anchor.line, 1);
    document.undo();
    EXPECT_EQ(document.folds().front().anchor.line, 0);
    document.previewReveal({2, 8});
    EXPECT_TRUE(document.folds().empty());
    document.endFoldPreview();
    EXPECT_EQ(document.folds().size(), 1u);

    editor::RowMap rows;
    rows.sync(document);
    EXPECT_EQ(rows.rowCount(), 2);
    EXPECT_EQ(rows.rowAt(1).line, 6);
    document.toggleFold(0);
    rows.sync(document);
    EXPECT_EQ(rows.rowCount(), 7);
}

TEST(DocumentTest, ReadingAndNavigatingLeaveTextAndHistoryAlone)
{
    editor::Document document("function f(a) {\n    if (a) {\n        g([1]);\n    }\n}\n");
    document.setLanguage("js");
    const std::uint64_t revision = document.revision();

    document.lineTarget(":3:9");
    document.previewReveal({2, 8});
    document.endFoldPreview();
    document.setSelections({{{{0, 14}, {0, 14}}}, 0});
    EXPECT_TRUE(document.highlightedPair());
    EXPECT_TRUE(document.jumpToMatchingPair());
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    EXPECT_TRUE(document.toggleFold(1));
    EXPECT_TRUE(document.toggleFold(0));
    editor::RowMap rows;
    rows.sync(document);
    document.reveal({2, 8});

    EXPECT_EQ(document.revision(), revision);
    EXPECT_FALSE(document.modified());
    EXPECT_FALSE(document.undo()) << "nada de esto entra en el historial";
}

namespace {

/// Teclea «key» en «marked» y devuelve el texto con la selección marcada del mismo modo.
std::string typed(const std::string &marked, const std::string &key, const char *language = "js")
{
    auto document = selected(marked, language);
    document.typeText(key);
    std::string result = contents(document);
    const auto item = document.selections().items[0];
    const auto offset = [&](TextPosition at) {
        std::size_t index = 0;
        for (int line = 0; line < at.line; ++line)
            index = result.find('\n', index) + 1;
        return index + static_cast<std::size_t>(at.column);
    };
    const auto a = offset(item.cursor), b = offset(item.anchor);
    result.insert(std::max(a, b), "]");
    result.insert(std::min(a, b), "[");
    return result;
}

}

TEST(DocumentTest, TypedOpenerClosesThePair)
{
    EXPECT_EQ(typed("f[]", "("), "f([])");
    EXPECT_EQ(typed("a = [] b", "["), "a = [[]] b");
    EXPECT_EQ(typed("x([])", "{"), "x({[]})");
    EXPECT_EQ(typed("f[];", "("), "f([]);");
    EXPECT_EQ(typed("f[];", "["), "f[[]];");
    EXPECT_EQ(typed("f[];", "{"), "f{[];");
    EXPECT_EQ(typed("f[]x", "("), "f([]x");
    EXPECT_EQ(typed("// a []", "("), "// a ([])");
    EXPECT_EQ(typed("if (a) []\n    b();", "{"), "if (a) {[]}\n    b();");
}

TEST(DocumentTest, TypedQuoteClosesThePair)
{
    EXPECT_EQ(typed("a = []", "\""), "a = \"[]\"");
    EXPECT_EQ(typed("f([])", "'"), "f('[]')");
    EXPECT_EQ(typed("don[]", "'"), "don'[]");
    EXPECT_EQ(typed("x1[]", "\""), "x1\"[]");
    EXPECT_EQ(typed("a_[]", "\""), "a_\"[]");
    EXPECT_EQ(typed("a = []x", "\""), "a = \"[]x");
    EXPECT_EQ(typed("a = [];", "\""), "a = \"[];");
    EXPECT_EQ(typed("a = \"hola []", "\""), "a = \"hola \"[]");
    EXPECT_EQ(typed("a = \"it []", "'"), "a = \"it '[]'");
    EXPECT_EQ(typed("<?php\n$a = \"x\ny []", "\"", "php"), "<?php\n$a = \"x\ny \"[]");
    EXPECT_EQ(typed("// di []", "\""), "// di \"[]\"");
    EXPECT_EQ(typed("<p class=[]>", "\"", "html"), "<p class=\"[]\">");
    EXPECT_EQ(typed("di []", "\"", "html"), "di \"[]\"");
    EXPECT_EQ(typed("di []", "\"", ""), "di \"[]\"");
}

TEST(DocumentTest, BacktickPairsOnlyInJavaScript)
{
    EXPECT_EQ(typed("a = []", "`"), "a = `[]`");
    EXPECT_EQ(typed("<script>\na = []\n</script>", "`", "html"), "<script>\na = `[]`\n</script>");
    EXPECT_EQ(typed("a = []", "`", "php"), "a = `[]");
    EXPECT_EQ(typed("<?php\n$a = []", "`", "php"), "<?php\n$a = `[]");
    EXPECT_EQ(typed("a = []", "`", ""), "a = `[]");
    EXPECT_EQ(typed("a = `x []", "`"), "a = `x `[]");
}

TEST(DocumentTest, TypedCloserSkipsTheOneThatFollows)
{
    EXPECT_EQ(typed("f([])", ")"), "f()[]");
    EXPECT_EQ(typed("    []}", "}"), "    }[]");
    EXPECT_EQ(typed("\"a[]\"", "\""), "\"a\"[]");
    EXPECT_EQ(typed("a[]", ")"), "a)[]");
    EXPECT_EQ(typed("    []", "}"), "}[]") << "sin cierre que saltar, baja la sangría como antes";

    auto document = selected("f([])", "js");
    document.typeText(")");
    EXPECT_FALSE(document.modified()) << "saltar no edita";
}

TEST(DocumentTest, TypedPairWrapsTheSelection)
{
    EXPECT_EQ(typed("a [bc] d", "("), "a ([bc]) d");
    EXPECT_EQ(typed("a[bc]d", "\""), "a\"[bc]\"d");
    EXPECT_EQ(typed("[a\nb]", "{"), "{[a\nb]}");
    EXPECT_EQ(typed("a [bc] d", ")"), "a )[] d");

    auto document = selected("a [bc] d", "js");
    document.typeText("(");
    document.undo();
    EXPECT_EQ(contents(document), "a bc d");
    document.redo();
    EXPECT_EQ(document.selections().items[0].anchor, (TextPosition{0, 3}));
    EXPECT_EQ(document.selections().items[0].cursor, (TextPosition{0, 5}));
}

TEST(DocumentTest, BackspaceDeletesAnEmptyPair)
{
    for (const char *pair : {"()", "[]", "{}", "\"\"", "''", "``"}) {
        Document document("a " + std::string(pair) + " b");
        document.setLanguage("js");
        select(document, {0, 3}, {0, 3});
        ASSERT_TRUE(document.eraseToAll({{0, 2}}, true)) << pair;
        EXPECT_EQ(content(document), "a  b") << pair;
    }
    Document forward("()");
    select(forward, {0, 1}, {0, 1});
    forward.erase(false, false);
    EXPECT_EQ(content(forward), "(") << "Suprimir borra solo lo de delante";
}

TEST(DocumentTest, TypedPairWithSeveralCursors)
{
    Document document("a \nb x\n");
    document.setLanguage("js");
    document.setSelections({{{{0, 2}, {0, 2}}, {{1, 2}, {1, 2}}}, 0});
    document.typeText("(");
    EXPECT_EQ(content(document), "a ()\nb (x\n");
}

TEST(DocumentTest, CutAndCopyTakeTheWholeLineWithoutSelection)
{
    Document document("uno\ndos beta\ntres");
    select(document, {1, 4}, {1, 4});
    EXPECT_EQ(document.lineClipboardText(), "dos beta\n");
    ASSERT_TRUE(document.eraseLines());
    EXPECT_EQ(content(document), "uno\ntres");
    EXPECT_EQ(cursor(document), (TextPosition{1, 0}));
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "uno\ndos beta\ntres");

    // La última, sin salto final: queda el de la anterior.
    select(document, {2, 2}, {2, 2});
    EXPECT_EQ(document.lineClipboardText(), "tres\n");
    ASSERT_TRUE(document.eraseLines());
    EXPECT_EQ(content(document), "uno\ndos beta\n");

    // Con selección, ni una cosa ni la otra.
    select(document, {1, 3}, {1, 0});
    EXPECT_EQ(document.lineClipboardText(), "");
    EXPECT_FALSE(document.eraseLines());
}

TEST(DocumentTest, AWholeLineIsPastedAboveTheCursorLine)
{
    Document document("uno\ncuatro");
    select(document, {1, 2}, {1, 2});
    ASSERT_TRUE(document.pasteLines("dos\r\n"));
    EXPECT_EQ(content(document), "uno\ndos\ncuatro");
    EXPECT_EQ(cursor(document), (TextPosition{2, 2}));
    select(document, {0, 0}, {0, 0});
    ASSERT_TRUE(document.pasteLines("cero\n"));
    EXPECT_EQ(content(document), "cero\nuno\ndos\ncuatro");
    EXPECT_EQ(cursor(document), (TextPosition{1, 0}));
    // Sobre una selección se pega como siempre.
    select(document, {1, 3}, {1, 0});
    ASSERT_TRUE(document.pasteLines("x\n"));
    EXPECT_EQ(content(document), "cero\nx\n\ndos\ncuatro");
}

TEST(DocumentTest, WholeLinesWithSeveralCursors)
{
    Document document("a\nb\nc\n");
    document.setSelections({{{{0, 0}, {0, 0}}, {{0, 1}, {0, 1}}, {{2, 1}, {2, 1}}}, 0});
    EXPECT_EQ(document.lineClipboardText(), "a\nc\n");
    ASSERT_TRUE(document.eraseLines());
    EXPECT_EQ(content(document), "b\n");
}
