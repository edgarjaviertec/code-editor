#include "FindBar.h"

#include "CodeCanvas.h"
#include "editor/Document.hpp"
#include "editor/Searcher.hpp"
#include "ui/button.h"
#include "ui/check_box.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/text_field.h"

#include <functional>
#include <utility>

namespace {

class FindField final : public ui::TextField {
public:
    std::function<void(bool)> navigate;

protected:
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty() && (event.key == ui::key::Return || event.key == ui::key::KeypadEnter)) {
            navigate(event.modifiers & ui::ShiftModifier);
            return true;
        }
        return TextField::keyPress(event);
    }
};

}

FindBar::FindBar(editor::EditorEngine &engine, CodeCanvas &canvas)
    : m_engine(engine), m_canvas(canvas)
{
    setName("editor:find");
    setLayoutHints({.fillWidth = true});
    setMargins({10, 6, 10, 6});
    setSpacing(4);

    auto *commands = addChild<ui::Row>();
    commands->setLayoutHints({.fillWidth = true});
    commands->setSpacing(4);
    auto *field = commands->addChild<FindField>();
    field->setName("editor:findQuery");
    field->setPlaceholder("Buscar en el documento");
    field->setLayoutHints({.fillWidth = true});
    field->navigate = [this](bool backwards) { run(backwards, false); };
    m_query = field;

    const auto addButton = [commands](const char *text, const char *name, const char *tooltip,
                                      std::function<void()> action) {
        auto *button = commands->addChild<ui::Button>(text);
        button->setName(name);
        button->setToolTip(tooltip);
        button->onClicked = std::move(action);
    };
    addButton("↑", "editor:findPrevious", "Coincidencia anterior", [this] { run(true, false); });
    addButton("↓", "editor:findNext", "Coincidencia siguiente", [this] { run(false, false); });
    addButton("Todas", "editor:findAll", "Seleccionar todas las coincidencias", [this] { findAll(); });
    addButton("×", "editor:findClose", "Cerrar búsqueda", [this] { close(); });

    auto *options = addChild<ui::Row>();
    options->setSpacing(8);
    m_matchCase = options->addChild<ui::CheckBox>("Mayúsc.");
    m_matchCase->setToolTip("Distinguir mayúsculas y minúsculas");
    m_wholeWords = options->addChild<ui::CheckBox>("Palabra");
    m_wholeWords->setToolTip("Buscar palabras completas");
    m_regex = options->addChild<ui::CheckBox>("Regex");
    m_regex->setName("editor:findRegex");
    m_inSelection = options->addChild<ui::CheckBox>("Selección");
    m_inSelection->setName("editor:findInSelection");
    m_inSelection->setToolTip("Buscar solo en la selección inicial");
    m_status = addChild<ui::Label>("");
    m_status->setName("editor:findStatus");
    m_status->setLayoutHints({.fillWidth = true});
    m_status->setElide(ui::Label::Elide::Right);
    m_query->onTextChanged = [this] { m_status->setText(""); };
    setVisible(false);
}

void FindBar::setDocument(editor::DocumentId document)
{
    if (document != m_document) {
        m_document = document;
        if (isVisible())
            close();
    }
}

void FindBar::open()
{
    const auto *document = m_engine.document(m_document);
    if (!document)
        return;
    if (!isVisible()) {
        const auto selection = document->primaryRange();
        m_scope = selection.start == selection.end ? std::nullopt : std::optional(selection);
        m_scopeRevision = document->revision();
        m_inSelection->setChecked(false);
        m_inSelection->setEnabled(m_scope.has_value());
        m_status->setText("");
        setVisible(true);
    }
    m_query->setFocus();
    m_query->selectAll();
}

void FindBar::findAll()
{
    run(false, true);
}

void FindBar::close()
{
    setVisible(false);
    m_scope.reset();
    m_canvas.setFocus();
}

bool FindBar::keyPress(const ui::KeyEvent &event)
{
    if (event.key != ui::key::Escape)
        return false;
    close();
    return true;
}

void FindBar::run(bool backwards, bool all)
{
    auto *document = m_engine.document(m_document);
    if (!document)
        return;
    if (m_query->text().empty()) {
        m_status->setText("Escribe qué quieres buscar");
        return;
    }
    const auto scope = m_inSelection->isChecked() ? m_scope : std::nullopt;
    if (scope && document->revision() != m_scopeRevision) {
        m_status->setText("El documento cambió. Vuelve a abrir la búsqueda.");
        return;
    }
    try {
        const editor::Searcher query(m_query->text(), {
            .caseSensitive = m_matchCase->isChecked(),
            .wholeWords = m_wholeWords->isChecked(),
            .regularExpression = m_regex->isChecked(),
        });
        if (!query.valid()) {
            m_status->setText("Patrón de búsqueda inválido");
            return;
        }
        const bool found = all ? document->selectAllMatches(query, scope) > 0
                               : document->findNext(query, backwards, scope);
        m_status->setText(found ? "" : "Sin coincidencias");
        if (found) {
            if (all)
                close();
            m_canvas.selectionChanged();
        }
    } catch (const editor::SearchCancelled &) {
        m_status->setText("Búsqueda cancelada");
    } catch (...) {
        m_status->setText("No se pudo completar la búsqueda");
    }
}
