#include "FileActions.h"
#include "MainWindow.h"
#include "base/i18n.h"
#include "editor/Version.hpp"
#include "ui/application.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

int main(int argc, char **argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--version") {
        std::printf("%s %s\n", EDITOR_EXECUTABLE, editor::version::display());
        return 0;
    }

    ui::Application application(argc, argv);
    application.setApplicationId(EDITOR_EXECUTABLE);
    cutefish::i18n::setDomain(EDITOR_EXECUTABLE);

    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        if (argv[i][0] != '-')
            paths.push_back(std::filesystem::absolute(argv[i]).string());
    }

    editor::EditorEngine engine;
    FileActions files(engine);
    MainWindow &window = files.newWindow();
    window.show();
    files.open(paths, window);
    return application.run();
}
