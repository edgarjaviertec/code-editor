#include "ContentFilters.h"

#include "base/i18n.h"
#include "ui/check_box.h"
#include "ui/event.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/text_field.h"
#include "ui/theme.h"

namespace ui = cutefish::ui;
using cutefish::i18n::tr;

Pill::Pill(const std::string &text)
{
    m_label = addChild<ui::Label>(text);
}

void Pill::setChecked(bool checked)
{
    m_checked = checked;
    requestPaint();
}

ui::SizeF Pill::sizeHint() const
{
    const ui::SizeF text = m_label->sizeHint();
    return {text.width + 16, 22};
}

void Pill::layout()
{
    const ui::SizeF text = m_label->sizeHint();
    m_label->setGeometry({(geometry().width - text.width) / 2, (geometry().height - text.height) / 2,
                          text.width, text.height});
}

void Pill::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    m_label->setColor(m_checked ? theme.text : theme.disabledText);
    if (m_checked || m_hovered)
        painter.drawRoundedRect(localRect(), {6, 0, ui::Corners::Circular},
                                theme.text.withAlpha(m_checked ? 0.14 : 0.07));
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
    const bool inside = event.position.x >= 0 && event.position.y >= 0
        && event.position.x < geometry().width && event.position.y < geometry().height;
    if (event.button == ui::MouseButton::Left && inside && onClicked)
        onClicked();
}

/// Campo de filtro, con la forma del campo de búsqueda. Las flechas, Enter y Escape siguen siendo de la lista.
class ContentControls::Field final : public ui::TextField {
public:
    explicit Field(ContentControls &controls) : m_controls(controls) {}

protected:
    void paint(ui::Painter &painter) override
    {
        const ui::RectF bounds = localRect();
        painter.drawRoundedRect(bounds, {bounds.height / 2, 0, ui::Corners::Circular},
                                ui::Theme::current().text.withAlpha(0.06));
        ui::TextField::paint(painter);
    }

    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty() && m_controls.onKey && m_controls.onKey(event))
            return true;
        return TextField::keyPress(event);
    }

private:
    ContentControls &m_controls;
};

ContentControls::ContentControls(ui::View &palette)
{
    const auto pill = [&palette](const std::string &text, const char *name) {
        Pill *created = palette.addChild<Pill>(text);
        created->setName(name);
        return created;
    };
    caseButton = pill("Cc", "editor:findCase");
    caseButton->setToolTip(tr("Match Case"));
    wordsButton = pill("W", "editor:findWords");
    wordsButton->setToolTip(tr("Whole Words"));
    regexButton = pill(".*", "editor:findRegex");
    regexButton->setToolTip(tr("Regular Expression"));
    scopeLabel = palette.addChild<ui::Label>(tr("Search in:"));
    projectButton = pill(tr("Open Folders"), "editor:findProject");
    directoryButton = pill(tr("Folder"), "editor:findDirectory");
    chooseButton = pill("…", "editor:findChoose");
    chooseButton->setToolTip(tr("Choose Folder"));
    clearButton = pill(tr("Clear Filters"), "editor:findClear");
    maskCheck = palette.addChild<ui::CheckBox>(tr("Mask"));
    maskField = palette.addChild<Field>(*this);
    maskField->setName("editor:findMask");
    maskField->setPlaceholder("*.php,!*.min.js");
    directoryField = palette.addChild<Field>(*this);
    directoryField->setName("editor:findFolder");

    const auto toggle = [this](bool ContentOptions::*option) {
        return [this, option] {
            ContentOptions next = m_options;
            next.*option = !(next.*option);
            apply(next);
        };
    };
    caseButton->onClicked = toggle(&ContentOptions::caseSensitive);
    wordsButton->onClicked = toggle(&ContentOptions::wholeWords);
    regexButton->onClicked = toggle(&ContentOptions::regex);
    projectButton->onClicked = [this] {
        ContentOptions next = m_options;
        next.inDirectory = false;
        apply(next);
    };
    directoryButton->onClicked = [this] {
        ContentOptions next = m_options;
        next.inDirectory = true;
        if (next.directory.empty() && onDefaultDirectory)
            next.directory = onDefaultDirectory();
        apply(next);
    };
    chooseButton->onClicked = [this] {
        if (onChooseDirectory)
            onChooseDirectory();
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
        ContentOptions next = m_options;
        next.directory = directoryField->text();
        apply(next);
    };
    setVisible(false);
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

void ContentControls::setVisible(bool visible)
{
    for (ui::View *view : std::initializer_list<ui::View *>{scopeLabel, caseButton, wordsButton, regexButton, projectButton,
             directoryButton, chooseButton, clearButton, maskCheck, maskField, directoryField})
        view->setVisible(visible);
}
