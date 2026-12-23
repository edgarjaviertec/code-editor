#include "ContentPreview.h"

#include "CodeLayout.h"
#include "EditorTheme.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>

namespace ui = cutefish::ui;

namespace {

// Una línea minificada no se dibuja entera: basta con pasar de la coincidencia activa.
constexpr std::size_t kMaximumBytes = 600;

}

ContentPreview::ContentPreview()
{
    setName("editor:findPreview");
    m_label = addChild<ui::Label>("");
    m_label->setElide(ui::Label::Elide::Middle);
}

void ContentPreview::show(PreviewSource source, const ContentMatch &match, const std::string &title, Marks marks)
{
    m_source = std::move(source);
    m_line = match.row.line;
    m_column = match.column();
    m_offset = 0;
    m_marks = std::move(marks);
    m_title = title;
    m_label->setText(title);
    requestPaint();
}

void ContentPreview::clear()
{
    m_source = {};
    m_title.clear();
    m_label->setText("");
    requestPaint();
}

void ContentPreview::layout()
{
    const double height = m_label->sizeHint().height;
    m_label->setGeometry({12, (kHeader - height) / 2, std::max(0.0, geometry().width - 24), height});
}

bool ContentPreview::scroll(const ui::ScrollEvent &event)
{
    if (!m_source.lineCount || event.deltaY == 0)
        return false;
    m_offset = std::clamp(m_offset + (event.deltaY > 0 ? 1 : -1), -m_line, m_source.lineCount - m_line);
    requestPaint();
    return true;
}

void ContentPreview::paint(ui::Painter &painter)
{
    const EditorTheme theme = EditorTheme::current();
    painter.fillRect(localRect(), theme.background);
    painter.drawHorizontalLine(0, 0, geometry().width, ui::color(ui::ColorId::HeaderSeparator));
    if (!m_source.lineCount || !m_source.line || m_line >= m_source.lineCount)
        return;
    const ui::TextLayoutMode mode = window() ? window()->textLayoutMode() : ui::TextLayoutMode{};
    const double height = CodeLayout::lineHeight(mode);
    const double digit = CodeLayout::digitWidth(mode);
    const double gutter = digit * std::max<std::size_t>(3, std::to_string(m_source.lineCount).size()) + 16;
    const int visible = std::max(1, static_cast<int>((geometry().height - kHeader) / height));
    int index = std::clamp(m_line - visible / 2 + m_offset, 0, std::max(0, m_source.lineCount - visible));
    painter.save();
    painter.clip({0, kHeader, geometry().width, std::max(0.0, geometry().height - kHeader)});
    // Si la coincidencia activa queda muy a la derecha, todo el fragmento se corre hasta verla.
    const std::string activeText = m_source.line(m_line);
    CodeLayout activeLayout(activeText.substr(0, std::min<std::size_t>(m_column, activeText.size())), mode);
    const double shift = std::max(0.0, activeLayout.width() - (geometry().width - gutter) * 0.6);
    for (double y = kHeader; index < m_source.lineCount && y < geometry().height; ++index, y += height) {
        if (index == m_line)
            painter.fillRect({0, y, geometry().width, height}, theme.currentLine);
        const std::string number = std::to_string(index + 1);
        CodeLayout label(number, mode, 1, {}, index == m_line ? theme.text : theme.gutterText);
        label.draw(painter, {gutter - 8 - label.width(), y});

        std::string text = m_source.line(index);
        std::size_t end = std::min(text.size(), kMaximumBytes + (index == m_line ? m_column : 0));
        while (end < text.size() && end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
            --end;
        text.resize(end);
        std::vector<editor::SyntaxSpan> spans = m_source.spans(index);
        std::erase_if(spans, [end](const editor::SyntaxSpan &span) {
            return static_cast<std::size_t>(span.start + span.length) > end;
        });
        CodeLayout code(text, mode, 1, spans);
        painter.save();
        painter.clip({gutter, y, std::max(0.0, geometry().width - gutter - 4), height});
        if (const auto found = m_marks.find(index); found != m_marks.end()) {
            for (const auto &[from, to] : found->second) {
                if (static_cast<std::size_t>(from) >= end)
                    continue;
                const double left = code.cursorToX(from);
                const double right = code.cursorToX(std::min<std::size_t>(to, end));
                painter.fillRect({gutter - shift + left, y + 1, right - left, height - 2},
                                 ui::Color::rgb(0xffd866).withAlpha(0.45));
            }
        }
        code.draw(painter, {gutter - shift, y});
        painter.restore();
    }
    painter.restore();
}
