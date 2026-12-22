#pragma once

#include "editor/Document.hpp"
#include "ui/view.h"

#include <functional>
#include <string>

/// El menú «Etiqueta / Emmet» y el campo de Emmet de «Envolver con…»: cubre la ventana y coloca su panel junto
/// a la selección. El campo se pone rojo mientras la abreviatura no sirve.
class SurroundField final : public cutefish::ui::View {
public:
    SurroundField();

    /// «anchor» es la línea de la selección, en coordenadas de la ventana: el panel va debajo o, sin sitio, encima.
    void open(cutefish::ui::RectF anchor, const std::string &initial);
    /// El menú no puede ser el del toolkit, que muestra las teclas de sus filas pero no las atiende.
    void openChoice(cutefish::ui::RectF anchor);
    void close();

    std::function<editor::WrapStatus(const std::string &abbreviation)> onCheck;
    std::function<void(const std::string &abbreviation)> onAccept;
    std::function<void()> onTag;
    std::function<void()> onEmmet;
    /// Con Escape o al perder el foco.
    std::function<void()> onCancel;

protected:
    void layout() override;

private:
    class Field;
    class Panel;
    class Choice;
    void place();

    Panel *m_panel = nullptr;
    Field *m_field = nullptr;
    Choice *m_choice = nullptr;
    cutefish::ui::RectF m_anchor;
};
