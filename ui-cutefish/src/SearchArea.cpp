#include "SearchArea.h"

#include "base/i18n.h"
#include "base/event_loop.h"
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
#include <numbers>
#include <utility>

namespace ui = cutefish::ui;
using cutefish::i18n::tr;

namespace {

constexpr double kTextLeft = 30;
// Unos 15 caracteres: con menos sitio para lo escrito, el recuento pasa a su forma corta.
constexpr double kMinTextWidth = 105;
constexpr double kGlyph = 14;

bool clicked(const ui::View &view, const ui::PointerEvent &event)
{
    return view.isEnabled() && event.button == ui::MouseButton::Left && view.localRect().contains(event.position);
}

}

void drawFieldBox(ui::Painter &painter, const ui::RectF &bounds, bool focused, bool invalid, bool enabled,
                  std::optional<ui::Color> fill)
{
    const ui::Theme &theme = ui::Theme::current();
    const ui::Color background = fill ? *fill : theme.text.withAlpha(enabled ? 0.06 : 0.0);
    // En reposo no hay filo; apagado, solo el filo dice dónde está.
    const ui::Color border = invalid ? FieldError::edge(focused)
        : focused                    ? theme.highlight
        : enabled                    ? background
                                     : theme.text.withAlpha(0.12);
    painter.drawRoundedRect(bounds, {theme.mediumRadius, 0, ui::Corners::Circular}, background, 1, border);
}

Spinner::Spinner()
{
    setVisible(false);
}

Spinner::~Spinner()
{
    setActive(false);
}

void Spinner::setActive(bool active)
{
    setVisible(active);
    if (active == isActive())
        return;
    if (!active) {
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_timer, -1));
        return;
    }
    m_timer = cutefish::base::EventLoop::current()->startTimer(std::chrono::milliseconds{80}, true, [this] {
        m_step = (m_step + 1) % 8;
        requestPaint();
    });
}

// Ocho puntos en círculo; el más marcado avanza.
void Spinner::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    for (int i = 0; i < 8; ++i) {
        const double angle = i * std::numbers::pi / 4;
        const double age = ((m_step - i + 8) % 8) / 8.0;
        painter.drawRoundedRect({kSize / 2 + 5.5 * std::cos(angle) - 1.5, kSize / 2 + 5.5 * std::sin(angle) - 1.5, 3, 3},
                                {1.5, 0, ui::Corners::Circular}, theme.text.withAlpha(0.8 - 0.65 * age));
    }
}

void registerEditorGlyphs()
{
    static bool done = false;
    if (std::exchange(done, true))
        return;
    const auto glyph = [](const char *name, const char *body) {
        ui::Icon::registerGlyph(name, std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" )"
            R"(viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round">)")
            + body + "</svg>");
    };
    // Trazo grueso: con el grosor normal el lápiz se ve demasiado fino junto a la lupa.
    glyph("editor-pencil", R"(<path stroke-width="1.7" d="M2.2 13.8l.7-3.3L11.4 2a1.5 1.5 0 0 1 2.1 0l.5.5a1.5 1.5 0 0 1 0 2.1L5.5 13.1zM9.9 3.5l2.6 2.6"/>)");
    glyph("editor-up", R"(<path stroke-width="1.5" d="M8 13.5v-11M3.5 7 8 2.5 12.5 7"/>)");
    glyph("editor-down", R"(<path stroke-width="1.5" d="M8 2.5v11M3.5 9 8 13.5 12.5 9"/>)");
    glyph("editor-more", R"(<path stroke-width="2.6" d="M8 3h.01M8 8h.01M8 13h.01"/>)");
    glyph("editor-folder", R"(<path stroke-width="1.3" d="M1.5 12.5v-9a1 1 0 0 1 1-1h3.3l1.5 2h6.2a1 1 0 0 1 1 1v7a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1z"/>)");
    glyph("editor-chevron", R"(<path stroke-width="2" d="M3.5 6 8 10.5 12.5 6"/>)");
    glyph("editor-close", R"(<path stroke-width="1.5" d="M3.5 3.5l9 9M12.5 3.5l-9 9"/>)");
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
        m_owner.error().restore();
        m_owner.requestPaint();
    }

    void focusOut() override
    {
        ui::TextArea::focusOut();
        m_owner.error().hide();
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

ClearButton::ClearButton(std::function<void()> action)
    : m_action(std::move(action))
{
    registerEditorGlyphs();
    m_icon = addChild<ui::Icon>("editor-close", 10);
}

void ClearButton::layout()
{
    m_icon->setColor(ui::Theme::current().disabledText);
    m_icon->setGeometry({5, 5, 10, 10});
}

void ClearButton::paint(ui::Painter &painter)
{
    if (m_hovered)
        painter.drawRoundedRect(localRect(), {localRect().height / 2, 0, ui::Corners::Circular},
                                ui::Theme::current().text.withAlpha(0.1));
}

void ClearButton::pointerEnter()
{
    m_hovered = true;
    requestPaint();
}

void ClearButton::pointerLeave()
{
    m_hovered = false;
    requestPaint();
}

void ClearButton::pointerRelease(const ui::PointerEvent &event)
{
    if (clicked(*this, event))
        m_action();
}

SearchArea::SearchArea(const std::string &glyph, const std::string &placeholder)
{
    registerEditorGlyphs();
    m_error.focused = [this] { return hasInputFocus(); };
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
    m_briefCount = addChild<ui::Label>("");
    m_briefCount->setFontSize(12);
    m_briefCount->setVisible(false);
    m_clear = addChild<ClearButton>([this] {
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

void SearchArea::setError(const std::string &message)
{
    m_error.show(*this, message);
    requestPaint();
}

void SearchArea::restoreFocus()
{
    m_editor->setFocus();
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

void SearchArea::setCount(const std::string &count, const std::string &brief)
{
    if (count == m_count->text() && brief == m_briefCount->text())
        return;
    m_count->setText(count);
    m_briefCount->setText(brief);
    // Cuál de las dos se ve lo decide «layout», según el ancho.
    m_count->setVisible(!count.empty());
    m_briefCount->setVisible(false);
    requestLayout();
}

void SearchArea::setNoMatches(bool none)
{
    const ui::Theme &theme = ui::Theme::current();
    const ui::Color red{0xd7, 0x2b, 0x2b, 0xff};
    m_editor->setTextColor(none ? std::optional(red) : std::nullopt);
    m_count->setColor(none ? red : theme.disabledText);
    m_briefCount->setColor(none ? red : theme.disabledText);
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
    if (!m_count->text().empty()) {
        const bool brief = !m_briefCount->text().empty()
            && right - m_count->sizeHint().width - 4 - kTextLeft < kMinTextWidth;
        m_count->setVisible(!brief);
        m_briefCount->setVisible(brief);
        ui::Label *shown = brief ? m_briefCount : m_count;
        place(shown, shown->sizeHint(), 4);
    }
    m_icon->setGeometry({9, std::round((kHeight - kGlyph) / 2), kGlyph, kGlyph});
    const double line = m_editor->sizeHint().height / lines();
    const double inset = std::floor((kHeight - line) / 2);
    m_scroll->setGeometry({kTextLeft, inset, std::max(0.0, right - kTextLeft), std::max(0.0, bounds.height - 2 * inset)});
}

void SearchArea::paint(ui::Painter &painter)
{
    drawFieldBox(painter, localRect(), hasInputFocus(), !m_error.message().empty());
}

void SearchArea::pointerPress(const ui::PointerEvent &)
{
    m_editor->setFocus();
}
