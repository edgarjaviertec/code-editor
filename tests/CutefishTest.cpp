#include "CodeLayout.h"
#include "EditorTheme.h"
#include "FileActions.h"
#include "FilePalette.h"
#include "FindBar.h"
#include "LineGutter.h"
#include "MainWindow.h"
#include "ProjectSidebar.h"
#include "RemoteEdits.h"
#include "StatusBar.h"
#include "ui/label.h"

#include "editor/Document.hpp"
#include "editor/Remote.hpp"
#include "editor/Syntax.hpp"
#include "ui/application.h"
#include "ui/clipboard.h"
#include "ui/scroll_view.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/list_view.h"
#include "ui/image.h"
#include "base/i18n.h"
#include "ui/test_driver.h"
#include "ui/text_field.h"
#include "ui/test_input.h"
#include "ui/theme.h"

#include <cmath>
#include <cstring>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <unistd.h>

namespace fs = std::filesystem;
using Driver = ui::TestDriver;

namespace {

std::unique_ptr<Driver> drive(ui::Window &window)
{
    auto driver = std::make_unique<Driver>(window, [](const std::string &message) { ADD_FAILURE() << message; });
    driver->layout();
    return driver;
}

/// Pulsa un botón del diálogo abierto sobre la ventana.
void answer(MainWindow &window, const std::string &button)
{
    auto driver = drive(window.window());
    ASSERT_TRUE(Driver::waitFor([&] { return driver->dialog() != nullptr; }));
    ui::Window *dialog = driver->dialog();
    auto inside = drive(*dialog);
    ASSERT_TRUE(inside->clickText(button));
    ASSERT_TRUE(Driver::waitFor([&] { return driver->dialog() == nullptr; }));
}

}

// Una sola aplicación por proceso: cada TEST corre en el suyo con CTest.
class CutefishTest : public ::testing::Test {
protected:
    char name[14] = "cutefish_test";
    char *arguments[2] = {name, nullptr};
    int count = 1;
    ui::Application application{count, arguments, ui::Application::Platform::Headless};
    editor::EditorEngine engine;
    FileActions files{engine};
};

TEST_F(CutefishTest, FirstFrame)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    engine.document(window.currentDocument())->insertText("a😀ñ");
    EXPECT_EQ(canvas->text(), "a😀ñ");

    const ui::Image frame = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(frame.isNull());

    window.window().resize({800, 500});
    driver->layout();
    EXPECT_GT(canvas->geometry().width, 640);
}

TEST_F(CutefishTest, LineNumberGutter)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    editor::Document &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    driver->typeText("uno dos");
    driver->layout();

    // El canal crece al pasar de 99 a 100 líneas y de ahí a 100 000.
    const auto mode = window.window().textLayoutMode();
    EXPECT_EQ(LineGutter::width(1, mode, 1), LineGutter::width(99, mode, 1));
    EXPECT_GT(LineGutter::width(100, mode, 1), LineGutter::width(99, mode, 1));
    EXPECT_GT(LineGutter::width(100000, mode, 1), LineGutter::width(100, mode, 1));

    // Ocultarlo devuelve el margen y lo muestra otra vez.
    ASSERT_TRUE(LineGutter::isShown());
    const double withGutter = canvas->textLeft();
    LineGutter::setShown(false);
    canvas->gutterChanged();
    driver->layout();
    const double withoutGutter = canvas->textLeft();
    EXPECT_GT(withGutter - withoutGutter, 20);
    LineGutter::setShown(true);
    canvas->gutterChanged();
    driver->layout();
    EXPECT_EQ(canvas->textLeft(), withGutter);
    EXPECT_EQ(canvas->positionAt({withGutter + 1, 12}).column, 0);

    // Un clic en el canal no mueve el cursor; uno en el texto sí.
    const auto before = document.selections().items[0].cursor;
    ASSERT_EQ(before.column, 7);
    const auto inGutter = canvas->mapToWindow({withGutter - 20, 12});
    ui::TestInput::press(window.window(), inGutter);
    ui::TestInput::release(window.window(), inGutter);
    EXPECT_EQ(document.selections().items[0].cursor.column, before.column);
    const auto inText = canvas->mapToWindow({withGutter + 1, 12});
    ui::TestInput::press(window.window(), inText);
    ui::TestInput::release(window.window(), inText);
    EXPECT_EQ(document.selections().items[0].cursor.column, 0);

    // Cambia el ancho con las líneas y se pinta sin fallar.
    canvas->textInput({.commit = std::string(200, '\n')});
    driver->layout();
    EXPECT_GT(canvas->textLeft(), withGutter);
    EXPECT_FALSE(ui::TestInput::presentFrame(window.window()).isNull());
}

TEST_F(CutefishTest, StatusBarShowsDocumentState)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    auto *bar = driver->find<StatusBar>("statusBar");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(bar, nullptr);
    canvas->setFocus();
    driver->typeText("uno dos");
    driver->layout();

    // Cada pieza cabe dentro de la barra, a la derecha de la posición y sin solaparse.
    const auto items = bar->items();
    ASSERT_EQ(items.size(), 6u);
    double previousRight = 0;
    for (const StatusItem *item : items) {
        if (!item->isVisible())
            continue;
        EXPECT_GE(item->geometry().x, previousRight) << item->label()->text();
        EXPECT_LE(item->geometry().x + item->geometry().width, bar->geometry().width);
        previousRight = item->geometry().x + item->geometry().width;
    }
    EXPECT_EQ(items[0]->label()->text(), "Ln 1, col 8");
    EXPECT_EQ(items[3]->label()->text(), "Plain Text");
    EXPECT_EQ(items[4]->label()->text(), "LF");
    EXPECT_EQ(items[5]->label()->text(), "UTF-8");
    EXPECT_FALSE(items[1]->isVisible());
    driver->typeKey('=', ui::ControlModifier);
    EXPECT_TRUE(items[1]->isVisible());
}

TEST_F(CutefishTest, IndentationLikeSublime)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    auto *bar = driver->find<StatusBar>("statusBar");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(bar, nullptr);
    editor::Document &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("\tx\n"));
    driver->layout();

    // Por defecto, como Sublime: tabulaciones y ancho 4.
    const auto &indentation = bar->items()[2];
    EXPECT_EQ(canvas->tabSize(), 4);
    EXPECT_EQ(indentation->label()->text(), "Tab Width: 4");
    const double wide = canvas->caretRectAt({0, 1}).x;

    // Un ancho menor acerca el texto que sigue a la tabulación y la barra lo anuncia.
    document.setIndentation({true, 2});
    canvas->indentationChanged(false);
    driver->layout();
    EXPECT_EQ(canvas->tabSize(), 2);
    EXPECT_EQ(indentation->label()->text(), "Spaces: 2");
    EXPECT_LT(canvas->caretRectAt({0, 1}).x, wide);

    // Convertir cambia el texto, que queda modificado, y se deshace de una vez.
    ASSERT_TRUE(document.convertIndentation(true));
    canvas->indentationChanged(true);
    EXPECT_EQ(canvas->text(), "  x");
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(canvas->text(), "\tx");

    // Pulsar la pieza de sangría pide el menú, con su posición.
    bool asked = false;
    bar->onIndentationClicked = [&](ui::PointF) { asked = true; };
    bar->items()[2]->onClicked();
    EXPECT_TRUE(asked);
}

TEST_F(CutefishTest, EmmetExpandsWithTabAndShortcut)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    editor::Document &document = *engine.document(window.currentDocument());
    const auto key = [&](int code, uint32_t modifiers) {
        ui::KeyEvent event;
        event.key = code;
        event.modifiers = modifiers;
        return canvas->keyPress(event);
    };
    const auto lines = [&] {
        std::string out;
        for (int i = 0; i < document.buffer().lineCount(); ++i)
            out += (i ? "\n" : "") + document.buffer().line(i);
        return out;
    };

    // Sin lenguaje, Tab sangra la línea y no expande.
    ASSERT_TRUE(document.insertText("ul>li*2"));
    EXPECT_TRUE(key(ui::key::Tab, 0));
    EXPECT_EQ(lines(), "\tul>li*2");
    ASSERT_TRUE(document.undo());

    // En HTML, Tab expande una abreviatura válida y deja el cursor en el primer <li>.
    ASSERT_TRUE(document.setLanguage("html"));
    document.setSelections({{{{0, 7}, {0, 7}}}, 0});
    EXPECT_TRUE(key(ui::key::Tab, 0));
    EXPECT_EQ(lines(), "<ul>\n\t<li></li>\n\t<li></li>\n</ul>");
    EXPECT_EQ(document.selections().items[0].cursor.line, 1);
    EXPECT_EQ(document.selections().items[0].cursor.column, 5);
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(lines(), "ul>li*2");

    // Ctrl+Alt+E también expande; con Mayús+Tab nunca expande.
    document.setSelections({{{{0, 7}, {0, 7}}}, 0});
    EXPECT_TRUE(key(ui::key::Tab, ui::ShiftModifier));
    EXPECT_EQ(lines(), "ul>li*2");
    EXPECT_TRUE(key(ui::key::letter('e'), ui::ControlModifier | ui::AltModifier));
    EXPECT_EQ(lines(), "<ul>\n\t<li></li>\n\t<li></li>\n</ul>");
    ASSERT_TRUE(document.undo());

    // Una palabra desconocida no se expande: Tab sangra.
    ASSERT_TRUE(document.insertText("\nhello"));
    EXPECT_FALSE(key(ui::key::letter('e'), ui::ControlModifier | ui::AltModifier));
    EXPECT_TRUE(key(ui::key::Tab, 0));
    EXPECT_EQ(document.buffer().line(1), "\thello");
}

TEST_F(CutefishTest, StatusBarFormatMenus)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *bar = driver->find<StatusBar>("statusBar");
    ASSERT_NE(bar, nullptr);
    editor::Document &document = *engine.document(window.currentDocument());

    // Cada pieza pide su menú con su posición en la ventana.
    std::string asked;
    bar->onLanguageClicked = [&](ui::PointF) { asked += "L"; };
    bar->onLineEndingClicked = [&](ui::PointF) { asked += "E"; };
    bar->onEncodingClicked = [&](ui::PointF) { asked += "C"; };
    bar->items()[3]->onClicked();
    bar->items()[4]->onClicked();
    bar->items()[5]->onClicked();
    EXPECT_EQ(asked, "LEC");

    // Elegir un formato cambia lo que muestra la barra y deja el documento modificado.
    EXPECT_FALSE(document.modified());
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Crlf));
    ASSERT_TRUE(document.setBom(true));
    ASSERT_TRUE(document.setLanguage("cpp"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "C++");
    EXPECT_EQ(bar->items()[4]->label()->text(), "CRLF");
    ASSERT_TRUE(document.setLanguage("html"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "HTML");
    ASSERT_TRUE(document.setLanguage("css"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "CSS");
    ASSERT_TRUE(document.setLanguage("js"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "JavaScript");
    ASSERT_TRUE(document.setLanguage("json"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "JSON");
    ASSERT_TRUE(document.setLanguage("php"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[3]->label()->text(), "PHP");
    EXPECT_EQ(std::size(EditorTheme::current().styles), size_t(editor::SyntaxStyle::Count));
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Cr));
    window.updateStatus();
    EXPECT_EQ(bar->items()[4]->label()->text(), "CR");
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Crlf));
    window.updateStatus();
    EXPECT_EQ(bar->items()[5]->label()->text(), "UTF-8 BOM");
    EXPECT_TRUE(document.modified());

    // La barra usa el nombre corto de la codificación elegida, con la marca si la lleva.
    ASSERT_TRUE(document.setEncoding("WINDOWS-1252"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[5]->label()->text(), "Windows-1252");
    ASSERT_TRUE(document.setEncoding("UTF-16LE"));
    window.updateStatus();
    EXPECT_EQ(bar->items()[5]->label()->text(), "UTF-16 LE BOM");
}

TEST_F(CutefishTest, TypeSelectAndScroll)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    const editor::DocumentId id = window.currentDocument();
    editor::Document &document = *engine.document(id);
    const auto text = [&] {
        const auto &buffer = document.buffer();
        const int last = buffer.lineCount() - 1;
        return buffer.text({{0, 0}, {last, static_cast<int>(buffer.line(last).size())}});
    };
    const auto cursor = [&] { return document.selections().items[0].cursor; };
    const auto key = [&](uint32_t code, uint32_t modifiers = ui::NoModifier) {
        driver->typeKey(code, modifiers);
        Driver::waitFor([] { return false; }, std::chrono::milliseconds(5));
    };
    canvas->setFocus();

    // ñ, un emoji de varios puntos de código y un acento combinado.
    const std::string family = "\U0001F469\u200D\U0001F469\u200D\U0001F467";
    canvas->textInput({.commit = "ñ" + family + "e\u0301"});
    key(ui::key::BackSpace);
    EXPECT_EQ(text(), "ñ" + family);
    key(ui::key::Left);
    EXPECT_EQ(cursor().column, 2);
    key(ui::key::Delete);
    EXPECT_EQ(text(), "ñ");

    // La composición se ve, pero no llega al motor; cancelarla no cambia nada.
    canvas->textInput({.preedit = "´", .preeditCursorBegin = 2, .preeditCursorEnd = 2});
    EXPECT_EQ(text(), "ñ");
    canvas->textInput({});
    EXPECT_EQ(text(), "ñ");
    canvas->textInput({.commit = "á"});
    EXPECT_EQ(text(), "ñá");

    // Teclado, portapapeles e historial.
    key('a', ui::ControlModifier);
    key(ui::key::BackSpace);
    driver->typeText("uno dos");
    key(ui::key::Return);
    driver->typeText("tres");
    EXPECT_EQ(text(), "uno dos\ntres");
    key(ui::key::Home, ui::ControlModifier);
    key(ui::key::Right, ui::ControlModifier);
    EXPECT_EQ(cursor().column, 3);
    key(ui::key::Right, ui::ControlModifier | ui::ShiftModifier);
    key('c', ui::ControlModifier);
    key(ui::key::End, ui::ControlModifier);
    key('v', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return text() == "uno dos\ntres dos"; })) << text();
    key('z', ui::ControlModifier);
    EXPECT_EQ(text(), "uno dos\ntres");
    key('z', ui::ControlModifier | ui::ShiftModifier);
    EXPECT_EQ(text(), "uno dos\ntres dos");
    key('a', ui::ControlModifier);
    key('x', ui::ControlModifier);
    EXPECT_EQ(text(), "");

    // Clic y arrastre con la geometría con la que se dibuja.
    driver->typeText("hola mundo");
    driver->layout();
    const ui::PointF start = canvas->mapToWindow({canvas->textLeft() + 1, 12});
    ui::TestInput::movePointer(window.window(), start);
    ui::TestInput::press(window.window(), start);
    EXPECT_EQ(cursor().column, 0);
    ui::TestInput::movePointer(window.window(), {start.x + 500, start.y});
    ui::TestInput::release(window.window(), {start.x + 500, start.y});
    EXPECT_EQ(cursor().column, 10);
    EXPECT_EQ(document.selections().items[0].anchor.column, 0);

    // Archivo largo: ir al final desplaza, y cambiar de pestaña lo recuerda.
    std::string big;
    for (int i = 0; i < 2000; ++i)
        big += "línea\n";
    document.insertText(big);
    key(ui::key::End, ui::ControlModifier);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    driver->layout();
    // Se mide desde el área de texto: con la segunda pestaña aparece su fila y toda el área baja.
    const auto offset = [&] { return canvas->mapToWindow({0, 0}).y - canvas->parent()->mapToWindow({0, 0}).y; };
    const double scrolled = offset();
    EXPECT_LT(scrolled, -10000);
    ASSERT_FALSE(ui::TestInput::presentFrame(window.window()).isNull());
    files.newTab(window);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    EXPECT_GE(offset(), 0);
    window.selectDocument(id);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    driver->layout();
    EXPECT_NEAR(offset(), scrolled, 2);

    // Una línea más ancha que la vista desplaza en horizontal.
    key(ui::key::End, ui::ControlModifier);
    document.insertText(std::string(500, 'x'));
    key(ui::key::Home);
    key(ui::key::End);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    driver->layout();
    EXPECT_LT(canvas->mapToWindow({0, 0}).x, -1000);
    key(ui::key::Home);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    driver->layout();
    EXPECT_NEAR(canvas->mapToWindow({0, 0}).x, 0, 2);
}

TEST_F(CutefishTest, MultiCursorCommands)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    const auto id = window.currentDocument();
    auto &document = *engine.document(id);
    canvas->setFocus();
    document.insertText("sol sol sol");
    driver->typeKey(ui::key::Home);
    for (int i = 0; i < 4; ++i)
        driver->typeKey('d', ui::ControlModifier);
    ASSERT_EQ(document.selections().items.size(), 3u);
    driver->typeKey('c', ui::ControlModifier);
    std::string copied;
    ui::Clipboard::requestText([&](std::string text) { copied = std::move(text); });
    EXPECT_EQ(copied, "sol\nsol\nsol");
    canvas->textInput({.preedit = "x", .preeditCursorBegin = 1});
    canvas->textInput({.commit = "ñ"});
    EXPECT_EQ(canvas->text(), "ñ ñ ñ");
    driver->typeKey('z', ui::ControlModifier);
    EXPECT_EQ(canvas->text(), "sol sol sol");
    EXPECT_EQ(document.selections().items.size(), 3u);
    driver->typeKey('x', ui::ControlModifier);
    EXPECT_EQ(canvas->text(), "  ");
    ui::Clipboard::setText("Z");
    driver->typeKey('v', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return canvas->text() == "Z Z Z"; }));
    driver->typeKey('z', ui::ControlModifier);
    driver->typeKey('z', ui::ControlModifier);
    canvas->textInput({.deleteBefore = 1, .commit = "X"});
    EXPECT_EQ(canvas->text(), "sol sol soX");
    EXPECT_EQ(document.selections().items.size(), 1u);

    driver->typeKey(ui::key::Home);
    driver->layout();
    const auto point = canvas->mapToWindow({canvas->textLeft() + 20, 12});
    ui::TestInput::press(window.window(), point, ui::MouseButton::Left, ui::ControlModifier);
    ui::TestInput::movePointer(window.window(), {point.x + 25, point.y});
    ui::TestInput::release(window.window(), {point.x + 25, point.y});
    ASSERT_EQ(document.selections().items.size(), 2u);
    ui::TestInput::press(window.window(), point, ui::MouseButton::Left, ui::ControlModifier);
    ui::TestInput::release(window.window(), point);
    EXPECT_EQ(document.selections().items.size(), 1u);
    const auto height = canvas->sizeHint().height;
    driver->typeKey('=', ui::ControlModifier);
    EXPECT_GT(canvas->sizeHint().height, height);

    // La respuesta se entrega en otra vuelta del bucle y caduca si cambió la revisión o la vista murió.
    ui::Clipboard::setText("tarde");
    ui::KeyEvent paste;
    paste.key = 'v';
    paste.modifiers = ui::ControlModifier;
    ASSERT_TRUE(canvas->keyPress(paste));
    document.insertText("!");
    const auto edited = canvas->text();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(30));
    EXPECT_EQ(canvas->text(), edited);
    {
        ui::ScrollView scroll;
        ScrollPositions positions;
        WrapStates wraps;
        CodeCanvas detached(engine, scroll, positions, wraps);
        detached.setDocument(id);
        ASSERT_TRUE(detached.keyPress(paste));
    }
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(30));
    EXPECT_EQ(canvas->text(), edited);
}

TEST_F(CutefishTest, OnlyTheTypedClosingBraceOutdents)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    document.insertText("\t\t");
    ui::KeyEvent brace;
    brace.key = '}';
    brace.text = "}";
    ASSERT_TRUE(canvas->keyPress(brace));
    EXPECT_EQ(canvas->text(), "\t}");
    driver->typeKey('z', ui::ControlModifier);
    ui::Clipboard::setText("}");
    driver->typeKey('v', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return canvas->text() == "\t\t}"; }));
    driver->typeKey('z', ui::ControlModifier);
    canvas->textInput({.preedit = "}", .preeditCursorBegin = 1});
    canvas->textInput({.commit = "}"});
    EXPECT_EQ(canvas->text(), "\t\t}");
}

TEST_F(CutefishTest, RendersSecondaryWithPrimaryOffscreen)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    std::string text = "sol\n";
    for (int i = 0; i < 80; ++i)
        text += "relleno\n";
    text += "sol";
    ASSERT_TRUE(document.insertText(text));
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->requestLayout();
    driver->layout();
    auto before = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(before.isNull());
    ASSERT_TRUE(document.selectNextOccurrence());
    ASSERT_TRUE(document.selectNextOccurrence());
    EXPECT_EQ(document.selections().items[document.selections().primary].cursor.line, 81);
    canvas->requestPaint();
    auto after = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(after.isNull());
    const auto point = canvas->mapToWindow({canvas->textLeft() + 1, 8});
    int changed = 0;
    for (int y = 1; y < 16; ++y) {
        for (int x = 0; x < 20; ++x) {
            const int px = static_cast<int>(point.x) + x;
            const int py = static_cast<int>(point.y) + y;
            changed += before.pixel(px, py).argb() != after.pixel(px, py).argb();
        }
    }
    EXPECT_GT(changed, 20);
}

TEST_F(CutefishTest, FindBarPrefillsStepsAndSelectsAll)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("apple banana apple\ncherry apple"));
    document.setSelections({{{{0, 5}, {0, 0}}}, 0});
    canvas->setFocus();
    driver->typeKey('f', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return driver->shows("editor:find"); }));
    driver->layout();
    auto *bar = driver->find<FindBar>("editor:find");
    ASSERT_NE(bar, nullptr);
    // Lo seleccionado es lo que se busca y la barra va sobre el texto.
    EXPECT_LT(bar->geometry().y, canvas->parent()->geometry().y);
    driver->typeKey(ui::key::Return);
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 13}));
    driver->typeKey(ui::key::Return, ui::ShiftModifier);
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 0}));

    driver->typeKey(ui::key::Escape);
    EXPECT_FALSE(bar->isVisible());
    EXPECT_TRUE(canvas->hasFocus());
    // F3 la muestra y salta sin sacar el cursor del código.
    driver->typeKey(ui::key::F1 + 2);
    ASSERT_TRUE(Driver::waitFor([&] { return document.primaryRange().start == editor::TextPosition{0, 13}; }));
    EXPECT_TRUE(bar->isVisible());
    EXPECT_TRUE(canvas->hasFocus());

    driver->typeKey('j', ui::ControlModifier | ui::AltModifier | ui::ShiftModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return document.selections().items.size() == 3; }));
    EXPECT_FALSE(bar->isVisible());
    driver->typeText("X");
    EXPECT_EQ(document.buffer().line(0), "X banana X");
    EXPECT_EQ(document.buffer().line(1), "cherry X");
}

TEST_F(CutefishTest, FindBarGrowsWithSeveralLinesAndRejectsThemAsRegex)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("one\ntwo\none\ntwo"));
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->setFocus();
    driver->typeKey('f', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return driver->shows("editor:find"); }));
    driver->layout();
    auto *bar = driver->find<FindBar>("editor:find");
    ASSERT_NE(bar, nullptr);
    const double one = bar->geometry().height;
    driver->typeText("one");
    driver->typeKey(ui::key::Return, ui::AltModifier);
    driver->typeText("two");
    driver->layout();
    EXPECT_GT(bar->geometry().height, one);
    driver->typeKey(ui::key::Return);
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 0}));
    EXPECT_EQ(document.primaryRange().end, (editor::TextPosition{1, 3}));
    ASSERT_TRUE(driver->click("editor:findRegex"));
    auto *status = driver->find<ui::Label>("editor:findStatus");
    ASSERT_NE(status, nullptr);
    EXPECT_EQ(status->text(), "Regular expressions can't span lines");
}

TEST_F(CutefishTest, FindInFilesStartsWithTheSeveralLinesSelected)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("one\ntwo\nthree"));
    document.setSelections({{{{1, 3}, {0, 0}}}, 0});
    canvas->setFocus();
    driver->typeKey('f', ui::ControlModifier | ui::ShiftModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return window.palette().isOpen(); }));
    EXPECT_EQ(window.palette().query(), "one\ntwo");
}

TEST_F(CutefishTest, FindBarSaysWhenASearchIsTooCostly)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText(std::string(40, 'a') + "b"));
    canvas->setFocus();
    driver->typeKey('f', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return driver->shows("editor:find"); }));
    driver->layout();
    driver->typeText("(a+)+$");
    ASSERT_TRUE(driver->click("editor:findRegex"));
    auto *status = driver->find<ui::Label>("editor:findStatus");
    ASSERT_NE(status, nullptr);
    const auto before = document.selections();
    ASSERT_TRUE(driver->click("editor:findNext"));
    EXPECT_EQ(document.selections(), before);
    EXPECT_EQ(status->text(), "Costly expression");
}

TEST_F(CutefishTest, FindBarCountFollowsEditsMadeWhileItIsOpen)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("foo foo"));
    canvas->setFocus();
    driver->typeKey('f', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return driver->shows("editor:find"); }));
    driver->layout();
    driver->typeText("foo");
    ASSERT_TRUE(Driver::waitFor([&] { return driver->showsText("2 matches"); }));
    // Se edita el texto con la barra abierta y la consulta intacta.
    canvas->setFocus();
    driver->typeText(" foo");
    EXPECT_TRUE(Driver::waitFor([&] { return driver->showsText("3 matches"); }));
}

TEST_F(CutefishTest, ReplaceFromBarIsOneUndoStep)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("apple banana apple\ncherry apple"));
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->setFocus();
    driver->typeKey('r', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return driver->shows("editor:replaceField"); }));
    driver->layout();
    driver->typeText("apple");
    ASSERT_TRUE(driver->click("editor:replaceField"));
    driver->typeText("kiwi");
    // La primera pulsación selecciona la primera coincidencia; la segunda la reemplaza y pasa a la siguiente.
    ASSERT_TRUE(driver->click("editor:replaceOne"));
    EXPECT_EQ(document.buffer().line(0), "apple banana apple");
    ASSERT_TRUE(driver->click("editor:replaceOne"));
    EXPECT_EQ(document.buffer().line(0), "kiwi banana apple");
    ASSERT_TRUE(driver->click("editor:replaceAll"));
    EXPECT_EQ(document.buffer().line(0), "kiwi banana kiwi");
    EXPECT_EQ(document.buffer().line(1), "cherry kiwi");
    EXPECT_FALSE(driver->shows("editor:find"));
    EXPECT_TRUE(canvas->hasFocus());
    driver->typeKey('z', ui::ControlModifier);
    EXPECT_EQ(document.buffer().line(0), "kiwi banana apple");
    EXPECT_EQ(document.buffer().line(1), "cherry apple");
}

TEST_F(CutefishTest, SidebarSurvivesMovingATabToAnotherWindow)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    files.newTab(window);
    files.newTab(window);
    driver->layout();
    // Al desprender o fusionar una pestaña la lista de archivos abiertos se acorta antes de volver a enlazar las
    // filas reciclables; una fila con un índice viejo no debe leer fuera de la lista.
    MainWindow &other = files.newEmptyWindow();
    const auto tabs = engine.tabs().tabs(window.id());
    ASSERT_GE(tabs.size(), 2u);
    // Como al soltar la única pestaña de una ventana sobre otra: la de origen se queda sin ninguna.
    for (const auto tab : tabs)
        engine.tabs().move(tab, other.id(), 0);
    window.sync();
    driver->layout();
    other.sync();
    EXPECT_TRUE(engine.tabs().tabs(window.id()).empty());
}

TEST_F(CutefishTest, SyntaxInDarkTheme)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    ASSERT_TRUE(document.insertText("int value = 42;"));
    document.markClean();
    const auto revision = document.revision();

    ui::Theme::setCurrent(ui::Theme::dark());
    const auto plain = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(plain.isNull());
    document.setFile({"ejemplo.cpp"});
    window.sync();
    const auto dark = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(dark.isNull());
    ui::Theme::setCurrent(ui::Theme::light());
    const auto light = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(light.isNull());

    const auto point = canvas->mapToWindow({canvas->textLeft() + 1, 9});
    int colored = 0;
    int changedTheme = 0;
    for (int y = 0; y < 14; ++y) {
        for (int x = 0; x < 20; ++x) {
            const int px = static_cast<int>(point.x) + x;
            const int py = static_cast<int>(point.y) + y;
            colored += plain.pixel(px, py) != dark.pixel(px, py);
            changedTheme += dark.pixel(px, py) != light.pixel(px, py);
        }
    }
    EXPECT_GT(colored, 0);
    EXPECT_GT(changedTheme, 0);
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(document.revision(), revision);
    EXPECT_EQ(canvas->text(), "int value = 42;");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(canvas->text(), "");
}

TEST_F(CutefishTest, OpenSaveAndClose)
{
    const fs::path folder = fs::temp_directory_path() / ("editor-ui-" + std::to_string(::getpid()));
    fs::create_directories(folder);
    const fs::path file = folder / "uno.txt";
    std::ofstream(file) << "uno\n";
    fs::create_symlink(file, folder / "enlace.txt");

    MainWindow &first = files.newWindow();
    first.show();
    const editor::DocumentId blank = first.currentDocument();

    // La pestaña vacía se ocupa y abrir un alias no duplica.
    files.open({file.string(), (folder / "enlace.txt").string()}, first);
    ASSERT_TRUE(Driver::waitFor([&] { return engine.document(blank) == nullptr; }));
    const editor::DocumentId id = first.currentDocument();
    MainWindow &second = files.newWindow();
    second.show();
    files.open({(folder / "enlace.txt").string()}, second);
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(200));
    EXPECT_EQ(engine.tabs().owner(id), first.id());
    EXPECT_EQ(engine.tabs().tabs(second.id()).size(), 1u);
    EXPECT_EQ(engine.tabs().tabs(first.id()).size(), 1u);

    // Cerrar con cambios y cancelar conserva el documento y su historial.
    engine.document(id)->insertText("x");
    first.requestClose(id);
    answer(first, "Cancel");
    ASSERT_NE(engine.document(id), nullptr);
    EXPECT_TRUE(engine.document(id)->modified());

    // Un cambio de fuera pide confirmación antes de sobrescribir.
    std::ofstream(file) << "de fuera\n";
    files.save(id);
    answer(first, "Cancel");
    std::string line;
    std::getline(std::ifstream(file) >> std::ws, line);
    EXPECT_EQ(line, "de fuera");
    files.save(id);
    answer(first, "Overwrite");
    ASSERT_TRUE(Driver::waitFor([&] { return !engine.document(id)->modified(); }));
    std::getline(std::ifstream(file) >> std::ws, line);
    EXPECT_EQ(line, "xuno");

    // Un archivo soltado sobre la ventana se abre en ella.
    std::ofstream(folder / "dos.txt") << "dos\n";
    EXPECT_TRUE(drive(first.window())->drop("editor:canvas",
                                            {{"text/uri-list", "file://" + (folder / "dos.txt").string() + "\r\n"}}));
    ASSERT_TRUE(Driver::waitFor([&] { return engine.tabs().tabs(first.id()).size() == 2u; }));
    EXPECT_EQ(first.title(first.currentDocument()), "dos.txt");
    files.closeDocument(first.currentDocument());

    ASSERT_TRUE(engine.document(id)->undo());
    first.requestClose(id);
    answer(first, "Discard");
    EXPECT_EQ(engine.document(id), nullptr);
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(100));
    EXPECT_EQ(files.windows().size(), 1u);
    fs::remove_all(folder);
}

TEST_F(CutefishTest, ProjectSidebarLoadsAndRecyclesRows)
{
    std::string pattern = (fs::temp_directory_path() / "cutefish-tree-XXXXXX").string();
    ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
    const fs::path folder = fs::canonical(pattern);
    fs::create_directories(folder / "A");
    fs::create_directories(folder / "B");
    for (int i = 0; i < 10000; ++i)
        std::ofstream(folder / "A" / ("f" + std::to_string(100000 + i))) << i;

    editor::Workspace workspace;
    ui::Window window;
    window.resize({220, 320});
    auto view = std::make_unique<ProjectSidebar>(workspace);
    ProjectSidebar *sidebar = view.get();
    window.setContentView(std::move(view));
    std::vector<std::string> opened;
    sidebar->onOpenFile = [&](const std::string &path) { opened.push_back(fs::path(path).filename().string()); };
    window.show();
    auto driver = drive(window);

    sidebar->addRoot((folder / "A").string());
    sidebar->addRoot((folder / "B").string());
    const editor::NodeId a = workspace.rows()[0].id;
    const editor::NodeId b = workspace.rows()[1].id;
    // B se retira con la lectura en marcha y vuelve como una raíz nueva.
    sidebar->activate(a);
    sidebar->activate(b);
    sidebar->removeRoot(b);
    sidebar->addRoot((folder / "B").string());
    ASSERT_TRUE(Driver::waitFor([&] { return workspace.rows().size() == 10002; }));
    EXPECT_FALSE(workspace.rows().back().expanded);

    driver->layout();
    auto *list = driver->find<ui::ListView>("editor:projectList");
    ASSERT_NE(list, nullptr);
    // La fila 0 es el título «Carpetas».
    list->scrollToRow(5001);
    driver->layout();
    // El clic cae en una fila reciclada: uno solo selecciona y el doble abre lo que muestra ahora.
    ASSERT_TRUE(driver->clickText("f104999"));
    EXPECT_TRUE(opened.empty());
    ASSERT_TRUE(driver->clickText("f104999"));
    EXPECT_EQ(opened, std::vector<std::string>{"f104999"});
    sidebar->activate(9999999);
    EXPECT_EQ(opened.size(), 1u);

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

TEST_F(CutefishTest, SidebarStaysWithItsWindow)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *sidebar = driver->find<ProjectSidebar>("editor:sidebar");
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(sidebar, nullptr);
    EXPECT_FALSE(sidebar->isVisible());
    const double full = canvas->geometry().width;
    window.toggleSidebar();
    driver->layout();
    EXPECT_TRUE(sidebar->isVisible());
    EXPECT_LT(canvas->geometry().width, full);
    MainWindow &other = files.newWindow();
    other.show();
    auto second = drive(other.window());
    EXPECT_FALSE(second->find<ProjectSidebar>("editor:sidebar")->isVisible());
    window.toggleSidebar();
    driver->layout();
    EXPECT_EQ(canvas->geometry().width, full);
}

TEST_F(CutefishTest, FilePaletteFindsInCollapsedRoots)
{
    std::string pattern = (fs::temp_directory_path() / "cutefish-palette-XXXXXX").string();
    ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
    const fs::path folder = fs::canonical(pattern);
    fs::create_directories(folder / "a/b/c/d/e/f");
    fs::create_directories(folder / "one");
    fs::create_directories(folder / "two");
    for (const char *name : {"a/b/c/d/e/f/profundo.txt", "one/main.cpp", "two/main.cpp", "two/gone.txt",
                             "zz1.txt", "zz2.txt"})
        std::ofstream(folder / name) << "x";

    editor::Workspace workspace;
    ui::Window window;
    window.resize({640, 400});
    auto view = std::make_unique<FilePalette>(workspace);
    FilePalette *palette = view.get();
    window.setContentView(std::move(view));
    std::vector<std::string> opened;
    int addFolder = 0, focus = 0;
    palette->onOpenFile = [&](const std::string &path) { opened.push_back(path); };
    palette->onAddFolder = [&] { ++addFolder; };
    palette->onRestoreFocus = [&] { ++focus; };
    window.show();
    auto driver = drive(window);

    // Sin carpetas ofrece agregar una.
    palette->open();
    EXPECT_TRUE(palette->isOpen());
    EXPECT_TRUE(palette->hits().empty());
    palette->accept();
    EXPECT_EQ(addFolder, 1);
    EXPECT_FALSE(palette->isOpen());

    std::error_code ec;
    workspace.addRoot(folder, ec);
    ASSERT_EQ(workspace.rows().size(), 1u);
    palette->open();
    palette->updateQuery("profundo");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->hits().size() == 1; }));
    EXPECT_EQ(palette->hits()[0].relative, "a/b/c/d/e/f/profundo.txt");
    EXPECT_EQ(workspace.rows().size(), 1u) << "indexar no toca el árbol";

    // Con muchos resultados el alto se adapta: entre 3 y 5 filas.
    palette->updateQuery("");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->hits().size() == 6; }));
    const double five = palette->preferredHeight(1000);
    const double four = palette->preferredHeight(five - 1);
    const double three = palette->preferredHeight(four - 1);
    EXPECT_GT(five, four);
    EXPECT_GT(four, three);
    EXPECT_DOUBLE_EQ(five - four, four - three);
    EXPECT_DOUBLE_EQ(palette->preferredHeight(0), three) << "nunca menos de 3 filas";
    EXPECT_DOUBLE_EQ(palette->preferredHeight(five), five);

    palette->updateQuery("main.cpp");
    ASSERT_TRUE(Driver::waitFor([&] {
        return palette->hits().size() == 2 && palette->hits()[0].relative == "one/main.cpp";
    }));
    EXPECT_EQ(palette->hits()[1].relative, "two/main.cpp");
    palette->moveSelection(1);
    EXPECT_EQ(palette->selected(), 1);
    palette->moveSelection(9);
    EXPECT_EQ(palette->selected(), 1);
    EXPECT_TRUE(opened.empty()) << "navegar no abre nada";
    palette->accept();
    ASSERT_EQ(opened.size(), 1u);
    EXPECT_EQ(opened[0], (folder / "two/main.cpp").string());
    EXPECT_FALSE(palette->isOpen());
    // Una vez al ofrecer la carpeta y otra al aceptar el archivo.
    EXPECT_EQ(focus, 2);

    // Un archivo borrado después de indexarlo no se abre.
    palette->open();
    palette->updateQuery("gone");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->hits().size() == 1; }));
    fs::remove(folder / "two/gone.txt");
    palette->accept();
    EXPECT_EQ(opened.size(), 1u);
    EXPECT_TRUE(palette->isOpen());

    // Cerrar con un tramo en vuelo y reabrir reutiliza el índice sin romperlo.
    palette->close();
    palette->open();
    palette->updateQuery("profundo");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->hits().size() == 1; }));

    // Otra raíz invalida el índice mientras la paleta está abierta.
    fs::create_directories(folder.parent_path() / (folder.filename().string() + "-extra"));
    const fs::path extra = folder.parent_path() / (folder.filename().string() + "-extra");
    std::ofstream(extra / "nuevo.txt") << "x";
    workspace.addRoot(extra, ec);
    palette->updateQuery("nuevo");
    ASSERT_TRUE(Driver::waitFor([&] {
        return palette->hits().size() == 1 && palette->hits()[0].relative == "nuevo.txt";
    }));

    palette->close();
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::remove_all(extra, ignored);
}

// Sin catálogo salen en inglés; lo que no es del motor lo redacta el sistema.
TEST(Cutefish, OwnFileErrorsAreWordedByTheInterface)
{
    EXPECT_EQ(errorText(editor::make_error_code(editor::FileError::Binary)), "The file appears to be binary");
    const std::error_code missing = std::make_error_code(std::errc::no_such_file_or_directory);
    EXPECT_EQ(errorText(missing), missing.message());
}

TEST_F(CutefishTest, PaletteWindowGrowsWithItsResults)
{
    std::string pattern = (fs::temp_directory_path() / "cutefish-popup-XXXXXX").string();
    ASSERT_NE(mkdtemp(pattern.data()), nullptr);
    const fs::path folder(pattern);
    for (const char *name : {"uno.txt", "dos.txt", "tres.txt"})
        std::ofstream(folder / name) << "x\n";
    MainWindow &window = files.newWindow();
    window.show();
    window.addFolder(folder.string());
    auto driver = drive(window.window());
    driver->typeKey('p', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return window.palette().hits().size() == 3; }));
    ASSERT_NE(window.paletteWindow(), nullptr);
    drive(*window.paletteWindow())->layout();
    // La ventana es la del panel lleno, para que todos salgan a la misma altura.
    EXPECT_EQ(window.paletteWindow()->size().height, std::round(window.palette().fullHeight(1000)));
    EXPECT_DOUBLE_EQ(window.palette().geometry().height, window.palette().preferredHeight(1000));
    driver->typeKey(ui::key::Escape);
    EXPECT_TRUE(Driver::waitFor([&] { return window.paletteWindow() == nullptr; }));
    fs::remove_all(folder);
}

TEST_F(CutefishTest, GoToLinePreviewsAndRestores)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    auto *palette = &window.palette();
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(palette, nullptr);
    const auto first = window.currentDocument();
    auto &document = *engine.document(first);
    canvas->setFocus();
    std::string text;
    for (int i = 1; i <= 200; ++i)
        text += "línea " + std::to_string(i) + "\n";
    text += "e\xCC\x81z";
    document.insertText(text);
    document.setSelections({{{{0, 0}, {0, 0}}, {{1, 0}, {1, 0}}}, 1});
    canvas->textEdited();
    driver->layout();
    const auto settle = [&] {
        Driver::waitFor([] { return false; }, std::chrono::milliseconds(30));
        driver->layout();
    };
    settle();
    const auto selections = document.selections();
    const auto revision = document.revision();
    ui::ScrollView *scroll = nullptr;
    for (ui::View *view = canvas->parent(); view && !scroll; view = view->parent())
        scroll = dynamic_cast<ui::ScrollView *>(view);
    ASSERT_NE(scroll, nullptr);
    const auto origin = scroll->scrollPosition();

    driver->typeKey('g', ui::ControlModifier);
    settle();
    ASSERT_TRUE(palette->isOpen());
    EXPECT_TRUE(palette->isLineMode());
    ASSERT_NE(window.paletteWindow(), nullptr) << "la paleta flota en su propia ventana";
    auto *field = drive(*window.paletteWindow())->find<ui::TextField>("editor:paletteQuery");
    ASSERT_NE(field, nullptr);
    EXPECT_EQ(field->text(), "2:1");
    EXPECT_EQ(field->selectedText(), "2:1");
    // El teclado lo tiene la ventana del panel.
    const auto press = [&](uint32_t key) { drive(*window.paletteWindow())->typeKey(key); };
    EXPECT_FALSE(canvas->previewPosition());
    press(ui::key::Return);
    settle();
    EXPECT_EQ(document.selections(), selections) << "Enter sin cambios no quita cursores";
    driver->typeKey('g', ui::ControlModifier);
    settle();
    const auto type = [&](const std::string &keys) {
        ui::TestInput::typeText(*window.paletteWindow(), keys);
        settle();
    };
    type("150:3");
    ASSERT_TRUE(canvas->previewPosition());
    EXPECT_EQ(*canvas->previewPosition(), (editor::TextPosition{149, 3})) << "la «í» ocupa dos bytes";
    EXPECT_GT(scroll->scrollPosition().y, origin.y);
    EXPECT_EQ(document.selections(), selections);
    press(ui::key::Escape);
    settle();
    EXPECT_FALSE(palette->isOpen());
    EXPECT_FALSE(canvas->previewPosition());
    EXPECT_EQ(scroll->scrollPosition().y, origin.y);
    EXPECT_EQ(document.selections(), selections);

    driver->typeKey('g', ui::ControlModifier);
    settle();
    type("999");
    press(ui::key::Return);
    EXPECT_TRUE(palette->isOpen()) << "una línea que no existe no se acepta";
    EXPECT_EQ(palette->status(), "That line does not exist");
    press(ui::key::Escape);

    // La columna 2 cae dentro del grafema «é»: queda antes de él.
    driver->typeKey('g', ui::ControlModifier);
    settle();
    type("201:2");
    press(ui::key::Return);
    settle();
    EXPECT_FALSE(palette->isOpen());
    ASSERT_EQ(document.selections().items.size(), 1u);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{200, 0}));
    EXPECT_GT(scroll->scrollPosition().y, origin.y);
    EXPECT_EQ(document.revision(), revision);

    // Cambiar de pestaña cancela en la de origen y no salta en la otra.
    driver->typeKey('g', ui::ControlModifier);
    settle();
    type("5");
    driver->typeKey('t', ui::ControlModifier);
    settle();
    EXPECT_FALSE(palette->isOpen());
    EXPECT_FALSE(canvas->previewPosition());
    EXPECT_NE(window.currentDocument(), first);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{200, 0}));
}

TEST_F(CutefishTest, TypingGreaterThanClosesTheTag)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    ASSERT_TRUE(document.setLanguage("html"));
    driver->typeText("<p>x");
    EXPECT_EQ(document.buffer().line(0), "<p>x</p>");
}

TEST_F(CutefishTest, SurroundsTheSelectionWithATagOrEmmet)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    const auto settle = [&] {
        Driver::waitFor([] { return false; }, std::chrono::milliseconds(30));
        driver->layout();
    };
    canvas->setFocus();
    ASSERT_TRUE(document.setLanguage("html"));
    document.insertText("algo");
    const editor::Selections all{{{{0, 4}, {0, 0}}}, 0};
    document.setSelections(all);
    canvas->textEdited();
    canvas->surroundWithTag();
    driver->typeText("em");
    EXPECT_EQ(document.buffer().line(0), "<em>algo</em>");
    driver->typeKey(ui::key::Escape, 0);
    EXPECT_EQ(document.buffer().line(0), "algo");

    canvas->surroundWithEmmet();
    settle();
    driver->typeText("strong");
    driver->typeKey(ui::key::Return, 0);
    settle();
    EXPECT_EQ(document.buffer().line(0), "<strong>algo</strong>");
}

TEST_F(CutefishTest, WrappedRowsConvertBothWays)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    std::string text;
    for (int i = 0; i < 60; ++i)
        text += "palabra ";
    document.insertText(text + "\nfin");
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->textEdited();
    driver->layout();
    canvas->setWraps(true);
    driver->layout();
    driver->typeKey(ui::key::Down, 0);
    auto cursor = document.selections().items[0].cursor;
    EXPECT_EQ(cursor.line, 0) << "abajo baja una fila, no una línea";
    EXPECT_GT(cursor.column, 0);
    EXPECT_EQ(cursor.column % 8, 0) << "parte tras un espacio";
    driver->typeKey(ui::key::Up, 0);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{0, 0}));
    // El mismo sitio, del documento a la pantalla y de vuelta.
    for (const editor::TextPosition at : {editor::TextPosition{0, 243}, editor::TextPosition{1, 2}}) {
        const ui::RectF where = canvas->caretRectAt(at);
        EXPECT_EQ(canvas->positionAt({where.x + 0.1, where.y + where.height / 2}), at);
    }
    EXPECT_GT(canvas->caretRectAt({1, 0}).y, canvas->caretRectAt({0, 0}).y + canvas->caretRectAt({0, 0}).height);
    EXPECT_EQ(canvas->sizeHint().width, 0) << "con ajuste no hay desplazamiento horizontal";
    canvas->setWraps(false);
    driver->layout();
    EXPECT_GT(canvas->sizeHint().width, 1000);
    driver->typeKey(ui::key::Down, 0);
    EXPECT_EQ(document.selections().items[0].cursor.line, 1);
}

TEST_F(CutefishTest, FoldsAndSkipsWhatIsHidden)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    document.setLanguage("js");
    canvas->setFocus();
    document.insertText("uno {\n    dos\n}\nfin");
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->textEdited();
    driver->layout();
    const double open = canvas->sizeHint().height;
    canvas->foldBlock();
    driver->layout();
    ASSERT_EQ(document.folds().size(), 1u);
    EXPECT_LT(canvas->sizeHint().height, open);
    driver->typeKey(ui::key::Down, 0);
    EXPECT_EQ(document.selections().items[0].cursor.line, 3) << "abajo salta lo escondido";
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    driver->typeKey(ui::key::End, 0);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{2, 1})) << "Fin va tras el cierre";
    driver->typeKey(ui::key::Left, 0);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{0, 4})) << "salta el marcador";
    driver->typeKey(ui::key::Right, 0);
    const ui::RectF where = canvas->caretRectAt({2, 1});
    EXPECT_EQ(canvas->positionAt({where.x + 0.1, where.y + where.height / 2}), (editor::TextPosition{2, 1}));
    driver->typeKey(ui::key::BackSpace, 0);
    EXPECT_TRUE(document.folds().empty()) << "borrar tras el marcador abre el bloque";
    EXPECT_EQ(document.buffer().lineCount(), 4);
    EXPECT_EQ(document.buffer().line(2), "}") << "sin borrar nada";
}

TEST_F(CutefishTest, ClicksFoldAndUnfoldAndEachTabKeepsItsView)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    const editor::DocumentId first = window.currentDocument();
    auto &document = *engine.document(first);
    document.setLanguage("js");
    canvas->setFocus();
    document.insertText("uno {\n    dos\n}\nfin");
    document.setSelections({{{{3, 0}, {3, 0}}}, 0});
    canvas->textEdited();
    driver->layout();
    const auto click = [&](ui::PointF at) {
        const ui::PointF point = canvas->mapToWindow(at);
        ui::TestInput::movePointer(window.window(), point);
        ui::TestInput::press(window.window(), point);
        ui::TestInput::release(window.window(), point);
        driver->layout();
    };
    const ui::RectF opener = canvas->caretRectAt({0, 4});
    click({canvas->textLeft() - 6, opener.y + opener.height / 2});
    ASSERT_EQ(document.folds().size(), 1u) << "clic en la flecha";
    const auto shapeAt = [&](ui::PointF at) {
        ui::TestInput::movePointer(window.window(), canvas->mapToWindow(at));
        return canvas->cursorShape();
    };
    const double middle = opener.y + opener.height / 2;
    EXPECT_EQ(shapeAt({canvas->textLeft() - 6, middle}), ui::CursorShape::Pointer) << "mano en la flecha de plegado";
    EXPECT_EQ(shapeAt({opener.x + 8, middle}), ui::CursorShape::Pointer) << "mano en el marcador";
    EXPECT_EQ(shapeAt({canvas->textLeft() - 30, middle}), ui::CursorShape::Default) << "flecha sobre los números";
    EXPECT_EQ(shapeAt({canvas->textLeft() - 6, middle + opener.height}), ui::CursorShape::Default)
        << "flecha donde no hay bloque";
    EXPECT_EQ(shapeAt({canvas->textLeft() + 2, middle}), ui::CursorShape::Text) << "cursor de texto en el código";
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{3, 0})) << "sin mover el cursor";
    click({opener.x + 8, opener.y + opener.height / 2});
    EXPECT_TRUE(document.folds().empty()) << "clic en el marcador";

    click({canvas->textLeft() - 6, opener.y + opener.height / 2});
    canvas->setWraps(true);
    files.newTab(window);
    driver->layout();
    EXPECT_FALSE(canvas->wraps()) << "la pestaña nueva empieza sin ajuste";
    window.selectDocument(first);
    driver->layout();
    EXPECT_TRUE(canvas->wraps());
    EXPECT_EQ(document.folds().size(), 1u);
}

TEST_F(CutefishTest, PastedTagEndStaysLiteral)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    document.setLanguage("html");
    driver->typeText("<p");
    ui::Clipboard::setText(">");
    driver->typeKey('v', ui::ControlModifier);
    ASSERT_TRUE(Driver::waitFor([&] { return canvas->text() == "<p>"; }));
}

TEST_F(CutefishTest, ControlMJumpsToTheMatchingPair)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    auto &document = *engine.document(window.currentDocument());
    canvas->setFocus();
    document.insertText("{\n}");
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    canvas->textEdited();
    driver->typeKey('m', ui::ControlModifier);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{1, 0}));
    driver->typeKey('m', ui::ControlModifier);
    EXPECT_EQ(document.selections().items[0].cursor, (editor::TextPosition{0, 0}));
}

TEST_F(CutefishTest, FilePaletteFindsTextInFiles)
{
    std::string pattern = (fs::temp_directory_path() / "cutefish-content-XXXXXX").string();
    ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
    const fs::path folder = fs::canonical(pattern);
    std::ofstream(folder / "a.php") << "uno\n\t$user = getUser($userId);\n";
    std::ofstream(folder / "b.css") << "User:hover\n";

    editor::Workspace workspace;
    std::error_code ec;
    workspace.addRoot(folder, ec);
    ui::Window window;
    window.resize({640, 400});
    auto view = std::make_unique<FilePalette>(workspace);
    FilePalette *palette = view.get();
    window.setContentView(std::move(view));
    std::vector<ContentMatch> opened;
    std::string selected = "user";
    palette->onSelectedText = [&] { return selected; };
    palette->onOpenMatch = [&](const ContentMatch &match, const std::string &, bool) { opened.push_back(match); };
    // Hace de ventana principal: carga sin pestaña y cierra lo que no se editó.
    editor::EditorEngine engine;
    WrapStates wraps;
    std::vector<editor::DocumentId> edited;
    palette->preview().attach(engine, wraps);
    palette->preview().onEdited = [&](editor::DocumentId id) { edited.push_back(id); };
    palette->preview().onRelease = [&](editor::DocumentId id) { engine.close(id, false); };
    palette->onLoadPreview = [&](const fs::path &path, std::function<bool()> current,
                                 std::function<void(editor::DocumentId)> done) {
        std::error_code failed;
        const editor::DocumentId id = engine.openFile(path, failed);
        if (current())
            done(failed ? 0 : id);
    };
    window.show();
    auto driver = drive(window);

    palette->openContent();
    EXPECT_EQ(palette->query(), "user");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->contentMatches().size() == 2; }));
    const int php = palette->contentMatches()[0].relative == "a.php" ? 0 : 1;
    const ContentMatch match = palette->contentMatches()[php];
    EXPECT_EQ(match.row.line, 1);
    EXPECT_EQ(match.column(), 2);
    EXPECT_EQ(match.row.ranges.size(), 3u);
    EXPECT_TRUE(match.stillMatches("\t$user = 1;"));
    EXPECT_FALSE(match.stillMatches("\t$otro = 1;"));
    palette->moveSelection(php - palette->selected());
    palette->accept();
    ASSERT_EQ(opened.size(), 1u);
    EXPECT_FALSE(palette->isOpen());

    // Sin selección vuelve la consulta y la fila en que se dejó.
    selected.clear();
    palette->openContent();
    EXPECT_EQ(palette->query(), "user");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->contentMatches().size() == 2 && palette->selected() == php; }));

    // Mientras cambia la consulta, Enter no abre una fila anterior.
    palette->updateQuery(":hover");
    palette->accept();
    EXPECT_EQ(opened.size(), 1u);
    palette->updateQuery("");
    ASSERT_TRUE(Driver::waitFor([&] { return palette->contentMatches().empty(); }));

    // Los filtros: cada uno recorta, y limpiarlos devuelve el total.
    const auto options = [&](auto change) {
        ContentOptions next;
        change(next);
        palette->controls().apply(next);
    };
    const auto found = [&](std::size_t count) {
        return Driver::waitFor([&] { return palette->contentMatches().size() == count; });
    };
    palette->updateQuery("user");
    ASSERT_TRUE(found(2));
    options([](ContentOptions &o) { o.maskEnabled = true; o.mask = "*.php"; });
    ASSERT_TRUE(found(1));
    options([](ContentOptions &o) { o.maskEnabled = true; o.mask = "*.md"; });
    ASSERT_TRUE(Driver::waitFor([&] { return palette->contentMatches().empty()
                                          && palette->controls().clearButton->isVisible(); }));
    palette->controls().clearButton->onClicked();
    ASSERT_TRUE(found(2));
    options([](ContentOptions &o) { o.caseSensitive = true; });
    ASSERT_TRUE(found(1));
    options([](ContentOptions &o) { o.regex = true; });
    palette->updateQuery("(user");
    ASSERT_TRUE(found(0));
    palette->accept();
    EXPECT_EQ(opened.size(), 1u);
    EXPECT_TRUE(palette->isOpen());
    palette->updateQuery("(user)");
    ASSERT_TRUE(found(2));
    options([&](ContentOptions &o) { o.inDirectory = true; o.directory = (folder / "falta").string(); });
    ASSERT_TRUE(found(0));
    options([&](ContentOptions &o) { o.inDirectory = true; o.directory = folder.string(); });
    palette->updateQuery("user");
    ASSERT_TRUE(found(2));
    ASSERT_TRUE(Driver::waitFor([&] {
        return palette->preview().shownTitle() == palette->contentMatches()[palette->selected()].relative;
    }));
    palette->moveSelection(1);
    ASSERT_TRUE(Driver::waitFor([&] { return palette->preview().shownTitle() == palette->contentMatches()[1].relative; }));

    // La vista previa es el editor: mirar no toca nada y escribir es cambiar ese archivo.
    EXPECT_TRUE(edited.empty());
    const editor::DocumentId previewed = palette->preview().document();
    const fs::path target = palette->preview().path();
    ASSERT_NE(previewed, 0u);
    palette->preview().canvas()->setFocus();
    EXPECT_EQ(palette->focusedPreview(), previewed);
    ui::TextInputEvent typed;
    typed.commit = "zz";
    palette->preview().canvas()->textInput(typed);
    ASSERT_FALSE(edited.empty());
    EXPECT_EQ(edited.front(), previewed);
    EXPECT_TRUE(palette->preview().edited(target));
    EXPECT_TRUE(engine.document(previewed)->modified());
    // Cinco filas y cinco líneas siempre, como en macOS.
    EXPECT_DOUBLE_EQ(palette->preferredHeight(244), palette->preferredHeight(1000));

    palette->open();
    EXPECT_FALSE(palette->isContentMode());
    palette->close();
    fs::remove_all(folder);
}

TEST_F(CutefishTest, ReplaceInFilesLeavesUnsavedTabsAndSaveAllWritesThem)
{
    std::string pattern = (fs::temp_directory_path() / "cutefish-replace-XXXXXX").string();
    ASSERT_NE(mkdtemp(pattern.data()), nullptr);
    const fs::path folder(pattern);
    std::ofstream(folder / "uno.txt") << "viejo y viejo\n";
    std::ofstream(folder / "dos.txt") << "algo viejo\n";
    const auto disk = [&](const char *name) {
        std::ifstream in(folder / name);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    MainWindow &window = files.newWindow();
    window.show();
    window.addFolder(folder.string());
    auto &palette = window.palette();
    window.openContentSearch({}, true);
    palette.updateQuery("viejo");
    palette.setReplacement("nuevo");
    ASSERT_TRUE(Driver::waitFor([&] { return palette.status().find("3 matches") != std::string::npos; }));
    ASSERT_TRUE(palette.isReplaceMode());

    // Una coincidencia: la primera de la fila elegida, sin tocar el disco.
    palette.replaceSelected();
    ASSERT_TRUE(Driver::waitFor([&] { return palette.status().find("2 matches") != std::string::npos; }));
    EXPECT_EQ(engine.unsavedTexts().size(), 1u);

    palette.onConfirmReplace = [](const std::string &, std::function<void()> accept) { accept(); };
    palette.replaceAll();
    ASSERT_TRUE(Driver::waitFor([&] { return !palette.isOpen(); }));
    EXPECT_EQ(engine.unsavedTexts().size(), 2u);
    EXPECT_EQ(disk("uno.txt"), "viejo y viejo\n");

    files.saveAll(window);
    ASSERT_TRUE(Driver::waitFor([&] { return engine.unsavedTexts().empty(); }));
    EXPECT_EQ(disk("uno.txt"), "nuevo y nuevo\n");
    EXPECT_EQ(disk("dos.txt"), "algo nuevo\n");
    fs::remove_all(folder);
}

/// Contra el servidor FTP desechable de `remote_server.py`; sin él se omiten.
class CutefishRemoteTest : public CutefishTest {
protected:
    void SetUp() override
    {
        const char *port = std::getenv("EDITOR_TEST_FTP");
        if (!port)
            GTEST_SKIP() << "sin servidor de ensayo";
        const std::string label = "ce-ui-" + std::to_string(::getpid());
        folder = fs::temp_directory_path() / label;
        fs::create_directories(folder / "code-editor");
        remote = "/" + label;
        std::ofstream(folder / "code-editor" / "servers.ini")
            << "[ensayo]\nname=Ensayo\nprotocol=ftp\nhost=127.0.0.1\nport=" << port
            << "\nuser=prueba\npath=" << label << "\nfingerprint=\npassive=1\nremember=0\n";
        // Antes de la primera ventana que mire los perfiles.
        ::setenv("XDG_CONFIG_HOME", folder.c_str(), 1);

        editor::remote::Server server;
        server.protocol = editor::remote::Protocol::Ftp;
        server.host = "127.0.0.1";
        server.port = std::atoi(port);
        server.user = "prueba";
        server.password = "clave";
        session = editor::remote::makeSession(server);
        ASSERT_TRUE(session->connect(cancel));
        ASSERT_TRUE(session->makeDirectory(remote, cancel));
    }

    void TearDown() override
    {
        std::error_code ignored;
        if (!folder.empty())
            fs::remove_all(folder, ignored);
        if (!session)
            return;
        std::vector<editor::remote::Entry> entries;
        if (session->list(remote, entries, cancel)) {
            for (const auto &entry : entries)
                session->removeFile(remote + "/" + entry.name, cancel);
        }
        session->removeDirectory(remote, cancel);
    }

    void connect(MainWindow &window)
    {
        auto driver = drive(window.window());
        window.browseServers();
        for (const std::string &keys : {std::string(), std::string("clave")}) {
            ASSERT_TRUE(Driver::waitFor([&] { return driver->dialog() != nullptr; }));
            ui::Window *popup = driver->dialog();
            auto inside = drive(*popup);
            inside->typeText(keys);
            inside->typeKey(ui::key::Return);
            ASSERT_TRUE(Driver::waitFor([&] { return driver->dialog() != popup; }));
        }
        ASSERT_TRUE(Driver::waitFor([&] { return window.isConnected(); }, std::chrono::seconds(10)));
    }

    std::string onServer(const char *name)
    {
        std::string text;
        session->read(remote + "/" + name, [&](const char *data, std::size_t size) {
            text.append(data, size);
            return true;
        }, cancel);
        return text;
    }

    void put(const char *name, const std::string &text)
    {
        std::size_t at = 0;
        ASSERT_TRUE(session->write(remote + "/" + name, [&](char *data, std::size_t size) -> std::ptrdiff_t {
            const std::size_t count = std::min(size, text.size() - at);
            std::memcpy(data, text.data() + at, count);
            at += count;
            return static_cast<std::ptrdiff_t>(count);
        }, text.size(), cancel));
    }

    /// Abre un archivo del servidor y espera a que tenga pestaña.
    editor::DocumentId openRemote(MainWindow &window, const char *name)
    {
        const editor::DocumentId before = window.currentDocument();
        files.edits().open(remote + "/" + name, window);
        EXPECT_TRUE(Driver::waitFor([&] {
            return window.currentDocument() != before && files.edits().isRemote(window.currentDocument());
        }, std::chrono::seconds(10)));
        return window.currentDocument();
    }

    bool published(editor::DocumentId id)
    {
        return Driver::waitFor([&] { return !files.isDirty(id); }, std::chrono::seconds(20));
    }

    fs::path folder;
    std::string remote;
    std::unique_ptr<editor::remote::Session> session;
    editor::remote::CancelFlag cancel = false;
};

TEST_F(CutefishRemoteTest, DroppingAFileOnTheRemoteSpaceUploadsIt)
{
    MainWindow &window = files.newWindow();
    window.show();
    connect(window);
    std::ofstream(folder / "soltado.txt") << "arrastrado";
    auto driver = drive(window.window());
    ASSERT_TRUE(driver->drop("editor:projectList",
                             {{"text/uri-list", "file://" + (folder / "soltado.txt").string() + "\r\n"}}));
    EXPECT_TRUE(Driver::waitFor([&] { return onServer("soltado.txt") == "arrastrado"; }, std::chrono::seconds(10)));
}

TEST_F(CutefishRemoteTest, SavingAgainWhileUploadingPublishesTheLatestText)
{
    MainWindow &window = files.newWindow();
    window.show();
    connect(window);
    put("a.txt", "uno");
    const editor::DocumentId id = openRemote(window, "a.txt");
    // Lo bastante grande para que la primera subida siga en marcha al guardar otra vez.
    const std::string big(4 * 1024 * 1024, 'x');
    engine.document(id)->insertText(big);
    files.save(id);
    ASSERT_TRUE(Driver::waitFor([&] { return files.edits().isUploading(id); }));
    engine.document(id)->insertText("fin");
    files.save(id);
    ASSERT_TRUE(published(id));
    EXPECT_EQ(onServer("a.txt"), big + "finuno");
}

TEST_F(CutefishRemoteTest, ARemoteTabMovedToAnotherWindowStillPublishesToItsServer)
{
    MainWindow &window = files.newWindow();
    window.show();
    connect(window);
    put("a.txt", "uno");
    const editor::DocumentId id = openRemote(window, "a.txt");
    MainWindow &other = files.newEmptyWindow();
    engine.tabs().move(id, other.id(), 0);
    window.sync();
    other.sync();
    other.show();
    EXPECT_EQ(files.windowOf(id), &other);
    EXPECT_EQ(files.edits().server(id), "Ensayo");
    EXPECT_FALSE(other.isConnected());
    engine.document(id)->insertText("dos ");
    files.save(id);
    ASSERT_TRUE(published(id));
    EXPECT_EQ(onServer("a.txt"), "dos uno");
}


// Una línea muy larga se compone en trozos: cada posición tiene que caer donde caería compuesta de una vez.
TEST_F(CutefishTest, ALongLineMeasuresAsAShortOne)
{
    const ui::TextLayoutMode mode{1, false};
    std::string head;
    for (int i = 0; i < 100; ++i)
        head += "ñu\t= 😀 " + std::to_string(i) + "; ";
    const std::string text = head + std::string(6000, 'x');
    const CodeLayout whole(head, mode);
    CodeLayout pieces(text, mode);
    for (std::size_t column : {std::size_t{0}, std::size_t{2}, std::size_t{3}, head.size() / 2, head.size()}) {
        while (column < head.size() && (static_cast<unsigned char>(head[column]) & 0xC0) == 0x80)
            ++column;
        EXPECT_NEAR(pieces.cursorToX(column), whole.cursorToX(column), 0.01) << column;
        EXPECT_EQ(pieces.xToCursor(pieces.cursorToX(column)), column);
    }
    // Escribir en medio reutiliza trozos sin mover lo que no cambió.
    std::string edited = text;
    edited.insert(head.size() + 3000, "yy");
    const CodeLayout after(edited, mode);
    const double added = after.cursorToX(head.size() + 3002) - after.cursorToX(head.size() + 3000);
    EXPECT_NEAR(after.width(), pieces.width() + added, 0.01);
    EXPECT_EQ(after.cursorToX(head.size()), pieces.cursorToX(head.size()));
}

TEST_F(CutefishTest, TheFindBarMarksEveryMatchWhileOpen)
{
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());
    auto *canvas = driver->find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    canvas->setFocus();
    driver->typeText("uno dos uno");
    canvas->setSearch(std::make_shared<editor::Searcher>("uno", editor::Searcher::Options{}));
    EXPECT_EQ(canvas->searchMatches(0), (std::vector<std::pair<int, int>>{{0, 3}, {8, 11}}));
    canvas->setSearch(nullptr);
    EXPECT_TRUE(canvas->searchMatches(0).empty());
}

TEST_F(CutefishRemoteTest, AChangedSftpKeyIsOnlyAcceptedOnPurpose)
{
    const char *port = std::getenv("EDITOR_TEST_SFTP");
    if (!port)
        GTEST_SKIP() << "sin servidor SFTP de ensayo";
    const fs::path servers = folder / "code-editor" / "servers.ini";
    std::ofstream(servers) << "[ensayo]\nname=Ensayo\nprotocol=sftp\nhost=127.0.0.1\nport=" << port
                           << "\nuser=prueba\npath=\nfingerprint=SHA256:otra\npassive=1\nremember=0\n";
    const auto saved = [&] {
        std::ifstream in(servers);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    MainWindow &window = files.newWindow();
    window.show();
    auto driver = drive(window.window());

    // Deja en pantalla el aviso de la clave.
    const auto attempt = [&]() -> ui::Window * {
        window.browseServers();
        for (const std::string &keys : {std::string(), std::string("clave")}) {
            EXPECT_TRUE(Driver::waitFor([&] { return driver->dialog() != nullptr; }));
            ui::Window *popup = driver->dialog();
            auto inside = drive(*popup);
            inside->typeText(keys);
            inside->typeKey(ui::key::Return);
            EXPECT_TRUE(Driver::waitFor([&] { return driver->dialog() != popup; }));
        }
        // Antes que el aviso pasa por aquí el panel de la espera.
        EXPECT_TRUE(Driver::waitFor([&] {
            return driver->dialog() && drive(*driver->dialog())->showsText(cutefish::i18n::tr("Accept the New One"));
        }, std::chrono::seconds(10)));
        return driver->dialog();
    };

    ui::Window *warning = attempt();
    ASSERT_NE(warning, nullptr);
    drive(*warning)->typeKey(ui::key::Return);
    EXPECT_TRUE(Driver::waitFor([&] { return driver->dialog() == nullptr; }));
    EXPECT_FALSE(window.isConnected());
    EXPECT_NE(saved().find("SHA256:otra"), std::string::npos);

    warning = attempt();
    ASSERT_NE(warning, nullptr);
    EXPECT_TRUE(drive(*warning)->clickText(cutefish::i18n::tr("Accept the New One")));
    EXPECT_TRUE(Driver::waitFor([&] { return window.isConnected(); }, std::chrono::seconds(10)));
    EXPECT_EQ(saved().find("SHA256:otra"), std::string::npos);
}
