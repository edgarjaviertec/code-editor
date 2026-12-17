#include "MainWindow.h"

#include "editor/Version.hpp"
#include "ui/application.h"

#include <cstdio>
#include <string_view>

int main(int argc, char **argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--version") {
        std::printf("%s %s\n", EDITOR_EXECUTABLE, editor::version::display());
        return 0;
    }

    ui::Application application(argc, argv);
    application.setApplicationId(EDITOR_EXECUTABLE);

    editor::EditorEngine engine;
    MainWindow window(engine);
    window.show();
    return application.run();
}
