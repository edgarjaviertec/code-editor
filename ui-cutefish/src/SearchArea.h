#pragma once

#include "FieldError.h"

#include "ui/color_provider.h"
#include "ui/view.h"

#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace cutefish::ui {
class Icon;
class Label;
class Painter;
class ScrollView;
}

/// El marco de todos los campos de texto. Con el foco, borde de acento de 1 px; con error, rojo; apagado, sin
/// relleno, del color de lo que lo rodea. «fill» cambia el relleno.
void drawFieldBox(cutefish::ui::Painter &painter, const cutefish::ui::RectF &bounds, bool focused,
                  bool invalid = false, bool enabled = true, std::optional<cutefish::ui::Color> fill = {});

/// Una rueda que gira mientras está visible.
class Spinner final : public cutefish::ui::View {
public:
    static constexpr double kSize = 16;

    Spinner();
    ~Spinner() override;
    void setActive(bool active);
    bool isActive() const { return m_timer >= 0; }
    cutefish::ui::SizeF sizeHint() const override { return {kSize, kSize}; }

protected:
    void paint(cutefish::ui::Painter &painter) override;

private:
    int m_timer = -1;
    int m_step = 0;
};

/// Los dibujos propios de la barra y los paneles.
void registerEditorGlyphs();

/// Botón de un dibujo: sin fondo hasta que el puntero está encima. No toma el foco.
class GlyphButton final : public cutefish::ui::View {
public:
    GlyphButton(const std::string &glyph, double glyphSize, const std::string &tip);

    std::function<void()> onClicked;

    bool acceptsPointer() const override { return true; }
    cutefish::ui::SizeF sizeHint() const override { return {26, 26}; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void enabledChanged() override;
    void pointerEnter() override;
    void pointerLeave() override;
    void pointerPress(const cutefish::ui::PointerEvent &) override {}
    void pointerRelease(const cutefish::ui::PointerEvent &event) override;

private:
    cutefish::ui::Icon *m_icon;
    double m_size;
    bool m_hovered = false;
};

/// «Cc», «W» y «.*»: encendido lleva el color de acento muy claro. No toma el foco.
class OptionToggle final : public cutefish::ui::View {
public:
    OptionToggle(const std::string &text, const std::string &tip);

    bool isChecked() const { return m_checked; }
    void setChecked(bool checked);
    /// Solo lo llama el usuario, no «setChecked».
    std::function<void()> onToggled;

    bool acceptsPointer() const override { return true; }
    cutefish::ui::SizeF sizeHint() const override { return {24, 22}; }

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

/// La «×» de los campos: sin fondo hasta que el puntero está encima. No toma el foco.
class ClearButton final : public cutefish::ui::View {
public:
    explicit ClearButton(std::function<void()> action);

    bool acceptsPointer() const override { return true; }
    cutefish::ui::SizeF sizeHint() const override { return {20, 20}; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void pointerEnter() override;
    void pointerLeave() override;
    void pointerPress(const cutefish::ui::PointerEvent &) override {}
    void pointerRelease(const cutefish::ui::PointerEvent &event) override;

private:
    cutefish::ui::Icon *m_icon;
    std::function<void()> m_action;
    bool m_hovered = false;
};

/// El campo de búsqueda que admite varias líneas: crece hasta tres y después se desplaza. Dentro lleva un dibujo a
/// la izquierda y, a la derecha y junto a la primera línea, el recuento, la «×» y los botones que se le den.
class SearchArea final : public cutefish::ui::View {
public:
    static constexpr double kHeight = 32;

    SearchArea(const std::string &glyph, const std::string &placeholder);

    /// El nombre lo lleva la vista que recibe el teclado.
    void setEditorName(const std::string &name);
    const std::string &text() const;
    void setText(const std::string &text);
    /// Toma el foco con todo seleccionado.
    void focus();
    /// Sin cambiar la selección.
    void restoreFocus();
    /// Borde rojo y globo con el motivo; vacío, los quita.
    void setError(const std::string &message);
    FieldError &error() { return m_error; }
    bool hasInputFocus() const;
    /// Vacío oculta el recuento. «brief» lo sustituye cuando el campo es estrecho.
    void setCount(const std::string &count, const std::string &brief = {});
    /// Sin resultados: el texto y el recuento en rojo.
    void setNoMatches(bool none);
    OptionToggle *addToggle(const std::string &text, const std::string &tip);
    double preferredHeight() const;

    /// También al asignar con «setText».
    std::function<void()> onTextChanged;
    /// Las teclas antes que el texto; si devuelve true no se escriben. Alt+Intro añade una línea.
    std::function<bool(const cutefish::ui::KeyEvent &)> onKey;
    std::function<void()> onHeightChange;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void pointerPress(const cutefish::ui::PointerEvent &) override;

private:
    FieldError m_error;
    class Editor;

    int lines() const;
    void textChanged();

    cutefish::ui::Icon *m_icon;
    cutefish::ui::ScrollView *m_scroll;
    Editor *m_editor;
    cutefish::ui::Label *m_count;
    cutefish::ui::Label *m_briefCount;
    ClearButton *m_clear;
    std::vector<OptionToggle *> m_toggles;
    double m_height = kHeight;
};
