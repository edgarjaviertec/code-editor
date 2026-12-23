#pragma once

#include "ContentSearch.h"
#include "ui/view.h"

#include <functional>
#include <string>

namespace cutefish::ui {
class CheckBox;
class Label;
class TextField;
}

/// Botón de texto con pastilla cuando está marcado o bajo el puntero: el toolkit no tiene uno así. No toma el foco.
class Pill final : public cutefish::ui::View {
public:
    explicit Pill(const std::string &text);

    void setChecked(bool checked);
    bool isChecked() const { return m_checked; }
    bool acceptsPointer() const override { return true; }
    cutefish::ui::SizeF sizeHint() const override;

    std::function<void()> onClicked;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void pointerEnter() override;
    void pointerLeave() override;
    void pointerPress(const cutefish::ui::PointerEvent &) override {}
    void pointerRelease(const cutefish::ui::PointerEvent &event) override;

private:
    cutefish::ui::Label *m_label;
    bool m_checked = false;
    bool m_hovered = false;
};

/// Los controles de «Buscar en archivos», hijos de la paleta, que es quien los coloca.
class ContentControls {
public:
    explicit ContentControls(cutefish::ui::View &palette);

    const ContentOptions &options() const { return m_options; }
    /// Pone los controles como dicen las opciones, sin avisar.
    void show(const ContentOptions &options);
    /// Como «show», y avisa si algo cambió.
    void apply(const ContentOptions &options);
    void setVisible(bool visible);

    std::function<void()> onChange;
    std::function<std::string()> onDefaultDirectory;
    std::function<void()> onChooseDirectory;
    /// Teclas de la lista, también desde los campos de texto.
    std::function<bool(const cutefish::ui::KeyEvent &)> onKey;

    cutefish::ui::Label *scopeLabel;
    Pill *caseButton, *wordsButton, *regexButton, *projectButton, *directoryButton, *chooseButton, *clearButton;
    cutefish::ui::CheckBox *maskCheck;
    cutefish::ui::TextField *maskField, *directoryField;

private:
    class Field;
    ContentOptions m_options;
};
