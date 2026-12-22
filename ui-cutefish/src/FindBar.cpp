#include "FindBar.h"

#include "CodeCanvas.h"
#include "base/i18n.h"
#include "base/event_loop.h"
#include "editor/Document.hpp"
#include "ui/button.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/header_button.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/navigation_buttons.h"
#include "ui/painter.h"
#include "ui/row_combo_box.h"
#include "ui/search_field.h"
#include "ui/text_field.h"
#include "ui/theme.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {

constexpr double kMargin = 10;
constexpr double kRow = 32;
constexpr double kGap = 8;
// Lo menos que se deja al campo de búsqueda al repartir la fila.
constexpr double kMinimumField = 90;
// Por debajo de este ancho no cabe todo en una fila.
constexpr double kOneRow = 660;

class FindField final : public ui::SearchField {
public:
    FindField() : ui::SearchField(tr("Find")) {}

    std::function<void(bool)> navigate;

protected:
    bool keyPress(const ui::KeyEvent &event) override
    {
        if (preedit().empty() && (event.key == ui::key::Return || event.key == ui::key::KeypadEnter)) {
            navigate(event.modifiers & ui::ShiftModifier);
            return true;
        }
        return SearchField::keyPress(event);
    }
};

/// Campo de reemplazo: el mismo campo en píldora que el de buscar, con un lápiz en lugar de la lupa.
class ReplaceField final : public ui::SearchField {
public:
    ReplaceField() : ui::SearchField(tr("Replace"))
    {
        // El toolkit no expone su lupa: es el primer icono hijo y se le cambia el glifo.
        for (const auto &child : children()) {
            if (auto *icon = dynamic_cast<ui::Icon *>(child.get())) {
                icon->setIconName("editor-pencil");
                break;
            }
        }
    }
};

void registerGlyphs()
{
    static bool done = false;
    if (std::exchange(done, true))
        return;
    ui::Icon::registerGlyph("editor-case",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><path d="M1 12.5 4.25 3.5h.5L8 12.5M2.2 9.3h4.6M14.5 7v5.5M14.5 9.7a2.3 2.5 0 1 0 0 .1" stroke="currentColor" stroke-width="1.3" stroke-linecap="round" stroke-linejoin="round"/></svg>)");
    // Trazo grueso: con el grosor normal el lápiz se ve demasiado fino junto a la lupa del campo de buscar.
    ui::Icon::registerGlyph("editor-pencil",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none"><path d="M2.2 13.8l.7-3.3L11.4 2a1.5 1.5 0 0 1 2.1 0l.5.5a1.5 1.5 0 0 1 0 2.1L5.5 13.1zM9.9 3.5l2.6 2.6" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)");
    ui::Icon::registerGlyph("editor-selection",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="currentColor"><path d="M6 3h9v4H6zM1 9h9v4H1z"/><path d="M1 3h3v2H1zM12 11h3v2h-3z" opacity=".5"/></svg>)");
}

}

/// Un botón que queda marcado con el color de acento.
class FindBar::Toggle final : public ui::View {
public:
    Toggle(const std::string &glyph, const std::string &tip)
    {
        m_icon = addChild<ui::Icon>(glyph, 16);
        setToolTip(tip);
    }

    std::function<void()> onToggled;
    bool isChecked() const { return m_checked; }
    void setChecked(bool checked)
    {
        m_checked = checked;
        layout();
        requestPaint();
    }
    ui::SizeF sizeHint() const override { return {kRow, kRow}; }
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override
    {
        const ui::Theme &theme = ui::Theme::current();
        m_icon->setColor(!isEnabled() ? theme.disabledText : m_checked ? theme.highlightedText : theme.text);
        m_icon->setGeometry({(geometry().width - 16) / 2, (geometry().height - 16) / 2, 16, 16});
    }

    void paint(ui::Painter &painter) override
    {
        const ui::Theme &theme = ui::Theme::current();
        painter.drawRoundedRect(localRect(), {theme.mediumRadius, 0, ui::Corners::Circular},
                                m_checked ? theme.highlight : theme.text.withAlpha(0.06));
    }

    void enabledChanged() override
    {
        layout();
        requestPaint();
    }

    void pointerPress(const ui::PointerEvent &) override {}

    void pointerRelease(const ui::PointerEvent &event) override
    {
        if (!isEnabled() || event.button != ui::MouseButton::Left || !localRect().contains(event.position))
            return;
        setChecked(!m_checked);
        if (onToggled)
            onToggled();
    }

private:
    ui::Icon *m_icon;
    bool m_checked = false;
};

FindBar::FindBar(editor::EditorEngine &engine, CodeCanvas &canvas)
    : m_engine(engine), m_canvas(canvas)
{
    registerGlyphs();
    setName("editor:find");
    setLayoutHints({.fillWidth = true});

    auto *field = addChild<FindField>();
    field->setName("editor:findQuery");
    // Su color de fábrica es el del panel y no se distinguiría.
    field->setFill(ui::Theme::current().text.withAlpha(0.06));
    field->navigate = [this](bool backwards) { run(backwards, false); };
    m_query = field;
    m_query->onTextChanged = [this] { updateCount(); };

    m_status = addChild<ui::Label>("");
    m_status->setName("editor:findStatus");
    m_status->setElide(ui::Label::Elide::Right);

    // En el orden de modes() más abajo.
    m_mode = addChild<ui::RowComboBox>(std::vector<std::string>{
        tr("Contains"), tr("Whole Word"), tr("Starts With"), tr("Ends With"), tr("Regular Expression")});
    m_mode->setName("editor:findMode");
    m_mode->setCurrentIndex(0);
    m_mode->onActivated = [this](int) {
        updateCount();
        requestLayout();
    };

    m_matchCase = addChild<Toggle>("editor-case", tr("Match Case"));
    m_matchCase->setName("editor:findCase");
    m_matchCase->onToggled = [this] { updateCount(); };
    m_inSelection = addChild<Toggle>("editor-selection", tr("Find in selection only"));
    m_inSelection->setName("editor:findInSelection");
    m_inSelection->onToggled = [this] { updateCount(); };

    m_arrows = addChild<ui::NavigationButtons>();
    m_arrows->back()->setName("editor:findPrevious");
    m_arrows->back()->setToolTip(tr("Previous Match"));
    m_arrows->back()->onClicked = [this] { run(true, false); };
    m_arrows->forward()->setName("editor:findNext");
    m_arrows->forward()->setToolTip(tr("Next Match"));
    m_arrows->forward()->onClicked = [this] { run(false, false); };

    m_all = addChild<ui::Button>(tr("Find All"));
    m_all->setName("editor:findAll");
    m_all->setToolTip(tr("Select all matches"));
    m_all->onClicked = [this] { findAll(); };
    m_done = addChild<ui::Button>(tr("Done"));
    m_done->setName("editor:findClose");
    m_done->onClicked = [this] { close(); };

    auto *replaceField = addChild<ReplaceField>();
    replaceField->setFill(ui::Theme::current().text.withAlpha(0.06));
    m_replaceField = replaceField;
    m_replaceField->setName("editor:replaceField");
    m_replaceField->onAccepted = [this] { replace(false); };
    m_replaceOne = addChild<ui::Button>(tr("Replace"));
    m_replaceOne->setName("editor:replaceOne");
    m_replaceOne->setToolTip(tr("Replace the match"));
    m_replaceOne->onClicked = [this] { replace(false); };
    m_replaceAll = addChild<ui::Button>(tr("Replace All"));
    m_replaceAll->setName("editor:replaceAll");
    m_replaceAll->setToolTip(tr("Replace all matches"));
    m_replaceAll->onClicked = [this] { replace(true); };
    for (ui::View *view : std::initializer_list<ui::View *>{m_replaceField, m_replaceOne, m_replaceAll})
        view->setVisible(false);
    setVisible(false);
}

int FindBar::rowCount(double width) const
{
    return (width < kOneRow ? 2 : 1) + (m_replaceMode ? 1 : 0);
}

double FindBar::heightForWidth(double width) const
{
    const int rows = rowCount(width);
    return kMargin * 2 + kRow * rows + kGap * (rows - 1);
}

ui::SizeF FindBar::sizeHint() const
{
    return {0, heightForWidth(geometry().width)};
}

void FindBar::layout()
{
    const double width = geometry().width;
    const bool narrow = width < kOneRow;
    double right = width - kMargin;
    const auto fromRight = [&right](ui::View *view, double y) {
        const ui::SizeF size = view->sizeHint();
        right -= size.width;
        view->setGeometry({right, y + std::round((kRow - size.height) / 2), size.width, size.height});
        right -= kGap;
    };
    const double first = kMargin;
    const double second = narrow ? kMargin + kRow + kGap : kMargin;

    fromRight(m_done, first);
    if (narrow) {
        fromRight(m_arrows, first);
    } else {
        fromRight(m_all, first);
        fromRight(m_arrows, first);
        fromRight(m_inSelection, first);
        fromRight(m_matchCase, first);
        fromRight(m_mode, first);
    }
    const ui::SizeF status = m_status->sizeHint();
    // El contador se ve completo; el campo cede hasta su ancho mínimo.
    const double statusWidth = std::min(status.width, std::max(0.0, right - kMargin - kGap - kMinimumField));
    right -= statusWidth;
    m_status->setGeometry({right, first + std::round((kRow - status.height) / 2), statusWidth, status.height});
    right -= kGap;
    m_query->setGeometry({kMargin, first, std::max(0.0, right - kMargin), kRow});

    if (narrow) {
        // La segunda fila va a la izquierda, como en el Mac.
        double left = kMargin;
        for (ui::View *view : std::initializer_list<ui::View *>{m_mode, m_matchCase, m_inSelection, m_all}) {
            const ui::SizeF size = view->sizeHint();
            view->setGeometry({left, second + std::round((kRow - size.height) / 2), size.width, size.height});
            left += size.width + kGap;
        }
    }

    // La fila de reemplazo es siempre la última; el campo ocupa lo que dejan los dos botones.
    if (m_replaceMode) {
        const double third = kMargin + (rowCount(width) - 1) * (kRow + kGap);
        double edge = width - kMargin;
        for (ui::View *view : std::initializer_list<ui::View *>{m_replaceAll, m_replaceOne}) {
            const ui::SizeF size = view->sizeHint();
            edge -= size.width;
            view->setGeometry({edge, third + std::round((kRow - size.height) / 2), size.width, size.height});
            edge -= kGap;
        }
        m_replaceField->setGeometry({kMargin, third, std::max(0.0, edge - kMargin), kRow});
    }
}

// Fondo y línea superior para separarla del texto.
void FindBar::paint(ui::Painter &painter)
{
    // No se iguala al de la barra de estado como en el Mac: los botones de Cutefish no admiten otro relleno y sobre
    // ese fondo casi no se distinguen.
    painter.fillRect(localRect(), ui::Theme::current().secondBackground);
    painter.fillRect({0, 0, geometry().width, 1}, ui::color(ui::ColorId::HeaderSeparator));
}

namespace {
const char *const kCostlyDetail =
    i18n::trNoop("The expression takes too long to evaluate. Simplify it; avoid nested repetitions such as (a+)+.");
}

void FindBar::setDocument(editor::DocumentId document)
{
    if (document != m_document) {
        m_document = document;
        if (isVisible())
            close();
    }
}

void FindBar::open(bool replace)
{
    const auto *document = m_engine.document(m_document);
    if (!document)
        return;
    if (replace != m_replaceMode) {
        m_replaceMode = replace;
        for (ui::View *view : std::initializer_list<ui::View *>{m_replaceField, m_replaceOne, m_replaceAll})
            view->setVisible(replace);
        requestLayout();
    }
    if (!isVisible()) {
        const auto selection = document->primaryRange();
        m_scope = selection.start == selection.end ? std::nullopt : std::optional(selection);
        m_scopeRevision = document->revision();
        m_inSelection->setChecked(false);
        m_inSelection->setEnabled(m_scope.has_value());
        setVisible(true);
        m_status->setColor(ui::Theme::current().disabledText);
        updateCount();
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
    cancelCount();
    m_countedRevision = 0;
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

editor::Searcher::Options FindBar::options() const
{
    const int mode = m_mode->currentIndex();
    return {
        .caseSensitive = m_matchCase->isChecked(),
        .wholeWords = mode == 1,
        .regularExpression = mode == 4,
        .wordStart = mode == 2,
        .wordEnd = mode == 3,
    };
}

std::optional<editor::TextRange> FindBar::scope() const
{
    return m_inSelection->isChecked() ? m_scope : std::nullopt;
}

void FindBar::setStatus(const std::string &text, const std::string &detail)
{
    m_status->setText(text);
    m_status->setToolTip(detail);
    requestLayout();
}

FindBar::~FindBar()
{
    cancelCount();
}

void FindBar::documentMayHaveChanged()
{
    const auto *document = m_engine.document(m_document);
    if (!isVisible() || !document || m_query->text().empty() || document->revision() == m_countedRevision)
        return;
    auto *loop = cutefish::base::EventLoop::current();
    if (m_recountTimer >= 0)
        loop->stopTimer(std::exchange(m_recountTimer, -1));
    m_recountTimer = loop->startTimer(std::chrono::milliseconds(120), false, [this] {
        m_recountTimer = -1;
        updateCount();
    });
}

void FindBar::cancelCount()
{
    if (m_recountTimer >= 0)
        cutefish::base::EventLoop::current()->stopTimer(std::exchange(m_recountTimer, -1));
    if (m_countCancel)
        m_countCancel->store(true);
    m_countCancel.reset();
    m_countNumber = 0;
    // Soltar el trabajo evita que su respuesta llegue a una barra que ya no la espera.
    m_countJob = {};
}

void FindBar::updateCount()
{
    cancelCount();
    const auto *document = m_engine.document(m_document);
    m_countedRevision = document ? document->revision() : 0;
    if (!document || m_query->text().empty()) {
        setStatus("");
        return;
    }
    if (scope() && document->revision() != m_scopeRevision) {
        setStatus(tr("The document changed. Reopen the search."));
        return;
    }
    try {
        // Compilar el patrón cuesta microsegundos: el aviso de error no espera al hilo de conteo.
        if (!editor::Searcher(m_query->text(), options()).valid()) {
            setStatus(tr("Invalid pattern"));
            return;
        }
        editor::CountRequest request = m_engine.prepareCount(m_document, m_query->text(), options(), scope());
        m_countNumber = request.number;
        m_countCancel = request.cancelled;
        m_countJob = cutefish::base::runInThread(
            [request = std::move(request)]() { return editor::EditorEngine::perform(request); },
            [this](editor::CountResult result) { finishCount(result); });
    } catch (...) {
        setStatus(tr("Could not complete the search"));
    }
}

void FindBar::finishCount(const editor::CountResult &result)
{
    // Otra petición, un cierre o un cambio de documento ya la dejaron atrás.
    if (result.number != m_countNumber)
        return;
    m_countNumber = 0;
    m_countCancel.reset();
    if (!m_engine.accepts(result)) {
        // El texto cambió mientras se contaba: se cuenta de nuevo sobre el texto visible.
        if (m_engine.document(m_document))
            updateCount();
        return;
    }
    using Status = editor::CountResult::Status;
    switch (result.status) {
    case Status::Done:
        setStatus(result.count == 0 ? std::string(tr("No matches"))
                  : i18n::trn("1 match", "{n} matches", result.count));
        break;
    case Status::InvalidPattern:
        setStatus(tr("Invalid pattern"));
        break;
    case Status::Cancelled:
        setStatus(tr("Search cancelled"));
        break;
    case Status::LimitExceeded:
        setStatus(tr("Costly expression"), tr(kCostlyDetail));
        break;
    default:
        setStatus(tr("Could not complete the search"));
    }
}

void FindBar::run(bool backwards, bool all)
{
    auto *document = m_engine.document(m_document);
    if (!document)
        return;
    if (m_query->text().empty()) {
        setStatus(tr("Type what you want to find"));
        return;
    }
    if (scope() && document->revision() != m_scopeRevision) {
        setStatus(tr("The document changed. Reopen the search."));
        return;
    }
    try {
        const editor::Searcher query(m_query->text(), options(), {}, editor::Searcher::kInteractiveBudget);
        const bool found = query.valid()
            && (all ? document->selectAllMatches(query, scope()) > 0 : document->findNext(query, backwards, scope()));
        updateCount();
        if (found) {
            if (all)
                close();
            m_canvas.selectionChanged();
        }
    } catch (const editor::SearchCancelled &) {
        setStatus(tr("Search cancelled"));
    } catch (const editor::SearchLimitExceeded &) {
        setStatus(tr("Costly expression"), tr(kCostlyDetail));
    } catch (...) {
        setStatus(tr("Could not complete the search"));
    }
}

void FindBar::replace(bool all)
{
    auto *document = m_engine.document(m_document);
    if (!document)
        return;
    if (m_query->text().empty()) {
        setStatus(tr("Type what you want to find"));
        return;
    }
    if (scope() && document->revision() != m_scopeRevision) {
        setStatus(tr("The document changed. Reopen the search."));
        return;
    }
    try {
        const editor::Searcher query(m_query->text(), options(), {}, editor::Searcher::kInteractiveBudget);
        if (!query.valid()) {
            setStatus(tr("Invalid pattern"));
            return;
        }
        const std::size_t replaced = document->replaceMatches(query, m_replaceField->text(), all, scope());
        if (replaced)
            m_canvas.textEdited();
        else
            m_canvas.selectionChanged();
        if (all) {
            setStatus(replaced == 0 ? std::string(tr("No matches"))
                                    : i18n::trn("1 replacement", "{n} replacements", replaced));
            if (replaced)
                close();
        } else {
            updateCount();
        }
    } catch (const editor::SearchCancelled &) {
        setStatus(tr("Search cancelled"));
    } catch (const editor::SearchLimitExceeded &) {
        setStatus(tr("Costly expression"), tr(kCostlyDetail));
    } catch (...) {
        setStatus(tr("Could not complete the replacement"));
    }
}
