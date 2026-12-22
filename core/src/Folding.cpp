#include "editor/Document.hpp"
#include "editor/ViewLine.hpp"

#include <algorithm>
#include <utility>

namespace editor {
namespace {

bool less(TextPosition a, TextPosition b)
{
    return std::pair(a.line, a.column) < std::pair(b.line, b.column);
}

bool inside(const TextRange &range, TextPosition position)
{
    return less(range.start, position) && less(position, range.end);
}

}

const std::vector<Fold> &Document::folds() const
{
    if (m_foldsRevision == m_revision && m_foldsVersion == m_foldVersion && m_foldsLanguage == language())
        return m_folds;
    std::vector<Fold> found;
    for (const TextPosition &anchor : m_folded) {
        if (auto fold = foldFrom(anchor))
            found.push_back(*fold);
    }
    std::sort(found.begin(), found.end(),
              [](const Fold &a, const Fold &b) { return less(a.hidden.start, b.hidden.start); });
    m_folds.clear();
    for (const Fold &fold : found) {
        if (m_folds.empty() || !less(fold.hidden.start, m_folds.back().hidden.end))
            m_folds.push_back(fold);
    }
    m_foldsRevision = m_revision;
    m_foldsVersion = m_foldVersion;
    m_foldsLanguage = language();
    return m_folds;
}

bool Document::toggleFold(int line)
{
    if (line < 0 || line >= m_buffer.lineCount())
        return false;
    for (const Fold &fold : folds()) {
        if (fold.anchor.line == line)
            return unfold(fold.anchor);
    }
    const auto fold = foldableAt(line);
    if (!fold)
        return false;
    for (const Selection &item : m_selections.items) {
        const bool empty = item.cursor == item.anchor;
        const TextRange range = less(item.anchor, item.cursor) ? TextRange{item.anchor, item.cursor}
                                                               : TextRange{item.cursor, item.anchor};
        const bool hidden = empty ? inside(fold->hidden, item.cursor)
                                  : less(range.start, fold->hidden.end) && less(fold->hidden.start, range.end)
                                        && (inside(fold->hidden, range.start) || inside(fold->hidden, range.end));
        if (!hidden)
            continue;
        // Un único cursor se lleva a la apertura; selecciones y cursores secundarios se quedan a la vista.
        if (!empty || m_selections.items.size() > 1)
            return false;
        m_selections.items.front() = {fold->hidden.start, fold->hidden.start};
        m_undo.seal();
    }
    m_folded.push_back(fold->anchor);
    foldsChanged();
    return true;
}

bool Document::unfold(TextPosition anchor)
{
    const auto found = std::find(m_folded.begin(), m_folded.end(), anchor);
    if (found == m_folded.end())
        return false;
    m_folded.erase(found);
    foldsChanged();
    return true;
}

bool Document::foldAtCursor()
{
    // Más atrás no se busca, para no recorrer un archivo enorme.
    constexpr int linesBack = 5000;
    const TextPosition caret = m_selections.items[m_selections.primary].cursor;
    for (int line = caret.line; line >= std::max(0, caret.line - linesBack); --line) {
        const auto fold = foldableAt(line);
        if (!fold || std::find(m_folded.begin(), m_folded.end(), fold->anchor) != m_folded.end())
            continue;
        if (line == caret.line || (less(fold->hidden.start, caret) && !less(fold->hidden.end, caret)))
            return toggleFold(line);
    }
    return false;
}

bool Document::unfoldAtCursor()
{
    const int line = viewStart(m_selections.items[m_selections.primary].cursor.line);
    const int last = viewEnd(line);
    for (const Fold &fold : folds()) {
        if (fold.hidden.start.line >= line && fold.hidden.start.line <= last)
            return unfold(fold.anchor);
    }
    return false;
}

void Document::restoreFolds(const std::vector<std::pair<TextPosition, std::string>> &previous)
{
    // Más lejos no se busca: un cambio así ya es otro archivo.
    constexpr int reach = 5000;
    for (const auto &[anchor, text] : previous) {
        for (int distance = 0; distance <= reach; ++distance) {
            bool found = false;
            for (const int line : {anchor.line - distance, anchor.line + distance}) {
                const TextPosition moved{line, anchor.column};
                if (line >= 0 && line < m_buffer.lineCount() && m_buffer.line(line) == text && foldFrom(moved)
                    && std::find(m_folded.begin(), m_folded.end(), moved) == m_folded.end()) {
                    m_folded.push_back(moved);
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
    }
    if (!m_folded.empty())
        foldsChanged();
}

bool Document::reveal(TextPosition position)
{
    bool changed = false;
    // También las interiores: al abrir la exterior seguirían escondiendo la posición.
    for (std::size_t i = 0; i < m_folded.size();) {
        const auto fold = foldFrom(m_folded[i]);
        if (fold && inside(fold->hidden, position)) {
            m_folded.erase(m_folded.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
        } else {
            ++i;
        }
    }
    if (changed)
        foldsChanged();
    return changed;
}

void Document::previewReveal(TextPosition position)
{
    if (!m_foldPreview) {
        m_foldPreview = m_folded;
    } else if (m_folded != *m_foldPreview) {
        m_folded = *m_foldPreview;
        foldsChanged();
    }
    reveal(position);
}

void Document::endFoldPreview()
{
    if (m_foldPreview && m_folded != *m_foldPreview) {
        m_folded = *m_foldPreview;
        foldsChanged();
    }
    m_foldPreview.reset();
}

TextPosition Document::skipFold(TextPosition position, bool forward) const
{
    for (const Fold &fold : folds()) {
        if (inside(fold.hidden, position))
            return forward ? fold.hidden.end : fold.hidden.start;
    }
    return position;
}

int Document::viewStart(int line) const
{
    const auto &all = folds();
    for (auto fold = all.rbegin(); fold != all.rend(); ++fold) {
        if (fold->hidden.start.line < line && line <= fold->hidden.end.line)
            line = fold->hidden.start.line;
    }
    return line;
}

int Document::viewEnd(int line) const
{
    line = viewStart(line);
    for (const Fold &fold : folds()) {
        if (fold.hidden.start.line == line)
            line = fold.hidden.end.line;
    }
    return line;
}

bool Document::revealInstead(const std::vector<Replacement> &changes)
{
    if (m_folded.empty())
        return false;
    std::vector<TextPosition> touched;
    for (const Fold &fold : folds()) {
        for (const Replacement &change : changes) {
            const TextRange &range = change.range;
            const bool whole = !less(fold.hidden.start, range.start) && !less(range.end, fold.hidden.end);
            const bool partly = less(range.start, fold.hidden.end) && less(fold.hidden.start, range.end);
            if (partly && !whole) {
                touched.push_back(fold.anchor);
                break;
            }
        }
    }
    for (const TextPosition &anchor : touched)
        unfold(anchor);
    return !touched.empty();
}

void Document::revealSelections()
{
    if (m_folded.empty())
        return;
    for (const Selection &item : m_selections.items) {
        reveal(item.cursor);
        reveal(item.anchor);
    }
}

int ViewLine::column(TextPosition position) const
{
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const Piece &piece = pieces[i];
        if (position.line == piece.line && position.column >= piece.from && position.column <= piece.to)
            return piece.column + position.column - piece.from;
        // Lo escondido queda entre este trozo y el siguiente.
        if (i < markers.size() && less({piece.line, piece.to}, position)
            && less(position, {pieces[i + 1].line, pieces[i + 1].from}))
            return markers[i].column;
    }
    return less(position, {pieces.front().line, pieces.front().from}) ? 0 : static_cast<int>(text.size());
}

TextPosition ViewLine::position(int column) const
{
    column = std::clamp(column, 0, static_cast<int>(text.size()));
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const Piece &piece = pieces[i];
        const int end = piece.column + piece.to - piece.from;
        if (column <= end)
            return {piece.line, piece.from + std::max(0, column - piece.column)};
        if (i < markers.size() && column < pieces[i + 1].column) {
            if (column - end <= pieces[i + 1].column - column)
                return {piece.line, piece.to};
            return {pieces[i + 1].line, pieces[i + 1].from};
        }
    }
    return {pieces.back().line, pieces.back().to};
}

ViewLine viewLine(const Document &document, int line)
{
    ViewLine view;
    line = document.viewStart(line);
    int from = 0;
    const auto add = [&](int to) {
        const std::string &source = document.buffer().line(line);
        const int column = static_cast<int>(view.text.size());
        view.pieces.push_back({column, line, from, to});
        view.text.append(source, static_cast<std::size_t>(from), static_cast<std::size_t>(to - from));
        for (const SyntaxSpan &span : document.syntaxSpans(line)) {
            const int start = std::max(span.start, from);
            const int end = std::min(span.start + span.length, to);
            if (start < end)
                view.spans.push_back({column + start - from, end - start, span.style});
        }
    };
    for (const Fold &fold : document.folds()) {
        if (fold.hidden.start.line != line || fold.hidden.start.column < from)
            continue;
        add(fold.hidden.start.column);
        const int column = static_cast<int>(view.text.size());
        view.markers.push_back({column, fold.label, fold.anchor});
        view.text += fold.label;
        view.spans.push_back({column, static_cast<int>(fold.label.size()),
                              static_cast<std::uint32_t>(SyntaxStyle::Comment)});
        line = fold.hidden.end.line;
        from = fold.hidden.end.column;
    }
    add(static_cast<int>(document.buffer().line(line).size()));
    return view;
}

}
