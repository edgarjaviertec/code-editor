// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Searcher.hpp"
#include "editor/Unicode.hpp"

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

std::string escape(std::string_view pattern)
{
    std::string result;
    for (char c : pattern) {
        if (std::string_view(R"(\.^$|()[]{}*+?)").find(c) != std::string_view::npos)
            result += '\\';
        result += c;
    }
    return result;
}

std::size_t nextBoundary(std::string_view text, std::size_t from)
{
    ++from;
    while (from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80)
        ++from;
    return from;
}

}

Searcher::Searcher(std::string_view pattern, Options options, std::function<bool()> cancelled,
                   std::chrono::milliseconds budget)
    : m_pattern(pattern), m_cancelled(std::move(cancelled)), m_budget(budget)
{
    if (pattern.empty() || !Unicode::isValid(pattern))
        return;
    const bool wordStart = options.wholeWords || options.wordStart;
    const bool wordEnd = options.wholeWords || options.wordEnd;
    if (options.regularExpression || wordStart || wordEnd || !options.caseSensitive) {
        std::string expression = options.regularExpression ? m_pattern : escape(m_pattern);
        if (wordStart || wordEnd)
            expression = (wordStart ? "(?<!\\w)(?:" : "(?:") + expression + (wordEnd ? ")(?!\\w)" : ")");
        m_expression.emplace(expression, options.caseSensitive);
    }
    m_valid = !m_expression || m_expression->valid();
}

void Searcher::checkCancelled() const
{
    checkLimits(true);
}

void Searcher::checkLimits(bool always) const
{
    if (m_cancelled && m_cancelled())
        throw SearchCancelled();
    if (m_budget.count() <= 0)
        return;
    if (!m_deadline) {
        m_deadline = std::chrono::steady_clock::now() + m_budget;
        return;
    }
    if (!always && (++m_checks & 63) != 0)
        return;
    if (std::chrono::steady_clock::now() > *m_deadline)
        throw SearchLimitExceeded();
}

std::vector<TextRange> Searcher::matchesInLine(const std::string &text, int line, int from, int to) const
{
    std::vector<TextRange> result;
    scanLine(text, line, from, to, &result);
    return result;
}

std::size_t Searcher::countInLine(const std::string &text, int line, int from, int to) const
{
    return scanLine(text, line, from, to, nullptr);
}

std::size_t Searcher::scanLine(const std::string &text, int line, int from, int to,
                               std::vector<TextRange> *matches) const
{
    checkCancelled();
    std::size_t count = 0;
    const auto limit = to < 0 ? text.size() : std::min(text.size(), static_cast<std::size_t>(to));
    if (!m_valid || from < 0 || static_cast<std::size_t>(from) >= limit)
        return count;

    auto offset = static_cast<std::size_t>(from);
    if (offset && (static_cast<unsigned char>(text[offset]) & 0xC0) == 0x80)
        offset = nextBoundary(text, offset);
    while (offset < limit) {
        checkLimits(false);
        std::size_t start = 0;
        std::size_t end = 0;
        if (m_expression) {
            const auto match = m_expression->find(text, offset, true);
            if (!match)
                break;
            std::tie(start, end) = *match;
        } else {
            start = text.find(m_pattern, offset);
            if (start == std::string::npos)
                break;
            end = start + m_pattern.size();
        }
        if (start >= limit)
            break;
        if (end > start && end <= limit) {
            ++count;
            if (matches)
                matches->push_back({{line, static_cast<int>(start)}, {line, static_cast<int>(end)}});
            offset = end;
        } else {
            // Si un resultado rebasa el alcance, aún puede haber otro más corto después.
            offset = nextBoundary(text, std::max(start, offset));
        }
    }
    return count;
}

TextRange Searcher::bounds(const TextBuffer &buffer, std::optional<TextRange> scope)
{
    if (scope) {
        const auto start = buffer.clamp(scope->start);
        const auto end = buffer.clamp(scope->end);
        return earlier(end, start) ? TextRange{end, start} : TextRange{start, end};
    }
    const int last = buffer.lineCount() - 1;
    return {{0, 0}, {last, static_cast<int>(buffer.line(last).size())}};
}

std::size_t Searcher::count(const TextBuffer &buffer, std::optional<TextRange> scope) const
{
    if (!m_valid)
        return 0;
    const auto range = bounds(buffer, scope);
    std::size_t total = 0;
    for (int line = range.start.line; line <= range.end.line; ++line) {
        total += countInLine(buffer.line(line), line, line == range.start.line ? range.start.column : 0,
                             line == range.end.line ? range.end.column : -1);
    }
    return total;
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
