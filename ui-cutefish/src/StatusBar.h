// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
//
// Adaptado de StatusBar (pagebars.cpp) y RoundButton (controls.cpp) de text-editor
// de Cutefish: mismas medidas, fuente, colores y reparto. Aquí solo informa; los
// menús de sangría, lenguaje, fin de línea y codificación quedan fuera porque el
// editor no tiene esos ajustes.

#pragma once

#include "TransferView.h"
#include "ui/view.h"

#include <functional>
#include <string>
#include <vector>

namespace cutefish::ui {
class Label;
}

namespace ui = cutefish::ui;

/// Una pieza de texto de la barra, con una placa al pasar el ratón si se puede pulsar.
class StatusItem : public ui::View {
public:
    StatusItem();

    ui::Label *label() const { return m_label; }
    ui::SizeF sizeHint() const override;
    bool acceptsPointer() const override { return static_cast<bool>(onClicked); }

    std::function<void()> onClicked;

protected:
    void layout() override;
    void paint(ui::Painter &painter) override;
    void pointerEnter() override;
    void pointerLeave() override;
    void pointerPress(const ui::PointerEvent &event) override;
    void pointerRelease(const ui::PointerEvent &event) override;

private:
    ui::Label *m_label;
    bool m_hovered = false;
    bool m_pressed = false;
};

/// Posición del cursor a la izquierda; zoom, sangría, lenguaje, fin de línea y codificación a la derecha.
class StatusBar : public ui::View {
public:
    struct State {
        int line = 1;
        int column = 1;
        /// Unidades UTF-16 seleccionadas; 0 sin selección.
        long long selected = 0;
        /// Porcentaje de zoom; se muestra solo si no es 100.
        int zoomPercent = 100;
        std::string indentation;
        std::string language;
        std::string lineEnding;
        std::string encoding;
    };

    StatusBar();

    void setState(const State &state);
    /// Solo con la barra lateral oculta.
    void setTransfer(const std::optional<TransferProgress> &progress);
    std::function<void()> onCancelTransfer;
    /// Pulsar el zoom lo restablece, como en text-editor.
    std::function<void()> onZoomClicked;
    /// Pulsar la sangría, con la posición de la pieza en la ventana, abre su menú.
    std::function<void(ui::PointF windowPosition)> onIndentationClicked;
    /// Lo mismo para el lenguaje, el fin de línea y la codificación.
    std::function<void(ui::PointF windowPosition)> onLanguageClicked;
    std::function<void(ui::PointF windowPosition)> onLineEndingClicked;
    std::function<void(ui::PointF windowPosition)> onEncodingClicked;

    /// Posición, zoom, sangría, lenguaje, fin de línea y codificación, en ese orden.
    const std::vector<StatusItem *> &items() const { return m_items; }

    ui::SizeF sizeHint() const override { return {0, 28}; }

protected:
    void layout() override;
    void paint(ui::Painter &painter) override;

private:
    StatusItem *addItem();

    StatusItem *m_position;
    StatusItem *m_zoom;
    StatusItem *m_indentation;
    StatusItem *m_language;
    StatusItem *m_lineEnding;
    StatusItem *m_encoding;
    TransferView *m_transfer;
    std::vector<StatusItem *> m_items;
};
