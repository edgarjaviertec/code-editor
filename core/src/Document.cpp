// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Borrado por palabras adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Document.hpp"
#include "editor/Emmet.hpp"
#include "editor/Searcher.hpp"
#include "editor/TextCodec.hpp"
#include "editor/Unicode.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <tuple>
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

bool earlier(TextPosition a, TextPosition b)
{
    return std::tie(a.line, a.column) < std::tie(b.line, b.column);
}

TextRange rangeOf(const Selection &selection)
{
    const TextPosition &a = selection.anchor;
    const TextPosition &c = selection.cursor;
    return earlier(c, a) ? TextRange{c, a} : TextRange{a, c};
}

TextPosition characterBoundary(const TextBuffer &buffer, TextPosition cursor, bool backward)
{
    const std::string &line = buffer.line(cursor.line);
    const auto column = static_cast<std::size_t>(cursor.column);
    if (backward) {
        if (column > 0)
            return {cursor.line, static_cast<int>(previousIndex(line, column))};
        if (cursor.line > 0)
            return {cursor.line - 1, static_cast<int>(buffer.line(cursor.line - 1).size())};
    } else {
        if (column < line.size())
            return {cursor.line, static_cast<int>(nextIndex(line, column))};
        if (cursor.line + 1 < buffer.lineCount())
            return {cursor.line + 1, 0};
    }
    return cursor;
}

std::size_t indentLength(const std::string &line)
{
    const auto end = line.find_first_not_of(" \t");
    return end == std::string::npos ? line.size() : end;
}

std::string indentUnit(const Indentation &indentation)
{
    return indentation.insertSpaces ? std::string(static_cast<std::size_t>(indentation.tabSize), ' ')
                                    : std::string("\t");
}

char closerFor(char opener)
{
    switch (opener) {
    case '{': return '}';
    case '(': return ')';
    case '[': return ']';
    default: return '\0';
    }
}

/// Lo que dice el resaltado sobre el byte en «column». Sin resaltado (texto plano o archivo demasiado
/// grande) todo cuenta como código.
bool isLiteralText(std::span<const SyntaxSpan> spans, std::string_view line, std::size_t column)
{
    for (const auto &span : spans) {
        const auto start = static_cast<std::size_t>(span.start);
        if (column < start || column >= start + static_cast<std::size_t>(span.length))
            continue;
        const auto style = static_cast<SyntaxStyle>(span.style);
        // «Key» es la cadena que nombra una propiedad en JSON.
        if (style == SyntaxStyle::Comment || style == SyntaxStyle::String || style == SyntaxStyle::Key)
            return true;
        // El «${» de una plantilla de JavaScript también es «Escape», pero abre código.
        if (style == SyntaxStyle::Escape)
            return !(column > 0 && line[column] == '{' && line[column - 1] == '$');
    }
    return false;
}

/// El cierre de una apertura que se empareja al teclearla; 0 si «c» no lo es.
char closerOf(char c)
{
    switch (c) {
    case '(': return ')';
    case '[': return ']';
    case '{': return '}';
    case '"':
    case '\'':
    case '`': return c;
    default: return 0;
    }
}

/// Cuántos de los caracteres que siguen a «column» cierran corchetes, llaves o paréntesis de la abreviatura que
/// se está escribiendo: los que puso el autocierre.
std::size_t pendingClosers(std::string_view line, std::size_t column)
{
    std::string open;
    for (const char c : line.substr(0, column)) {
        if (!open.empty() && c == open.back()) {
            open.pop_back();
        } else if (!open.empty() && (open.back() == '"' || open.back() == '\'')) {
            continue;
        } else if (c == '(' || c == '[' || c == '{') {
            open += closerOf(c);
        } else if ((c == '"' || c == '\'') && !open.empty() && open.back() == ']') {
            // Las comillas solo abren en el valor de un atributo; en «{…}» son texto.
            open += c;
        }
    }
    std::size_t count = 0;
    while (column + count < line.size() && !open.empty() && line[column + count] == open.back()) {
        open.pop_back();
        ++count;
    }
    return count;
}

struct OpenTag {
    int line;
    std::string name;
    bool hasContent;
};

/// La etiqueta de apertura cuyo «>» acaba en «end», aunque empiece unas líneas antes. Se apoya en el
/// resaltado para saltarse cadenas, comentarios y bloques PHP, así que sin él no encuentra ninguna.
std::optional<OpenTag> openTagEndingAt(const Document &document, TextPosition end)
{
    constexpr int maxLinesBack = 20;
    const auto isTag = [](const SyntaxSpan &span) {
        return static_cast<SyntaxStyle>(span.style) == SyntaxStyle::Tag;
    };
    const std::string &last = document.buffer().line(end.line);
    const auto endSpans = document.syntaxSpans(end.line);
    if (std::none_of(endSpans.begin(), endSpans.end(), [&](const SyntaxSpan &span) {
            return isTag(span) && span.start + span.length == end.column;
        }))
        return std::nullopt;
    const bool selfClosing = end.column > 1 && last[static_cast<std::size_t>(end.column) - 2] == '/';

    for (int line = end.line; line >= std::max(0, end.line - maxLinesBack); --line) {
        const std::string &text = document.buffer().line(line);
        const auto spans = document.syntaxSpans(line);
        for (auto span = spans.rbegin(); span != spans.rend(); ++span) {
            const auto start = static_cast<std::size_t>(span->start);
            if (!isTag(*span) || (line == end.line && span->start >= end.column) || text[start] != '<')
                continue;
            const auto nameEnd = std::min(text.find_first_of(" \t/<>", start + 1), text.size());
            const std::string name = text.substr(start + 1, nameEnd - start - 1);
            // Cierres («</»), declaraciones («<!») y PHP («<?») no abren un elemento.
            if (name.empty() || name.front() == '!' || name.front() == '?')
                return std::nullopt;
            return OpenTag{line, name, !selfClosing && !emmet::isVoidElement(name)};
        }
    }
    return std::nullopt;
}

bool startsWithClosingTag(std::string_view text, std::string_view name)
{
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    if (text.size() < name.size() + 3 || !text.starts_with("</")
        || !std::equal(name.begin(), name.end(), text.begin() + 2,
                       [&](char a, char b) { return lower(a) == lower(b); }))
        return false;
    const auto close = text.find_first_not_of(" \t", name.size() + 2);
    return close != std::string_view::npos && text[close] == '>';
}

/// Lo que se deduce del texto: tabulaciones si dominan las líneas que empiezan con una;
/// si no, espacios con el paso de sangría más repetido entre una línea y la anterior.
std::optional<Indentation> deduceIndentation(const TextBuffer &buffer, Indentation current)
{
    constexpr int maxLines = 2000;
    int tabs = 0;
    int spaces = 0;
    int steps[Document::maxTabSize + 1] = {};
    int previous = 0;
    for (int i = 0; i < buffer.lineCount() && i < maxLines; ++i) {
        const std::string &line = buffer.line(i);
        const auto length = indentLength(line);
        if (length == line.size())
            continue;
        if (line.front() == '\t') {
            ++tabs;
            previous = 0;
            continue;
        }
        // La continuación « * » de un comentario no es sangría.
        if (length > 0 && line[length] == '*')
            continue;
        if (length > 0)
            ++spaces;
        const int step = static_cast<int>(length) - previous;
        if (step >= 1 && step <= Document::maxTabSize)
            ++steps[step];
        previous = static_cast<int>(length);
    }
    if (tabs + spaces < 3)
        return std::nullopt;
    if (tabs > spaces)
        return Indentation{false, current.tabSize};
    int best = 0;
    for (int step = 1; step <= Document::maxTabSize; ++step) {
        if (steps[step] > steps[best])
            best = step;
    }
    if (best == 0)
        return std::nullopt;
    return Indentation{true, best};
}

}

Document::Document(std::string_view initial)
{
    m_buffer.setText(initial);
    detectIndentation();
}

void Document::setFile(FileInfo file)
{
    if (file.path != m_file.path) {
        const auto extension = file.path.extension().string();
        m_syntax.setLanguage(Syntax::languageForExtension(extension));
    }
    m_file = std::move(file);
}

bool Document::setLineEnding(LineEnding lineEnding)
{
    if (m_file.lineEnding == lineEnding)
        return false;
    m_file.lineEnding = lineEnding;
    return true;
}

bool Document::setBom(bool bom)
{
    if (m_file.bom == bom || (bom && !TextCodec::supportsBom(m_file.encoding)))
        return false;
    m_file.bom = bom;
    return true;
}

bool Document::setEncoding(std::string_view id)
{
    const std::string_view canonical = TextCodec::canonical(id);
    if (canonical.empty() || canonical == m_file.encoding)
        return false;
    const bool hadBom = TextCodec::supportsBom(m_file.encoding);
    m_file.encoding = std::string(canonical);
    if (!TextCodec::supportsBom(canonical))
        m_file.bom = false;
    else if (!hadBom)
        m_file.bom = canonical != "UTF-8";
    return true;
}

void Document::reload(std::string_view utf8, FileInfo file)
{
    const std::string language(m_syntax.language());
    const std::uint64_t revision = m_revision + 1;
    const std::uint64_t changes = m_lineChangeCount + 1;
    const std::uint64_t foldVersion = m_foldVersion + 1;
    std::vector<std::pair<TextPosition, std::string>> folded;
    for (const TextPosition anchor : m_folded)
        folded.emplace_back(anchor, std::string(m_buffer.line(anchor.line)));
    *this = Document(utf8);
    m_foldVersion = foldVersion;
    // El texto es otro entero: no quedan cambios que seguir.
    m_lineChangeCount = changes;
    m_revision = revision;
    m_syntax.setLanguage(language);
    m_savedBom = file.bom;
    m_savedLineEnding = file.lineEnding;
    m_savedEncoding = file.encoding;
    m_file = std::move(file);
    restoreFolds(folded);
}

bool Document::setLanguage(std::string_view id)
{
    const std::string before(m_syntax.language());
    m_syntax.setLanguage(id);
    return before != m_syntax.language();
}

void Document::setSelections(Selections next)
{
    if (next.primary >= next.items.size())
        return;
    next = EditBatch::normalize(m_buffer, std::move(next));
    if (next == m_selections)
        return;
    m_selections = std::move(next);
    m_undo.seal();
    revealSelections();
}

LineTarget Document::lineTarget(std::string_view query) const
{
    using Status = LineTarget::Status;
    // Nueve cifras caben en un int; más que eso no es una línea ni una columna.
    const auto number = [](std::string_view text) -> int {
        if (text.empty() || text.size() > 9)
            return 0;
        int value = 0;
        for (const char c : text) {
            if (c < '0' || c > '9')
                return 0;
            value = value * 10 + (c - '0');
        }
        return value;
    };
    // El «:» solo lo necesita la paleta de archivos, para no confundir un número con un nombre.
    if (query.starts_with(':'))
        query.remove_prefix(1);
    if (query.empty())
        return {Status::Incomplete};
    const auto separator = query.find(':');
    const int line = number(query.substr(0, separator));
    if (line == 0)
        return {Status::BadFormat};
    if (line > m_buffer.lineCount())
        return {Status::NoSuchLine};
    int column = 1;
    if (separator != std::string_view::npos) {
        const auto rest = query.substr(separator + 1);
        if (rest.empty())
            return {Status::Incomplete};
        column = number(rest);
        if (column == 0)
            return {Status::BadFormat};
    }
    const std::string &text = m_buffer.line(line - 1);
    std::size_t at = 0;
    for (int visual = 0; at < text.size();) {
        visual += text[at] == '\t' ? m_indentation.tabSize - visual % m_indentation.tabSize : 1;
        if (visual > column - 1)
            break;
        do {
            ++at;
        } while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80);
    }
    return {Status::Ok, {line - 1, static_cast<int>(at)}};
}

int Document::visualColumn(TextPosition position) const
{
    position = m_buffer.clamp(position);
    const std::string &text = m_buffer.line(position.line);
    int column = 0;
    for (std::size_t i = 0; i < static_cast<std::size_t>(position.column) && i < text.size(); ++i) {
        // Cada carácter cuenta una vez: se saltan los bytes de continuación UTF-8.
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
            continue;
        column += text[i] == '\t' ? m_indentation.tabSize - column % m_indentation.tabSize : 1;
    }
    return column + 1;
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
    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    for (std::size_t i = 0; i < m_selections.items.size(); ++i)
        changes.push_back({rangeOf(m_selections.items[i]), text, i});
    return applyBatch(std::move(changes), typed ? UndoGroup::Kind::Typing : UndoGroup::Kind::Other);
}

SyntaxStyle Document::styleAfter(TextPosition at, std::string_view added, std::string_view word)
{
    std::string text = m_buffer.line(at.line).substr(0, static_cast<std::size_t>(at.column));
    text += added;
    text += ' ';
    const auto probe = static_cast<int>(text.size());
    text += word;
    auto style = SyntaxStyle{};  // cero: texto normal
    m_syntax.preview(m_buffer, at.line, text, 1, [&](int, std::string_view, std::span<const SyntaxSpan> spans) {
        for (const auto &span : spans) {
            if (probe >= span.start && probe < span.start + span.length)
                style = static_cast<SyntaxStyle>(span.style);
        }
        return false;
    });
    return style;
}

bool Document::inJavaScript(TextPosition at)
{
    const auto language = m_syntax.language();
    // En HTML solo lo es dentro de <script>: allí «let» se pinta como palabra clave.
    return language == "js"
        || ((language == "html" || language == "php") && styleAfter(at, "", "let") == SyntaxStyle::Keyword);
}

bool Document::pairsBefore(char key, TextPosition at)
{
    const std::string &line = m_buffer.line(at.line);
    const auto column = static_cast<std::size_t>(at.column);
    const bool quote = closerOf(key) == key;
    if (column < line.size()) {
        std::string_view followers = " \t)]}";
        if (key == '(' || key == '[')
            followers = " \t)]};";
        else if (quote)
            followers = " \t)]}>";
        if (followers.find(line[column]) == std::string_view::npos)
            return false;
    }
    if (!quote)
        return true;
    if (column > 0) {
        const auto previous = static_cast<unsigned char>(line[column - 1]);
        if (previous == key || previous == '_' || previous >= 0x80 || (previous >= '0' && previous <= '9')
            || (previous >= 'a' && previous <= 'z') || (previous >= 'A' && previous <= 'Z'))
            return false;
    }
    const auto literal = [](SyntaxStyle style) {
        return style == SyntaxStyle::String || style == SyntaxStyle::Key || style == SyntaxStyle::Escape;
    };
    // Dentro de una cadena no se empareja la comilla que la cierra; la invertida, en ninguna.
    return !literal(styleAfter(at, "", "x")) || (key != '`' && literal(styleAfter(at, std::string(1, key), "x")));
}

TextRange Document::withEmptyPair(TextRange range)
{
    if (range.start.line != range.end.line || range.end.column - range.start.column != 1)
        return range;
    const std::string &line = m_buffer.line(range.start.line);
    const char opener = line[static_cast<std::size_t>(range.start.column)];
    const char closer = closerOf(opener);
    if (closer && static_cast<std::size_t>(range.end.column) < line.size()
        && line[static_cast<std::size_t>(range.end.column)] == closer
        && (opener != '`' || inJavaScript(range.start)))
        ++range.end.column;
    return range;
}

bool Document::typeText(std::string_view utf8)
{
    if (utf8 == ">")
        return typeTagEnd();
    const char key = utf8.size() == 1 ? utf8.front() : 0;
    const char closer = closerOf(key);
    const bool closes = key == ')' || key == ']' || key == '}' || (closer && closer == key);
    if (!closer && !closes)
        return insertText(utf8);

    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    bool paired = false, wrapped = false;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const Selection &selection = m_selections.items[i];
        Replacement change{rangeOf(selection), std::string(1, key), i};
        const TextPosition at = change.range.start;
        const std::string &line = m_buffer.line(at.line);
        const auto column = static_cast<std::size_t>(at.column);
        const bool here = key != '`' || inJavaScript(at);
        if (selection.cursor != selection.anchor) {
            if (closer && here) {
                change.text += m_buffer.text(change.range);
                const int end = static_cast<int>(change.text.size());
                change.text += closer;
                const bool backwards = selection.cursor == at;
                change.caret = backwards ? 1 : end;
                change.anchor = backwards ? end : 1;
                paired = wrapped = true;
            }
        } else if (closes && here && column < line.size() && line[column] == key) {
            // Sustituirlo por sí mismo solo mueve el cursor: no entra en el historial.
            ++change.range.end.column;
            change.caret = 1;
            paired = true;
        } else if (closer && here && pairsBefore(key, at)) {
            change.text += closer;
            change.caret = 1;
            paired = true;
        }
        changes.push_back(std::move(change));
    }
    if (!paired)
        return key == '}' ? typeClosingBrace() : insertText(utf8);
    return applyBatch(std::move(changes), wrapped ? UndoGroup::Kind::Other : UndoGroup::Kind::Typing);
}

bool Document::erase(bool backward, bool word)
{
    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    auto kind = backward ? UndoGroup::Kind::Backspace : UndoGroup::Kind::Delete;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const Selection &selection = m_selections.items[i];
        TextRange range = rangeOf(selection);
        if (selection.cursor == selection.anchor) {
            const auto other = word ? wordBoundary(m_buffer, selection.cursor, !backward)
                                    : characterBoundary(m_buffer, selection.cursor, backward);
            range = rangeOf({other, selection.cursor});
            if (backward && !word)
                range = withEmptyPair(range);
        } else {
            kind = UndoGroup::Kind::Other;
        }
        changes.push_back({range, {}, i});
    }
    return applyBatch(std::move(changes), kind);
}

bool Document::eraseTo(TextPosition other, bool backward)
{
    const Selection &selection = m_selections.items[m_selections.primary];
    if (selection.cursor != selection.anchor)
        return applyBatch({{rangeOf(selection), {}, m_selections.primary}});
    const auto kind = backward ? UndoGroup::Kind::Backspace : UndoGroup::Kind::Delete;
    auto range = rangeOf({m_buffer.clamp(other), selection.cursor});
    if (backward)
        range = withEmptyPair(range);
    return applyBatch({{range, {}, m_selections.primary}}, kind);
}

bool Document::eraseToAll(const std::vector<TextPosition> &others, bool backward)
{
    if (others.size() != m_selections.items.size())
        return false;
    if (others.size() == 1)
        return eraseTo(others.front(), backward);
    std::vector<Replacement> changes;
    changes.reserve(others.size());
    for (std::size_t i = 0; i < others.size(); ++i) {
        const auto &item = m_selections.items[i];
        auto range = rangeOf(item);
        if (item.cursor == item.anchor) {
            range = rangeOf({m_buffer.clamp(others[i]), item.cursor});
            if (backward)
                range = withEmptyPair(range);
        }
        changes.push_back({range, {}, i});
    }
    return applyBatch(std::move(changes));
}

bool Document::toggleCaret(TextPosition position)
{
    position = m_buffer.clamp(position);
    auto next = m_selections;
    for (std::size_t i = 0; i < next.items.size(); ++i) {
        const auto &item = next.items[i];
        const auto range = rangeOf(item);
        if (item.cursor == position && item.anchor == position) {
            if (next.items.size() == 1)
                return false;
            next.items.erase(next.items.begin() + i);
            if (i < next.primary)
                --next.primary;
            next.primary = std::min(next.primary, next.items.size() - 1);
            setSelections(std::move(next));
            return true;
        }
        if (!earlier(position, range.start) && earlier(position, range.end))
            return false;
    }
    next.primary = next.items.size();
    next.items.push_back({position, position});
    setSelections(std::move(next));
    return true;
}

bool Document::selectNextOccurrence()
{
    auto next = m_selections;
    Selection &primary = next.items[next.primary];
    if (primary.cursor == primary.anchor) {
        const auto word = Searcher::wordAt(m_buffer, primary.cursor);
        if (!word)
            return false;
        primary = {word->end, word->start};
    } else {
        const auto range = rangeOf(primary);
        if (range.start.line != range.end.line)
            return false;
        const auto literal = m_buffer.text(range);
        const auto match = Searcher::nextLiteral(m_buffer, literal, range.end, m_selections);
        if (!match)
            return false;
        next.primary = next.items.size();
        next.items.push_back(primary.cursor == range.start ? Selection{match->start, match->end}
                                                           : Selection{match->end, match->start});
    }
    setSelections(std::move(next));
    return true;
}

void Document::keepPrimary()
{
    setSelections({{m_selections.items[m_selections.primary]}, 0});
}

std::string Document::clipboardText() const
{
    std::string result;
    for (const auto &item : m_selections.items) {
        if (item.cursor == item.anchor)
            continue;
        if (!result.empty())
            result += '\n';
        result += m_buffer.text(rangeOf(item));
    }
    return result;
}

std::vector<std::pair<int, std::size_t>> Document::cursorLines() const
{
    std::vector<std::pair<int, std::size_t>> lines;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const auto &item = m_selections.items[i];
        if (item.cursor != item.anchor)
            return {};
        // Las selecciones están ordenadas: una línea repetida es la anterior.
        if (lines.empty() || lines.back().first != item.cursor.line)
            lines.emplace_back(item.cursor.line, i);
    }
    return lines;
}

std::string Document::lineClipboardText() const
{
    std::string result;
    for (const auto &[line, source] : cursorLines())
        result += m_buffer.line(line) + '\n';
    return result;
}

bool Document::eraseLines()
{
    std::vector<Replacement> changes;
    for (const auto &[line, source] : cursorLines()) {
        // La última no tiene salto propio: el de la anterior se queda, como en Sublime Text.
        const TextPosition end = line + 1 < m_buffer.lineCount()
            ? TextPosition{line + 1, 0}
            : TextPosition{line, static_cast<int>(m_buffer.line(line).size())};
        changes.push_back({{{line, 0}, end}, {}, source});
    }
    return !changes.empty() && applyBatch(std::move(changes), UndoGroup::Kind::Other);
}

bool Document::pasteLines(std::string_view utf8)
{
    const auto lines = cursorLines();
    if (lines.empty())
        return insertText(utf8);
    if (utf8.empty() || !Unicode::isValid(utf8))
        return false;
    std::string text;
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        if (utf8[i] != '\r')
            text += utf8[i];
        else if (i + 1 == utf8.size() || utf8[i + 1] != '\n')
            text += '\n';
    }
    if (text.back() != '\n')
        text += '\n';
    std::vector<Replacement> changes;
    for (const auto &[line, source] : lines)
        changes.push_back({{{line, 0}, {line, 0}}, text, source});
    return applyBatch(std::move(changes), UndoGroup::Kind::Other, true);
}

TextRange Document::primaryRange() const
{
    return rangeOf(m_selections.items[m_selections.primary]);
}

TextRange Document::searchScope(std::optional<TextRange> scope) const
{
    return Searcher::bounds(m_buffer, scope);
}

bool Document::findNext(const Searcher &query, bool backwards, std::optional<TextRange> scope)
{
    if (!query.valid())
        return false;
    const auto bounds = searchScope(scope);
    const auto current = primaryRange();
    const auto origin = backwards ? current.start : current.end;
    const int first = std::clamp(origin.line, bounds.start.line, bounds.end.line);
    const auto matches = [&](int line) {
        return query.matchesInLine(m_buffer.line(line), line,
            line == bounds.start.line ? bounds.start.column : 0,
            line == bounds.end.line ? bounds.end.column : -1);
    };
    const auto select = [&](const TextRange &hit) {
        query.checkCancelled();
        setSelections({{{hit.end, hit.start}}, 0});
        return true;
    };
    if (query.multiline()) {
        const auto hits = query.matchesAcross(m_buffer, scope);
        if (hits.empty())
            return false;
        if (backwards) {
            for (auto hit = hits.rbegin(); hit != hits.rend(); ++hit) {
                if (!earlier(origin, hit->end))
                    return select(*hit);
            }
            return select(hits.back());
        }
        for (const auto &hit : hits) {
            if (!earlier(hit.start, origin))
                return select(hit);
        }
        return select(hits.front());
    }

    const auto initial = matches(first);
    if (backwards) {
        for (auto hit = initial.rbegin(); hit != initial.rend(); ++hit) {
            if (!earlier(origin, hit->end))
                return select(*hit);
        }
    } else {
        for (const auto &hit : initial) {
            if (!earlier(hit.start, origin))
                return select(hit);
        }
    }
    const auto advance = [&](int line) {
        if (backwards)
            return line == bounds.start.line ? bounds.end.line : line - 1;
        return line == bounds.end.line ? bounds.start.line : line + 1;
    };
    for (int line = advance(first); line != first; line = advance(line)) {
        const auto hits = matches(line);
        if (!hits.empty())
            return select(backwards ? hits.back() : hits.front());
    }
    return !initial.empty() && select(backwards ? initial.back() : initial.front());
}

std::size_t Document::selectAllMatches(const Searcher &query, std::optional<TextRange> scope)
{
    if (!query.valid())
        return 0;
    const auto bounds = searchScope(scope);
    const auto current = primaryRange();
    Selections result{{}, 0};
    // Todos los cursores quedan del mismo lado que el de la selección de la que se parte.
    const Selection &reference = m_selections.items[m_selections.primary];
    const bool backwards = earlier(reference.cursor, reference.anchor);
    const auto add = [&](const TextRange &hit) {
        if (current.start == hit.start && current.end == hit.end)
            result.primary = result.items.size();
        result.items.push_back(backwards ? Selection{hit.start, hit.end} : Selection{hit.end, hit.start});
    };
    if (query.multiline()) {
        for (const auto &hit : query.matchesAcross(m_buffer, scope))
            add(hit);
    } else {
        for (int line = bounds.start.line; line <= bounds.end.line; ++line) {
            for (const auto &hit : query.matchesInLine(m_buffer.line(line), line,
                     line == bounds.start.line ? bounds.start.column : 0,
                     line == bounds.end.line ? bounds.end.column : -1))
                add(hit);
        }
    }
    query.checkCancelled();
    const auto count = result.items.size();
    // El buscador ya entrega rangos válidos, ordenados y sin solapamientos.
    if (count && result != m_selections) {
        m_selections = std::move(result);
        m_undo.seal();
    }
    return count;
}

std::size_t Document::replaceMatches(const Searcher &query, std::string_view text, bool all,
                                     std::optional<TextRange> scope)
{
    if (!query.valid() || !Unicode::isValid(text))
        return 0;
    // Mismo tratamiento de saltos de línea que insertText.
    std::string normalized;
    normalized.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\r')
            normalized += text[i];
        else if (i + 1 == text.size() || text[i + 1] != '\n')
            normalized += '\n';
    }
    if (all) {
        const auto count = selectAllMatches(query, scope);
        if (!count)
            return 0;
        std::vector<Replacement> changes;
        changes.reserve(m_selections.items.size());
        for (std::size_t i = 0; i < m_selections.items.size(); ++i)
            changes.push_back({rangeOf(m_selections.items[i]), normalized, i});
        return applyBatch(std::move(changes), UndoGroup::Kind::Other) ? count : 0;
    }
    const auto current = primaryRange();
    // Una selección fuera del alcance no se toca, aunque coincida con la consulta.
    const auto limits = searchScope(scope);
    const auto key = [](TextPosition position) { return std::pair(position.line, position.column); };
    const bool insideScope = key(current.start) >= key(limits.start) && key(current.end) <= key(limits.end);
    bool isMatch = false;
    if (query.multiline()) {
        for (const auto &hit : query.matchesAcross(m_buffer, scope))
            isMatch = isMatch || (hit.start == current.start && hit.end == current.end);
    } else if (insideScope && current.start.line == current.end.line && current.start != current.end) {
        for (const auto &hit : query.matchesInLine(m_buffer.line(current.start.line), current.start.line,
                                                   current.start.column, current.end.column))
            isMatch = isMatch || (hit.start == current.start && hit.end == current.end);
    }
    if (!isMatch) {
        findNext(query, false, scope);
        return 0;
    }
    keepPrimary();
    if (!applyBatch({{current, normalized, 0}}, UndoGroup::Kind::Other))
        return 0;
    // La edición ya está hecha y es una sola orden de deshacer: un fallo o una cancelación al buscar la
    // siguiente no puede ocultarla. La selección se queda donde terminó el reemplazo.
    try {
        findNext(query, false, scope);
    } catch (const SearchCancelled &) {
    } catch (const std::runtime_error &) {
    }
    return 1;
}

std::size_t Document::countMatches(const Searcher &query, std::optional<TextRange> scope) const
{
    return query.count(m_buffer, scope);
}

bool Document::insertNewline(bool autoIndent)
{
    const bool markup = m_syntax.language() == "html" || m_syntax.language() == "php";
    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const TextRange range = rangeOf(m_selections.items[i]);
        std::string text = "\n";
        int caret = -1;
        if (autoIndent) {
            const auto &line = m_buffer.line(range.start.line);
            const auto column = static_cast<std::size_t>(range.start.column);
            const bool hasSelection = m_selections.items[i].cursor != m_selections.items[i].anchor;
            const char previous = hasSelection || column == 0 ? '\0' : line[column - 1];
            std::string base = line.substr(0, std::min(indentLength(line), column));
            bool addsLevel = false;
            bool opensBlock = false;
            // El resaltado solo se consulta cuando junto al cursor hay algo que pueda abrir un bloque.
            if (const char closer = closerFor(previous)) {
                addsLevel = !isLiteralText(syntaxSpans(range.start.line), line, column - 1);
                opensBlock = column < line.size() && line[column] == closer;
            } else if (previous == '>' && markup) {
                if (const auto tag = openTagEndingAt(*this, range.start)) {
                    // Con la etiqueta repartida en varias líneas, la base es la de la línea donde empieza.
                    const auto &first = m_buffer.line(tag->line);
                    base = first.substr(0, indentLength(first));
                    addsLevel = tag->hasContent;
                    opensBlock = startsWithClosingTag(std::string_view(line).substr(column), tag->name);
                }
            }
            text += base;
            if (addsLevel) {
                text += indentUnit(m_indentation);
                if (opensBlock) {
                    caret = static_cast<int>(text.size());
                    text += "\n" + base;
                }
            }
        }
        changes.push_back({range, std::move(text), i, caret});
    }
    return applyBatch(std::move(changes));
}

bool Document::typeClosingBrace()
{
    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    bool outdented = false;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        TextRange range = rangeOf(m_selections.items[i]);
        const auto &line = m_buffer.line(range.start.line);
        const auto column = static_cast<std::size_t>(range.start.column);
        if (m_selections.items[i].cursor == m_selections.items[i].anchor && column > 0 && indentLength(line) >= column
            && !isLiteralText(syntaxSpans(range.start.line), line, column - 1)) {
            std::size_t start = column;
            if (line[start - 1] == '\t') {
                --start;
            } else {
                const auto width = static_cast<std::size_t>(m_indentation.tabSize);
                while (start > 0 && column - start < width && line[start - 1] == ' ')
                    --start;
            }
            // Dos cursores en la misma sangría no pueden retirar los mismos espacios: el lote se rechazaría.
            if (!changes.empty() && changes.back().range.end.line == range.start.line)
                start = std::max(start, static_cast<std::size_t>(changes.back().range.end.column));
            range.start.column = static_cast<int>(start);
            outdented = outdented || start < column;
        }
        changes.push_back({range, "}", i});
    }
    // Sin sangría que retirar es una escritura corriente, que se agrupa al deshacer.
    return outdented ? applyBatch(std::move(changes)) : insertText("}");
}

bool Document::indent(bool unindent)
{
    std::vector<Replacement> changes;
    int nextLine = 0;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const auto range = rangeOf(m_selections.items[i]);
        // Una selección que termina al inicio de una línea no la incluye.
        const bool endsAtLineStart = range.start.line != range.end.line && range.end.column == 0;
        const int last = range.end.line - endsAtLineStart;
        for (int line = std::max(nextLine, range.start.line); line <= last; ++line) {
            if (!unindent) {
                changes.push_back({{{line, 0}, {line, 0}}, indentUnit(m_indentation), i});
                continue;
            }
            const auto &text = m_buffer.line(line);
            int count = 0;
            if (!text.empty() && text.front() == '\t') {
                count = 1;
            } else {
                const int tabWidth = m_indentation.tabSize;
                while (count < tabWidth && static_cast<std::size_t>(count) < text.size() && text[count] == ' ')
                    ++count;
            }
            if (count)
                changes.push_back({{{line, 0}, {line, count}}, {}, i});
        }
        nextLine = std::max(nextLine, last + 1);
    }
    return applyBatch(std::move(changes), UndoGroup::Kind::Other, true);
}

void Document::setIndentation(Indentation next)
{
    next.tabSize = std::clamp(next.tabSize, minTabSize, maxTabSize);
    m_indentation = next;
}

bool Document::detectIndentation()
{
    const auto deduced = deduceIndentation(m_buffer, m_indentation);
    if (!deduced)
        return false;
    m_indentation = *deduced;
    return true;
}

bool Document::convertIndentation(bool toSpaces)
{
    const int tabSize = m_indentation.tabSize;
    std::vector<Replacement> changes;
    for (int line = 0; line < m_buffer.lineCount(); ++line) {
        const std::string &text = m_buffer.line(line);
        const auto length = indentLength(text);
        if (length == 0 || length == text.size())
            continue;
        // El ancho visual de la sangría, con las tabulaciones hasta su siguiente parada.
        int width = 0;
        for (std::size_t i = 0; i < length; ++i)
            width += text[i] == '\t' ? tabSize - width % tabSize : 1;
        const std::string replacement = toSpaces
            ? std::string(static_cast<std::size_t>(width), ' ')
            : std::string(static_cast<std::size_t>(width / tabSize), '\t')
                  + std::string(static_cast<std::size_t>(width % tabSize), ' ');
        if (text.compare(0, length, replacement) != 0)
            changes.push_back({{{line, 0}, {line, static_cast<int>(length)}}, replacement, 0});
    }
    m_indentation.insertSpaces = toSpaces;
    return applyBatch(std::move(changes), UndoGroup::Kind::Other, true);
}

std::optional<std::vector<LineChange>> Document::lineChangesSince(std::uint64_t count) const
{
    if (count > m_lineChangeCount || m_lineChangeCount - count > m_lineChanges.size())
        return std::nullopt;
    return std::vector<LineChange>(m_lineChanges.end() - static_cast<std::ptrdiff_t>(m_lineChangeCount - count),
                                   m_lineChanges.end());
}

bool Document::canWrap() const
{
    const auto language = m_syntax.language();
    if ((language != "html" && language != "php") || m_selections.items.size() != 1)
        return false;
    const TextRange range = rangeOf(m_selections.items.front());
    if (range.start == range.end)
        return false;
    emmet::LanguageContext context(language);
    for (int line = 0; line < range.start.line; ++line)
        context.advance(m_buffer.line(line));
    auto atStart = context;
    atStart.advance(std::string_view(m_buffer.line(range.start.line)).substr(0, range.start.column));
    for (int line = range.start.line; line < range.end.line; ++line)
        context.advance(m_buffer.line(line));
    context.advance(std::string_view(m_buffer.line(range.end.line)).substr(0, range.end.column));
    return atStart.language() == "html" && context.language() == "html";
}

Replacement Document::wrapping(TextRange range, std::string_view markup, int field, bool afterContent) const
{
    std::string content = m_buffer.text(range);
    const std::string &first = m_buffer.line(range.start.line);
    const std::string base = first.substr(0, indentLength(first));
    const std::string unit = indentUnit(m_indentation);
    const bool block = content.find('\n') != std::string::npos;
    const auto column = static_cast<std::size_t>(range.start.column);
    std::string text;
    bool trailing = false;
    if (block) {
        // Una selección desde el principio de la línea incluye su sangría: se repone delante.
        if (column < base.size()) {
            text = base.substr(column);
            content.erase(0, std::min(content.size(), base.size() - column));
        }
        // Con líneas enteras seleccionadas, el salto final queda detrás del cierre.
        trailing = !content.empty() && content.back() == '\n';
        if (trailing)
            content.pop_back();
    }

    int caret = -1;
    std::size_t markupLine = 0;
    bool placed = false;
    for (std::size_t i = 0; i <= markup.size(); ++i) {
        if (static_cast<int>(i) == field)
            caret = static_cast<int>(text.size());
        if (i == markup.size())
            break;
        if (markup[i] == '\n') {
            text += '\n' + base;
            markupLine = i + 1;
        } else if (markup[i] != emmet::Wrapping::contentMark) {
            text += markup[i];
        } else {
            const auto before = static_cast<int>(text.size());
            // Las líneas que siguen a la primera van un nivel dentro de la que abre el elemento.
            const auto words = std::min(markup.find_first_not_of(" \t", markupLine), markup.size());
            const std::string margin = base + std::string(markup.substr(markupLine, words - markupLine)) + unit;
            std::string_view rest = content;
            for (bool firstLine = true;; firstLine = false) {
                const auto end = rest.find('\n');
                std::string_view line = rest.substr(0, end);
                if (!firstLine) {
                    if (line.starts_with(base))
                        line.remove_prefix(base.size());
                    text += '\n';
                    if (!line.empty())
                        text += margin;
                }
                text += line;
                if (end == std::string_view::npos)
                    break;
                rest.remove_prefix(end + 1);
            }
            if (!placed && field < 0)
                caret = afterContent ? static_cast<int>(text.size()) : before;
            placed = true;
        }
    }
    if (trailing)
        text += '\n';
    return {range, std::move(text), 0, caret};
}

WrapStatus Document::checkWrap(std::string_view abbreviation) const
{
    return emmet::wrap(abbreviation, indentUnit(m_indentation)) ? WrapStatus::Ok : WrapStatus::Invalid;
}

WrapStatus Document::wrapWithAbbreviation(std::string_view abbreviation)
{
    if (!canWrap())
        return WrapStatus::Unavailable;
    const auto markup = emmet::wrap(abbreviation, indentUnit(m_indentation));
    if (!markup)
        return WrapStatus::Invalid;
    applyBatch({wrapping(rangeOf(m_selections.items.front()), markup->text, markup->field, markup->afterContent)});
    return WrapStatus::Ok;
}

void Document::applyTagWrap(std::string_view typed)
{
    const std::string opening(typed);
    // El cierre solo copia el nombre, sin los atributos.
    const std::string name = opening.substr(0, opening.find_first_of(" \t/"));
    const std::string markup = '<' + opening + '>' + emmet::Wrapping::contentMark + "</" + name + '>';
    applyBatch({wrapping(rangeOf(m_selections.items.front()), markup, static_cast<int>(1 + opening.size()), false)});
    m_tagWrap->name = opening;
    m_tagWrap->revision = m_revision;
}

void Document::revertTagWrap()
{
    // El historial vuelve a ser el de antes, con lo que se podía rehacer.
    undo();
    m_undo = m_tagWrap->undo;
}

bool Document::beginTagWrap()
{
    if (!canWrap())
        return false;
    m_tagWrap = TagWrap{m_selections, m_undo, m_revision, {}};
    applyTagWrap({});
    return true;
}

bool Document::setTagWrapName(std::string_view name)
{
    if (!tagWrapActive())
        return false;
    revertTagWrap();
    applyTagWrap(name);
    return true;
}

WrapStatus Document::commitTagWrap()
{
    if (!tagWrapActive()) {
        m_tagWrap.reset();
        return WrapStatus::Unavailable;
    }
    const std::string name = m_tagWrap->name.substr(0, m_tagWrap->name.find_first_of(" \t/"));
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    const auto rest = [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '.' || c == '_'; };
    if (name.empty() || !letter(name.front()) || !std::all_of(name.begin(), name.end(), rest))
        return WrapStatus::Invalid;
    m_tagWrap.reset();
    return WrapStatus::Ok;
}

void Document::cancelTagWrap()
{
    if (tagWrapActive()) {
        revertTagWrap();
        setSelections(m_tagWrap->selections);
    }
    m_tagWrap.reset();
}

bool Document::expandAbbreviation(std::string_view language, std::string_view indent)
{
    if (language != "css" && language != "html" && language != "php")
        return false;

    std::vector<Replacement> changes;
    // Las selecciones están ordenadas: las líneas completas anteriores se leen una sola vez.
    emmet::LanguageContext context(language);
    int nextLine = 0;
    for (std::size_t source = 0; source < m_selections.items.size(); ++source) {
        const auto &selection = m_selections.items[source];
        const bool backwards = selection.cursor.line < selection.anchor.line
            || (selection.cursor.line == selection.anchor.line && selection.cursor.column < selection.anchor.column);
        TextRange range{backwards ? selection.cursor : selection.anchor, backwards ? selection.anchor : selection.cursor};
        if (range.start.line != range.end.line)
            continue;
        const std::string &line = m_buffer.line(range.start.line);
        const auto prefix = std::string_view(line).substr(0, range.start.column);
        // En CSS puro solo cuenta CSS, y su longitud se calcula una vez. En HTML y PHP el lenguaje depende del
        // punto, así que sin nada que expandir en ninguno de los dos no hace falta averiguar cuál es.
        std::size_t cssLength = 0;
        const std::size_t closers = language != "css" && range.start == range.end
            ? pendingClosers(line, static_cast<std::size_t>(range.start.column)) : 0;
        if (range.start == range.end) {
            if (language == "css") {
                cssLength = emmet::abbreviationLength(prefix, "css");
                if (cssLength == 0)
                    continue;
            } else if (closers == 0 && emmet::abbreviationLength(prefix, "html") == 0
                       && emmet::abbreviationLength(prefix, "css") == 0) {
                continue;
            }
        }
        // El lenguaje depende del punto: dentro de `<?php`, `<script>` o `<style>` cambia o no hay.
        std::string_view where = "css";
        bool heredoc = false;
        if (language != "css") {
            for (; nextLine < range.start.line; ++nextLine)
                context.advance(m_buffer.line(nextLine));
            auto here = context;
            here.advance(prefix);
            heredoc = language == "php" && m_syntax.insideHtmlHeredoc(m_buffer, range.start.line);
            where = heredoc ? here.markupLanguage() : here.language();
        }
        const auto expanded = [&](std::string_view abbreviation) {
            return heredoc ? emmet::expandInPhpString(abbreviation, where, indent)
                           : emmet::expand(abbreviation, where, indent);
        };
        std::optional<emmet::Expansion> expansion;
        // Primero con los cierres que quedan delante; si así no es una abreviatura, solo lo de atrás.
        if (closers > 0 && where == "html") {
            const auto whole = std::string_view(line).substr(0, static_cast<std::size_t>(range.start.column) + closers);
            const auto length = emmet::abbreviationLength(whole, where);
            if (length > closers && whole[whole.size() - length] != '{') {
                expansion = expanded(whole.substr(whole.size() - length));
                if (expansion) {
                    range.start.column = static_cast<int>(whole.size() - length);
                    range.end.column = static_cast<int>(whole.size());
                }
            }
        }
        std::string abbreviation;
        if (!expansion && range.start == range.end) {
            const auto length = language == "css" ? cssLength : emmet::abbreviationLength(prefix, where);
            if (length == 0)
                continue;
            range.start.column -= static_cast<int>(length);
            // En el CSS de un heredoc, lo que sigue a «$» es el nombre de una variable.
            if (heredoc && where == "css" && range.start.column > 0
                && line[static_cast<std::size_t>(range.start.column) - 1] == '$')
                continue;
            abbreviation = line.substr(static_cast<std::size_t>(range.start.column), length);
        } else if (!expansion) {
            abbreviation = m_buffer.text(range);
        }
        if (!expansion)
            expansion = expanded(abbreviation);
        if (!expansion)
            continue;
        // Las líneas nuevas llevan la sangría de la línea donde está la abreviatura.
        const std::string base = line.substr(0, std::min(indentLength(line), static_cast<std::size_t>(range.start.column)));
        std::string text;
        int caret = expansion->caret;
        for (std::size_t i = 0; i < expansion->text.size(); ++i) {
            text += expansion->text[i];
            if (expansion->text[i] == '\n') {
                text += base;
                if (i < static_cast<std::size_t>(expansion->caret))
                    caret += static_cast<int>(base.size());
            }
        }
        changes.push_back({range, std::move(text), source, caret});
    }
    if (changes.empty())
        return false;
    return applyBatch(std::move(changes), UndoGroup::Kind::Other);
}

bool Document::applyBatch(std::vector<Replacement> changes)
{
    return applyBatch(std::move(changes), UndoGroup::Kind::Other);
}

bool Document::applyBatch(std::vector<Replacement> changes, UndoGroup::Kind kind, bool preserveSelections)
{
    if (revealInstead(changes))
        return false;
    auto group = EditBatch::prepare(m_buffer, m_selections, std::move(changes), preserveSelections);
    if (!group)
        return false;
    if (group->steps.empty()) {
        setSelections(std::move(group->after));
        return false;
    }

    // Los multicursores producen un grupo independiente por comando.
    if (m_selections.items.size() == 1)
        group->kind = kind;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    group->time = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    for (const auto &step : group->steps)
        apply(step, false);
    group->after = EditBatch::normalize(m_buffer, std::move(group->after));
    m_selections = group->after;
    m_undo.push(std::move(*group));
    ++m_revision;
    revealSelections();
    return true;
}

void Document::apply(const EditStep &step, bool reverse)
{
    const std::string &remove = reverse ? step.inserted : step.removed;
    const std::string &insert = reverse ? step.removed : step.inserted;
    const auto oldEnd = TextBuffer::endOf(step.at, remove);
    m_buffer.remove({step.at, oldEnd});
    const auto newEnd = m_buffer.insert(step.at, insert);
    // Los plegados siguen a su apertura; si el cambio se la lleva, se descartan.
    const auto follow = [&](std::vector<TextPosition> &anchors) {
        const auto before = [](TextPosition a, TextPosition b) {
            return std::pair(a.line, a.column) < std::pair(b.line, b.column);
        };
        std::erase_if(anchors, [&](TextPosition &anchor) {
            if (before(anchor, step.at))
                return false;
            if (before(anchor, oldEnd))
                return true;
            if (anchor.line == oldEnd.line)
                anchor.column += newEnd.column - oldEnd.column;
            anchor.line += newEnd.line - oldEnd.line;
            return false;
        });
    };
    const std::size_t folded = m_folded.size();
    follow(m_folded);
    if (m_foldPreview)
        follow(*m_foldPreview);
    if (folded != m_folded.size())
        foldsChanged();
    constexpr std::size_t keptChanges = 512;
    if (m_lineChanges.size() == keptChanges)
        m_lineChanges.erase(m_lineChanges.begin());
    m_lineChanges.push_back({step.at.line, oldEnd.line - step.at.line + 1, newEnd.line - step.at.line + 1});
    ++m_lineChangeCount;
    if (m_buffer.byteSize() > Syntax::maxBytes) {
        m_syntax.clear();
    } else {
        // Se sigue el mismo orden que el búfer, también al deshacer un lote.
        m_syntax.invalidate(step.at.line, oldEnd.line - step.at.line + 1, newEnd.line - step.at.line + 1);
    }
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
    revealSelections();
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
    revealSelections();
    return true;
}

}
