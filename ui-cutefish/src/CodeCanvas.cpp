#include "CodeCanvas.h"

#include "ui/event.h"
#include "ui/painter.h"
#include "ui/text_layout.h"
#include "ui/theme.h"

#include <utility>

namespace {

void drawLine(ui::Painter &painter, const std::string &text, double y)
{
    ui::TextLayout layout(text, ui::systemFixedFont(), painter.scale());
    layout.setDefaultColor(ui::Theme::current().text);
    layout.beginLayout();
    // Sin ajuste de línea: el ancho solo tiene que ser suficiente.
    layout.createLine(1e6, {16, y});
    layout.endLayout();
    layout.draw(painter, {0, 0});
}

}

CodeCanvas::CodeCanvas(editor::EditorEngine &engine, editor::DocumentId id)
    : m_engine(engine)
    , m_id(id)
{
    setName("editor:canvas");
}

std::string CodeCanvas::text() const
{
    return m_engine.contains(m_id, 0) ? std::string(m_engine.line(m_id, 0)) : std::string();
}

void CodeCanvas::setDocument(editor::DocumentId id)
{
    m_id = id;
    requestPaint();
}

void CodeCanvas::setStatus(std::string status)
{
    m_status = std::move(status);
    requestPaint();
}

void CodeCanvas::paint(ui::Painter &painter)
{
    painter.fillRect(localRect(), ui::Theme::current().background);
    // Desplazamiento y edición llegan con las vistas de texto.
    for (int i = 0; 16 + i * 22 < localRect().height && m_engine.contains(m_id, i); ++i)
        drawLine(painter, std::string(m_engine.line(m_id, i)), 16 + i * 22);
    if (!m_status.empty())
        drawLine(painter, m_status, localRect().height - 28);
}

bool CodeCanvas::keyPress(const ui::KeyEvent &event)
{
    if (event.text.empty())
        return false;
    setStatus("Tecla: " + event.text);
    return true;
}

void CodeCanvas::pointerPress(const ui::PointerEvent &event)
{
    setFocus(ui::FocusReason::Mouse);
    setStatus("Clic en " + std::to_string(static_cast<int>(event.position.x)) + ", "
              + std::to_string(static_cast<int>(event.position.y)));
}
