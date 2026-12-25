#include "FieldError.h"

#include "base/event_loop.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/path.h"
#include "ui/view.h"
#include "ui/window.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ui = cutefish::ui;

namespace {

constexpr double kGap = 8;
constexpr double kRadius = 6;
constexpr double kPadX = 10;
constexpr double kPadY = 6;
// El campo termina de colocarse antes de medir dónde quedó.
constexpr std::chrono::milliseconds kSettle{30};

class Balloon final : public ui::View {
public:
    explicit Balloon(const std::string &text, bool warning)
        : m_warning(warning)
    {
        m_label = addChild<ui::Label>(text);
        m_label->setName("editor:fieldError");
        m_label->setColor(warning ? ui::Color{70, 52, 0, 255} : ui::Color{60, 30, 30, 255});
    }
    ui::SizeF sizeHint() const override
    {
        const ui::SizeF text = m_label->sizeHint();
        // Sin holgura, Label recorta el texto con puntos suspensivos.
        return {std::ceil(text.width) + 2 * kPadX + 2, std::ceil(text.height) + 2 * kPadY};
    }

protected:
    void layout() override
    {
        m_label->setGeometry({kPadX, kPadY, std::max(0.0, geometry().width - 2 * kPadX),
                              std::max(0.0, geometry().height - 2 * kPadY)});
    }
    void paint(ui::Painter &painter) override
    {
        painter.drawRoundedRect(localRect(), {kRadius, 0, ui::Corners::Circular},
                                m_warning ? ui::Color{0xff, 0xf8, 0xdc, 0xff} : ui::Color{0xff, 0xf2, 0xf3, 0xff}, 1,
                                m_warning ? ui::Color{0xe8, 0xc4, 0x54, 0xff} : ui::Color{0xed, 0x9b, 0xa3, 0xff});
    }

private:
    ui::Label *m_label;
    bool m_warning;
};

}

FieldError::FieldError() = default;

FieldError::~FieldError()
{
    hide();
}

void FieldError::show(ui::View &field, const std::string &message, bool below, bool warning)
{
    if (message == m_message && &field == m_field && warning == m_warning && (m_popup || m_timer >= 0))
        return;
    hide();
    m_field = &field;
    m_message = message;
    m_below = below;
    m_warning = warning;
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
    if (!window || !m_field->isVisible())
        return;
    const ui::PointF at = m_field->mapToWindow({0, 0});
    ui::PopupPlacement placement;
    // Alineado a la derecha del campo y a kGap de él.
    placement.anchorRect = {at.x, at.y - kGap, m_field->geometry().width, m_field->geometry().height + 2 * kGap};
    placement.anchor = m_below ? ui::PopupAnchor::BottomRight : ui::PopupAnchor::TopRight;
    placement.gravity = m_below ? ui::PopupAnchor::BottomLeft : ui::PopupAnchor::TopLeft;
    placement.flipX = false;
    auto balloon = std::make_unique<Balloon>(m_message, m_warning);
    const ui::SizeF size = balloon->sizeHint();
    m_popup = ui::Window::createPopup(window, placement, false);
    m_popup->setBackgroundColor(ui::Color{0, 0, 0, 0});
    m_popup->setInputTransparent(true);
    m_popup->setContentView(std::move(balloon));
    m_popup->resize(size);
    ui::Path body;
    body.addRoundedRect({0, 0, size.width, size.height}, kRadius, kRadius);
    m_popup->setBodyShape(body);
    m_popup->show();
}
