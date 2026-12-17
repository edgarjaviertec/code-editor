#pragma once

#include "editor/EditorEngine.hpp"
#include "ui/view.h"

#include <string>

namespace ui = cutefish::ui;

/// Muestra las primeras líneas del documento y, al pie, la última entrada recibida.
class CodeCanvas : public ui::View {
public:
    CodeCanvas(editor::EditorEngine &engine, editor::DocumentId id);

    void setDocument(editor::DocumentId id);
    /// La primera línea.
    std::string text() const;
    const std::string &status() const { return m_status; }
    void setStatus(std::string status);

    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }

protected:
    void paint(ui::Painter &painter) override;
    bool keyPress(const ui::KeyEvent &event) override;
    void pointerPress(const ui::PointerEvent &event) override;

private:
    editor::EditorEngine &m_engine;
    editor::DocumentId m_id;
    std::string m_status;
};
