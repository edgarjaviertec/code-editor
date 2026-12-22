#include "editor/RowMap.hpp"
#include "editor/Document.hpp"

#include <algorithm>

namespace editor {

std::vector<int> wrapColumns(std::string_view line, const std::function<int(int from)> &fit)
{
    std::vector<int> starts{0};
    const int size = static_cast<int>(line.size());
    const auto isSpace = [&](int at) { return line[static_cast<std::size_t>(at)] == ' ' || line[static_cast<std::size_t>(at)] == '\t'; };
    int from = 0;
    while (from < size) {
        int end = std::min(fit(from), size);
        // Una fila avanza al menos un carácter, aunque no quepa.
        if (end <= from) {
            end = from + 1;
            while (end < size && (static_cast<unsigned char>(line[static_cast<std::size_t>(end)]) & 0xC0) == 0x80)
                ++end;
        }
        if (end >= size)
            break;
        if (isSpace(end)) {
            while (end < size && isSpace(end))
                ++end;
        } else {
            int space = end;
            while (space > from && !isSpace(space - 1))
                --space;
            // No deja una fila solo con la sangría delante de una palabra larga.
            int text = from;
            while (text < space && isSpace(text))
                ++text;
            if (text < space)
                end = space;
        }
        if (end >= size)
            break;
        starts.push_back(end);
        from = end;
    }
    return starts;
}

void RowMap::reset(int lines)
{
    m_rows.assign(static_cast<std::size_t>(std::max(lines, 0)), 0);
    m_stale = true;
    rebuild();
}

void RowMap::sync(const Document &document)
{
    const bool folded = m_foldVersion != document.foldVersion();
    const bool edited = m_revision != document.revision();
    followText(document);
    if (folded)
        reset(lineCount());
    m_foldVersion = document.foldVersion();
    m_revision = document.revision();
    if (document.folds().empty() || (!folded && !edited && !m_stale))
        return;
    m_stale = false;
    bool changed = false;
    for (const Fold &fold : document.folds()) {
        const int start = document.viewStart(fold.hidden.start.line);
        // La fila visible junta texto de varias líneas: cualquier edición puede cambiarla.
        if (edited && !folded && m_rows[static_cast<std::size_t>(start)] != 0) {
            m_rows[static_cast<std::size_t>(start)] = 0;
            changed = true;
        }
        for (int line = fold.hidden.start.line + 1; line <= fold.hidden.end.line; ++line) {
            if (m_rows[static_cast<std::size_t>(line)] != -1) {
                m_rows[static_cast<std::size_t>(line)] = -1;
                changed = true;
            }
        }
    }
    if (changed)
        rebuild();
}

void RowMap::followText(const Document &document)
{
    const auto changes = document.lineChangesSince(m_changes);
    m_changes = document.lineChangeCount();
    const int lines = document.buffer().lineCount();
    if (!changes) {
        reset(lines);
        return;
    }
    if (changes->empty()) {
        if (lines != lineCount())
            reset(lines);
        return;
    }
    for (const LineChange &change : *changes) {
        const auto first = static_cast<std::size_t>(change.first);
        if (first + static_cast<std::size_t>(change.removed) > m_rows.size()) {
            reset(lines);
            return;
        }
        m_rows.erase(m_rows.begin() + change.first, m_rows.begin() + change.first + change.removed);
        m_rows.insert(m_rows.begin() + change.first, static_cast<std::size_t>(change.added), 0);
    }
    if (lines != lineCount())
        reset(lines);
    else
        rebuild();
}

void RowMap::rebuild()
{
    const std::size_t size = m_rows.size();
    m_sums.assign(size + 1, 0);
    for (std::size_t i = 1; i <= size; ++i) {
        m_sums[i] += rows(static_cast<int>(i - 1));
        const std::size_t parent = i + (i & (~i + 1));
        if (parent <= size)
            m_sums[parent] += m_sums[i];
    }
}

int RowMap::rowCount() const
{
    return firstRow(lineCount());
}

void RowMap::setRows(int line, int rows)
{
    if (m_rows[static_cast<std::size_t>(line)] == -1)
        return;
    const int delta = std::max(1, rows) - this->rows(line);
    m_rows[static_cast<std::size_t>(line)] = std::max(1, rows);
    for (auto i = static_cast<std::size_t>(line) + 1; delta && i < m_sums.size(); i += i & (~i + 1))
        m_sums[i] += delta;
}

int RowMap::rows(int line) const
{
    const int rows = m_rows[static_cast<std::size_t>(line)];
    return rows < 0 ? 0 : std::max(1, rows);
}

int RowMap::firstRow(int line) const
{
    int sum = 0;
    for (auto i = static_cast<std::size_t>(std::clamp(line, 0, lineCount())); i > 0; i -= i & (~i + 1))
        sum += m_sums[i];
    return sum;
}

RowMap::Row RowMap::rowAt(int row) const
{
    if (m_rows.empty())
        return {0, 0};
    row = std::clamp(row, 0, rowCount() - 1);
    std::size_t line = 0;
    int left = row;
    std::size_t step = 1;
    while (step * 2 <= m_rows.size())
        step *= 2;
    for (; step; step /= 2) {
        if (line + step <= m_rows.size() && m_sums[line + step] <= left) {
            line += step;
            left -= m_sums[line];
        }
    }
    return {static_cast<int>(line), left};
}

}
