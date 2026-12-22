#include "SurroundField.h"

#include "base/i18n.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/text_field.h"
#include "ui/theme.h"

#include <algorithm>

namespace ui = cutefish::ui;
namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {
constexpr double kPadding = 8;
constexpr double kWidth = 276;
constexpr double kChoiceWidth = 200;
constexpr double kRow = 30;
}

class SurroundField::Field final : public ui::TextField {
public:
    explicit Field(SurroundField &owner) : m_owner(owner)
    {
        setPlaceholder(tr("Abbreviation"));
        setFrameVisible(false);
        setTextMargins(10, 10);
        onTextEdited = [this] {
            m_invalid = m_owner.onCheck && m_owner.onCheck(text()) != editor::WrapStatus::Ok;
            requestPaint();
        };
    }

    void reset(const std::string &initial)
    {
        setText(initial);
        selectAll();
        m_invalid = false;
        requestPaint();
    }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::Color fill = m_invalid ? ui::Color::rgb(0xFF5C6D).withAlpha(0.3)
                                         : ui::Theme::current().text.withAlpha(0.06);
        painter.drawRoundedRect(localRect(), {localRect().height / 2, 0, ui::Corners::Circular}, fill);
        ui::TextField::paint(painter);
    }

    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty()) {
            if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter) {
                if (m_owner.onCheck && m_owner.onCheck(text()) == editor::WrapStatus::Ok && m_owner.onAccept)
                    m_owner.onAccept(text());
                return true;
            }
            if (event.key == ui::key::Escape) {
                if (m_owner.onCancel)
                    m_owner.onCancel();
                return true;
            }
        }
        return ui::TextField::keyPress(event);
    }

    void focusOut() override
    {
        ui::TextField::focusOut();
        if (m_owner.isVisible() && m_owner.onCancel)
            m_owner.onCancel();
    }

private:
    SurroundField &m_owner;
    bool m_invalid = false;
};

class SurroundField::Panel final : public ui::View {
public:
    bool acceptsPointer() const override { return true; }

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::Theme &theme = ui::Theme::current();
        painter.drawRoundedRect(localRect(), {theme.mediumRadius * 1.5, 0, ui::Corners::Circular},
                                theme.background, 1, ui::color(ui::ColorId::HeaderSeparator));
    }
};

class SurroundField::Choice final : public ui::View {
public:
    explicit Choice(SurroundField &owner) : m_owner(owner)
    {
        const std::string titles[] = {tr("Tag"), tr("Emmet")};
        const char *keys[] = {"T", "E"};
        for (int i = 0; i < 2; ++i) {
            m_titles[i] = addChild<ui::Label>(titles[i]);
            m_keys[i] = addChild<ui::Label>(keys[i]);
        }
    }

    bool acceptsPointer() const override { return true; }
    bool acceptsFocus() const override { return true; }

    void reset()
    {
        m_row = 0;
        requestPaint();
    }

    bool keyPress(const ui::KeyEvent &event) override
    {
        if (event.key == ui::key::letter('t')) {
            choose(0);
        } else if (event.key == ui::key::letter('e')) {
            choose(1);
        } else if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter) {
            choose(m_row);
        } else if (event.key == ui::key::Up || event.key == ui::key::Down) {
            m_row = 1 - m_row;
            requestPaint();
        } else if (event.key == ui::key::Escape && m_owner.onCancel) {
            m_owner.onCancel();
        }
        return true;
    }

protected:
    void layout() override
    {
        for (int i = 0; i < 2; ++i) {
            const double height = m_titles[i]->sizeHint().height;
            const double y = kPadding + i * kRow + (kRow - height) / 2;
            const double keyWidth = m_keys[i]->sizeHint().width;
            m_titles[i]->setGeometry({kPadding + 10, y, kChoiceWidth - 2 * kPadding - 40, height});
            m_keys[i]->setGeometry({kChoiceWidth - kPadding - 10 - keyWidth, y, keyWidth, height});
        }
    }

    void paint(ui::Painter &painter) override
    {
        const ui::Theme &theme = ui::Theme::current();
        painter.drawRoundedRect(localRect(), {theme.mediumRadius * 1.5, 0, ui::Corners::Circular},
                                theme.background, 1, ui::color(ui::ColorId::HeaderSeparator));
        painter.drawRoundedRect({kPadding, kPadding + m_row * kRow, kChoiceWidth - 2 * kPadding, kRow},
                                {theme.mediumRadius, 0, ui::Corners::Circular}, theme.text.withAlpha(0.08));
    }

    void pointerPress(const ui::PointerEvent &event) override
    {
        choose(event.position.y < kPadding + kRow ? 0 : 1);
    }

    void focusOut() override
    {
        if (m_owner.isVisible() && isVisible() && m_owner.onCancel)
            m_owner.onCancel();
    }

private:
    void choose(int row)
    {
        const auto &action = row == 0 ? m_owner.onTag : m_owner.onEmmet;
        if (action)
            action();
    }

    SurroundField &m_owner;
    ui::Label *m_titles[2] = {};
    ui::Label *m_keys[2] = {};
    int m_row = 0;
};

SurroundField::SurroundField()
{
    m_panel = addChild<Panel>();
    m_field = m_panel->addChild<Field>(*this);
    m_choice = addChild<Choice>(*this);
    setVisible(false);
}

void SurroundField::open(ui::RectF anchor, const std::string &initial)
{
    m_anchor = anchor;
    m_field->reset(initial);
    m_choice->setVisible(false);
    m_panel->setVisible(true);
    setVisible(true);
    place();
    m_field->setFocus();
}

void SurroundField::openChoice(ui::RectF anchor)
{
    m_anchor = anchor;
    m_choice->reset();
    m_panel->setVisible(false);
    m_choice->setVisible(true);
    setVisible(true);
    place();
    m_choice->setFocus();
}

void SurroundField::close()
{
    setVisible(false);
}

void SurroundField::layout()
{
    place();
}

void SurroundField::place()
{
    const ui::RectF bounds = localRect();
    const auto at = [&](double width, double height) {
        const double x = std::clamp(m_anchor.x - kPadding, kPadding,
                                    std::max(kPadding, bounds.width - width - kPadding));
        double y = m_anchor.y + m_anchor.height + 4;
        if (y + height > bounds.height - kPadding)
            y = m_anchor.y - height - 4;
        return ui::RectF{x, y, width, height};
    };
    const double fieldHeight = m_field->sizeHint().height;
    m_panel->setGeometry(at(kWidth, fieldHeight + 2 * kPadding));
    m_field->setGeometry({kPadding, kPadding, kWidth - 2 * kPadding, fieldHeight});
    m_choice->setGeometry(at(kChoiceWidth, 2 * kRow + 2 * kPadding));
}
