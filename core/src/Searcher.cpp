// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Searcher.hpp"
#include "editor/RegExp.hpp"

#include <algorithm>
#include <tuple>

namespace editor {
namespace {

bool earlier(TextPosition a, TextPosition b)
{
    return std::tie(a.line, a.column) < std::tie(b.line, b.column);
}

bool blocked(TextRange match, const Selections &occupied)
{
    const auto item = std::lower_bound(occupied.items.begin(), occupied.items.end(), match.start,
        [](const Selection &selection, TextPosition position) {
            const auto end = earlier(selection.cursor, selection.anchor) ? selection.anchor : selection.cursor;
            return earlier(end, position) || (end == position && selection.anchor != selection.cursor);
        });
    if (item == occupied.items.end())
        return false;
    const auto start = earlier(item->cursor, item->anchor) ? item->cursor : item->anchor;
    return earlier(start, match.end);
}

}

std::optional<TextRange> Searcher::wordAt(const TextBuffer &buffer, TextPosition cursor)
{
    // Se usa una instancia por hilo porque PCRE2 reutiliza los datos de coincidencia.
    static thread_local const RegExp word(R"([\p{L}\p{N}\p{M}_]+)");
    const auto &line = buffer.line(cursor.line);
    std::size_t from = 0;
    const auto column = static_cast<std::size_t>(cursor.column);
    while (const auto match = word.find(line, from)) {
        const auto [start, end] = *match;
        if (column < start)
            break;
        if (column <= end)
            return TextRange{{cursor.line, static_cast<int>(start)}, {cursor.line, static_cast<int>(end)}};
        from = end;
    }
    return std::nullopt;
}

std::optional<TextRange> Searcher::nextLiteral(const TextBuffer &buffer, std::string_view literal,
                                              TextPosition from, const Selections &occupied)
{
    if (literal.empty() || literal.find('\n') != std::string_view::npos)
        return std::nullopt;
    const auto search = [&](int line, std::size_t first, std::size_t limit) -> std::optional<TextRange> {
        const auto &text = buffer.line(line);
        auto start = text.find(literal, first);
        while (start != std::string::npos && start < limit) {
            TextRange match{{line, static_cast<int>(start)}, {line, static_cast<int>(start + literal.size())}};
            if (!blocked(match, occupied))
                return match;
            start = text.find(literal, start + 1);
        }
        return std::nullopt;
    };
    for (int line = from.line; line < buffer.lineCount(); ++line) {
        if (const auto match = search(line, line == from.line ? from.column : 0, buffer.line(line).size()))
            return match;
    }
    for (int line = 0; line <= from.line; ++line) {
        if (const auto match = search(line, 0, line == from.line ? from.column : buffer.line(line).size()))
            return match;
    }
    return std::nullopt;
}

}
