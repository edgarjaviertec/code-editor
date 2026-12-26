#include "ContentFilters.h"

#include "SearchArea.h"
#include "base/i18n.h"
#include "ui/check_box.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/label.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/text_field.h"
#include "ui/theme.h"

#include <cmath>

namespace ui = cutefish::ui;
using cutefish::i18n::tr;

namespace {

bool clicked(const ui::View &view, const ui::PointerEvent &event)
{
    return view.isEnabled() && event.button == ui::MouseButton::Left && view.localRect().contains(event.position);
}

}

Pill::Pill(const std::string &text)
{
    m_label = addChild<ui::Label>(text);
}

void Pill::setText(const std::string &text)
{
    m_label->setText(text);
    requestLayout();
}

void Pill::setChecked(bool checked)
{
    m_checked = checked;
    requestPaint();
}

ui::SizeF Pill::sizeHint() const
{
    const ui::SizeF text = m_label->sizeHint();
    return {text.width + 20, kHeight};
}

void Pill::layout()
{
    const ui::SizeF text = m_label->sizeHint();
    m_label->setGeometry({std::round((geometry().width - text.width) / 2),
                          std::round((geometry().height - text.height) / 2), text.width, text.height});
}

void Pill::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    m_label->setColor(m_link ? theme.highlight : m_checked ? theme.text : theme.disabledText);
    if (!m_link && (m_checked || m_hovered))
        painter.drawRoundedRect(localRect(), {theme.mediumRadius, 0, ui::Corners::Circular},
                                theme.text.withAlpha(m_checked ? 0.13 : 0.06));
}

void Pill::pointerEnter()
{
    m_hovered = true;
    requestPaint();
}

void Pill::pointerLeave()
{
    m_hovered = false;
    requestPaint();
}

void Pill::pointerRelease(const ui::PointerEvent &event)
{
    if (clicked(*this, event) && onClicked)
        onClicked();
}

/// Las flechas, Enter y Escape siguen siendo de la lista.
class FilterField::Input final : public ui::TextField {
public:
    explicit Input(FilterField &owner) : m_owner(owner) { setFrameVisible(false); }

protected:
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty() && m_owner.onKey && m_owner.onKey(event))
            return true;
        return TextField::keyPress(event);
    }

    // El borde de foco lo pinta el campo, que es quien tiene el marco.
    void focusIn(ui::FocusReason reason) override
    {
        TextField::focusIn(reason);
        m_owner.error().restore();
        m_owner.requestPaint();
    }
    void focusOut() override
    {
        TextField::focusOut();
        m_owner.error().hide();
        m_owner.requestPaint();
    }

private:
    FilterField &m_owner;
};

FilterField::FilterField(const std::string &placeholder)
{
    m_input = addChild<Input>(*this);
    m_error.focused = [this] { return m_input->hasFocus(); };
    m_input->setPlaceholder(placeholder);
    m_input->setTextMargins(10, 4);
    m_input->onTextChanged = [this] {
        if (m_clear)
            m_clear->setVisible(!m_input->text().empty());
        requestLayout();
        if (onTextChanged)
            onTextChanged();
    };
}

void FilterField::setEditorName(const std::string &name)
{
    m_input->setName(name);
}

const std::string &FilterField::text() const
{
    return m_input->text();
}

void FilterField::setText(const std::string &text)
{
    m_input->setText(text);
}

void FilterField::focus()
{
    m_input->setFocus();
    m_input->selectAll();
}

void FilterField::select(std::size_t anchor, std::size_t cursor)
{
    m_input->select(anchor, cursor);
}

void FilterField::setError(const std::string &message)
{
    m_error.show(*this, message);
    requestPaint();
}

void FilterField::setPassword()
{
    m_input->setEchoMode(ui::TextField::EchoMode::Password);
}

void FilterField::addClear()
{
    m_clear = addChild<GlyphButton>("editor-close", 10.0, "");
    m_clear->setVisible(false);
    m_clear->onClicked = [this] {
        m_input->setText("");
        m_input->setFocus();
    };
}

void FilterField::setAccessory(std::unique_ptr<ui::View> view)
{
    m_accessory = view.get();
    addChild(std::move(view));
}

void FilterField::layout()
{
    const ui::RectF bounds = localRect();
    double right = bounds.width - 4;
    const auto place = [&](ui::View *view) {
        const ui::SizeF size = view->sizeHint();
        const double height = std::min(size.height, bounds.height - 6);
        const double width = std::min(size.width, height);
        right -= width;
        view->setGeometry({right, std::round((bounds.height - height) / 2), width, height});
        right -= 2;
    };
    if (m_accessory)
        place(m_accessory);
    if (m_clear && m_clear->isVisible())
        place(m_clear);
    m_input->setGeometry({0, 0, std::max(0.0, right), bounds.height});
}

void FilterField::paint(ui::Painter &painter)
{
    drawFieldBox(painter, localRect(), m_input->hasFocus(), !m_error.message().empty(), isEnabled());
}

void FilterField::enabledChanged()
{
    requestPaint();
}

/// La flecha de la máscara: un galón plano separado del texto por una línea.
class ContentControls::DropButton final : public ui::View {
public:
    DropButton() { m_icon = addChild<ui::Icon>("editor-chevron", 12); }

    std::function<void()> onClicked;
    bool acceptsPointer() const override { return true; }
    ui::SizeF sizeHint() const override { return {22, 22}; }

protected:
    void layout() override
    {
        const ui::Theme &theme = ui::Theme::current();
        m_icon->setColor(isEnabled() ? theme.disabledText : theme.text.withAlpha(0.25));
        m_icon->setGeometry({std::round((geometry().width - 12) / 2) + 1, std::round((geometry().height - 12) / 2),
                             12, 12});
    }
    void paint(ui::Painter &painter) override
    {
        painter.fillRect({0, 0, 1, geometry().height}, ui::Theme::current().text.withAlpha(0.16));
    }
    void enabledChanged() override
    {
        layout();
        requestPaint();
    }
    void pointerPress(const ui::PointerEvent &) override {}
    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (clicked(*this, event) && onClicked)
            onClicked();
    }

private:
    ui::Icon *m_icon;
};

std::optional<bool> &ContentControls::chosenInDirectory()
{
    static std::optional<bool> chosen;
    return chosen;
}

ContentControls::ContentControls(ui::View &palette, SearchArea &query)
{
    registerEditorGlyphs();
    const auto toggle = [this, &query](const char *text, const std::string &tip, const char *name,
                                       bool ContentOptions::*option) {
        OptionToggle *created = query.addToggle(text, tip);
        created->setName(name);
        created->onToggled = [this, option] {
            ContentOptions next = m_options;
            next.*option = !(next.*option);
            apply(next);
        };
        return created;
    };
    caseButton = toggle("Cc", tr("Match Case"), "editor:findCase", &ContentOptions::caseSensitive);
    wordsButton = toggle("W", tr("Whole Words"), "editor:findWords", &ContentOptions::wholeWords);
    regexButton = toggle(".*", tr("Regular Expression"), "editor:findRegex", &ContentOptions::regex);

    const auto pill = [&palette](const std::string &text, const char *name) {
        Pill *created = palette.addChild<Pill>(text);
        created->setName(name);
        return created;
    };
    projectButton = pill(tr("All Folders"), "editor:findProject");
    directoryButton = pill(tr("One Folder"), "editor:findDirectory");
    maskCheck = palette.addChild<ui::CheckBox>(tr("Mask"));
    maskCheck->setName("editor:findMaskCheck");

    maskField = palette.addChild<FilterField>("*.php,!*.min.js");
    maskField->setEditorName("editor:findMask");
    maskField->addClear();
    auto arrow = std::make_unique<DropButton>();
    arrow->setName("editor:findMaskList");
    arrow->setToolTip(tr("Choose Mask"));
    arrow->onClicked = [this] { showMasks(); };
    maskField->setAccessory(std::move(arrow));

    directoryField = palette.addChild<FilterField>();
    directoryField->setEditorName("editor:findFolder");
    auto choose = std::make_unique<GlyphButton>("editor-folder", 14.0, tr("Choose Folder"));
    choose->setName("editor:findChoose");
    choose->onClicked = [this] {
        if (onChooseDirectory)
            onChooseDirectory();
    };
    directoryField->setAccessory(std::move(choose));

    clearButton = pill(tr("Clear all options"), "editor:findClear");
    clearButton->setLink();

    for (FilterField *field : {maskField, directoryField})
        field->onKey = [this](const ui::KeyEvent &event) { return onKey && onKey(event); };
    projectButton->onClicked = [this] {
        chosenInDirectory() = false;
        ContentOptions next = m_options;
        next.inDirectory = false;
        apply(next);
    };
    directoryButton->onClicked = [this] {
        chosenInDirectory() = true;
        ContentOptions next = m_options;
        next.inDirectory = true;
        if (next.directory.empty() && onDefaultDirectory)
            next.directory = onDefaultDirectory();
        apply(next);
    };
    clearButton->onClicked = [this] {
        ContentOptions next = m_options;
        next.caseSensitive = next.wholeWords = next.regex = next.maskEnabled = false;
        apply(next);
    };
    maskCheck->onToggled = [this](bool checked) {
        ContentOptions next = m_options;
        next.maskEnabled = checked;
        apply(next);
        if (checked)
            maskField->focus();
    };
    maskField->onTextChanged = [this] {
        if (maskField->text() == m_options.mask)
            return;
        ContentOptions next = m_options;
        next.mask = maskField->text();
        // Escribir una máscara es querer usarla.
        next.maskEnabled = true;
        apply(next);
    };
    directoryField->onTextChanged = [this] {
        if (directoryField->text() == m_options.directory)
            return;
        ContentOptions next = m_options;
        next.directory = directoryField->text();
        apply(next);
    };
    setVisible(false);
}

ContentControls::~ContentControls() = default;

void ContentControls::showMasks()
{
    m_menu = std::make_unique<ui::Menu>();
    m_menu->setDropDown(true);
    m_menu->setMinimumWidth(maskField->geometry().width);
    if (maskItems.empty())
        m_menu->setItemEnabled(m_menu->addItem(tr("No extensions"), [] {}), false);
    for (const std::string &mask : maskItems)
        // Elegir una máscara de la lista es querer usarla.
        m_menu->addItem(mask, [this, mask] {
            ContentOptions next = m_options;
            next.mask = mask;
            next.maskEnabled = true;
            apply(next);
        });
    m_menu->popup(maskField->window(), maskField->mapToWindow({0, maskField->geometry().height + 4}));
}

void ContentControls::show(const ContentOptions &options)
{
    m_options = options;
    caseButton->setChecked(options.caseSensitive);
    wordsButton->setChecked(options.wholeWords);
    regexButton->setChecked(options.regex);
    projectButton->setChecked(!options.inDirectory);
    directoryButton->setChecked(options.inDirectory);
    if (maskCheck->isChecked() != options.maskEnabled)
        maskCheck->setChecked(options.maskEnabled);
    maskField->setEnabled(options.maskEnabled);
    if (maskField->text() != options.mask)
        maskField->setText(options.mask);
    if (directoryField->text() != options.directory)
        directoryField->setText(options.directory);
}

void ContentControls::apply(const ContentOptions &options)
{
    const bool changed = !(options == m_options);
    show(options);
    if (changed && onChange)
        onChange();
}

// «Cc», «W» y «.*» van con su campo.
void ContentControls::setVisible(bool visible)
{
    for (ui::View *view : std::initializer_list<ui::View *>{projectButton, directoryButton, maskCheck, maskField,
             directoryField})
        view->setVisible(visible);
    // El enlace solo lo muestra la búsqueda sin resultados, que es quien lo coloca.
    clearButton->setVisible(false);
}
