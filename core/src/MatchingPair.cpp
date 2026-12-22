#include "editor/Document.hpp"
#include "editor/Emmet.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace editor {
namespace {

constexpr std::string_view openers = "{([";
constexpr std::string_view closers = "})]";

/// Si el byte en «column» es texto de un comentario, una cadena o una expresión regular.
bool isLiteral(std::span<const SyntaxSpan> spans, std::string_view line, std::size_t column)
{
    for (const auto &span : spans) {
        const auto start = static_cast<std::size_t>(span.start);
        if (column < start || column >= start + static_cast<std::size_t>(span.length))
            continue;
        const auto style = static_cast<SyntaxStyle>(span.style);
        if (style == SyntaxStyle::Comment || style == SyntaxStyle::String || style == SyntaxStyle::Key)
            return true;
        if (style == SyntaxStyle::Escape) {
            // El resaltado también llama «Escape» a los «${» y «}» de una interpolación, que son código.
            const auto text = line.substr(start, static_cast<std::size_t>(span.length));
            return text != "${" && text != "}";
        }
    }
    return false;
}

/// Una línea así no se resalta: no se sabe qué es texto y qué es código.
bool unreliable(const Document &document, int line)
{
    return !document.language().empty() && document.buffer().line(line).size() > Syntax::maxLineUnits;
}

struct Tag {
    int line;
    int nameStart;
    int nameEnd;
    bool closing;
    std::string name; // en minúsculas
};

TextRange nameRange(const Tag &tag)
{
    return {{tag.line, tag.nameStart}, {tag.line, tag.nameEnd}};
}

/// Las aperturas y cierres cuyo «<» está en la línea, fuera de cadenas, comentarios y bloques PHP.
std::vector<Tag> tagsIn(const Document &document, int line)
{
    std::vector<Tag> tags;
    const std::string &text = document.buffer().line(line);
    if (text.find('<') == std::string::npos)
        return tags;
    for (const auto &span : document.syntaxSpans(line)) {
        auto at = static_cast<std::size_t>(span.start);
        if (static_cast<SyntaxStyle>(span.style) != SyntaxStyle::Tag || text[at] != '<')
            continue;
        const bool closing = ++at < text.size() && text[at] == '/';
        if (closing)
            ++at;
        const auto end = std::min(text.find_first_of(" \t/<>", at), text.size());
        if (end == at || text[at] == '!' || text[at] == '?')
            continue;
        std::string name = text.substr(at, end - at);
        for (char &c : name) {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        tags.push_back({line, static_cast<int>(at), static_cast<int>(end), closing, std::move(name)});
    }
    return tags;
}

/// Si la apertura tiene contenido: falso para las vacías, las autocerradas y las que no llegan a su «>».
bool hasContent(const Document &document, const Tag &tag)
{
    if (emmet::isVoidElement(tag.name))
        return false;
    for (int line = tag.line; line < document.buffer().lineCount(); ++line) {
        const std::string &text = document.buffer().line(line);
        if (text.find_first_of("<>") == std::string::npos)
            continue;
        for (const auto &span : document.syntaxSpans(line)) {
            if (static_cast<SyntaxStyle>(span.style) != SyntaxStyle::Tag || (line == tag.line && span.start < tag.nameEnd))
                continue;
            const char first = text[static_cast<std::size_t>(span.start)];
            if (first == '>' || first == '/')
                return first == '>';
            if (first == '<')
                return false;
        }
    }
    return false;
}

std::optional<MatchingPair> tagPair(const Document &document, TextPosition caret)
{
    std::optional<Tag> origin;
    for (auto &tag : tagsIn(document, caret.line)) {
        if (caret.column >= tag.nameStart && caret.column <= tag.nameEnd)
            origin = std::move(tag);
    }
    if (!origin || (!origin->closing && !hasContent(document, *origin)))
        return std::nullopt;

    const bool forward = !origin->closing;
    const int step = forward ? 1 : -1;
    int depth = 0;
    for (int line = origin->line; line >= 0 && line < document.buffer().lineCount(); line += step) {
        if (unreliable(document, line))
            return std::nullopt;
        auto tags = tagsIn(document, line);
        if (!forward)
            std::reverse(tags.begin(), tags.end());
        for (const Tag &tag : tags) {
            if (line == origin->line && (forward ? tag.nameStart <= origin->nameStart : tag.nameStart >= origin->nameStart))
                continue;
            if (tag.name != origin->name || (!tag.closing && !hasContent(document, tag)))
                continue;
            // Otra del mismo sentido que la de partida abre un nivel; la contraria lo cierra.
            if (tag.closing == origin->closing)
                ++depth;
            else if (depth > 0)
                --depth;
            else
                return forward ? MatchingPair{nameRange(*origin), nameRange(tag)}
                               : MatchingPair{nameRange(tag), nameRange(*origin)};
        }
    }
    return std::nullopt;
}

/// El delimitador que toca el cursor, con preferencia por el de la derecha.
std::optional<int> delimiterAt(const Document &document, TextPosition caret)
{
    const std::string &text = document.buffer().line(caret.line);
    for (const int column : {caret.column, caret.column - 1}) {
        if (column < 0 || column >= static_cast<int>(text.size()))
            continue;
        const char c = text[static_cast<std::size_t>(column)];
        if ((openers.find(c) != std::string_view::npos || closers.find(c) != std::string_view::npos)
            && !isLiteral(document.syntaxSpans(caret.line), text, static_cast<std::size_t>(column)))
            return column;
    }
    return std::nullopt;
}

std::optional<MatchingPair> delimiterPair(const Document &document, int originLine, int originColumn)
{
    const char origin = document.buffer().line(originLine)[static_cast<std::size_t>(originColumn)];
    const bool forward = openers.find(origin) != std::string_view::npos;
    const auto kind = forward ? openers.find(origin) : closers.find(origin);
    const char other = forward ? closers[kind] : openers[kind];
    const std::string wanted{origin, other};
    const int step = forward ? 1 : -1;
    const auto at = [](int line, int column) { return TextRange{{line, column}, {line, column + 1}}; };

    int depth = 0;
    for (int line = originLine; line >= 0 && line < document.buffer().lineCount(); line += step) {
        const std::string &text = document.buffer().line(line);
        const auto size = static_cast<int>(text.size());
        int column = line == originLine ? originColumn + step : forward ? 0 : size - 1;
        if (column < 0 || column >= size || text.find_first_of(wanted) == std::string::npos)
            continue;
        if (unreliable(document, line))
            return std::nullopt;
        const auto spans = document.syntaxSpans(line);
        for (; column >= 0 && column < size; column += step) {
            const char c = text[static_cast<std::size_t>(column)];
            if ((c != origin && c != other) || isLiteral(spans, text, static_cast<std::size_t>(column)))
                continue;
            if (c == origin)
                ++depth;
            else if (depth > 0)
                --depth;
            else
                return forward ? MatchingPair{at(originLine, originColumn), at(line, column)}
                               : MatchingPair{at(line, column), at(originLine, originColumn)};
        }
    }
    return std::nullopt;
}

}

std::optional<MatchingPair> Document::matchingPair(TextPosition caret) const
{
    caret = m_buffer.clamp(caret);
    // Con lenguaje pero sin resaltado por tamaño, las cadenas y comentarios pasarían por código.
    if ((!language().empty() && (m_buffer.byteSize() > Syntax::maxBytes || m_buffer.lineCount() > Syntax::maxLines))
        || unreliable(*this, caret.line))
        return std::nullopt;
    if (const auto column = delimiterAt(*this, caret))
        return delimiterPair(*this, caret.line, *column);
    if (language() == "html" || language() == "php")
        return tagPair(*this, caret);
    return std::nullopt;
}

bool Document::jumpToMatchingPair()
{
    Selections next = m_selections;
    bool moved = false;
    for (Selection &item : next.items) {
        if (item.cursor != item.anchor)
            continue;
        const TextPosition caret = item.cursor;
        const auto pair = matchingPair(caret);
        if (!pair)
            continue;
        const auto touches = [&](const TextRange &end) {
            return end.start.line == caret.line && caret.column >= end.start.column && caret.column <= end.end.column;
        };
        // Entre «(» y «)» el cursor toca los dos: cuenta el de la derecha, como al buscar la pareja.
        const bool onClose = pair->close.start == caret || !touches(pair->open);
        const TextRange &from = onClose ? pair->close : pair->open;
        const TextRange &to = onClose ? pair->open : pair->close;
        TextPosition target{to.start.line, to.start.column + caret.column - from.start.column};
        // Detrás de un delimitador puede empezar otro, y la segunda pulsación iría a ese.
        const auto back = matchingPair(target);
        if (!back || back->open.start != pair->open.start)
            target = to.start;
        item = {target, target};
        moved = true;
    }
    if (moved)
        setSelections(std::move(next));
    return moved;
}

std::optional<MatchingPair> Document::highlightedPair() const
{
    const Selection &primary = m_selections.items[m_selections.primary];
    if (primary.cursor != primary.anchor)
        return std::nullopt;
    if (!m_pairCache || m_pairCache->revision != m_revision || m_pairCache->caret != primary.cursor
        || m_pairCache->language != language())
        m_pairCache = PairCache{m_revision, primary.cursor, std::string(language()), matchingPair(primary.cursor)};
    return m_pairCache->pair;
}

}
