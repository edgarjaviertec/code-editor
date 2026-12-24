#include "SearchArea.h"

#include "base/i18n.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/scroll_view.h"
#include "ui/text_area.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace ui = cutefish::ui;
using cutefish::i18n::tr;

namespace {

constexpr double kTextLeft = 30;
constexpr double kGlyph = 14;

bool clicked(const ui::View &view, const ui::PointerEvent &event)
{
    return view.isEnabled() && event.button == ui::MouseButton::Left && view.localRect().contains(event.position);
}

}

GlyphButton::GlyphButton(const std::string &glyph, double glyphSize, const std::string &tip)
    : m_size(glyphSize)
{
    m_icon = addChild<ui::Icon>(glyph, glyphSize);
    setToolTip(tip);
}

void GlyphButton::layout()
{
    const ui::Theme &theme = ui::Theme::current();
    m_icon->setColor(isEnabled() ? theme.text : theme.disabledText);
    m_icon->setGeometry({std::round((geometry().width - m_size) / 2), std::round((geometry().height - m_size) / 2),
                         m_size, m_size});
}

void GlyphButton::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    if (m_hovered && isEnabled())
        painter.drawRoundedRect(localRect(), {theme.mediumRadius, 0, ui::Corners::Circular},
                                theme.text.withAlpha(0.08));
}

void GlyphButton::enabledChanged()
{
    layout();
    requestPaint();
}

void GlyphButton::pointerEnter()
{
    m_hovered = true;
    requestPaint();
}

void GlyphButton::pointerLeave()
{
    m_hovered = false;
    requestPaint();
}

void GlyphButton::pointerRelease(const ui::PointerEvent &event)
{
    if (clicked(*this, event) && onClicked)
        onClicked();
}

OptionToggle::OptionToggle(const std::string &text, const std::string &tip)
{
    m_label = addChild<ui::Label>(text);
    m_label->setFontSize(12);
    setToolTip(tip);
}

void OptionToggle::setChecked(bool checked)
{
    m_checked = checked;
    layout();
    requestPaint();
}

void OptionToggle::layout()
{
    const ui::Theme &theme = ui::Theme::current();
    m_label->setColor(m_checked ? theme.text : theme.disabledText);
    const ui::SizeF size = m_label->sizeHint();
    m_label->setGeometry({std::round((geometry().width - size.width) / 2),
                          std::round((geometry().height - size.height) / 2), size.width, size.height});
}

void OptionToggle::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    if (m_checked || m_hovered)
        painter.drawRoundedRect(localRect(), {theme.mediumRadius, 0, ui::Corners::Circular},
                                m_checked ? theme.highlight.withAlpha(0.2) : theme.text.withAlpha(0.08));
}

void OptionToggle::pointerEnter()
{
    m_hovered = true;
    requestPaint();
}

void OptionToggle::pointerLeave()
{
    m_hovered = false;
    requestPaint();
}

void OptionToggle::pointerRelease(const ui::PointerEvent &event)
{
    if (!clicked(*this, event))
        return;
    setChecked(!m_checked);
    if (onToggled)
        onToggled();
}

/// El área del toolkit no sigue al cursor cuando quien se desplaza es la vista que la contiene: se hace aquí.
class SearchArea::Editor final : public ui::TextArea {
public:
    Editor(SearchArea &owner, ui::ScrollView &scroll)
        : m_owner(owner), m_scroll(scroll)
    {
    }

protected:
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty() && m_owner.onKey && m_owner.onKey(event))
            return true;
        const bool used = ui::TextArea::keyPress(event);
        if (used)
            reveal();
        return used;
    }

    void textInput(const ui::TextInputEvent &event) override
    {
        ui::TextArea::textInput(event);
        reveal();
    }

    // Tras escribir, el contenido ya mide lo nuevo.
    void layout() override
    {
        ui::TextArea::layout();
        if (hasFocus())
            reveal();
    }

    void focusIn(ui::FocusReason reason) override
    {
        ui::TextArea::focusIn(reason);
        m_owner.requestPaint();
    }

    void focusOut() override
    {
        ui::TextArea::focusOut();
        m_owner.requestPaint();
    }

private:
    void reveal()
    {
        const auto cursor = textInputState().cursorRectangle;
        const ui::PointF at = mapFromWindow({cursor.x, cursor.y});
        m_scroll.ensureVisible({at.x, at.y, cursor.width + 2, cursor.height});
    }

    SearchArea &m_owner;
    ui::ScrollView &m_scroll;
};

class SearchArea::Clear final : public ui::View {
public:
    explicit Clear(std::function<void()> action)
        : m_action(std::move(action))
    {
        m_icon = addChild<ui::Icon>("clear", kGlyph);
        setToolTip(tr("Clear"));
    }
    bool acceptsPointer() const override { return true; }
    ui::SizeF sizeHint() const override { return {20, 20}; }

protected:
    void layout() override { m_icon->setGeometry({3, 3, kGlyph, kGlyph}); }
    void pointerPress(const ui::PointerEvent &) override {}
    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (clicked(*this, event))
            m_action();
    }

private:
    ui::Icon *m_icon;
    std::function<void()> m_action;
};

SearchArea::SearchArea(const std::string &glyph, const std::string &placeholder)
{
    m_icon = addChild<ui::Icon>(glyph, kGlyph);
    m_scroll = addChild<ui::ScrollView>();
    m_scroll->setScrollDirections(true, true);
    m_scroll->setElastic(false);
    m_editor = m_scroll->setContent<Editor>(*this, *m_scroll);
    m_editor->setLayoutHints({.fillWidth = true, .fillHeight = true});
    // Sin ajuste: cada línea de lo que se busca ocupa un renglón.
    m_editor->setWrapMode(ui::TextArea::WrapMode::NoWrap);
    m_editor->setFrameVisible(false);
    m_editor->setPadding({0, 0, 2, 0});
    m_editor->setPlaceholder(placeholder);
    m_editor->onTextChanged = [this] { textChanged(); };
    m_count = addChild<ui::Label>("");
    m_count->setFontSize(12);
    m_count->setVisible(false);
    m_clear = addChild<Clear>([this] {
        m_editor->setText("");
        m_editor->setFocus();
    });
    m_clear->setVisible(false);
    setNoMatches(false);
}

void SearchArea::setEditorName(const std::string &name)
{
    m_editor->setName(name);
}

const std::string &SearchArea::text() const
{
    return m_editor->text();
}

void SearchArea::setText(const std::string &text)
{
    m_editor->setText(text);
}

void SearchArea::focus()
{
    m_editor->setFocus();
    m_editor->selectAll();
}

bool SearchArea::hasInputFocus() const
{
    return m_editor->hasFocus();
}

void SearchArea::setCount(const std::string &count)
{
    if (count == m_count->text())
        return;
    m_count->setText(count);
    m_count->setVisible(!count.empty());
    requestLayout();
}

void SearchArea::setNoMatches(bool none)
{
    const ui::Theme &theme = ui::Theme::current();
    const ui::Color red{0xd7, 0x2b, 0x2b, 0xff};
    m_editor->setTextColor(none ? std::optional(red) : std::nullopt);
    m_count->setColor(none ? red : theme.disabledText);
}

OptionToggle *SearchArea::addToggle(const std::string &text, const std::string &tip)
{
    auto *toggle = addChild<OptionToggle>(text, tip);
    m_toggles.push_back(toggle);
    return toggle;
}

int SearchArea::lines() const
{
    const std::string &value = m_editor->text();
    return 1 + static_cast<int>(std::count(value.begin(), value.end(), '\n'));
}

double SearchArea::preferredHeight() const
{
    // El alto de una línea, del propio texto: depende de la letra del sistema.
    const double line = m_editor->sizeHint().height / lines();
    return std::round(kHeight + (std::min(lines(), 3) - 1) * line);
}

void SearchArea::textChanged()
{
    m_clear->setVisible(!text().empty());
    m_scroll->setVerticalBarPolicy(lines() > 3 ? ui::ScrollView::BarPolicy::AlwaysOn
                                               : ui::ScrollView::BarPolicy::AsNeeded);
    const double height = preferredHeight();
    requestLayout();
    if (height != m_height) {
        m_height = height;
        if (onHeightChange)
            onHeightChange();
    }
    if (onTextChanged)
        onTextChanged();
}

void SearchArea::layout()
{
    const ui::RectF bounds = localRect();
    double right = bounds.width - 4;
    const auto place = [&right](ui::View *view, const ui::SizeF &size, double gap) {
        right -= size.width;
        view->setGeometry({right, std::round((kHeight - size.height) / 2), size.width, size.height});
        right -= gap;
    };
    for (auto it = m_toggles.rbegin(); it != m_toggles.rend(); ++it)
        place(*it, (*it)->sizeHint(), 2);
    if (m_clear->isVisible())
        place(m_clear, m_clear->sizeHint(), 4);
    if (m_count->isVisible())
        place(m_count, m_count->sizeHint(), 4);
    m_icon->setGeometry({9, std::round((kHeight - kGlyph) / 2), kGlyph, kGlyph});
    const double line = m_editor->sizeHint().height / lines();
    const double inset = std::floor((kHeight - line) / 2);
    m_scroll->setGeometry({kTextLeft, inset, std::max(0.0, right - kTextLeft), std::max(0.0, bounds.height - 2 * inset)});
}

void SearchArea::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    const ui::Color fill = theme.text.withAlpha(0.06);
    painter.drawRoundedRect(localRect(), {theme.mediumRadius, 0, ui::Corners::Circular}, fill, 1,
                            m_focusBorder && hasInputFocus() ? theme.highlight : fill);
}

void SearchArea::pointerPress(const ui::PointerEvent &)
{
    m_editor->setFocus();
}
