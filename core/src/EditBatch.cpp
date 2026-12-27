#include "editor/EditBatch.hpp"
#include "editor/Unicode.hpp"

#include <algorithm>
#include <limits>
#include <tuple>
#include <utility>

namespace editor {
namespace {

bool earlier(TextPosition a, TextPosition b)
{
    return std::tie(a.line, a.column) < std::tie(b.line, b.column);
}

TextRange rangeOf(const Selection &selection)
{
    return earlier(selection.cursor, selection.anchor)
        ? TextRange{selection.cursor, selection.anchor}
        : TextRange{selection.anchor, selection.cursor};
}

struct NormalizedSelection {
    TextRange range;
    bool backward;
    bool primary;
};

struct PreparedReplacement {
    Replacement change;
    std::string removed;
    TextPosition start{};
    TextPosition end{};
};

// El tramo intacto conserva sus columnas después del primer salto.
TextPosition translate(TextPosition original, TextPosition result, TextPosition position)
{
    if (original.line == position.line)
        return {result.line, result.column + (position.column - original.column)};
    return {result.line + (position.line - original.line), position.column};
}

bool validSizes(const TextBuffer &buffer, const std::vector<PreparedReplacement> &changes)
{
    constexpr auto limit = std::numeric_limits<int>::max();
    std::int64_t lineCount = buffer.lineCount();
    TextPosition next{};
    std::int64_t nextTail = 0;
    bool hasNext = false;
    for (auto item = changes.rbegin(); item != changes.rend(); ++item) {
        const auto &range = item->change.range;
        const auto &text = item->change.text;
        const auto firstBreak = text.find('\n');
        const auto lastBreak = text.rfind('\n');
        const auto firstSize = static_cast<std::int64_t>(
            firstBreak == std::string::npos ? text.size() : firstBreak);
        const std::int64_t suffix = hasNext && next.line == range.end.line
            ? next.column - range.end.column + nextTail
            : static_cast<std::int64_t>(buffer.line(range.end.line).size()) - range.end.column;
        const auto prefix = static_cast<std::int64_t>(range.start.column);
        // El borrado une los extremos antes de que se inserte el reemplazo.
        if (prefix + suffix > limit || prefix + firstSize > limit)
            return false;
        if (lastBreak == std::string::npos) {
            nextTail = firstSize + suffix;
            if (prefix + nextTail > limit)
                return false;
        } else {
            const auto lastSize = static_cast<std::int64_t>(text.size() - lastBreak - 1);
            if (lastSize + suffix > limit)
                return false;
            nextTail = firstSize;
        }
        lineCount += std::count(text.begin(), text.end(), '\n') - (range.end.line - range.start.line);
        if (lineCount > limit)
            return false;
        next = range.start;
        hasNext = true;
    }
    return true;
}

}

Selections EditBatch::normalize(const TextBuffer &buffer, Selections input)
{
    if (input.items.empty())
        return {{{{0, 0}, {0, 0}}}, 0};
    if (input.primary >= input.items.size())
        input.primary = 0;

    std::vector<NormalizedSelection> sorted;
    sorted.reserve(input.items.size());
    for (std::size_t i = 0; i < input.items.size(); ++i) {
        const Selection &item = input.items[i];
        const Selection clamped{buffer.clamp(item.cursor), buffer.clamp(item.anchor)};
        sorted.push_back({rangeOf(clamped), earlier(clamped.cursor, clamped.anchor), i == input.primary});
    }
    // Una selección precede al punto que comparte su inicio para poder absorberlo.
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        if (a.range.start != b.range.start)
            return earlier(a.range.start, b.range.start);
        return earlier(b.range.end, a.range.end);
    });

    std::vector<NormalizedSelection> merged;
    for (const auto &next : sorted) {
        if (!merged.empty()) {
            auto &last = merged.back();
            const bool duplicate = last.range.start == next.range.start;
            if (duplicate || earlier(next.range.start, last.range.end)) {
                if (earlier(last.range.end, next.range.end))
                    last.range.end = next.range.end;
                if (next.primary) {
                    if (next.range.start != next.range.end)
                        last.backward = next.backward;
                    last.primary = true;
                }
                continue;
            }
        }
        merged.push_back(next);
    }

    Selections result{{}, 0};
    result.items.reserve(merged.size());
    for (const auto &item : merged) {
        if (item.primary)
            result.primary = result.items.size();
        result.items.push_back(item.backward ? Selection{item.range.start, item.range.end}
                                             : Selection{item.range.end, item.range.start});
    }
    return result;
}

std::optional<UndoGroup> EditBatch::prepare(const TextBuffer &buffer, const Selections &before,
                                           std::vector<Replacement> changes)
{
    return prepare(buffer, before, std::move(changes), false);
}

std::optional<UndoGroup> EditBatch::prepare(const TextBuffer &buffer, const Selections &before,
                                           std::vector<Replacement> changes, bool preserveSelections)
{
    if (before.primary >= before.items.size())
        return std::nullopt;
    for (const auto &item : before.items) {
        if (buffer.clamp(item.cursor) != item.cursor || buffer.clamp(item.anchor) != item.anchor)
            return std::nullopt;
    }
    for (const auto &change : changes) {
        const auto &range = change.range;
        const auto &text = change.text;
        const auto source = change.source;
        if (source >= before.items.size() || earlier(range.end, range.start)
            || buffer.clamp(range.start) != range.start || buffer.clamp(range.end) != range.end
            || text.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max())
            || text.find('\r') != std::string::npos || !Unicode::isValid(text))
            return std::nullopt;
    }
    std::stable_sort(changes.begin(), changes.end(), [](const auto &a, const auto &b) {
        if (a.range.start != b.range.start)
            return earlier(a.range.start, b.range.start);
        return earlier(a.range.end, b.range.end);
    });

    std::vector<PreparedReplacement> edits;
    edits.reserve(changes.size());
    std::vector<std::optional<std::size_t>> destinations(before.items.size());
    for (auto &change : changes) {
        if (change.range.start == change.range.end && change.text.empty())
            continue;
        if (!edits.empty()) {
            auto &last = edits.back();
            const auto &current = last.change.range;
            const auto &next = change.range;
            const bool sameRange = current.start == next.start && current.end == next.end;
            if (sameRange || earlier(next.start, current.end)) {
                const bool sameText = sameRange && last.change.text == change.text;
                const bool deleting = last.change.text.empty() && change.text.empty();
                if (!sameText && !deleting)
                    return std::nullopt;
                if (earlier(current.end, next.end))
                    last.change.range.end = next.end;
                destinations[change.source] = edits.size() - 1;
                continue;
            }
        }
        destinations[change.source] = edits.size();
        edits.push_back({std::move(change), {}});
    }
    if (!validSizes(buffer, edits))
        return std::nullopt;

    TextPosition original{0, 0};
    TextPosition result{0, 0};
    for (auto &item : edits) {
        item.removed = buffer.text(item.change.range);
        item.start = translate(original, result, item.change.range.start);
        item.end = TextBuffer::endOf(item.start, item.change.text);
        original = item.change.range.end;
        result = item.end;
    }

    // Buscar el último cambio que empieza en la posición o antes de ella.
    const auto relocate = [&edits](TextPosition position) {
        auto it = std::upper_bound(edits.begin(), edits.end(), position,
            [](TextPosition point, const PreparedReplacement &edit) {
                return earlier(point, edit.change.range.start);
            });
        if (it == edits.begin())
            return position;
        --it;
        // Una sustitución idéntica no desplaza los puntos ajenos dentro de su rango.
        if (it->removed == it->change.text)
            return translate(it->change.range.start, it->start, position);
        if (position == it->change.range.start && position != it->change.range.end)
            return it->start;
        if (earlier(position, it->change.range.end))
            return it->end;
        return translate(it->change.range.end, it->end, position);
    };

    UndoGroup group{{}, before, before};
    for (auto &item : group.after.items)
        item = {relocate(item.cursor), relocate(item.anchor)};
    if (!preserveSelections) {
        for (std::size_t source = 0; source < destinations.size(); ++source) {
            if (const auto index = destinations[source]) {
                const auto &edit = edits[*index];
                auto end = edit.end;
                const auto &text = edit.change.text;
                if (edit.change.caret >= 0 && static_cast<std::size_t>(edit.change.caret) <= text.size())
                    end = TextBuffer::endOf(edit.start, std::string_view(text).substr(0, static_cast<std::size_t>(edit.change.caret)));
                auto anchor = end;
                if (edit.change.anchor >= 0 && static_cast<std::size_t>(edit.change.anchor) <= text.size())
                    anchor = TextBuffer::endOf(edit.start, std::string_view(text).substr(0, static_cast<std::size_t>(edit.change.anchor)));
                group.after.items[source] = {end, anchor};
            }
        }
    }

    group.steps.reserve(edits.size());
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) {
        auto &change = it->change;
        if (it->removed != change.text)
            group.steps.push_back({change.range.start, std::move(it->removed), std::move(change.text)});
    }
    return group;
}

}
