#include "FileActions.h"
#include "MainWindow.h"

#include "editor/Document.hpp"
#include "ui/application.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/image.h"
#include "ui/test_driver.h"
#include "ui/test_input.h"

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
    const ui::PointF start = canvas->mapToWindow({17, 12});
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
    const double scrolled = canvas->mapToWindow({0, 0}).y;
    EXPECT_LT(scrolled, -10000);
    ASSERT_FALSE(ui::TestInput::presentFrame(window.window()).isNull());
    files.newTab(window);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    EXPECT_GT(canvas->mapToWindow({0, 0}).y, 0);
    window.selectDocument(id);
    driver->layout();
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(50));
    driver->layout();
    EXPECT_NEAR(canvas->mapToWindow({0, 0}).y, scrolled, 2);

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
    answer(first, "Cancelar");
    ASSERT_NE(engine.document(id), nullptr);
    EXPECT_TRUE(engine.document(id)->modified());

    // Un cambio de fuera pide confirmación antes de sobrescribir.
    std::ofstream(file) << "de fuera\n";
    files.save(id);
    answer(first, "Cancelar");
    std::string line;
    std::getline(std::ifstream(file) >> std::ws, line);
    EXPECT_EQ(line, "de fuera");
    files.save(id);
    answer(first, "Sobrescribir");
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
    answer(first, "Descartar");
    EXPECT_EQ(engine.document(id), nullptr);
    Driver::waitFor([] { return false; }, std::chrono::milliseconds(100));
    EXPECT_EQ(files.windows().size(), 1u);
    fs::remove_all(folder);
}
