#include "CodeCanvas.h"

#include "ui/path.h"
#include "SurroundField.h"
#include "base/i18n.h"
#include "ui/window.h"

#include "CodeLayout.h"
#include "EditorTheme.h"
#include "LineGutter.h"
#include "base/event_loop.h"
#include "editor/Document.hpp"
#include "ui/clipboard.h"
#include "ui/editable_text.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/painter.h"
#include "ui/scroll_view.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

namespace i18n = cutefish::i18n;
using i18n::tr;

namespace {
/// Acompaña en el portapapeles a lo copiado sin selección: líneas enteras, que se pegan encima.
constexpr const char *kWholeLines = "application/x-code-editor-lines";

/// Márgenes de text-editor de Cutefish.
constexpr double insetX = LineGutter::padding;
constexpr double insetY = 6;
constexpr double bottomInset = 12;
constexpr int measuredLines = 5000;

bool before(const editor::TextPosition &a, const editor::TextPosition &b)
{
    return a.line != b.line ? a.line < b.line : a.column < b.column;
}

editor::TextPosition startOf(const editor::Selection &s)
{
    return before(s.anchor, s.cursor) ? s.anchor : s.cursor;
}

editor::TextPosition endOf(const editor::Selection &s)
{
    return before(s.anchor, s.cursor) ? s.cursor : s.anchor;
}

/// Grafemas y palabras como los entienden los campos del toolkit.
ui::EditableText segments(const std::string &line)
{
    ui::EditableText text;
    text.setText(line);
    return text;
}

ui::TextLayoutMode modeOf(const ui::View &view)
{
    return view.window() ? view.window()->textLayoutMode() : ui::TextLayoutMode{};
}

}

CodeCanvas::CodeCanvas(editor::EditorEngine &engine, ui::ScrollView &scroll, ScrollPositions &positions,
                       WrapStates &wraps)
    : m_engine(engine)
    , m_scroll(scroll)
    , m_positions(positions), m_wraps(wraps)
{
    // Los números no se desplazan en horizontal, así que al moverse hay que repintar.
    m_scroll.onScrolled = [this] { requestPaint(); };
    setTracksHover(true);
    setName("editor:canvas");
    setCursorShape(ui::CursorShape::Text);
    m_blink.onTimeout = [this] {
        m_caretVisible = !m_caretVisible;
        const auto scroll = m_scroll.scrollPosition();
        const auto viewport = m_scroll.geometry();
        requestPaint({scroll.x, scroll.y, viewport.width, viewport.height});
    };
}

const editor::Document *CodeCanvas::document() const
{
    return m_engine.document(m_id);
}

editor::Selection CodeCanvas::selection() const
{
    const editor::Document *current = document();
    if (!current)
        return {{0, 0}, {0, 0}};
    return current->selections().items[current->selections().primary];
}

int CodeCanvas::lineCount() const
{
    return document() ? document()->buffer().lineCount() : 1;
}

std::string CodeCanvas::line(int index) const
{
    return m_engine.contains(m_id, index) ? std::string(m_engine.line(m_id, index)) : std::string();
}

std::string CodeCanvas::text() const
{
    return line(0);
}

int CodeCanvas::displayLineCount() const
{
    const editor::Selection s = selection();
    return m_preedit.empty() ? lineCount() : lineCount() - (endOf(s).line - startOf(s).line);
}

std::string CodeCanvas::displayLine(int index) const
{
    if (m_preedit.empty())
        return line(index);
    const editor::Selection s = selection();
    const editor::TextPosition start = startOf(s);
    const editor::TextPosition end = endOf(s);
    if (index < start.line)
        return line(index);
    if (index > start.line)
        return line(index + end.line - start.line);
    return line(start.line).substr(0, start.column) + m_preedit + line(end.line).substr(end.column);
}

editor::ViewLine CodeCanvas::viewAt(int index) const
{
    const auto *current = document();
    // La composición se pinta sobre la línea tal cual: al empezar se abre lo que tuviera plegado.
    if (current && !current->folds().empty() && (m_preedit.empty() || index < startOf(selection()).line))
        return editor::viewLine(*current, index);
    editor::ViewLine view;
    view.text = displayLine(index);
    view.pieces.push_back({0, index, 0, std::numeric_limits<int>::max()});
    return view;
}

int CodeCanvas::visibleStart(int line) const
{
    return document() && m_preedit.empty() ? document()->viewStart(line) : line;
}

CodeLayout CodeCanvas::lineLayout(int displayIndex, ui::TextLayoutMode scale, std::optional<ui::Color> ink) const
{
    const auto *current = document();
    if (current && !current->folds().empty() && m_preedit.empty()) {
        const editor::ViewLine view = editor::viewLine(*current, displayIndex);
        return CodeLayout(view.text, scale, m_zoom, ink ? decltype(view.spans){} : view.spans, ink, tabSize());
    }
    const auto s = selection();
    const auto start = startOf(s);
    const auto end = endOf(s);
    const bool composing = !m_preedit.empty();
    const int index = composing && displayIndex > start.line
        ? displayIndex + end.line - start.line : displayIndex;
    // La línea compuesta usa texto provisional y no comparte intervalos con el búfer.
    const auto spans = current && (!composing || displayIndex != start.line)
        ? current->syntaxSpans(index) : std::span<const editor::SyntaxSpan>();
    return CodeLayout(displayLine(displayIndex), scale, m_zoom, ink ? decltype(spans){} : spans, ink, tabSize());
}

editor::TextPosition CodeCanvas::caret() const
{
    if (m_preedit.empty())
        return selection().cursor;
    const editor::TextPosition start = startOf(selection());
    return {start.line, start.column + std::max(0, m_preeditCursor)};
}

void CodeCanvas::setWraps(bool wraps)
{
    if (wraps == this->wraps() || !document())
        return;
    if (wraps) {
        WrapState &state = m_wraps[m_id];
        state.wraps = true;
        state.width = 0;
    } else {
        m_wraps.erase(m_id);
    }
    m_widest = 0;
    finishTagWrap();
    requestLayout();
    m_scroll.setScrollPosition({0, m_scroll.scrollPosition().y});
    selectionChanged();
}

double CodeCanvas::wrapWidth() const
{
    return std::max(1.0, m_scroll.geometry().width - textLeft() - insetX);
}

editor::RowMap *CodeCanvas::rows() const
{
    const auto *current = document();
    if (!current || (!wraps() && current->folds().empty()))
        return nullptr;
    WrapState &state = m_wraps[m_id];
    const double width = wrapWidth();
    const bool composed = state.composing && m_preedit.empty();
    state.composing = !m_preedit.empty();
    if (composed || (state.wraps && (width != state.width || m_zoom != state.zoom || tabSize() != state.tabSize))) {
        state.width = width;
        state.zoom = m_zoom;
        state.tabSize = tabSize();
        state.rows.reset(lineCount());
    }
    state.rows.sync(*current);
    return &state.rows;
}

double CodeCanvas::continuationIndent(const CodeLayout &layout, const std::string &text) const
{
    const std::size_t blank = std::min(text.find_first_not_of(" \t"), text.size());
    // Nunca más de media fila.
    return std::min(layout.cursorToX(blank), std::floor(wrapWidth() / 2));
}

double CodeCanvas::shift(int row, const std::vector<int> &starts, const CodeLayout &layout,
                         const std::string &text) const
{
    return row == 0 ? 0 : continuationIndent(layout, text) - layout.cursorToX(starts[static_cast<std::size_t>(row)]);
}

std::vector<int> CodeCanvas::rowStarts(const std::string &text, const CodeLayout &layout) const
{
    const double width = wrapWidth();
    if (const std::vector<int> *kept = layout.rowStarts(width))
        return *kept;
    const double indent = continuationIndent(layout, text);
    const ui::EditableText graphemes = segments(text);
    std::vector<int> starts = editor::wrapColumns(text, [&](int from) {
        const double limit = layout.cursorToX(from) + (from == 0 ? width : width - indent);
        std::size_t column = layout.xToCursor(limit);
        // La columna más cercana puede caer pasado el borde.
        if (layout.cursorToX(column) > limit)
            column = graphemes.previousGrapheme(column);
        return static_cast<int>(column);
    });
    layout.keepRowStarts(width, starts);
    return starts;
}

std::vector<int> CodeCanvas::breaks(int index, const CodeLayout &layout) const
{
    editor::RowMap *map = rows();
    if (!map || !wraps())
        return {0};
    std::vector<int> starts = rowStarts(viewAt(index).text, layout);
    if (index < map->lineCount())
        map->setRows(index, static_cast<int>(starts.size()));
    return starts;
}

void CodeCanvas::measureAll() const
{
    editor::RowMap *map = rows();
    if (!map || !wraps() || !m_preedit.empty() || map->lineCount() > measuredLines)
        return;
    const ui::TextLayoutMode scale = modeOf(*this);
    const double width = wrapWidth();
    const double digit = CodeLayout::digitWidth(scale, m_zoom);
    for (int index = 0; index < map->lineCount(); ++index) {
        if (map->measured(index))
            continue;
        const std::string text = viewAt(index).text;
        // Si cabe aun contando cada byte como una columna, no hace falta componerla.
        const auto tabs = std::count(text.begin(), text.end(), '\t');
        const double columns = static_cast<double>(text.size()) + static_cast<double>(tabs) * (tabSize() - 1);
        map->setRows(index, columns * digit <= width
                                ? 1
                                : static_cast<int>(rowStarts(text, CodeLayout(text, scale, m_zoom, {}, {}, tabSize())).size()));
    }
}

int CodeCanvas::firstRow(int index) const
{
    const editor::RowMap *map = rows();
    return map ? map->firstRow(index) : index;
}

int CodeCanvas::rowCount() const
{
    const editor::RowMap *map = rows();
    return map ? map->rowCount() : displayLineCount();
}

std::pair<int, double> CodeCanvas::place(editor::TextPosition position) const
{
    const int first = visibleStart(position.line);
    const editor::ViewLine view = viewAt(first);
    const auto layout = lineLayout(first, modeOf(*this));
    const int column = view.column(position);
    const std::vector<int> starts = breaks(first, layout);
    const auto index = std::upper_bound(starts.begin(), starts.end(), column) - starts.begin() - 1;
    return {firstRow(first) + static_cast<int>(index),
            layout.cursorToX(column) + shift(static_cast<int>(index), starts, layout, view.text)};
}

editor::TextPosition CodeCanvas::positionInRow(int row, double x) const
{
    const editor::RowMap *map = rows();
    const editor::RowMap::Row found = map ? map->rowAt(row)
                                          : editor::RowMap::Row{std::clamp(row, 0, displayLineCount() - 1), 0};
    const editor::ViewLine view = viewAt(found.line);
    const auto layout = lineLayout(found.line, modeOf(*this));
    const std::vector<int> starts = breaks(found.line, layout);
    const int index = std::min(found.index, static_cast<int>(starts.size()) - 1);
    const int start = starts[static_cast<std::size_t>(index)];
    const double offset = shift(index, starts, layout, view.text);
    int column = std::max(start, static_cast<int>(layout.xToCursor(x - offset)));
    // El final de una fila que sigue es el principio de la siguiente.
    if (index + 1 < static_cast<int>(starts.size())) {
        const auto next = static_cast<std::size_t>(starts[static_cast<std::size_t>(index) + 1]);
        column = std::min(column, static_cast<int>(segments(view.text).previousGrapheme(next)));
    }
    return view.position(column);
}

ui::RectF CodeCanvas::caretRect(editor::TextPosition position) const
{
    const double height = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    const auto [row, x] = place(position);
    return {textLeft() + x, insetY + row * height, 1.5, height};
}

editor::TextPosition CodeCanvas::positionAt(ui::PointF point)
{
    const double height = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    // Bajo los números fijos no se pulsa el texto que tapan.
    const double scrolled = m_scroll.scrollPosition().x;
    const double x = LineGutter::isShown() && scrolled > 0 ? std::max(point.x, scrolled + textLeft()) : point.x;
    return positionInRow(static_cast<int>(std::floor((point.y - insetY) / height)), x - textLeft());
}

int CodeCanvas::tabSize() const
{
    return document() ? document()->indentation().tabSize : 4;
}

void CodeCanvas::indentationChanged(bool textChanged)
{
    // El ancho de la tabulación cambia dónde cae cada columna.
    m_widest = 0;
    if (textChanged)
        changed();
    else
        selectionChanged();
}

double CodeCanvas::textLeft() const
{
    if (!LineGutter::isShown())
        return insetX;
    return LineGutter::width(lineCount(), modeOf(*this), m_zoom);
}

void CodeCanvas::gutterChanged()
{
    requestLayout();
    requestPaint();
    updateTextInput();
}

ui::SizeF CodeCanvas::sizeHint() const
{
    measureAll();
    // Con ajuste no hay desplazamiento horizontal.
    const double line = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    // En la vista previa la última línea puede subir hasta arriba.
    const double end = m_searchPreview ? std::max(bottomInset, m_scroll.geometry().height - line - insetY) : bottomInset;
    return {wraps() ? 0 : m_widest + textLeft() + insetX, insetY + rowCount() * line + end};
}

void CodeCanvas::post(std::function<void()> task)
{
    cutefish::base::EventLoop::current()->post(
        [task = std::move(task), alive = std::weak_ptr<bool>(m_alive)] {
            if (!alive.expired())
                task();
        });
}

std::string CodeCanvas::currentLineQuery() const
{
    const auto *current = document();
    if (!current)
        return "";
    const editor::TextPosition cursor = selection().cursor;
    return std::to_string(cursor.line + 1) + ':' + std::to_string(current->visualColumn(cursor));
}

editor::LineTarget CodeCanvas::lineTarget(const std::string &query) const
{
    const auto *current = document();
    if (!current)
        return {};
    auto target = current->lineTarget(query);
    if (target.status == editor::LineTarget::Status::Ok) {
        const ui::EditableText text = segments(line(target.position.line));
        const auto column = static_cast<std::size_t>(target.position.column);
        std::size_t start = 0;
        while (start < column && text.nextGrapheme(start) <= column)
            start = text.nextGrapheme(start);
        target.position.column = static_cast<int>(start);
    }
    return target;
}

void CodeCanvas::preview(std::optional<editor::TextPosition> position)
{
    if (!position) {
        endPreview(true);
        return;
    }
    if (!m_previewOrigin)
        m_previewOrigin = m_scroll.scrollPosition();
    m_preview = position;
    if (auto *current = m_engine.document(m_id)) {
        current->previewReveal(*position);
        requestLayout();
    }
    requestPaint();
    // Más arriba que el centro, para que «Ir a línea» no la tape.
    center(*position, 0.2);
}

void CodeCanvas::endPreview(bool restoreScroll)
{
    if (auto *current = m_engine.document(m_id)) {
        current->endFoldPreview();
        requestLayout();
    }
    ++m_previewGeneration;
    if (restoreScroll && m_previewOrigin)
        m_scroll.setScrollPosition(*m_previewOrigin);
    m_previewOrigin.reset();
    m_preview.reset();
    requestPaint();
}

void CodeCanvas::setSearch(std::shared_ptr<const editor::Searcher> search)
{
    m_search = std::move(search);
    requestPaint();
}

std::vector<std::pair<int, int>> CodeCanvas::searchMatches(int line) const
{
    std::vector<std::pair<int, int>> found;
    const auto *current = document();
    // Componiendo, las columnas no son las del motor.
    if (!m_search || !current || !m_preedit.empty() || line < 0 || line >= current->buffer().lineCount())
        return found;
    try {
        for (const editor::TextRange &match : m_search->matchesInLine(current->buffer().line(line), line))
            found.emplace_back(match.start.column, match.end.column);
    } catch (const std::runtime_error &) {
        // Una expresión demasiado costosa deja la línea sin marcar; la barra ya lo dice.
    }
    return found;
}

void CodeCanvas::setMatchMarks(std::map<int, std::vector<Mark>> marks)
{
    m_marks = std::move(marks);
    requestPaint();
}

editor::TextPosition CodeCanvas::clamped(editor::TextPosition position) const
{
    position.line = std::clamp(position.line, 0, lineCount() - 1);
    const std::string content = line(position.line);
    const ui::EditableText text = segments(content);
    const auto column = std::min(static_cast<std::size_t>(std::max(0, position.column)), content.size());
    std::size_t start = 0;
    while (start < column && text.nextGrapheme(start) <= column)
        start = text.nextGrapheme(start);
    position.column = static_cast<int>(start);
    return position;
}

void CodeCanvas::jumpTo(editor::TextPosition position)
{
    endPreview(false);
    select({position, position});
    // Después del desplazamiento que encola «select», que solo acerca el cursor al borde.
    center(position);
    if (onStateChanged)
        onStateChanged();
}

void CodeCanvas::center(editor::TextPosition position, double fraction)
{
    m_widest = std::max(m_widest, lineLayout(position.line, modeOf(*this)).width());
    requestLayout();
    // Después de que el ScrollView conozca el tamaño nuevo.
    post([this, position, fraction, document = m_documentGeneration, preview = ++m_previewGeneration] {
        if (document != m_documentGeneration || preview != m_previewGeneration)
            return;
        const ui::RectF at = caretRect(position);
        const auto viewport = m_scroll.geometry();
        const double bottom = std::max(0.0, sizeHint().height - viewport.height);
        // En horizontal se vuelve al principio salvo que el destino quede fuera.
        m_scroll.setScrollPosition({std::max(0.0, at.x + at.width + insetX - viewport.width),
                                    std::clamp(at.y + at.height / 2 - viewport.height * fraction, 0.0, bottom)});
        requestPaint();
    });
}

void CodeCanvas::setDocument(editor::DocumentId id)
{
    // La ventana vuelve a fijar el mismo documento tras cada cambio: solo otro cierra lo que esté abierto.
    if (id != m_id) {
        finishTagWrap();
        if (m_surroundField)
            m_surroundField->close();
    }
    if (id != m_id && onDocumentLeaving)
        onDocumentLeaving();
    if (id == m_id) {
        requestPaint();
        return;
    }
    if (document())
        m_positions[m_id] = m_scroll.scrollPosition();
    m_id = id;
    ++m_documentGeneration;
    restartBlink();
    m_preedit.clear();
    m_desiredX = -1;
    m_widest = 0;
    // Se recupera cuando el tamaño del nuevo texto ya esté calculado. La vista previa salta a la coincidencia.
    m_restore = !m_searchPreview;
    requestLayout();
    requestPaint();
    updateTextInput();
}

void CodeCanvas::layout()
{
    if (!std::exchange(m_restore, false))
        return;
    const auto found = m_positions.find(m_id);
    const ui::PointF position = found == m_positions.end() ? ui::PointF{0, 0} : found->second;
    // Fuera del recorrido de layout; el ScrollView vive lo que la vista.
    post([this, position, generation = m_documentGeneration] {
        if (generation == m_documentGeneration)
            m_scroll.setScrollPosition(position);
    });
}

void CodeCanvas::paint(ui::Painter &painter)
{
    const EditorTheme theme = EditorTheme::current();
    painter.fillRect(localRect(), theme.background);
    if (!document())
        return;

    const ui::TextLayoutMode scale = modeOf(*this);
    const double height = CodeLayout::lineHeight(scale, m_zoom);
    const double left = textLeft();
    // Otra ventana pudo mostrar u ocultar el canal, o cambiar sus cifras.
    if (left != m_laidLeft) {
        m_laidLeft = left;
        post([this] { requestLayout(); });
    }
    const double top = m_scroll.scrollPosition().y;
    int first = std::max(0, static_cast<int>((top - insetY) / height));
    int last = std::min(displayLineCount(), static_cast<int>((top + m_scroll.geometry().height - insetY) / height) + 2);
    if (editor::RowMap *map = rows()) {
        const int bottom = static_cast<int>((top + m_scroll.geometry().height - insetY) / height) + 1;
        first = visibleStart(map->rowAt(first).line);
        // Se miden las líneas que se ven, de arriba abajo, hasta llenar la zona.
        for (last = first; last < displayLineCount() && map->firstRow(last) <= bottom; ++last)
            if (wraps())
                breaks(last, lineLayout(last, scale));
        if (map->rowCount() != m_laidRows) {
            m_laidRows = map->rowCount();
            post([this] { requestLayout(); });
        }
    }
    const editor::Selection s = selection();
    const editor::TextPosition composedStart = startOf(s);
    const editor::TextPosition composedEnd = endOf(s);
    const auto &state = document()->selections();
    const auto displayed = [&](std::size_t index) {
        const auto &item = state.items[index];
        if (m_preedit.empty())
            return item;
        if (index == state.primary) {
            const auto position = caret();
            return editor::Selection{position, position};
        }
        const auto translate = [&](editor::TextPosition position) {
            if (!before(position, composedEnd)) {
                if (position.line == composedEnd.line)
                    position.column += composedStart.column + static_cast<int>(m_preedit.size()) - composedEnd.column;
                position.line -= composedEnd.line - composedStart.line;
            }
            return position;
        };
        return editor::Selection{translate(item.cursor), translate(item.anchor)};
    };
    std::size_t current = 0;
    std::size_t limit = state.items.size();
    while (current < limit) {
        const auto middle = current + (limit - current) / 2;
        if (endOf(displayed(middle)).line < first)
            current = middle + 1;
        else
            limit = middle;
    }
    const double scrolled = m_scroll.scrollPosition().x;
    const double bottom = top + m_scroll.geometry().height;
    bool grew = false;
    // Con una composición las columnas del motor no son las que se ven.
    const auto pair = m_preedit.empty() ? document()->highlightedPair() : std::nullopt;
    int following = first;
    while (following < last) {
        const int i = following;
        const editor::ViewLine view = viewAt(i);
        // Las líneas que junta esta fila visible.
        const int tail = view.markers.empty() ? i : view.pieces.back().line;
        following = tail + 1;
        const auto inView = [&](editor::TextPosition position) { return position.line >= i && position.line <= tail; };
        auto layout = lineLayout(i, scale);
        const std::string &text = view.text;
        const std::vector<int> starts = breaks(i, layout);
        const int count = static_cast<int>(starts.size());
        const int length = static_cast<int>(text.size());
        const int firstOfLine = firstRow(i);
        // Con una escala fraccionaria, el origen de cada fila cae en un píxel físico
        // (redondeo con holgura, como text-editor) o el texto se corre un píxel en filas sueltas.
        const auto rowTop = [&](int row) {
            return std::floor((insetY + (firstOfLine + row) * height) * scale.scale + 0.5 + 1e-4) / scale.scale;
        };
        const ui::RectF whole{0, rowTop(0), geometry().width, count * height};
        const bool previewed = m_preview && inView(*m_preview);
        if (previewed)
            painter.fillRect(whole, theme.selection.withAlpha(0.4));
        while (current < state.items.size() && endOf(displayed(current)).line < i)
            ++current;
        auto after = current;
        while (after < state.items.size() && startOf(displayed(after)).line <= tail)
            ++after;
        // La vista previa de «Ir a línea» ya marca su línea: entonces no hay franja.
        std::optional<double> currentRowTop;
        // Con algo plegado las columnas no son las de la línea.
        const auto hits = view.markers.empty() ? searchMatches(i) : std::vector<std::pair<int, int>>();
        // Las que además están seleccionadas: llevan borde en vez del color de la selección.
        std::vector<std::pair<int, int>> chosen;
        for (auto index = current; index < after && !hits.empty(); ++index) {
            const auto from = startOf(displayed(index));
            const auto to = endOf(displayed(index));
            const std::pair range{from.column, to.column};
            if (from.line == i && to.line == i && std::binary_search(hits.begin(), hits.end(), range))
                chosen.push_back(range);
        }
        const auto isChosen = [&](const std::pair<int, int> &range) {
            return std::find(chosen.begin(), chosen.end(), range) != chosen.end();
        };
        for (int row = 0; row < count; ++row) {
            const double y = rowTop(row);
            if (y + height < top || y > bottom)
                continue;
            const bool isLast = row == count - 1;
            const int start = starts[static_cast<std::size_t>(row)];
            const int end = isLast ? std::numeric_limits<int>::max() : starts[static_cast<std::size_t>(row) + 1];
            const double dx = left + shift(row, starts, layout, text);
            const auto x = [&](int column) { return dx + layout.cursorToX(column); };
            // El trozo de [from, to) que cae en esta fila.
            const auto box = [&](int from, int to, double boxTop, double boxHeight, ui::Color color) {
                const int low = std::max(from, start);
                const int high = std::min(to, end);
                if (low < high)
                    painter.fillRect({x(low), boxTop, x(std::min(high, length)) - x(low), boxHeight}, color);
            };
            // Con ajuste de línea solo se marca la fila visual del cursor.
            if (!m_preview && inView(caret()) && view.column(caret()) >= start && view.column(caret()) < end) {
                currentRowTop = y;
                painter.fillRect({0, y, geometry().width, height}, theme.currentLine);
            }
            for (auto index = current; index < after; ++index) {
                const auto item = displayed(index);
                if (item.cursor == item.anchor)
                    continue;
                const auto fromPosition = startOf(item);
                const auto toPosition = endOf(item);
                if (fromPosition.line == i && toPosition.line == i && isChosen({fromPosition.column, toPosition.column}))
                    continue;
                const int from = std::max(fromPosition.line >= i ? view.column(fromPosition) : 0, start);
                const int to = toPosition.line <= tail ? view.column(toPosition) : std::numeric_limits<int>::max();
                if (from >= end || to < from)
                    continue;
                // Un hueco al final de la línea marca que el salto entra en la selección.
                const double right = to < end ? x(to) : isLast ? x(length) + 6 : x(end);
                painter.fillRect({x(from), y, right - x(from), height}, theme.selection);
            }
            for (const auto &marker : view.markers) {
                const int low = std::max(marker.column, start);
                const int high = std::min(marker.column + static_cast<int>(marker.label.size()), end);
                if (low < high)
                    painter.fillRoundedRect({x(low) - 1.5, y + 2, x(high) - x(low) + 3, height - 4}, 3, theme.text.withAlpha(0.1));
            }
            if (pair) {
                for (const editor::TextRange &part : {pair->open, pair->close}) {
                    // Las llaves que van dentro del marcador no se resaltan: parecería una selección.
                    const bool marked = std::any_of(view.markers.begin(), view.markers.end(), [&](const auto &marker) {
                        return marker.column == view.column(part.start);
                    });
                    if (inView(part.start) && !marked)
                        box(view.column(part.start), view.column(part.end), y + 1, height - 2,
                            theme.text.withAlpha(0.22));
                }
            }
            // Después de la pareja de etiquetas, que si no oscurece la marca de la vista previa.
            std::vector<ui::RectF> marked;
            std::vector<ui::RectF> outlines;
            if (const auto found = m_marks.find(i); found != m_marks.end() && view.markers.empty()) {
                for (const Mark &mark : found->second) {
                    if (mark.to > length || text.compare(mark.from, mark.to - mark.from, mark.bytes) != 0)
                        continue;
                    box(mark.from, mark.to, y + 2, height - 4, theme.matchMark);
                    const int low = std::max(mark.from, start);
                    const int high = std::min(mark.to, end);
                    if (low < high)
                        marked.push_back({x(low), y + 2, x(std::min(high, length)) - x(low), height - 4});
                    if (low < high && mark.chosen)
                        outlines.push_back(marked.back());
                }
            }
            for (const auto &hit : hits) {
                const int low = std::max(hit.first, start);
                const int high = std::min(hit.second, end);
                if (low >= high)
                    continue;
                const ui::RectF rect{x(low), y + 2, x(std::min(high, length)) - x(low), height - 4};
                // En una línea muy larga, casi todas quedan fuera de la vista.
                const auto clip = painter.clipBounds();
                if (rect.x > clip.x + clip.width || rect.x + rect.width < clip.x)
                    continue;
                painter.fillRect(rect, theme.matchMark);
                marked.push_back(rect);
                if (isChosen(hit))
                    outlines.push_back(rect);
            }
            if (count == 1) {
                layout.draw(painter, {dx, y});
            } else {
                // La línea entera, corrida y recortada: así las tabulaciones caen donde se midieron.
                const double from = row == 0 ? left : x(start);
                painter.save();
                painter.clip({from, y, (isLast ? geometry().width : x(end)) - from, height});
                layout.draw(painter, {dx, y});
                painter.restore();
            }
            // Encima de la marca, el mismo texto de un solo color.
            if (!marked.empty()) {
                auto ink = lineLayout(i, scale, EditorTheme::matchInk());
                for (const ui::RectF &rect : marked) {
                    painter.save();
                    painter.clip(rect);
                    ink.draw(painter, {dx, y});
                    painter.restore();
                }
            }
            for (const ui::RectF &rect : outlines)
                painter.strokeRoundedRect({rect.x - 1.5, rect.y - 1.5, rect.width + 3, rect.height + 3}, 3, theme.matchOutline, 2);
            if (!m_preedit.empty() && i == composedStart.line)
                box(composedStart.column, composedStart.column + static_cast<int>(m_preedit.size()), y + height - 2, 1, theme.text);
            const auto isHere = [&](int column) { return column >= start && column < end; };
            if (hasFocus() && (m_caretVisible || !m_preedit.empty())) {
                for (auto index = current; index < after; ++index) {
                    const auto cursor = displayed(index).cursor;
                    if (inView(cursor) && isHere(view.column(cursor)))
                        painter.fillRect({x(view.column(cursor)), y, 1.5, height}, theme.text);
                }
            }
            // El foco está en el campo: este cursor se dibuja igualmente y sin parpadeo.
            if (previewed && isHere(view.column(*m_preview)))
                painter.fillRect({x(view.column(*m_preview)), y, 1.5, height}, theme.text);
        }
        if (LineGutter::isShown()) {
            // Desplazado en horizontal, el canal tapa el texto que pasa por debajo.
            if (scrolled > 0) {
                const ui::RectF gutter{scrolled, whole.y, left, whole.height};
                painter.fillRect(gutter, theme.background);
                if (currentRowTop)
                    painter.fillRect({scrolled, *currentRowTop, left, height}, theme.currentLine);
                if (previewed)
                    painter.fillRect(gutter, theme.selection.withAlpha(0.4));
            }
            LineGutter::draw(painter, i + 1, scrolled + left, rowTop(0), scale, m_zoom,
                             inView(m_preview ? *m_preview : caret()));
            drawFoldArrow(painter, i, rowTop(0), height);
        }
        if (!wraps() && layout.width() > m_widest) {
            m_widest = layout.width();
            grew = true;
        }
    }
    // El tamaño no se cambia mientras se pinta.
    if (grew) {
        post([this] { requestLayout(); });
    }
}

void CodeCanvas::reveal()
{
    const ui::RectF at = caretRect(caret());
    m_widest = std::max(m_widest, lineLayout(caret().line, modeOf(*this)).width());
    requestLayout();
    // Después de que el ScrollView conozca el tamaño nuevo.
    post([this, at, generation = m_documentGeneration] {
        if (generation != m_documentGeneration)
            return;
        m_scroll.ensureVisible({at.x - textLeft(), at.y - insetY, at.width + textLeft() + insetX, at.height + insetY + bottomInset});
    });
}

void CodeCanvas::select(editor::Selection next, bool keepX)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    current->setSelections({{next}, 0});
    if (!keepX)
        m_desiredX = -1;
    restartBlink();
    requestPaint();
    reveal();
    updateTextInput();
}

void CodeCanvas::moveTo(editor::TextPosition position, bool extend, bool keepX)
{
    select({position, extend ? selection().anchor : position}, keepX);
}

void CodeCanvas::moveVertically(int lines, bool extend)
{
    const auto [from, at] = place(selection().cursor);
    const double x = m_desiredX >= 0 ? m_desiredX : at;
    const int row = from + lines;
    editor::TextPosition target{0, 0};
    if (row >= rowCount())
        target = {lineCount() - 1, static_cast<int>(line(lineCount() - 1).size())};
    else if (row >= 0)
        target = positionInRow(row, x);
    moveTo(target, extend, true);
    m_desiredX = x;
}

editor::TextPosition CodeCanvas::previous(editor::TextPosition position, bool word) const
{
    if (position.column > 0) {
        const ui::EditableText text = segments(line(position.line));
        const auto column = static_cast<std::size_t>(position.column);
        return {position.line,
                static_cast<int>(word ? text.previousWordStart(column) : text.previousGrapheme(column))};
    }
    if (position.line == 0)
        return position;
    return {position.line - 1, static_cast<int>(line(position.line - 1).size())};
}

editor::TextPosition CodeCanvas::next(editor::TextPosition position, bool word) const
{
    const std::string current = line(position.line);
    const auto column = static_cast<std::size_t>(position.column);
    if (column < current.size()) {
        const ui::EditableText text = segments(current);
        return {position.line, static_cast<int>(word ? text.nextWordEnd(column) : text.nextGrapheme(column))};
    }
    if (position.line + 1 >= lineCount())
        return position;
    return {position.line + 1, 0};
}

void CodeCanvas::restartBlink()
{
    m_caretVisible = true;
    if (hasFocus())
        m_blink.start(std::chrono::milliseconds(500));
}

namespace {
/// El principio y el final de una selección.
std::pair<editor::TextPosition, editor::TextPosition> ordered(const editor::Selection &s)
{
    const bool forward = std::pair(s.anchor.line, s.anchor.column) <= std::pair(s.cursor.line, s.cursor.column);
    return forward ? std::pair(s.anchor, s.cursor) : std::pair(s.cursor, s.anchor);
}
}

CodeCanvas::~CodeCanvas() = default;

bool CodeCanvas::canSurround() const
{
    const auto *current = document();
    return current && m_preedit.empty() && current->canWrap();
}

SurroundField &CodeCanvas::surroundOverlay()
{
    if (!m_surroundField) {
        m_surroundField = window()->overlay()->addChild<SurroundField>();
        m_surroundField->onCheck = [this](const std::string &abbreviation) {
            const auto *current = document();
            return current ? current->checkWrap(abbreviation) : editor::WrapStatus::Unavailable;
        };
        m_surroundField->onCancel = [this] {
            m_surroundField->close();
            setFocus();
        };
        // Después de la tecla: la letra elegida no debe llegar a lo que se abre.
        m_surroundField->onTag = [this] {
            m_surroundField->close();
            setFocus();
            post([this] { surroundWithTag(); });
        };
        m_surroundField->onEmmet = [this] {
            m_surroundField->close();
            setFocus();
            post([this] { surroundWithEmmet(); });
        };
    }
    m_surroundField->setGeometry(window()->overlay()->localRect());
    return *m_surroundField;
}

ui::RectF CodeCanvas::selectionAnchor() const
{
    const auto [first, last] = ordered(selection());
    const ui::RectF start = caretRect(first);
    const ui::RectF end = caretRect(last);
    const ui::PointF top = mapToWindow({start.x, start.y});
    return {top.x, top.y, 1, mapToWindow({end.x, end.y + end.height}).y - top.y};
}

void CodeCanvas::surround()
{
    if (canSurround() && window())
        surroundOverlay().openChoice(selectionAnchor());
}

void CodeCanvas::surroundWithTag()
{
    auto *current = m_engine.document(m_id);
    if (!current || !current->beginTagWrap())
        return;
    setFocus();
    m_tagName = std::string();
    changed();
}

void CodeCanvas::showTagName(const std::string &name)
{
    auto *current = m_engine.document(m_id);
    if (!current)
        return;
    m_tagName = name;
    current->setTagWrapName(name);
    changed();
}

void CodeCanvas::typeTagName(const std::string &text)
{
    // Tras el nombre se pueden escribir atributos.
    if (m_tagName && text.find_first_of("<>\r\n") == std::string::npos)
        showTagName(*m_tagName + text);
}

bool CodeCanvas::tagWrapKey(const ui::KeyEvent &event)
{
    auto *current = m_engine.document(m_id);
    if (!current)
        return false;
    if (event.key == ui::key::Escape) {
        current->cancelTagWrap();
        m_tagName.reset();
        changed();
        return true;
    }
    if (event.key == ui::key::Return || event.key == ui::key::KeypadEnter || event.key == ui::key::Tab) {
        if (current->commitTagWrap() == editor::WrapStatus::Ok) {
            m_tagName.reset();
            changed();
        }
        return true;
    }
    if (event.key == ui::key::BackSpace) {
        std::string name = *m_tagName;
        // Se quita el carácter entero, no solo su último byte.
        while (!name.empty() && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80)
            name.pop_back();
        if (!name.empty())
            name.pop_back();
        showTagName(name);
        return true;
    }
    const bool command = event.modifiers & (ui::ControlModifier | ui::AltModifier);
    if (!command && !event.text.empty() && static_cast<unsigned char>(event.text[0]) >= 0x20
        && event.text[0] != 0x7f) {
        typeTagName(event.text);
        return true;
    }
    // Mayúsculas y otras teclas sin texto no terminan la etiqueta.
    if (!command && event.text.empty() && event.key != ui::key::Left && event.key != ui::key::Right
        && event.key != ui::key::Up && event.key != ui::key::Down && event.key != ui::key::Home
        && event.key != ui::key::End && event.key != ui::key::Delete)
        return true;
    finishTagWrap();
    return false;
}

void CodeCanvas::finishTagWrap()
{
    if (!m_tagName)
        return;
    m_tagName.reset();
    if (auto *current = m_engine.document(m_id)) {
        if (current->commitTagWrap() != editor::WrapStatus::Ok)
            current->cancelTagWrap();
        changed();
    }
}

void CodeCanvas::surroundWithEmmet()
{
    if (!canSurround() || !window())
        return;
    SurroundField &field = surroundOverlay();
    const editor::DocumentId id = m_id;
    const editor::Selection original = selection();
    m_surroundField->onAccept = [this, id, original](const std::string &abbreviation) {
        m_surroundField->close();
        setFocus();
        auto *current = m_engine.document(m_id);
        // Si el documento o la selección cambiaron, no se envuelve otra cosa.
        if (!current || m_id != id || !(selection() == original))
            return;
        if (current->wrapWithAbbreviation(abbreviation) == editor::WrapStatus::Ok) {
            m_lastAbbreviation = abbreviation;
            changed();
        }
    };
    field.open(selectionAnchor(), m_lastAbbreviation);
}

void CodeCanvas::selectionChanged()
{
    m_desiredX = -1;
    restartBlink();
    requestPaint();
    reveal();
    updateTextInput();
    if (onStateChanged)
        onStateChanged();
}

bool CodeCanvas::expandAbbreviation()
{
    editor::Document *current = m_engine.document(m_id);
    if (!current || !m_preedit.empty())
        return false;
    const editor::Indentation &indentation = current->indentation();
    const std::string indent = indentation.insertSpaces ? std::string(static_cast<std::size_t>(indentation.tabSize), ' ') : "\t";
    if (!current->expandAbbreviation(current->language(), indent))
        return false;
    changed();
    return true;
}

void CodeCanvas::changed()
{
    selectionChanged();
    if (onChange)
        onChange();
}

void CodeCanvas::setZoom(double zoom)
{
    m_zoom = std::clamp(zoom, 0.6, 2.4);
    m_widest = 0;
    selectionChanged();
}

void CodeCanvas::insert(const std::string &text)
{
    editor::Document *current = m_engine.document(m_id);
    if (current && current->insertText(text))
        changed();
    else if (current)
        selectionChanged();
}

void CodeCanvas::erase(bool backward, bool word)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    bool done = false;
    if (word) {
        done = current->erase(backward, true);
    } else {
        std::vector<editor::TextPosition> targets;
        for (const auto &item : current->selections().items)
            targets.push_back(backward ? previous(item.cursor, false) : next(item.cursor, false));
        done = current->eraseToAll(targets, backward);
    }
    if (done)
        changed();
    else
        selectionChanged();
}

bool CodeCanvas::copy()
{
    if (!document())
        return false;
    const auto lines = document()->lineClipboardText();
    if (lines.empty()) {
        const auto text = document()->clipboardText();
        if (text.empty())
            return false;
        ui::Clipboard::setText(text);
        return true;
    }
    ui::MimeData data;
    data.setText(lines);
    data.setData(kWholeLines, "1");
    ui::Clipboard::setMimeData(data);
    return true;
}

void CodeCanvas::paste()
{
    const auto *current = document();
    if (!current)
        return;
    auto receive = [this, id = m_id, generation = m_documentGeneration, revision = current->revision(),
                    selections = current->selections(), alive = std::weak_ptr<bool>(m_alive)](std::string text) {
        if (alive.expired() || id != m_id || generation != m_documentGeneration || text.empty())
            return;
        const auto *target = document();
        if (!target || target->revision() != revision || target->selections() != selections)
            return;
        const auto types = ui::Clipboard::mimeTypes();
        if (std::find(types.begin(), types.end(), kWholeLines) == types.end())
            insert(text);
        else if (m_engine.document(m_id)->pasteLines(text))
            changed();
    };
    ui::Clipboard::requestText([receive = std::move(receive)](std::string text) {
        // La entrega se difiere también cuando el portapapeles puede responder en la misma llamada.
        cutefish::base::EventLoop::current()->post([receive, text = std::move(text)] { receive(text); });
    });
}

bool CodeCanvas::keyPress(const ui::KeyEvent &event)
{
    // Los atajos de la ventana y las teclas de Ctrl o Mayús solas pasan antes por aquí y no son usar el editor:
    // Ctrl+Mayús+F necesita la carpeta señalada en la barra.
    const bool editorKey = (!event.text.empty() && static_cast<unsigned char>(event.text[0]) >= 0x20)
        || (event.key >= ui::key::BackSpace && event.key <= ui::key::PageDown + 1) || event.key == ui::key::Delete;
    if (onUserInput && editorKey && !(event.modifiers & (ui::ControlModifier | ui::AltModifier | ui::SuperModifier)))
        onUserInput();
    if (m_tagName && tagWrapKey(event))
        return true;
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return false;
    const bool shift = event.modifiers & ui::ShiftModifier;
    const bool control = event.modifiers & ui::ControlModifier;
    const bool command = event.modifiers & (ui::ControlModifier | ui::AltModifier | ui::SuperModifier);
    const editor::Selection s = selection();
    const int page = std::max(1, static_cast<int>(m_scroll.geometry().height
                                                  / CodeLayout::lineHeight(modeOf(*this), m_zoom)) - 1);
    const editor::TextPosition last{lineCount() - 1, static_cast<int>(line(lineCount() - 1).size())};

    if (control && (event.modifiers & ui::AltModifier) && !shift && !(event.modifiers & ui::SuperModifier)
        && event.key == ui::key::letter('e'))
        return expandAbbreviation();

    if (control && !(event.modifiers & (ui::AltModifier | ui::SuperModifier))) {
        switch (event.key) {
        case ui::key::letter('a'):
            select({last, {0, 0}});
            return true;
        case ui::key::letter('c'):
            copy();
            return true;
        case ui::key::letter('x'):
            if (copy()) {
                if (current->eraseLines())
                    changed();
                else
                    insert("");
            }
            return true;
        case ui::key::letter('d'):
            if (m_preedit.empty() && current->selectNextOccurrence())
                selectionChanged();
            return true;
        case ui::key::letter('m'):
            if (m_preedit.empty() && current->jumpToMatchingPair())
                selectionChanged();
            return true;
        case ui::key::letter('v'):
            paste();
            return true;
        case '+':
        case '=':
            setZoom(m_zoom + 0.15);
            return true;
        case '-':
            setZoom(m_zoom - 0.15);
            return true;
        case '0':
            setZoom(1);
            return true;
        case ui::key::letter('z'):
            if (shift ? current->redo() : current->undo())
                changed();
            return true;
        case ui::key::letter('y'):
            if (current->redo())
                changed();
            return true;
        default:
            break;
        }
    }

    switch (event.key) {
    case ui::key::Left:
        moveTo(!shift && !control && s.cursor != s.anchor ? startOf(s)
                                                          : current->skipFold(previous(s.cursor, control), false),
               shift);
        return true;
    case ui::key::Right:
        moveTo(!shift && !control && s.cursor != s.anchor ? endOf(s)
                                                          : current->skipFold(next(s.cursor, control), true),
               shift);
        return true;
    case ui::key::Up:
        moveVertically(-1, shift);
        return true;
    case ui::key::Down:
        moveVertically(1, shift);
        return true;
    case ui::key::PageUp:
        moveVertically(-page, shift);
        return true;
    case ui::key::PageDown:
        moveVertically(page, shift);
        return true;
    case ui::key::Home:
        moveTo(control ? editor::TextPosition{0, 0} : editor::TextPosition{visibleStart(s.cursor.line), 0}, shift);
        return true;
    case ui::key::End:
    {
        const int end = current->viewEnd(s.cursor.line);
        moveTo(control ? last : editor::TextPosition{end, static_cast<int>(line(end).size())}, shift);
    }
        return true;
    case ui::key::BackSpace:
        erase(true, control);
        return true;
    case ui::key::Delete:
        erase(false, control);
        return true;
    case ui::key::Return:
    case ui::key::KeypadEnter:
        if (current->insertNewline(true))
            changed();
        return true;
    case ui::key::Tab:
        // Como en Sublime Text: con una abreviatura válida antes del cursor, Tab la expande; si no, sangra.
        if (!shift && expandAbbreviation())
            return true;
        if (current->indent(shift))
            changed();
        return true;
    case ui::key::Escape:
        if (onEscape && m_preedit.empty()) {
            onEscape();
            return true;
        }
        // Escape con la paleta abierta solo la cierra: no toca el cursor ni la selección.
        if (dismissPalette && dismissPalette())
            return true;
        m_preedit.clear();
        current->keepPrimary();
        selectionChanged();
        return true;
    default:
        break;
    }
    // Lo demás con Ctrl, Alt o Super es un atajo de la ventana.
    if (command || event.text.empty() || static_cast<unsigned char>(event.text[0]) < 0x20
        || event.text[0] == 0x7f)
        return false;
    // Pegar y confirmar una composición no pasan por aquí: esto es la tecla.
    if (!m_preedit.empty())
        insert(event.text);
    else if (current->typeText(event.text))
        changed();
    else
        selectionChanged();
    return true;
}

ui::TextInputState CodeCanvas::textInputState() const
{
    ui::TextInputState state;
    const editor::Selection s = selection();
    const std::string current = line(s.cursor.line);
    // Basta la línea del cursor, recortada alrededor de él por caracteres.
    std::size_t from = s.cursor.column > 1000 ? s.cursor.column - 1000 : 0;
    while (from > 0 && (static_cast<unsigned char>(current[from]) & 0xC0) == 0x80)
        --from;
    std::size_t to = std::min(current.size(), from + 2000);
    while (to < current.size() && to > 0 && (static_cast<unsigned char>(current[to]) & 0xC0) == 0x80)
        --to;
    state.surroundingText = current.substr(from, to - from);
    state.cursor = s.cursor.column - from;
    state.anchor = s.anchor.line == s.cursor.line
        ? std::clamp<std::size_t>(s.anchor.column, from, to) - from
        : state.cursor;
    const ui::RectF at = caretRect(caret());
    const ui::PointF origin = mapToWindow({at.x, at.y});
    state.cursorRectangle = {origin.x, origin.y, 1, at.height};
    return state;
}

void CodeCanvas::textInput(const ui::TextInputEvent &event)
{
    // Lo que confirma el método de entrada también escribe la etiqueta.
    if (m_tagName) {
        typeTagName(event.commit);
        return;
    }
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    m_preedit.clear();
    const bool contextual = event.deleteBefore || event.deleteAfter;
    if (contextual) {
        current->keepPrimary();
        const auto cursor = selection().cursor;
        const auto size = line(cursor.line).size();
        const auto beforeCount = std::min<std::size_t>(cursor.column, event.deleteBefore);
        const auto afterCount = std::min<std::size_t>(size - cursor.column, event.deleteAfter);
        const editor::TextPosition from{cursor.line, cursor.column - static_cast<int>(beforeCount)};
        const editor::TextPosition to{cursor.line, cursor.column + static_cast<int>(afterCount)};
        current->setSelections({{{to, from}}, 0});
    }
    if (m_preedit.empty() && !event.preedit.empty() && !current->folds().empty()) {
        const int first = current->viewStart(current->selections().items[0].cursor.line);
        for (const auto &marker : editor::viewLine(*current, first).markers)
            current->unfold(marker.anchor);
    }
    const bool edited = (contextual || !event.commit.empty()) && current->insertText(event.commit);
    m_preedit = event.preedit;
    m_preeditCursor = event.preeditCursorBegin;
    if (edited)
        changed();
    else
        selectionChanged();
}

void CodeCanvas::drawFoldArrow(ui::Painter &painter, int line, double top, double height) const
{
    if (m_searchPreview)
        return;
    const auto *current = document();
    // Componiendo, las columnas del motor solo valen antes de la línea que se escribe.
    if (!current || (!m_preedit.empty() && line >= startOf(selection()).line))
        return;
    const auto &folds = current->folds();
    const bool folded = std::any_of(folds.begin(), folds.end(),
                                    [&](const editor::Fold &fold) { return fold.anchor.line == line; });
    if (!folded && !(m_gutterHovered && current->foldableAt(line)))
        return;
    // Entre el número y el texto: la de lo plegado, siempre; las demás, con el ratón en el margen.
    const double x = m_scroll.scrollPosition().x + textLeft() - LineGutter::padding / 2;
    const double y = top + height / 2;
    ui::Path path;
    if (folded) {
        path.moveTo({x - 2.5, y - 4});
        path.lineTo({x + 3.5, y});
        path.lineTo({x - 2.5, y + 4});
    } else {
        path.moveTo({x - 4, y - 2.5});
        path.lineTo({x + 4, y - 2.5});
        path.lineTo({x, y + 3.5});
    }
    path.lineTo(folded ? ui::PointF{x - 2.5, y - 4} : ui::PointF{x - 4, y - 2.5});
    const EditorTheme theme = EditorTheme::current();
    painter.fillPath(path, folded ? theme.text : theme.gutterText);
}

void CodeCanvas::foldsChanged()
{
    requestLayout();
    requestPaint();
    updateTextInput();
}

void CodeCanvas::foldBlock()
{
    if (m_searchPreview)
        return;
    auto *current = m_engine.document(m_id);
    if (current && m_preedit.empty() && current->foldAtCursor()) {
        foldsChanged();
        selectionChanged();
    }
}

void CodeCanvas::unfoldBlock()
{
    auto *current = m_engine.document(m_id);
    if (current && m_preedit.empty() && current->unfoldAtCursor()) {
        foldsChanged();
        selectionChanged();
    }
}

bool CodeCanvas::clickFold(ui::PointF point)
{
    auto *current = m_engine.document(m_id);
    const double height = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    const int row = static_cast<int>(std::floor((point.y - insetY) / height));
    if (!current || row < 0 || row >= rowCount())
        return false;
    const editor::RowMap *map = rows();
    const int start = map ? map->rowAt(row).line : row;
    const double scrolled = m_scroll.scrollPosition().x;
    if (LineGutter::isShown() && point.x - scrolled < textLeft()) {
        if (point.x - scrolled < textLeft() - LineGutter::padding || firstRow(start) != row
            || !current->toggleFold(start))
            return false;
        foldsChanged();
        return true;
    }
    const auto found = markerAt(point);
    if (!found)
        return false;
    const auto &[view, marker] = *found;
    const editor::TextPosition target = view.position(marker.column);
    current->unfold(marker.anchor);
    foldsChanged();
    select({target, target});
    return true;
}

std::optional<std::pair<editor::ViewLine, editor::ViewLine::Marker>> CodeCanvas::markerAt(ui::PointF point) const
{
    const double height = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    const int row = static_cast<int>(std::floor((point.y - insetY) / height));
    if (row < 0 || row >= rowCount())
        return std::nullopt;
    const editor::RowMap *map = rows();
    const int start = map ? map->rowAt(row).line : row;
    const editor::ViewLine view = viewAt(start);
    if (view.markers.empty())
        return std::nullopt;
    const auto layout = lineLayout(start, modeOf(*this));
    const std::vector<int> starts = breaks(start, layout);
    const int index = std::min(row - firstRow(start), static_cast<int>(starts.size()) - 1);
    const double x = point.x - textLeft() - shift(index, starts, layout, view.text);
    for (const auto &marker : view.markers) {
        const int end = marker.column + static_cast<int>(marker.label.size());
        // «...» mide pocos puntos en la letra de Cutefish: se admite un margen al apuntar.
        if (marker.column >= starts[static_cast<std::size_t>(index)] && x >= layout.cursorToX(marker.column) - 4
            && x <= layout.cursorToX(end) + 4)
            return std::make_pair(view, marker);
    }
    return std::nullopt;
}

// Mano donde un clic pliega o despliega, flecha en el resto del margen y cursor de texto en el código.
void CodeCanvas::updatePointer(ui::PointF point)
{
    const double x = point.x - m_scroll.scrollPosition().x;
    if (!LineGutter::isShown() || x >= textLeft()) {
        setCursorShape(markerAt(point) ? ui::CursorShape::Pointer : ui::CursorShape::Text);
        return;
    }
    setCursorShape(onFoldArrow(point) ? ui::CursorShape::Pointer : ui::CursorShape::Default);
}

bool CodeCanvas::onFoldArrow(ui::PointF point) const
{
    if (m_searchPreview)
        return false;
    const auto *current = document();
    const double height = CodeLayout::lineHeight(modeOf(*this), m_zoom);
    const int row = static_cast<int>(std::floor((point.y - insetY) / height));
    if (!current || point.x - m_scroll.scrollPosition().x < textLeft() - LineGutter::padding || row < 0
        || row >= rowCount())
        return false;
    const editor::RowMap *map = rows();
    const int start = map ? map->rowAt(row).line : row;
    if (firstRow(start) != row)
        return false;
    const auto &folds = current->folds();
    return current->foldableAt(start)
        || std::any_of(folds.begin(), folds.end(),
                       [&](const editor::Fold &fold) { return fold.anchor.line == start; });
}

void CodeCanvas::hoverGutter(bool inside)
{
    if (inside == m_gutterHovered)
        return;
    m_gutterHovered = inside;
    requestPaint();
}

void CodeCanvas::hoverMove(const ui::PointerEvent &event)
{
    updatePointer(event.position);
    hoverGutter(LineGutter::isShown() && event.position.x - m_scroll.scrollPosition().x < textLeft());
}

void CodeCanvas::hoverChanged()
{
    if (!isHovered())
        hoverGutter(false);
}

void CodeCanvas::pointerPress(const ui::PointerEvent &event)
{
    if (onUserInput)
        onUserInput();
    finishTagWrap();
    // El clic cae donde se ve: la vista previa se descarta sin devolver el desplazamiento.
    endPreview(false);
    if (dismissPalette)
        dismissPalette();
    setFocus(ui::FocusReason::Mouse);
    if (event.button != ui::MouseButton::Left)
        return;
    if (m_preedit.empty() && clickFold(event.position)) {
        m_dragging = false;
        return;
    }
    // Un clic en el canal solo da el foco: no mueve el cursor.
    if (LineGutter::isShown()
        && event.position.x - m_scroll.scrollPosition().x < textLeft() - LineGutter::padding / 2)
        return;
    m_preedit.clear();
    m_dragging = false;
    const editor::TextPosition hit = positionAt(event.position);
    if (event.modifiers & ui::ControlModifier) {
        auto *current = m_engine.document(m_id);
        if (current && current->toggleCaret(hit))
            selectionChanged();
        return;
    }
    const std::string current = line(hit.line);
    if (event.clickCount == 2) {
        const auto [first, last] = segments(current).wordAt(hit.column);
        select({{hit.line, static_cast<int>(last)}, {hit.line, static_cast<int>(first)}});
    } else if (event.clickCount >= 3) {
        const int tail = document() ? document()->viewEnd(hit.line) : hit.line;
        select({next({tail, static_cast<int>(line(tail).size())}, false), {visibleStart(hit.line), 0}});
    } else {
        m_dragging = true;
        moveTo(hit, event.modifiers & ui::ShiftModifier);
    }
}

void CodeCanvas::pointerMove(const ui::PointerEvent &event)
{
    if (m_dragging)
        moveTo(positionAt(event.position), true);
}

void CodeCanvas::pointerRelease(const ui::PointerEvent &)
{
    m_dragging = false;
}

void CodeCanvas::focusIn(ui::FocusReason)
{
    restartBlink();
    requestPaint();
}

void CodeCanvas::focusOut()
{
    finishTagWrap();
    m_blink.stop();
    m_preedit.clear();
    m_dragging = false;
    requestPaint();
}
