#pragma once

#include "CodeCanvas.h"
#include "ui/file_chooser.h"
#include "ui/window.h"

class MainWindow {
public:
    explicit MainWindow(editor::EditorEngine &engine);
    void show();

    ui::Window &window() { return m_window; }

private:
    ui::Window m_window;
    CodeCanvas *m_canvas = nullptr;
    // Se declara después de la ventana para destruirse antes que ella.
    ui::FileChooser m_chooser{&m_window};
};
