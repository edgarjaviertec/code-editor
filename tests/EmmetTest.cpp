#include "editor/Document.hpp"
#include "editor/Emmet.hpp"

#include <gtest/gtest.h>

#include <string>

using editor::Document;
using editor::Selection;
using editor::emmet::abbreviationLength;
using editor::emmet::expand;
using editor::emmet::languageAt;

namespace {

std::string content(const Document &document)
{
    const auto &buffer = document.buffer();
    const int last = buffer.lineCount() - 1;
    return buffer.text({{0, 0}, {last, static_cast<int>(buffer.line(last).size())}});
}

std::string html(std::string_view abbreviation, std::string_view indent = "\t")
{
    const auto result = expand(abbreviation, "html", indent);
    return result ? result->text : "<sin expansión>";
}

std::string css(std::string_view abbreviation)
{
    const auto result = expand(abbreviation, "css", "\t");
    return result ? result->text : "<sin expansión>";
}

void putCursor(Document &document, int line, int column)
{
    document.setSelections({{{{line, column}, {line, column}}}, 0});
}

}

TEST(EmmetTest, Basic)
{
    EXPECT_EQ(html("a"), "<a href=\"\"></a>");
    EXPECT_EQ(html("p{Hola}"), "<p>Hola</p>");
    EXPECT_EQ(html(".box"), "<div class=\"box\"></div>");
    EXPECT_EQ(html("a#x.y.z[title=\"un título\" target=_blank]"),
              "<a href=\"\" id=\"x\" class=\"y z\" title=\"un título\" target=\"_blank\"></a>");
    EXPECT_EQ(html("img[alt=x]"), "<img src=\"\" alt=\"x\">");
    EXPECT_EQ(html("button.btn[disabled]"), "<button class=\"btn\" disabled=\"disabled\"></button>");
    EXPECT_EQ(html("br"), "<br>");
    EXPECT_EQ(html("input"), "<input type=\"text\">");
    EXPECT_EQ(html("div{\"hola\"}"), "<div>\"hola\"</div>");
    EXPECT_EQ(html("!"),
              "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n\t<meta charset=\"UTF-8\">\n"
              "\t<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">\n"
              "\t<title>Document</title>\n</head>\n<body>\n\t\n</body>\n</html>");
}

TEST(EmmetTest, CaretGoesToTheFirstPlaceToType)
{
    const auto list = expand("ul>li.item*2", "html", "\t");
    ASSERT_TRUE(list);
    EXPECT_EQ(list->text, "<ul>\n\t<li class=\"item\"></li>\n\t<li class=\"item\"></li>\n</ul>");
    EXPECT_EQ(list->text.substr(0, static_cast<std::size_t>(list->caret)), "<ul>\n\t<li class=\"item\">");

    // Un enlace vacío empieza por su `href`.
    const auto link = expand("a", "html", "\t");
    ASSERT_TRUE(link);
    EXPECT_EQ(link->text.substr(0, static_cast<std::size_t>(link->caret)), "<a href=\"");

    // Sin nada que rellenar, al final.
    const auto text = expand("p{Hola}", "html", "\t");
    ASSERT_TRUE(text);
    EXPECT_EQ(text->caret, static_cast<int>(text->text.size()));

    // El documento base deja el cursor en el cuerpo.
    const auto doc = expand("!", "html", "\t");
    ASSERT_TRUE(doc);
    EXPECT_EQ(doc->text.substr(static_cast<std::size_t>(doc->caret)), "\n</body>\n</html>");
}

TEST(EmmetTest, Nesting)
{
    EXPECT_EQ(html("div>p>span+em"), "<div>\n\t<p><span></span><em></em></p>\n</div>");
    EXPECT_EQ(html("ul>li>a{x}^li"), "<ul>\n\t<li><a href=\"\">x</a></li>\n\t<li></li>\n</ul>");
    EXPECT_EQ(html("div>p^span"), "<div>\n\t<p></p>\n</div>\n<span></span>");
    EXPECT_EQ(html("div>ul>li*2^^footer"), "<div>\n\t<ul>\n\t\t<li></li>\n\t\t<li></li>\n\t</ul>\n</div>\n<footer></footer>");
    EXPECT_EQ(html("div>(h1+p)*2"), "<div>\n\t<h1></h1>\n\t<p></p>\n\t<h1></h1>\n\t<p></p>\n</div>");
    EXPECT_EQ(html("div>(p>b)+i"), "<div>\n\t<p><b></b></p>\n\t<i></i>\n</div>");
    // Etiquetas que se deducen del padre.
    EXPECT_EQ(html("ul>.x"), "<ul>\n\t<li class=\"x\"></li>\n</ul>");
    EXPECT_EQ(html("table>.r>.c"), "<table>\n\t<tr class=\"r\">\n\t\t<td class=\"c\"></td>\n\t</tr>\n</table>");
    EXPECT_EQ(html("p>.x"), "<p><span class=\"x\"></span></p>");
    // Los hijos de html no se sangran.
    EXPECT_EQ(html("html>body>p"), "<html>\n<body>\n\t<p></p>\n</body>\n</html>");
    // Texto suelto entre elementos y tres hermanos en línea: cada uno en su línea.
    EXPECT_EQ(html("div>{x}+p"), "<div>\n\tx\n\t<p></p>\n</div>");
    EXPECT_EQ(html("p>a+a+a"),
              "<p>\n\t<a href=\"\"></a>\n\t<a href=\"\"></a>\n\t<a href=\"\"></a>\n</p>");
}

TEST(EmmetTest, Multiply)
{
    EXPECT_EQ(html("ul>li{$}*3"), "<ul>\n\t<li>1</li>\n\t<li>2</li>\n\t<li>3</li>\n</ul>");
    EXPECT_EQ(html("ul#nav>li.item$*2>a{Item $}"),
              "<ul id=\"nav\">\n\t<li class=\"item1\"><a href=\"\">Item 1</a></li>\n"
              "\t<li class=\"item2\"><a href=\"\">Item 2</a></li>\n</ul>");
    EXPECT_EQ(html("li.a$$*3"),
              "<li class=\"a01\"></li>\n<li class=\"a02\"></li>\n<li class=\"a03\"></li>");
    EXPECT_EQ(html("li{$@3}*2"), "<li>3</li>\n<li>4</li>");
    EXPECT_EQ(html("li{$@-}*3"), "<li>3</li>\n<li>2</li>\n<li>1</li>");
    // Cuatro elementos en línea seguidos: cada uno en su línea.
    EXPECT_EQ(html("(a+b)*2"), "<a href=\"\"></a>\n<b></b>\n<a href=\"\"></a>\n<b></b>");
    EXPECT_EQ(html("li*501"), "<sin expansión>");
    EXPECT_EQ(html("li*0"), "<sin expansión>");
}

TEST(EmmetTest, IndentUnit)
{
    EXPECT_EQ(html("ul>li*2", "  "), "<ul>\n  <li></li>\n  <li></li>\n</ul>");
    EXPECT_EQ(html("div>ul>li", "    "), "<div>\n    <ul>\n        <li></li>\n    </ul>\n</div>");
}

TEST(EmmetTest, Css)
{
    EXPECT_EQ(css("m10"), "margin: 10px;");
    EXPECT_EQ(css("p0"), "padding: 0;");
    EXPECT_EQ(css("df"), "display: flex;");
    EXPECT_EQ(css("dib"), "display: inline-block;");
    EXPECT_EQ(css("w100"), "width: 100px;");
    EXPECT_EQ(css("w100p"), "width: 100%;");
    EXPECT_EQ(css("h50%"), "height: 50%;");
    EXPECT_EQ(css("c#f00"), "color: #f00;");
    EXPECT_EQ(css("c#1"), "color: #111;");
    EXPECT_EQ(css("c#12"), "color: #121212;");
    EXPECT_EQ(css("bd1-s#f.5"), "border: 1px solid rgba(255, 255, 255, 0.5);");
    EXPECT_EQ(css("mt-10"), "margin-top: -10px;");
    EXPECT_EQ(css("m10-20"), "margin: 10px 20px;");
    EXPECT_EQ(css("m0-auto"), "margin: 0 auto;");
    EXPECT_EQ(css("lh1.5"), "line-height: 1.5;");
    EXPECT_EQ(css("fz1.5e"), "font-size: 1.5em;");
    EXPECT_EQ(css("fz16px"), "font-size: 16px;");
    EXPECT_EQ(css("zi10"), "z-index: 10;");
    EXPECT_EQ(css("fw700"), "font-weight: 700;");
    EXPECT_EQ(css("posa"), "position: absolute;");
    EXPECT_EQ(css("tac"), "text-align: center;");
    EXPECT_EQ(css("bgc#000"), "background-color: #000;");
    EXPECT_EQ(css("m10!"), "margin: 10px !important;");
    // Sin valor: el cursor queda donde se escribe el valor.
    const auto bare = expand("m", "css", "\t");
    ASSERT_TRUE(bare);
    EXPECT_EQ(bare->text, "margin: ;");
    EXPECT_EQ(bare->caret, 8);
    const auto full = expand("m10", "css", "\t");
    ASSERT_TRUE(full);
    EXPECT_EQ(full->caret, static_cast<int>(full->text.size()));
}

TEST(EmmetTest, Unknown)
{
    // Una palabra suelta que no es etiqueta no se expande; con estructura sí.
    EXPECT_EQ(html("hello"), "<sin expansión>");
    EXPECT_EQ(html("hello>p"), "<hello>\n\t<p></p>\n</hello>");
    EXPECT_EQ(html("mi-elemento"), "<mi-elemento></mi-elemento>");
    EXPECT_EQ(html(""), "<sin expansión>");
    EXPECT_EQ(html("div>"), "<sin expansión>");
    EXPECT_EQ(html("div[a=\"b]"), "<sin expansión>");
    EXPECT_EQ(html("(div"), "<sin expansión>");
    EXPECT_EQ(html("div)"), "<sin expansión>");
    EXPECT_EQ(html("*3"), "<sin expansión>");
    EXPECT_EQ(css("color"), "<sin expansión>");
    EXPECT_EQ(css("margin"), "<sin expansión>");
    EXPECT_EQ(css("xyz10"), "<sin expansión>");
    EXPECT_EQ(css("10"), "<sin expansión>");
    EXPECT_FALSE(expand("div", "js", "\t"));
    EXPECT_FALSE(expand("div", "", "\t"));
    EXPECT_FALSE(expand("div", "php", "\t"));
}

TEST(EmmetTest, FindsTheAbbreviationBeforeTheCursor)
{
    EXPECT_EQ(abbreviationLength("  ul>li.item*2", "html"), 12u);
    EXPECT_EQ(abbreviationLength("texto previo ul>li", "html"), 5u);
    EXPECT_EQ(abbreviationLength("a[href=x title]", "html"), 15u);
    EXPECT_EQ(abbreviationLength("p{Hola mundo}", "html"), 13u);
    EXPECT_EQ(abbreviationLength("<div class=\"x\">ul>li", "html"), 5u);
    EXPECT_EQ(abbreviationLength("<div>", "html"), 0u);
    EXPECT_EQ(abbreviationLength("</p>", "html"), 0u);
    EXPECT_EQ(abbreviationLength("", "html"), 0u);
    EXPECT_EQ(abbreviationLength("  ", "html"), 0u);
    EXPECT_EQ(abbreviationLength("  m10", "css"), 3u);
    EXPECT_EQ(abbreviationLength("color: m10", "css"), 3u);
    EXPECT_EQ(abbreviationLength("bd1-s#f.5", "css"), 9u);
    EXPECT_EQ(abbreviationLength("m10", "json"), 0u);
}

TEST(EmmetTest, LanguageDependsOnWhereTheCursorIs)
{
    EXPECT_EQ(languageAt("<p>", "html"), "html");
    EXPECT_EQ(languageAt("<style>\n", "html"), "css");
    EXPECT_EQ(languageAt("<style>a{}</style>\n", "html"), "html");
    EXPECT_EQ(languageAt("<script>\n", "html"), "");
    EXPECT_EQ(languageAt("<script>x</script>\n<p>", "html"), "html");
    EXPECT_EQ(languageAt("<scripting>", "html"), "html");
    EXPECT_EQ(languageAt("<?php echo 1; ", "php"), "");
    EXPECT_EQ(languageAt("<?php echo 1; ?>\n", "php"), "html");
    EXPECT_EQ(languageAt("<?= $x ", "php"), "");
    EXPECT_EQ(languageAt("<?= $x ?> <style>", "php"), "css");
    EXPECT_EQ(languageAt("hola", "php"), "html");
    EXPECT_EQ(languageAt("a{}", "css"), "css");
    EXPECT_EQ(languageAt("<p>", "json"), "");
    EXPECT_EQ(languageAt("<p>", ""), "");
}

TEST(EmmetTest, DocumentExpandsOnTheCaretLine)
{
    Document document("<body>\n\tul>li*2\n</body>\n");
    putCursor(document, 1, 8);
    ASSERT_TRUE(document.expandAbbreviation("html", "\t"));
    // Las líneas nuevas toman la sangría de la línea de la abreviatura.
    EXPECT_EQ(content(document), "<body>\n\t<ul>\n\t\t<li></li>\n\t\t<li></li>\n\t</ul>\n</body>\n");
    // El cursor queda dentro del primer <li>.
    EXPECT_EQ(document.selections().items[0].cursor.line, 2);
    EXPECT_EQ(document.selections().items[0].cursor.column, 6);
    EXPECT_EQ(document.selections().items[0].anchor, document.selections().items[0].cursor);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "<body>\n\tul>li*2\n</body>\n");
    EXPECT_EQ(document.selections().items[0].cursor.column, 8);
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.selections().items[0].cursor.line, 2);
    EXPECT_EQ(document.selections().items[0].cursor.column, 6);
}

TEST(EmmetTest, DocumentUsesTheRequestedIndent)
{
    Document document("  div>p\n");
    putCursor(document, 0, 9);
    ASSERT_TRUE(document.expandAbbreviation("html", "  "));
    EXPECT_EQ(content(document), "  <div>\n    <p></p>\n  </div>\n");
}

TEST(EmmetTest, DocumentExpandsTheSelection)
{
    Document document("x ul>li{a b} y\n");
    // Con selección se usa la selección, aunque haya espacios.
    document.setSelections({{{{0, 12}, {0, 2}}}, 0});
    ASSERT_TRUE(document.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(document), "x <ul>\n\t<li>a b</li>\n</ul> y\n");

    Document twoLines("a\nb\n");
    twoLines.setSelections({{{{1, 1}, {0, 0}}}, 0});
    EXPECT_FALSE(twoLines.expandAbbreviation("html", "\t"));
}

TEST(EmmetTest, SeveralCursorsAreOneUndoStep)
{
    Document document("ul>li\np.a\n.b");
    document.setSelections({{{{0, 5}, {0, 5}}, {{1, 3}, {1, 3}}, {{2, 2}, {2, 2}}}, 0});
    ASSERT_TRUE(document.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(document),
              "<ul>\n\t<li></li>\n</ul>\n<p class=\"a\"></p>\n<div class=\"b\"></div>");
    ASSERT_EQ(document.selections().items.size(), 3u);
    EXPECT_EQ(document.selections().items[0].cursor.line, 1);
    EXPECT_EQ(document.selections().items[0].cursor.column, 5);
    EXPECT_EQ(document.selections().items[1].cursor.line, 3);
    EXPECT_EQ(document.selections().items[2].cursor.line, 4);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "ul>li\np.a\n.b");
    EXPECT_EQ(document.selections().items.size(), 3u);
    EXPECT_FALSE(document.undo());
}

TEST(EmmetTest, InvalidAbbreviationChangesNothing)
{
    Document document("hello\n");
    putCursor(document, 0, 5);
    EXPECT_FALSE(document.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(document), "hello\n");
    EXPECT_FALSE(document.modified());

    // Con varios cursores solo se expanden los válidos.
    Document mixed("hello\nul>li\n");
    mixed.setSelections({{{{0, 5}, {0, 5}}, {{1, 5}, {1, 5}}}, 0});
    ASSERT_TRUE(mixed.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(mixed), "hello\n<ul>\n\t<li></li>\n</ul>\n");

    // Sin lenguaje (archivo sin extensión o de otro tipo) no se expande.
    Document plain("ul>li\n");
    putCursor(plain, 0, 5);
    EXPECT_FALSE(plain.expandAbbreviation("", "\t"));
    EXPECT_FALSE(plain.expandAbbreviation("json", "\t"));
    EXPECT_EQ(content(plain), "ul>li\n");
}

TEST(EmmetTest, DocumentFollowsTheLanguageAtTheCursor)
{
    // En PHP solo se expande fuera de `<?php … ?>`.
    Document php("<?php\n$x = ul>li;\n?>\n<div>\nul>li\n");
    putCursor(php, 1, 12);
    EXPECT_FALSE(php.expandAbbreviation("php", "\t"));
    putCursor(php, 4, 5);
    ASSERT_TRUE(php.expandAbbreviation("php", "\t"));
    EXPECT_EQ(content(php), "<?php\n$x = ul>li;\n?>\n<div>\n<ul>\n\t<li></li>\n</ul>\n");

    // Dentro de <style> de un HTML la abreviatura es CSS.
    Document page("<style>\n  m10\n</style>\n");
    putCursor(page, 1, 5);
    ASSERT_TRUE(page.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(page), "<style>\n  margin: 10px;\n</style>\n");

    // Y dentro de <script> no hay expansión.
    Document script("<script>\nul>li\n</script>\n");
    putCursor(script, 1, 5);
    EXPECT_FALSE(script.expandAbbreviation("html", "\t"));
}

TEST(EmmetTest, EachCursorUsesTheLanguageWhereItIs)
{
    Document document("<?php\np\n?>\n<STYLE>\nm10\n</style>\n<script>\np\n</script>\np <?php p ?> p\n");
    document.setSelections({{{{1, 1}, {1, 1}}, {{4, 3}, {4, 3}}, {{7, 1}, {7, 1}},
                             {{9, 1}, {9, 1}}, {{9, 9}, {9, 9}}, {{9, 14}, {9, 14}}}, 0});
    ASSERT_TRUE(document.expandAbbreviation("php", "\t"));
    EXPECT_EQ(content(document), "<?php\np\n?>\n<STYLE>\nmargin: 10px;\n</style>\n<script>\np\n</script>\n"
                                 "<p></p> <?php p ?> <p></p>\n");
}

TEST(EmmetTest, DocumentExpandsCss)
{
    Document document("a {\n\tbd1-s#f.5\n}\n");
    putCursor(document, 1, 10);
    ASSERT_TRUE(document.expandAbbreviation("css", "\t"));
    EXPECT_EQ(content(document), "a {\n\tborder: 1px solid rgba(255, 255, 255, 0.5);\n}\n");
    EXPECT_EQ(document.selections().items[0].cursor.line, 1);
}

TEST(EmmetTest, EmptyAttributeGetsTheCaret)
{
    Document document("a");
    putCursor(document, 0, 1);
    ASSERT_TRUE(document.expandAbbreviation("html", "\t"));
    EXPECT_EQ(content(document), "<a href=\"\"></a>");
    EXPECT_EQ(document.selections().items[0].cursor.column, 9);
}

TEST(EmmetTest, DocumentExpandsInsideAnHtmlHeredoc)
{
    // Solo <<<HTML y <<<'HTML', y ni la línea que abre ni la que cierra.
    const auto expands = [](std::string_view text, int line, int column) {
        Document document(text);
        document.setLanguage("php");
        putCursor(document, line, column);
        return document.expandAbbreviation("php", "\t") ? content(document) : std::string();
    };
    EXPECT_EQ(expands("<?php\n$a = <<<HTML\nul>li\nHTML;\n", 2, 5), "<?php\n$a = <<<HTML\n<ul>\n\t<li></li>\n</ul>\nHTML;\n");
    EXPECT_EQ(expands("<?php\necho <<<'HTML'\n  p\n  HTML;\n", 2, 3), "<?php\necho <<<'HTML'\n  <p></p>\n  HTML;\n");
    // Un «?>» dentro del heredoc no lo cierra.
    EXPECT_EQ(expands("<?php\n$a = <<<HTML\n?>\np\nHTML;\n", 3, 1), "<?php\n$a = <<<HTML\n?>\n<p></p>\nHTML;\n");
    EXPECT_EQ(expands("<?php\n$a = <<<HTML\n<style>\nm10\n</style>\nHTML;\n", 3, 3),
              "<?php\n$a = <<<HTML\n<style>\nmargin: 10px;\n</style>\nHTML;\n");
    EXPECT_EQ(expands("<?php\n$a = <<<SQL\np\nSQL;\n", 2, 1), "");
    EXPECT_EQ(expands("<?php\n$a = 'x\np\n';\n", 2, 1), "");
    EXPECT_EQ(expands("<?php\n// language=HTML\n$a = \"\np\n\";\n", 3, 1), "");
    EXPECT_EQ(expands("<?php\n// $a = <<<HTML\np\n", 2, 1), "");
    EXPECT_EQ(expands("<?php\n$a = <<<HTML\nHTML\n", 2, 4), "");
    EXPECT_EQ(expands("<?php\n$a = <<<HTML\n<script>\np\n</script>\nHTML;\n", 3, 1), "");
}

TEST(EmmetTest, HeredocVariablesAreKept)
{
    const auto expands = [](const std::string &line) {
        Document document("<?php\n$a = <<<HTML\n" + line + "\nHTML;\n");
        document.setLanguage("php");
        putCursor(document, 2, static_cast<int>(line.size()));
        if (!document.expandAbbreviation("php", "\t"))
            return std::string();
        const auto all = content(document);
        const auto from = all.find("<<<HTML\n") + 8;
        return all.substr(from, all.rfind("\nHTML;") - from);
    };
    EXPECT_EQ(expands("p{$nombre}"), "<p>$nombre</p>");
    EXPECT_EQ(expands("p{{$nombre}}"), "<p>{$nombre}</p>");
    EXPECT_EQ(expands("p{Hola {$usuario->nombre}}"), "<p>Hola {$usuario->nombre}</p>");
    EXPECT_EQ(expands("p.{$clase}"), "<p class=\"{$clase}\"></p>");
    EXPECT_EQ(expands("p.item-$tipo"), "<p class=\"item-$tipo\"></p>");
    EXPECT_EQ(expands("a[href=$url]"), "<a href=\"$url\"></a>");
    // La numeración de Emmet sigue igual.
    EXPECT_EQ(expands("p.item$*2"), "<p class=\"item1\"></p>\n<p class=\"item2\"></p>");
    // Una variable sola no es una abreviatura.
    EXPECT_EQ(expands("$nombre"), "");
    EXPECT_EQ(expands("{$nombre}"), "");
    EXPECT_EQ(expands("<td>{$fila['id']}"), "");
    EXPECT_EQ(expands("$usuario->nombre"), "");
    EXPECT_EQ(expands("<style>a { color: $color"), "");
}

TEST(EmmetTest, NestedBracesAndBracedNames)
{
    EXPECT_EQ(expand("p{{x}}", "html", "\t")->text, "<p>{x}</p>");
    EXPECT_EQ(expand("p.{x}", "html", "\t")->text, "<p class=\"{x}\"></p>");
    EXPECT_EQ(expand("p#id-{x}", "html", "\t")->text, "<p id=\"id-{x}\"></p>");
    // Como en PhpStorm; fuera de PHP «$» sigue siendo la numeración.
    EXPECT_EQ(expand("p{{$nombre}}", "html", "\t")->text, "<p>{1nombre}</p>");
    EXPECT_EQ(expand("p.{$clase}", "html", "\t")->text, "<p class=\"{1clase}\"></p>");
    // Tras un nombre completo las llaves siguen siendo el texto.
    EXPECT_EQ(expand("p.a{x}", "html", "\t")->text, "<p class=\"a\">x</p>");
    EXPECT_FALSE(expand("p{{x}", "html", "\t"));
    // «{{ }}» sola es de las plantillas: no se le quita una llave.
    EXPECT_FALSE(expand("{{ nombre }}", "html", "\t"));
}

TEST(EmmetTest, DocumentTakesTheClosersAfterTheCursor)
{
    // «|» es el cursor; los cierres que le siguen son los que puso el autocierre.
    const auto expands = [](std::string line) {
        const auto column = line.find('|');
        line.erase(column, 1);
        Document document(line);
        putCursor(document, 0, static_cast<int>(column));
        return document.expandAbbreviation("html", "\t") ? content(document) : std::string();
    };
    EXPECT_EQ(expands("p{Hola|}"), "<p>Hola</p>");
    EXPECT_EQ(expands("p{Hola mundo |}"), "<p>Hola mundo </p>");
    EXPECT_EQ(expands("p{{x|}}"), "<p>{x}</p>");
    EXPECT_EQ(expands("p[title|]"), "<p title=\"\"></p>");
    EXPECT_EQ(expands("p[title=\"a|\"]"), "<p title=\"a\"></p>");
    EXPECT_EQ(expands("(p+p|)"), "<p></p>\n<p></p>");
    EXPECT_EQ(expands("(ver p|)"), "(ver <p></p>)");
    EXPECT_EQ(expands("{{ p|}}"), "{{ <p></p>}}");
}
