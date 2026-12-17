#include "CodeLayout.h"

#include "ui/editable_text.h"
#include "ui/theme.h"

#include <array>
#include <cmath>
#include <utility>

namespace {

void lay(ui::TextLayout &layout)
{
    layout.beginLayout();
    // Sin ajuste de línea: el ancho solo tiene que ser suficiente.
    layout.createLine(1e9, {0, 0});
    layout.endLayout();
}

ui::FontSpec editorFont(double zoom)
{
    auto font = ui::systemFixedFont();
    font.pointSize *= zoom;
    return font;
}

double charWidth(double scale, double zoom)
{
    ui::TextLayout layout("0", editorFont(zoom), scale);
    lay(layout);
    return layout.lineAt(0).naturalTextWidth;
}

std::vector<ui::TextFormatRange> syntaxFormats(std::span<const editor::SyntaxSpan> spans, bool dark)
{
    // El índice corresponde al estilo semántico devuelto por el motor.
    static constexpr std::array light = {
        0, 0x8B246F, 0x005A68, 0x734408, 0x3E671E, 0x925017, 0x83531D, 0x54665C, 0x755588, 0x255B9F,
    };
    static constexpr std::array darkColors = {
        0, 0xE8A4D3, 0x86D7D6, 0xF2C17F, 0xA8CE85, 0xF8BB88, 0xEDBD7E, 0x9AAEA0, 0xC7A8DA, 0x9FBFFF,
    };
    const auto &colors = dark ? darkColors : light;
    std::vector<ui::TextFormatRange> formats;
    formats.reserve(spans.size());
    for (const auto &span : spans) {
        if (span.style > 0 && span.style < colors.size()) {
            formats.push_back({static_cast<std::size_t>(span.start), static_cast<std::size_t>(span.length),
                               ui::Color::rgb(colors[span.style])});
        }
    }
    return formats;
}

}

CodeLayout::CodeLayout(std::string text, double scale, double zoom, std::span<const editor::SyntaxSpan> spans)
    : m_layout(std::move(text), editorFont(zoom), scale)
{
    m_layout.setTabStopDistance(4 * charWidth(scale, zoom));
    const auto &theme = ui::Theme::current();
    m_layout.setDefaultColor(theme.text);
    if (!spans.empty())
        m_layout.setFormats(syntaxFormats(spans, theme.darkMode));
    lay(m_layout);
}

double CodeLayout::lineHeight(double scale, double zoom)
{
    ui::TextLayout layout("M", editorFont(zoom), scale);
    lay(layout);
    return std::ceil(layout.lineAt(0).ascent + layout.lineAt(0).descent) + 2;
}

double CodeLayout::width() const
{
    return m_layout.lineCount() ? m_layout.lineAt(0).naturalTextWidth : 0;
}

double CodeLayout::cursorToX(std::size_t column) const
{
    return m_layout.lineCount() ? m_layout.cursorToX(0, column) : 0;
}

std::size_t CodeLayout::xToCursor(double x) const
{
    if (!m_layout.lineCount())
        return 0;
    ui::EditableText text;
    text.setText(m_layout.text());
    return text.snapped(m_layout.xToCursor(0, x));
}

void CodeLayout::draw(ui::Painter &painter, ui::PointF origin)
{
    m_layout.draw(painter, origin);
}
