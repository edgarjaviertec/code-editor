// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
//
// Adaptado de StatusBar (pagebars.cpp) y RoundButton (controls.cpp) de text-editor.

#include "StatusBar.h"

#include "base/i18n.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

/// Alto de la placa de cada pieza y relleno del texto a cada lado.
constexpr double itemSize = 22;
constexpr double itemPadding = 8;

/// Centrado en vertical, en píxeles enteros.
double centreIn(double extent, double item)
{
    return std::round((extent - item) / 2);
}

}

StatusItem::StatusItem()
    : m_label(addChild<ui::Label>())
{
    m_label->setFontSize(12);
    // Si la pieza se queda corta (ventana estrecha), el texto se acorta en vez de pisar a la vecina.
    m_label->setElide(ui::Label::Elide::Right);
}

ui::SizeF StatusItem::sizeHint() const
{
    return {std::ceil(m_label->sizeHint().width) + 2 * itemPadding, itemSize};
}

void StatusItem::layout()
{
    ui::SizeF size = m_label->sizeHint();
    size.width = std::min(size.width, std::max(0.0, geometry().width - 2 * itemPadding));
    m_label->setGeometry({std::round(geometry().width / 2) - std::round(size.width / 2),
                          std::round(geometry().height / 2) - std::round(size.height / 2), size.width, size.height});
}

void StatusItem::paint(ui::Painter &painter)
{
    if (!onClicked)
        return;
    ui::Color fill{0, 0, 0, 0};
    if (m_pressed)
        fill = ui::color(ui::ColorId::RoundButtonPressed);
    else if (m_hovered)
        fill = ui::color(ui::ColorId::RoundButtonHovered);
    if (fill.a == 0)
        return;
    // Píxeles físicos enteros, con la paridad del lado de la placa, como RoundButton.
    const double ratio = painter.scale();
    const double icon = std::round(itemSize);
    const auto plateLength = [&](double length) {
        double pixels = std::round(length * ratio);
        if (static_cast<long long>(pixels - std::round(icon * ratio)) % 2 != 0)
            pixels -= 1;
        return pixels / ratio;
    };
    const double margin = std::round(itemSize * 0.1);
    const double width = plateLength(geometry().width - margin * 2);
    const double height = plateLength(geometry().height - margin * 2);
    const double iconX = std::round((geometry().width - icon) / 2);
    const double iconY = std::round((geometry().height - icon) / 2);
    const ui::RectF plate{iconX + (icon - width) / 2, iconY + (icon - height) / 2, width, height};
    painter.drawRoundedRect(plate, {std::min(width, height) / 2, 0, ui::Corners::Circular}, fill);
}

void StatusItem::pointerEnter()
{
    m_hovered = true;
    requestPaint();
}

void StatusItem::pointerLeave()
{
    m_hovered = false;
    requestPaint();
}

void StatusItem::pointerPress(const ui::PointerEvent &event)
{
    if (event.button != ui::MouseButton::Left)
        return;
    m_pressed = true;
    requestPaint();
}

void StatusItem::pointerRelease(const ui::PointerEvent &event)
{
    if (!m_pressed)
        return;
    m_pressed = false;
    requestPaint();
    if (localRect().contains(event.position) && onClicked)
        onClicked();
}

StatusBar::StatusBar()
{
    setName("statusBar");
    m_position = addItem();
    m_zoom = addItem();
    m_indentation = addItem();
    m_language = addItem();
    m_lineEnding = addItem();
    m_encoding = addItem();
    m_zoom->onClicked = [this] {
        if (onZoomClicked)
            onZoomClicked();
    };
    m_indentation->onClicked = [this] {
        if (onIndentationClicked)
            onIndentationClicked(m_indentation->mapToWindow({0, 0}));
    };
    m_language->onClicked = [this] {
        if (onLanguageClicked)
            onLanguageClicked(m_language->mapToWindow({0, 0}));
    };
    m_lineEnding->onClicked = [this] {
        if (onLineEndingClicked)
            onLineEndingClicked(m_lineEnding->mapToWindow({0, 0}));
    };
    m_encoding->onClicked = [this] {
        if (onEncodingClicked)
            onEncodingClicked(m_encoding->mapToWindow({0, 0}));
    };
    m_transfer = addChild<TransferView>(TransferView::Place::Status);
    m_transfer->onCancel = [this] {
        if (onCancelTransfer)
            onCancelTransfer();
    };
}

void StatusBar::setTransfer(const std::optional<TransferProgress> &progress)
{
    m_transfer->show(progress);
    requestLayout();
}

StatusItem *StatusBar::addItem()
{
    StatusItem *item = addChild<StatusItem>();
    item->setName("statusItem");
    item->label()->setColor(ui::ColorId::DisabledText);
    m_items.push_back(item);
    return item;
}

void StatusBar::setState(const State &state)
{
    std::string position = i18n::format(tr("Ln {line}, col {column}"), {{"line", std::to_string(state.line)}, {"column", std::to_string(state.column)}});
    if (state.selected > 0) {
        position += "  (" + i18n::trn("1 selected", "{n} selected", state.selected) + ")";
    }
    m_position->label()->setText(position);
    m_zoom->setVisible(state.zoomPercent != 100);
    m_zoom->label()->setText(std::to_string(state.zoomPercent) + "%");
    m_indentation->label()->setText(state.indentation);
    m_language->label()->setText(state.language);
    m_lineEnding->label()->setText(state.lineEnding);
    m_encoding->label()->setText(state.encoding);
    requestLayout();
}

void StatusBar::layout()
{
    // Una fila con márgenes de 8 y separación de 2: la posición primero y el resto,
    // pegado a la derecha, en orden inverso.
    const double width = geometry().width;
    const double height = geometry().height;
    const double x = 8;
    double right = width - 8;
    for (auto it = m_items.rbegin(); it != m_items.rend(); ++it) {
        StatusItem *item = *it;
        if (item == m_position || !item->isVisible())
            continue;
        const ui::SizeF size = item->sizeHint();
        right -= size.width;
        item->setGeometry({right, centreIn(height, size.height), size.width, size.height});
        right -= 2;
    }
    // La posición ocupa lo que dejan los demás; si no cabe, se acorta.
    const ui::SizeF first = m_position->sizeHint();
    const double available = std::max(0.0, right - x);
    m_position->setGeometry({x, centreIn(height, first.height), std::min(first.width, available), first.height});
    // El indicador, centrado en el hueco entre la posición y los demás.
    if (m_transfer->isVisible()) {
        const ui::SizeF size = m_transfer->sizeHint();
        const double from = x + std::min(first.width, available) + 8;
        m_transfer->setGeometry({std::round(from + std::max(0.0, (right - from - size.width) / 2)),
                                 centreIn(height, size.height), size.width, size.height});
        m_transfer->requestLayout();
    }
}

void StatusBar::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    painter.fillRect(localRect(), theme.background);
    // Línea fina de un píxel físico en el borde superior.
    painter.drawRoundedRect({0, 0, geometry().width, 1 / painter.scale()}, {0, 0, ui::Corners::Circular},
                            theme.text.withAlpha(0.1));
}
