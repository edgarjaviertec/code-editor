#include "FileActions.h"
#include "MainWindow.h"

#include "editor/Document.hpp"
#include "ui/application.h"
#include "ui/event.h"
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

    EXPECT_TRUE(driver->click("editor:canvas"));
    EXPECT_EQ(canvas->status().rfind("Clic en ", 0), 0u);
    driver->typeKey('x', ui::NoModifier, "x");
    EXPECT_EQ(canvas->status(), "Tecla: x");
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
