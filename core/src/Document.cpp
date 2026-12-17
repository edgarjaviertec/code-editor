// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Borrado por palabras adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Document.hpp"
#include "editor/Unicode.hpp"

#include <chrono>
#include <string>
#include <utility>

namespace editor {
namespace {

enum class CharClass { Space, Word, Other };

std::size_t previousIndex(std::string_view text, std::size_t index)
{
    --index;
    while (index > 0 && (static_cast<unsigned char>(text[index]) & 0xC0) == 0x80)
        --index;
    return index;
}

std::size_t nextIndex(std::string_view text, std::size_t index)
{
    ++index;
    while (index < text.size() && (static_cast<unsigned char>(text[index]) & 0xC0) == 0x80)
        ++index;
    return index;
}

char32_t codePointAt(std::string_view text, std::size_t index)
{
    const auto lead = static_cast<unsigned char>(text[index]);
    if (lead < 0x80)
        return lead;
    char32_t value = lead & (lead < 0xE0 ? 0x1F : lead < 0xF0 ? 0x0F : 0x07);
    for (std::size_t i = index + 1; i < nextIndex(text, index); ++i)
        value = (value << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
    return value;
}

// Aproximación sin ICU: fuera de ASCII todo es letra salvo los bloques conocidos de
// espacios, puntuación, símbolos y emoji.
CharClass classify(char32_t c)
{
    if (c == ' ' || c == '\t' || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A))
        return CharClass::Space;
    if (c < 0x80) {
        const bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '_';
        return word ? CharClass::Word : CharClass::Other;
    }
    const bool symbol = (c >= 0xA1 && c <= 0xBF && c != 0xAA && c != 0xB5 && c != 0xBA)
        || c == 0xD7 || c == 0xF7 || (c >= 0x2010 && c <= 0x2BFF) || (c >= 0x3001 && c <= 0x303F)
        || c >= 0x1F000;
    return symbol ? CharClass::Other : CharClass::Word;
}

// Dónde termina de borrar un «borrar palabra» que parte de «from».
TextPosition wordBoundary(const TextBuffer &buffer, TextPosition from, bool forward)
{
    const std::string &line = buffer.line(from.line);
    std::size_t i = static_cast<std::size_t>(from.column);
    if (forward) {
        if (i >= line.size())
            return from.line + 1 < buffer.lineCount() ? TextPosition{from.line + 1, 0} : from;
        while (i < line.size() && classify(codePointAt(line, i)) == CharClass::Space)
            i = nextIndex(line, i);
        if (i < line.size()) {
            const CharClass kind = classify(codePointAt(line, i));
            while (i < line.size() && classify(codePointAt(line, i)) == kind)
                i = nextIndex(line, i);
        }
    } else {
        if (i == 0) {
            if (from.line == 0)
                return from;
            return {from.line - 1, static_cast<int>(buffer.line(from.line - 1).size())};
        }
        while (i > 0 && classify(codePointAt(line, previousIndex(line, i))) == CharClass::Space)
            i = previousIndex(line, i);
        if (i > 0) {
            const CharClass kind = classify(codePointAt(line, previousIndex(line, i)));
            while (i > 0 && classify(codePointAt(line, previousIndex(line, i))) == kind)
                i = previousIndex(line, i);
        }
    }
    return {from.line, static_cast<int>(i)};
}

TextRange rangeOf(const Selection &selection)
{
    const TextPosition &a = selection.anchor;
    const TextPosition &c = selection.cursor;
    const bool forward = a.line < c.line || (a.line == c.line && a.column <= c.column);
    return forward ? TextRange{a, c} : TextRange{c, a};
}

}

Document::Document(std::string_view initial)
{
    m_buffer.setText(initial);
}

void Document::setSelections(Selections next)
{
    if (next.primary >= next.items.size())
        return;
    for (Selection &selection : next.items)
        selection = {m_buffer.clamp(selection.cursor), m_buffer.clamp(selection.anchor)};
    if (next == m_selections)
        return;
    m_selections = std::move(next);
    m_undo.seal();
}

bool Document::insertText(std::string_view utf8)
{
    if (!Unicode::isValid(utf8))
        return false;
    // Se copia antes de editar: «utf8» puede ser una vista prestada de este documento.
    std::string text;
    text.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        if (utf8[i] != '\r')
            text += utf8[i];
        else if (i + 1 == utf8.size() || utf8[i + 1] != '\n')
            text += '\n';
    }
    const bool typed = text.find('\n') == std::string::npos && Unicode::utf16Length(text) <= 2;
    const TextRange range = rangeOf(m_selections.items[m_selections.primary]);
    return replace(range, text, typed ? UndoGroup::Kind::Typing : UndoGroup::Kind::Other);
}

bool Document::erase(bool backward, bool word)
{
    const Selection selection = m_selections.items[m_selections.primary];
    if (selection.cursor != selection.anchor)
        return replace(rangeOf(selection), {}, UndoGroup::Kind::Other);

    const TextPosition cursor = selection.cursor;
    const std::string &line = m_buffer.line(cursor.line);
    const auto column = static_cast<std::size_t>(cursor.column);
    TextPosition other = cursor;
    if (word) {
        other = wordBoundary(m_buffer, cursor, !backward);
    } else if (backward) {
        if (column > 0)
            other.column = static_cast<int>(previousIndex(line, column));
        else if (cursor.line > 0)
            other = {cursor.line - 1, static_cast<int>(m_buffer.line(cursor.line - 1).size())};
    } else {
        if (column < line.size())
            other.column = static_cast<int>(nextIndex(line, column));
        else if (cursor.line + 1 < m_buffer.lineCount())
            other = {cursor.line + 1, 0};
    }
    return replace(rangeOf({other, cursor}), {},
                   backward ? UndoGroup::Kind::Backspace : UndoGroup::Kind::Delete);
}

bool Document::eraseTo(TextPosition other, bool backward)
{
    const Selection selection = m_selections.items[m_selections.primary];
    if (selection.cursor != selection.anchor)
        return replace(rangeOf(selection), {}, UndoGroup::Kind::Other);
    return replace(rangeOf({m_buffer.clamp(other), selection.cursor}), {},
                   backward ? UndoGroup::Kind::Backspace : UndoGroup::Kind::Delete);
}

bool Document::replace(TextRange range, std::string_view inserted, UndoGroup::Kind kind)
{
    EditStep step{range.start, m_buffer.text(range), std::string(inserted)};
    const TextPosition end = TextBuffer::endOf(range.start, inserted);
    const Selections after{{Selection{end, end}}, 0};
    if (step.removed == step.inserted) {
        if (!step.removed.empty())
            setSelections(after);
        return false;
    }

    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    UndoGroup group{{}, m_selections, after, kind,
                    std::chrono::duration_cast<std::chrono::milliseconds>(now).count()};
    apply(step, false);
    group.steps.push_back(std::move(step));
    m_undo.push(std::move(group));
    m_selections = after;
    ++m_revision;
    return true;
}

void Document::apply(const EditStep &step, bool reverse)
{
    const std::string &remove = reverse ? step.inserted : step.removed;
    const std::string &insert = reverse ? step.removed : step.inserted;
    m_buffer.remove({step.at, TextBuffer::endOf(step.at, remove)});
    m_buffer.insert(step.at, insert);
}

bool Document::undo()
{
    const UndoGroup *group = m_undo.undo();
    if (!group)
        return false;
    for (auto step = group->steps.rbegin(); step != group->steps.rend(); ++step)
        apply(*step, true);
    m_selections = group->before;
    ++m_revision;
    return true;
}

bool Document::redo()
{
    const UndoGroup *group = m_undo.redo();
    if (!group)
        return false;
    for (const EditStep &step : group->steps)
        apply(step, false);
    m_selections = group->after;
    ++m_revision;
    return true;
}

}
