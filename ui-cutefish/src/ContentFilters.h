#pragma once

#include "ContentSearch.h"
#include "FieldError.h"
#include "ui/event.h"
#include "ui/view.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cutefish::ui {
class CheckBox;
class Icon;
class Label;
class Menu;
class TextField;
}

class GlyphButton;
class OptionToggle;
class SearchArea;

/// Botón de texto con pastilla cuando está marcado o bajo el puntero: el toolkit no tiene uno así. No toma el foco.
class Pill final : public cutefish::ui::View {
public:
    static constexpr double kHeight = 28;

    explicit Pill(const std::string &text);

    void setText(const std::string &text);
    /// Sin pastilla y con el color de acento, como un enlace.
    void setLink()
    {
        m_link = true;
        setCursorShape(cutefish::ui::CursorShape::Pointer);
    }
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
    bool m_link = false;
    bool m_checked = false;
    bool m_hovered = false;
};

/// Campo de filtro, con la forma del de búsqueda. Puede llevar dentro su «×» y un botón a la derecha.
class FilterField final : public cutefish::ui::View {
public:
    static constexpr double kHeight = 28;

    explicit FilterField(const std::string &placeholder = {});

    void setEditorName(const std::string &name);
    const std::string &text() const;
    void setText(const std::string &text);
    void focus();
    /// En bytes. Después de «focus», que selecciona todo.
    void select(std::size_t anchor, std::size_t cursor);
    /// Oculta lo escrito, para contraseñas.
    void setPassword();
    /// Añade la «×», visible mientras haya texto.
    void addClear();
    /// Borde rojo y globo con el motivo; vacío, los quita.
    void setError(const std::string &message);
    FieldError &error() { return m_error; }
    /// El botón de la derecha; queda del campo.
    void setAccessory(std::unique_ptr<cutefish::ui::View> view);

    std::function<void()> onTextChanged;
    std::function<bool(const cutefish::ui::KeyEvent &)> onKey;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void enabledChanged() override;

private:
    class Input;

    FieldError m_error;
    Input *m_input;
    GlyphButton *m_clear = nullptr;
    cutefish::ui::View *m_accessory = nullptr;
};

/// Los controles de «Buscar en archivos», hijos de la paleta, que es quien los coloca.
class ContentControls {
public:
    /// «Cc», «W» y «.*» van dentro de «query».
    ContentControls(cutefish::ui::View &palette, SearchArea &query);
    ~ContentControls();

    const ContentOptions &options() const { return m_options; }
    /// Pone los controles como dicen las opciones, sin avisar.
    void show(const ContentOptions &options);
    /// Como «show», y avisa si algo cambió.
    void apply(const ContentOptions &options);
    void setVisible(bool visible);

    /// El ámbito que eligió el usuario, para todas las ventanas y solo mientras la app esté abierta.
    static std::optional<bool> &chosenInDirectory();

    std::function<void()> onChange;
    std::function<std::string()> onDefaultDirectory;
    std::function<void()> onChooseDirectory;
    /// Teclas de la lista, también desde los campos de texto.
    std::function<bool(const cutefish::ui::KeyEvent &)> onKey;
    /// Las máscaras que ofrece la flecha.
    std::vector<std::string> maskItems;

    OptionToggle *caseButton, *wordsButton, *regexButton;
    Pill *projectButton, *directoryButton, *clearButton;
    cutefish::ui::CheckBox *maskCheck;
    FilterField *maskField, *directoryField;

private:
    class DropButton;

    void showMasks();

    ContentOptions m_options;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
};
