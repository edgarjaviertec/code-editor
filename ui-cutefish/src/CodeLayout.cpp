#include "CodeLayout.h"

#include "ui/editable_text.h"
#include "ui/theme.h"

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

}

CodeLayout::CodeLayout(std::string text, double scale, double zoom)
    : m_layout(std::move(text), editorFont(zoom), scale)
{
    m_layout.setTabStopDistance(4 * charWidth(scale, zoom));
    m_layout.setDefaultColor(ui::Theme::current().text);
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
