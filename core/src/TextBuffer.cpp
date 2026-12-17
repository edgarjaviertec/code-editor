// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/TextBuffer.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace editor {
namespace {

std::vector<std::string> splitAtNewlines(std::string_view text)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t newline = text.find('\n', start);
        if (newline == std::string_view::npos) {
            lines.emplace_back(text.substr(start));
            return lines;
        }
        lines.emplace_back(text.substr(start, newline - start));
        start = newline + 1;
    }
}

bool before(const TextPosition &a, const TextPosition &b)
{
    return a.line < b.line || (a.line == b.line && a.column < b.column);
}

}

void TextBuffer::setText(std::string_view text)
{
    m_lines = splitAtNewlines(text);
    m_byteSize = text.size();
}

int TextBuffer::lineCount() const
{
    return static_cast<int>(m_lines.size());
}

const std::string &TextBuffer::line(int index) const
{
    return m_lines[static_cast<std::size_t>(index)];
}

std::string TextBuffer::text(const TextRange &range) const
{
    TextPosition start = clamp(range.start);
    TextPosition end = clamp(range.end);
    if (before(end, start))
        std::swap(start, end);

    const std::string &first = line(start.line);
    if (start.line == end.line)
        return first.substr(static_cast<std::size_t>(start.column),
                            static_cast<std::size_t>(end.column - start.column));
    std::string result = first.substr(static_cast<std::size_t>(start.column));
    for (int i = start.line + 1; i < end.line; ++i) {
        result += '\n';
        result += line(i);
    }
    result += '\n';
    result.append(line(end.line), 0, static_cast<std::size_t>(end.column));
    return result;
}

TextPosition TextBuffer::clamp(const TextPosition &p) const
{
    if (p.line < 0)
        return {0, 0};
    if (p.line >= lineCount())
        return {lineCount() - 1, static_cast<int>(m_lines.back().size())};
    const std::string &text = line(p.line);
    int column = std::clamp(p.column, 0, static_cast<int>(text.size()));
    while (column > 0 && column < static_cast<int>(text.size())
           && (static_cast<unsigned char>(text[column]) & 0xC0) == 0x80)
        --column;
    return {p.line, column};
}

TextPosition TextBuffer::endOf(const TextPosition &p, std::string_view text)
{
    const std::size_t last = text.rfind('\n');
    if (last == std::string_view::npos)
        return {p.line, p.column + static_cast<int>(text.size())};
    const auto breaks = std::count(text.begin(), text.end(), '\n');
    return {p.line + static_cast<int>(breaks), static_cast<int>(text.size() - last - 1)};
}

TextPosition TextBuffer::insert(const TextPosition &p, std::string_view text)
{
    const TextPosition at = clamp(p);
    if (text.empty())
        return at;

    std::string &first = m_lines[static_cast<std::size_t>(at.line)];
    if (text.find('\n') == std::string_view::npos) {
        const int size = static_cast<int>(text.size());
        first.insert(static_cast<std::size_t>(at.column), text);
        m_byteSize += text.size();
        return {at.line, at.column + size};
    }

    // Copiar antes de modificar: text puede apuntar a una línea del búfer.
    std::vector<std::string> pieces = splitAtNewlines(text);
    const TextPosition result{at.line + static_cast<int>(pieces.size()) - 1,
                              static_cast<int>(pieces.back().size())};
    pieces.back() += first.substr(static_cast<std::size_t>(at.column));
    first.resize(static_cast<std::size_t>(at.column));
    first += pieces.front();
    m_lines.insert(m_lines.begin() + at.line + 1, std::make_move_iterator(pieces.begin() + 1),
                   std::make_move_iterator(pieces.end()));
    m_byteSize += text.size();
    return result;
}

void TextBuffer::remove(const TextRange &range)
{
    TextPosition start = clamp(range.start);
    TextPosition end = clamp(range.end);
    if (before(end, start))
        std::swap(start, end);

    std::string &first = m_lines[static_cast<std::size_t>(start.line)];
    if (start.line == end.line) {
        const auto size = static_cast<std::size_t>(end.column - start.column);
        first.erase(static_cast<std::size_t>(start.column), size);
        m_byteSize -= size;
        return;
    }
    // El intervalo contiene también los LF que separan las líneas eliminadas.
    auto removed = first.size() - start.column + end.column + (end.line - start.line);
    for (int i = start.line + 1; i < end.line; ++i)
        removed += line(i).size();
    first.resize(static_cast<std::size_t>(start.column));
    first.append(line(end.line), static_cast<std::size_t>(end.column));
    m_lines.erase(m_lines.begin() + start.line + 1, m_lines.begin() + end.line + 1);
    m_byteSize -= removed;
}

}
