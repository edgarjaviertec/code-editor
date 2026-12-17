#include "MainWindow.h"

#include "ui/application.h"
#include "ui/event.h"
#include "ui/image.h"
#include "ui/test_driver.h"
#include "ui/test_input.h"

#include <gtest/gtest.h>

#include <string>

TEST(CutefishTest, FirstFrame)
{
    char name[] = "cutefish_test";
    char *arguments[] = {name, nullptr};
    int count = 1;
    ui::Application application(count, arguments, ui::Application::Platform::Headless);
    editor::EditorEngine engine;
    MainWindow window(engine);
    window.show();

    ui::TestDriver driver(window.window(), [](const std::string &message) { ADD_FAILURE() << message; });
    driver.layout();
    auto *canvas = driver.find<CodeCanvas>("editor:canvas");
    ASSERT_NE(canvas, nullptr);
    EXPECT_EQ(canvas->text(), "a😀ñ");

    const ui::Image frame = ui::TestInput::presentFrame(window.window());
    ASSERT_FALSE(frame.isNull());

    window.window().resize({800, 500});
    driver.layout();
    const double width = canvas->geometry().width;
    EXPECT_GT(width, 640);

    EXPECT_TRUE(driver.click("editor:canvas"));
    EXPECT_EQ(canvas->status().rfind("Clic en ", 0), 0u);
    driver.typeKey('x', ui::NoModifier, "x");
    EXPECT_EQ(canvas->status(), "Tecla: x");
}
