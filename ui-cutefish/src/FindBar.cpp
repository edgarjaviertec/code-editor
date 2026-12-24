#include "FindBar.h"

#include "CodeCanvas.h"
#include "SearchArea.h"
#include "base/i18n.h"
#include "base/event_loop.h"
#include "editor/Document.hpp"
#include "ui/button.h"
#include "ui/color_provider.h"
#include "ui/event.h"
#include "ui/icon.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/menu.h"
#include "ui/painter.h"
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
constexpr double kGap = 8;
constexpr double kButton = 26;

void registerGlyphs()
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
    glyph("editor-close", R"(<path stroke-width="1.5" d="M3.5 3.5l9 9M12.5 3.5l-9 9"/>)");
}

/// Los caracteres con significado en una expresión regular, precedidos de «\».
std::string literal(const std::string &text)
{
    std::string escaped;
    for (const char character : text) {
        if (std::string_view(R"(\^$.|?*+()[]{})").find(character) != std::string_view::npos)
            escaped += '\\';
        escaped += character;
    }
    return escaped;
}

}

FindBar::FindBar(editor::EditorEngine &engine, CodeCanvas &canvas)
    : m_engine(engine), m_canvas(canvas)
{
    registerGlyphs();
    setName("editor:find");
    setLayoutHints({.fillWidth = true});

    m_query = addChild<SearchArea>("search", tr("Find"));
    m_query->setEditorName("editor:findQuery");
    m_query->onTextChanged = [this] { updateCount(); };
    m_query->onKey = [this](const ui::KeyEvent &event) { return fieldKey(*m_query, event); };
    m_query->onHeightChange = [this] { requestLayout(); };
    const auto toggle = [this](const char *text, const std::string &tip, const char *name) {
        OptionToggle *button = m_query->addToggle(text, tip);
        button->setName(name);
        button->onToggled = [this] { updateCount(); };
        return button;
    };
    m_matchCase = toggle("Cc", tr("Match Case"), "editor:findCase");
    m_words = toggle("W", tr("Whole Words"), "editor:findWords");
    m_regex = toggle(".*", tr("Regular Expression"), "editor:findRegex");

    const auto button = [this](const char *glyph, const std::string &tip, const char *name,
                               std::function<void()> action) {
        auto *view = addChild<GlyphButton>(glyph, 14.0, tip);
        view->setName(name);
        view->onClicked = std::move(action);
        return view;
    };
    m_previous = button("editor-up", tr("Previous Match"), "editor:findPrevious", [this] { run(true, false); });
    m_next = button("editor-down", tr("Next Match"), "editor:findNext", [this] { run(false, false); });
    m_more = button("editor-more", tr("More"), "editor:findMore", [this] { showMore(); });
    m_status = addChild<ui::Label>("");
    m_status->setName("editor:findStatus");
    m_status->setElide(ui::Label::Elide::Right);
    m_close = button("editor-close", tr("Close"), "editor:findClose", [this] { close(); });

    m_replaceField = addChild<SearchArea>("editor-pencil", tr("Replace"));
    m_replaceField->setEditorName("editor:replaceField");
    m_replaceField->onKey = [this](const ui::KeyEvent &event) { return fieldKey(*m_replaceField, event); };
    m_replaceField->onHeightChange = [this] { requestLayout(); };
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

double FindBar::heightForWidth(double) const
{
    const double replace = m_replaceMode ? kGap + m_replaceField->preferredHeight() : 0;
    return 2 * kMargin + m_query->preferredHeight() + replace;
}

ui::SizeF FindBar::sizeHint() const
{
    return {0, heightForWidth(geometry().width)};
}

void FindBar::layout()
{
    const double width = geometry().width;
    const double row = SearchArea::kHeight;
    // Los dos campos miden igual: ceden ancho a lo más largo que tengan a su derecha.
    const double arrows = 4 * kButton + 8;
    const double buttons = m_replaceMode
        ? m_replaceOne->sizeHint().width + m_replaceAll->sizeHint().width + kGap : 0;
    const double field = std::min(440.0, std::max(160.0, width - 3 * kMargin - std::max(arrows, buttons)));
    m_query->setGeometry({kMargin, kMargin, field, m_query->preferredHeight()});

    const double top = kMargin + std::round((row - kButton) / 2);
    double left = kMargin + field + kGap;
    for (GlyphButton *view : {m_previous, m_next, m_more}) {
        if (view == m_more)
            left += 8;
        view->setGeometry({left, top, kButton, kButton});
        left += kButton;
    }
    const double close = width - kMargin - kButton;
    m_close->setGeometry({close, top, kButton, kButton});
    const double status = m_status->sizeHint().height;
    m_status->setGeometry({left + 8, kMargin + std::round((row - status) / 2), std::max(0.0, close - left - 16), status});

    if (!m_replaceMode)
        return;
    const double second = kMargin + m_query->preferredHeight() + kGap;
    m_replaceField->setGeometry({kMargin, second, field, m_replaceField->preferredHeight()});
    double x = kMargin + field + kGap;
    for (ui::Button *view : {m_replaceOne, m_replaceAll}) {
        const ui::SizeF size = view->sizeHint();
        view->setGeometry({x, second + std::round((row - size.height) / 2), size.width, size.height});
        x += size.width + kGap;
    }
}

// Fondo y línea inferior para separarla del texto.
void FindBar::paint(ui::Painter &painter)
{
    // No se iguala al de la barra de estado como en el Mac: los botones de Cutefish no admiten otro relleno y sobre
    // ese fondo casi no se distinguen.
    painter.fillRect(localRect(), ui::Theme::current().secondBackground);
    painter.fillRect({0, geometry().height - 1, geometry().width, 1}, ui::color(ui::ColorId::HeaderSeparator));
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
    if (!m_engine.document(m_document))
        return;
    if (replace != m_replaceMode) {
        m_replaceMode = replace;
        for (ui::View *view : std::initializer_list<ui::View *>{m_replaceField, m_replaceOne, m_replaceAll})
            view->setVisible(replace);
        requestLayout();
    }
    const bool filled = fillFromSelection();
    if (!reveal() && filled)
        updateCount();
    m_query->focus();
}

bool FindBar::reveal()
{
    if (isVisible())
        return false;
    setVisible(true);
    updateCount();
    return true;
}

bool FindBar::fillFromSelection()
{
    const auto *document = m_engine.document(m_document);
    if (!document)
        return false;
    const std::string selected = document->buffer().text(document->primaryRange());
    if (selected.empty())
        return false;
    // Si ya es una coincidencia de lo escrito, se respeta: con expresiones regulares no es el mismo texto.
    if (isVisible() && m_position > 0)
        return false;
    if (m_regex->isChecked() && selected.find('\n') != std::string::npos)
        m_regex->setChecked(false);
    const std::string next = m_regex->isChecked() ? literal(selected) : selected;
    if (next == m_query->text())
        return false;
    m_query->setText(next);
    return true;
}

void FindBar::step(bool backwards)
{
    if (m_query->text().empty()) {
        open(m_replaceMode);
        return;
    }
    reveal();
    run(backwards, false);
}

void FindBar::selectAllOccurrences()
{
    if (!isVisible())
        fillFromSelection();
    if (m_query->text().empty()) {
        open();
        return;
    }
    run(false, true);
}

/// Amplía la selección con la coincidencia siguiente; si el cursor no está en ninguna, va a la primera.
void FindBar::selectNext()
{
    if (m_position == 0) {
        run(false, false);
        return;
    }
    ui::KeyEvent event;
    event.key = ui::key::letter('d');
    event.modifiers = ui::ControlModifier;
    m_canvas.keyPress(event);
}

void FindBar::showMore()
{
    m_menu = std::make_unique<ui::Menu>();
    const std::size_t next = m_menu->addItem(tr("Select Next Occurrence"), [this] { selectNext(); });
    m_menu->setItemKeyEquivalent(next, "d", ui::ControlModifier);
    const std::size_t every = m_menu->addItem(tr("Select All Occurrences"), [this] { selectAllOccurrences(); });
    m_menu->setItemKeyEquivalent(every, "j", ui::ControlModifier | ui::AltModifier | ui::ShiftModifier);
    m_menu->popup(window(), m_more->mapToWindow({0, m_more->geometry().height + 4}));
}

void FindBar::close()
{
    cancelCount();
    m_countedRevision = 0;
    setVisible(false);
    m_canvas.setFocus();
}

bool FindBar::fieldKey(SearchArea &field, const ui::KeyEvent &event)
{
    switch (event.key) {
    case ui::key::Return:
    case ui::key::KeypadEnter:
        // Alt+Intro añade una línea: lo hace el propio campo.
        if (event.modifiers & ui::AltModifier)
            return false;
        if (&field == m_replaceField)
            replace(false);
        else
            run(event.modifiers & ui::ShiftModifier, false);
        return true;
    case ui::key::Tab:
        if (m_replaceMode)
            (&field == m_query ? m_replaceField : m_query)->focus();
        return true;
    case ui::key::Escape:
        close();
        return true;
    default:
        return false;
    }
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
    return {
        .caseSensitive = m_matchCase->isChecked(),
        .wholeWords = m_words->isChecked(),
        .regularExpression = m_regex->isChecked(),
    };
}

/// Las expresiones regulares no cruzan líneas.
std::string FindBar::patternError() const
{
    return m_regex->isChecked() && m_query->text().find('\n') != std::string::npos
        ? tr("Regular expressions can't span lines") : tr("Invalid pattern");
}

void FindBar::setStatus(const std::string &text, const std::string &detail)
{
    m_status->setText(text);
    m_status->setToolTip(detail);
    requestLayout();
}

/// Sin recuento ni marca de «sin resultados».
void FindBar::clearCount()
{
    m_position = 0;
    m_query->setCount("");
    m_query->setNoMatches(false);
    for (GlyphButton *button : {m_previous, m_next, m_more})
        button->setEnabled(true);
}

void FindBar::showCount(std::size_t count, std::size_t position)
{
    setStatus("");
    m_position = position;
    m_query->setCount(position > 0
        ? i18n::format(tr("{position} of {count}"),
                       {{"position", std::to_string(position)}, {"count", std::to_string(count)}})
        : i18n::trn("1 match", "{n} matches", count));
    m_query->setNoMatches(count == 0);
    for (GlyphButton *button : {m_previous, m_next, m_more})
        button->setEnabled(count > 0);
}

FindBar::~FindBar()
{
    cancelCount();
}

void FindBar::documentMayHaveChanged()
{
    const auto *document = m_engine.document(m_document);
    if (!isVisible() || !document || m_query->text().empty()
        || (document->revision() == m_countedRevision && document->selections() == m_countedSelection))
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
    m_countedSelection = document ? document->selections() : editor::Selections{};
    if (!document || m_query->text().empty()) {
        clearCount();
        setStatus("");
        return;
    }
    try {
        // Compilar el patrón cuesta microsegundos: el aviso de error no espera al hilo de conteo.
        if (!editor::Searcher(m_query->text(), options()).valid()) {
            clearCount();
            for (GlyphButton *button : {m_previous, m_next, m_more})
                button->setEnabled(false);
            setStatus(patternError());
            return;
        }
        editor::CountRequest request = m_engine.prepareCount(m_document, m_query->text(), options(), std::nullopt);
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
    if (result.status == Status::Done) {
        showCount(result.count, result.position);
        return;
    }
    clearCount();
    switch (result.status) {
    case Status::InvalidPattern:
        setStatus(patternError());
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
    try {
        const editor::Searcher query(m_query->text(), options(), {}, editor::Searcher::kInteractiveBudget);
        const bool found = query.valid()
            && (all ? document->selectAllMatches(query, std::nullopt) > 0
                    : document->findNext(query, backwards, std::nullopt));
        updateCount();
        if (found) {
            if (all && isVisible())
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
    try {
        const editor::Searcher query(m_query->text(), options(), {}, editor::Searcher::kInteractiveBudget);
        if (!query.valid()) {
            setStatus(patternError());
            return;
        }
        const std::size_t replaced = document->replaceMatches(query, m_replaceField->text(), all, std::nullopt);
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
