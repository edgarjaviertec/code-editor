#include "FieldError.h"

#include "base/event_loop.h"
#include "ui/bubble_shape.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "ui/theme.h"
#include "ui/view.h"
#include "ui/window.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ui = cutefish::ui;

namespace {

// Las mismas medidas que en Mac.
constexpr double kGap = 2;
constexpr double kRadius = 6;
constexpr double kPadX = 10;
constexpr double kPadY = 6;
constexpr double kArrowWidth = 14;
constexpr double kArrowLength = 6;
constexpr double kArrowOffset = 20;
// El campo termina de colocarse antes de medir dónde quedó.
constexpr std::chrono::milliseconds kSettle{30};

ui::Color themed(unsigned light, unsigned dark)
{
    return ui::Color::rgb(ui::Theme::current().darkMode ? dark : light);
}

/// El contorno, medio punto hacia dentro para que el filo de 1 quede entero.
ui::BubbleShape outline(ui::SizeF size, bool above)
{
    ui::BubbleShape shape;
    shape.width = size.width - 1;
    shape.height = size.height - 1;
    shape.radius = kRadius;
    shape.continuousCorners = false;
    shape.arrowEdge = above ? ui::BubbleShape::Edge::Bottom : ui::BubbleShape::Edge::Top;
    shape.arrowPosition = kArrowOffset;
    shape.arrowWidth = kArrowWidth;
    shape.arrowLength = kArrowLength;
    shape.arrowTipRadius = 1;
    // Con radio 0, el toolkit omite los dos vértices de la base.
    shape.arrowBaseRadius = 1;
    return shape;
}

class Balloon final : public ui::View {
public:
    explicit Balloon(const std::string &text)
    {
        m_label = addChild<ui::Label>(text);
        m_label->setName("editor:fieldError");
        m_label->setColor(themed(0xB3261E, 0xFFB4AE));
    }
    void setAbove(bool above) { m_above = above; }
    ui::SizeF sizeHint() const override
    {
        const ui::SizeF text = m_label->sizeHint();
        // Sin holgura, Label recorta el texto con puntos suspensivos.
        return {std::ceil(text.width) + 2 * kPadX + 2, std::ceil(text.height) + 2 * kPadY + kArrowLength};
    }

protected:
    void layout() override
    {
        m_label->setGeometry({kPadX, kPadY + (m_above ? 0 : kArrowLength),
                              std::max(0.0, geometry().width - 2 * kPadX),
                              std::max(0.0, geometry().height - 2 * kPadY - kArrowLength)});
    }
    void paint(ui::Painter &painter) override
    {
        const ui::Path path = outline(geometry().size(), m_above).path();
        painter.save();
        painter.translate({0.5, 0.5});
        painter.fillPath(path, themed(0xFFEDED, 0x3A1A1C));
        painter.strokePath(path, FieldError::edge(true), 1);
        painter.restore();
    }

private:
    ui::Label *m_label;
    bool m_above = false;
};

}

ui::Color FieldError::edge(bool focused)
{
    return focused ? themed(0xFF3B30, 0xFF453A) : themed(0xE57373, 0x8E3532);
}

FieldError::FieldError() = default;

FieldError::~FieldError()
{
    hide();
}

void FieldError::show(ui::View &field, const std::string &message)
{
    if (message == m_message && &field == m_field && (m_popup || m_timer >= 0))
        return;
    hide();
    m_field = &field;
    m_message = message;
    restore();
}

void FieldError::hide()
{
    if (m_timer >= 0)
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_timer, -1));
    if (m_popup) {
        m_popup->hide();
        m_popup.reset();
    }
}

void FieldError::restore()
{
    if (m_message.empty() || !m_field || m_popup || m_timer >= 0)
        return;
    m_timer = cutefish::base::EventLoop::current()->startTimer(kSettle, false, [this] {
        m_timer = -1;
        place();
    });
}

void FieldError::place()
{
    ui::Window *window = m_field->window();
    if (!window || !m_field->isVisible() || (focused && !focused()))
        return;
    const ui::PointF at = m_field->mapToWindow({0, 0});
    auto balloon = std::make_unique<Balloon>(m_message);
    const ui::SizeF size = balloon->sizeHint();
    // Encima solo si debajo se saldría de la ventana.
    const bool above = at.y + m_field->geometry().height + kGap + size.height > window->size().height;
    balloon->setAbove(above);
    ui::PopupPlacement placement;
    // Alineado al inicio del campo y a kGap de él.
    placement.anchorRect = {at.x, at.y - kGap, m_field->geometry().width, m_field->geometry().height + 2 * kGap};
    placement.anchor = above ? ui::PopupAnchor::TopLeft : ui::PopupAnchor::BottomLeft;
    placement.gravity = above ? ui::PopupAnchor::TopRight : ui::PopupAnchor::BottomRight;
    // Si el compositor lo volteara, la flecha apuntaría al revés.
    placement.flipX = false;
    placement.flipY = false;
    const ui::Path body = outline(size, above).path();
    m_popup = ui::Window::createPopup(window, placement, false);
    m_popup->setBackgroundColor(ui::Color{0, 0, 0, 0});
    m_popup->setInputTransparent(true);
    m_popup->setContentView(std::move(balloon));
    m_popup->resize(size);
    m_popup->setBodyShape(body);
    m_popup->show();
}
