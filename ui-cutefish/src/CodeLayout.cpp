#include "CodeLayout.h"

#include "EditorTheme.h"
#include "ui/editable_text.h"
#include "ui/glyph_run.h"
#include "ui/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

void lay(ui::TextLayout &layout, double y = 0)
{
    layout.beginLayout();
    // Sin ajuste de línea: el ancho solo tiene que ser suficiente.
    layout.createLine(1e9, {0, y});
    layout.endLayout();
}

/// La fuente de text-editor: la fija del sistema a 10 pt por el zoom, en pasos de medio punto.
ui::FontSpec editorFont(double zoom)
{
    auto font = ui::systemFixedFont();
    font.pointSize = std::max(4.0, std::round(10 * zoom * 2) / 2);
    return font;
}

double fontHeight(ui::TextLayoutMode mode, double zoom)
{
    return ui::FontMetrics(editorFont(zoom), mode.scale, mode.hinted).heightF();
}

std::vector<ui::TextFormatRange> syntaxFormats(std::span<const editor::SyntaxSpan> spans, const EditorTheme &theme)
{
    std::vector<ui::TextFormatRange> formats;
    formats.reserve(spans.size());
    for (const auto &span : spans) {
        // El índice es el estilo semántico devuelto por el motor; el cero es el texto.
        if (span.style > 0 && span.style < std::size(theme.styles)) {
            formats.push_back({static_cast<std::size_t>(span.start), static_cast<std::size_t>(span.length),
                               theme.styles[span.style]});
        }
    }
    return formats;
}

}

CodeLayout::CodeLayout(std::string text, ui::TextLayoutMode mode, double zoom,
                       std::span<const editor::SyntaxSpan> spans, std::optional<ui::Color> color, int tabSize,
                       std::optional<bool> dark)
    : m_layout(std::move(text), editorFont(zoom), mode.scale, mode.hinted)
{
    // Sin ajuste de línea, como text-editor: cambia el reparto de los avances.
    m_layout.setWrap(ui::TextLayout::Wrap::None);
    m_layout.setTabStopDistance(tabSize * digitWidth(mode, zoom));
    const EditorTheme theme = dark ? EditorTheme::of(*dark) : EditorTheme::current();
    m_layout.setDefaultColor(color.value_or(theme.text));
    if (!spans.empty())
        m_layout.setFormats(syntaxFormats(spans, theme));
    lay(m_layout, lineInset(mode, zoom));
}

double CodeLayout::lineHeight(ui::TextLayoutMode mode, double zoom)
{
    return std::ceil(fontHeight(mode, zoom) * 1.4 * mode.scale) / mode.scale;
}

double CodeLayout::lineInset(ui::TextLayoutMode mode, double zoom)
{
    return std::round((lineHeight(mode, zoom) - fontHeight(mode, zoom)) / 2 * mode.scale) / mode.scale;
}

double CodeLayout::digitWidth(ui::TextLayoutMode mode, double zoom)
{
    return ui::FontMetrics(editorFont(zoom), mode.scale, mode.hinted).horizontalAdvanceF("0");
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
