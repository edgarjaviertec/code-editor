#include "MainWindow.h"

#include "editor/Version.hpp"
#include "ui/application.h"
#include "ui/event.h"
#include "ui/label.h"
#include "ui/layout.h"
#include "ui/window_header.h"

#include <memory>
#include <string>
#include <vector>

MainWindow::MainWindow(editor::EditorEngine &engine)
{
    const std::string title = std::string(EDITOR_DISPLAY_NAME) + " – " + editor::version::display();
    m_window.setTitle(title);
    m_window.setMinimumSize({320, 200});
    m_window.resize({640, 428});

    auto root = std::make_unique<ui::Column>();

    auto *header = root->addChild<ui::WindowHeader>();
    header->setLayoutHints({.fillWidth = true});
    header->setContentUnderButtons(true);
    auto *label = header->setContent<ui::Label>(title);
    label->setWeight(600);
    label->setTextAlignment(ui::Label::TextAlignment::Center);
    label->setVerticallyCentered(true);

    m_canvas = root->addChild<CodeCanvas>(engine, engine.newDocument("a😀ñ"));
    m_canvas->setLayoutHints({.fillWidth = true, .fillHeight = true});

    m_window.setContentView(std::move(root));

    m_chooser.setMode(ui::FileChooser::Mode::OpenFile);
    // Abrir el archivo elegido llega con la E/S; aquí solo se muestra su ruta.
    m_chooser.onAccepted = [this](const std::vector<std::string> &paths, const std::string &) {
        if (!paths.empty())
            m_canvas->setStatus("Elegido: " + paths.front());
    };
    m_chooser.onRejected = [this] { m_canvas->setStatus("Selección cancelada"); };
    m_window.addShortcut(ui::ControlModifier, 'o', [this] { m_chooser.open(); });
    m_window.addShortcut(ui::ControlModifier, 'q', [] { ui::Application::instance()->quit(); });
}

void MainWindow::show()
{
    m_window.show();
    m_canvas->setFocus();
}
