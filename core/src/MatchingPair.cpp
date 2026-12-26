#include "editor/Document.hpp"
#include "editor/Emmet.hpp"

#include <algorithm>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace editor {
namespace {

// Lo que se mira alrededor de un «>» tecleado, para no recorrer un archivo enorme en cada pulsación.
constexpr int closingScanLines = 5000;
// Las mismas líneas hacia atrás que admite la sangría para una apertura repartida.
constexpr int openTagLines = 20;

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

/// Las columnas de la línea que abren algo sin cerrarlo en ella, de izquierda a derecha. Lo que abre y cierra
/// en la misma línea no se pliega, y buscar la pareja de cada uno es carísimo en un archivo minificado.
std::vector<int> openColumns(const Document &document, int line)
{
    std::vector<int> columns;
    if (unreliable(document, line))
        return columns;
    const std::string &text = document.buffer().line(line);
    if (text.find_first_of("{([<") == std::string::npos)
        return columns;
    const auto spans = document.syntaxSpans(line);

    std::vector<bool> literal(text.size(), false);
    for (const auto &span : spans) {
        const auto start = static_cast<std::size_t>(span.start);
        if (start >= text.size() || !isLiteral({&span, 1}, text, start))
            continue;
        const auto end = std::min(start + static_cast<std::size_t>(span.length), text.size());
        for (std::size_t i = start; i < end; ++i)
            literal[i] = true;
    }
    std::vector<int> open[openers.size()];
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (literal[i])
            continue;
        if (const auto kind = openers.find(text[i]); kind != std::string_view::npos)
            open[kind].push_back(static_cast<int>(i));
        else if (const auto closing = closers.find(text[i]); closing != std::string_view::npos && !open[closing].empty())
            open[closing].pop_back();
    }
    for (const auto &left : open)
        columns.insert(columns.end(), left.begin(), left.end());

    if (document.language() == "html" || document.language() == "php") {
        for (auto at = text.find("<!--"); at != std::string::npos; at = text.find("<!--", at + 4)) {
            if (text.find("-->", at + 4) == std::string::npos) {
                columns.push_back(static_cast<int>(at));
                break;
            }
        }
        std::map<std::string, std::vector<int>> tags;
        for (const Tag &tag : tagsIn(document, line)) {
            if (tag.closing) {
                if (auto &same = tags[tag.name]; !same.empty())
                    same.pop_back();
                continue;
            }
            if (emmet::isVoidElement(tag.name))
                continue;
            // El «/>» de una autocerrada: no abre nada que un cierre posterior pueda reclamar.
            auto span = std::lower_bound(spans.begin(), spans.end(), tag.nameEnd,
                                         [](const SyntaxSpan &item, int column) { return item.start < column; });
            char end = 0;
            for (; span != spans.end() && !end; ++span) {
                const char first = text[static_cast<std::size_t>(span->start)];
                if (static_cast<SyntaxStyle>(span->style) == SyntaxStyle::Tag
                    && (first == '>' || first == '/' || first == '<'))
                    end = first;
            }
            if (end != '/' && end != '<')
                tags[tag.name].push_back(tag.nameStart - 1);
        }
        for (const auto &[name, left] : tags)
            columns.insert(columns.end(), left.begin(), left.end());
    }
    std::sort(columns.begin(), columns.end());
    return columns;
}

bool equalsIgnoringCase(std::string_view text, std::string_view lowerName)
{
    return std::equal(text.begin(), text.end(), lowerName.begin(), lowerName.end(), [](char a, char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    });
}

/// Cuántas aperturas de «name» siguen sin cerrar antes de «before».
int unclosedBefore(const Document &document, TextPosition before, std::string_view name)
{
    int closed = 0;
    int unclosed = 0;
    for (int line = before.line; line >= std::max(0, before.line - closingScanLines); --line) {
        const auto tags = tagsIn(document, line);
        for (auto tag = tags.rbegin(); tag != tags.rend(); ++tag) {
            if ((line == before.line && tag->nameStart >= before.column) || tag->name != name)
                continue;
            if (tag->closing)
                ++closed;
            else if (!hasContent(document, *tag))
                continue;
            else if (closed > 0)
                --closed;
            else
                ++unclosed;
        }
    }
    return unclosed;
}

/// El nombre del cierre que pide un «>» tecleado en «caret», tal como está escrito; vacío si no pide ninguno
/// o hay duda sobre dónde cae.
std::string closingNameFor(const Document &document, Syntax &syntax, TextPosition caret)
{
    const TextBuffer &buffer = document.buffer();
    const std::string &line = buffer.line(caret.line);
    const auto column = static_cast<std::size_t>(caret.column);
    if (column == 0 || line.size() > Syntax::maxLineUnits)
        return {};
    const std::string typed = line.substr(0, column) + '>' + line.substr(column);

    std::string name;
    std::string lower;
    int ancestors = 0;
    int depth = 0;
    int excess = 0;
    bool opening = false;
    bool wanted = false;
    syntax.preview(buffer, caret.line, typed, closingScanLines,
                   [&](int at, std::string_view text, std::span<const SyntaxSpan> spans) {
        std::size_t first = 0;
        if (at == caret.line) {
            // El «>» tiene que cerrar una etiqueta: ni «/>», ni «?>», ni texto, cadena, comentario o código.
            while (first < spans.size() && spans[first].start != caret.column)
                ++first;
            if (first == spans.size() || spans[first].length != 1
                || static_cast<SyntaxStyle>(spans[first].style) != SyntaxStyle::Tag)
                return false;
            // La apertura es el «<nombre» anterior más cercano; los de PHP («<?») no cuentan.
            bool found = false;
            for (int back = caret.line; !found && back >= std::max(0, caret.line - openTagLines); --back) {
                const std::string_view source = back == caret.line ? text : std::string_view(buffer.line(back));
                const auto lineSpans = back == caret.line ? spans.first(first) : document.syntaxSpans(back);
                for (auto span = lineSpans.rbegin(); span != lineSpans.rend(); ++span) {
                    const auto start = static_cast<std::size_t>(span->start);
                    if (static_cast<SyntaxStyle>(span->style) != SyntaxStyle::Tag || source[start] != '<'
                        || source.substr(start).starts_with("<?"))
                        continue;
                    const auto end = std::min(source.find_first_of(" \t/<>", start + 1), source.size());
                    name = source.substr(start + 1, end - start - 1);
                    if (name.empty() || name.front() == '!')
                        return false;
                    lower = name;
                    for (char &c : lower) {
                        if (c >= 'A' && c <= 'Z')
                            c = static_cast<char>(c - 'A' + 'a');
                    }
                    if (emmet::isVoidElement(lower))
                        return false;
                    ancestors = unclosedBefore(document, {back, static_cast<int>(start)}, lower);
                    found = true;
                    break;
                }
            }
            if (!found)
                return false;
            wanted = true;
            ++first;
        }
        // Un cierre que sobra más adelante es de esta apertura, salvo que lo reclame un contenedor.
        for (std::size_t i = first; i < spans.size(); ++i) {
            if (static_cast<SyntaxStyle>(spans[i].style) != SyntaxStyle::Tag)
                continue;
            auto start = static_cast<std::size_t>(spans[i].start);
            if (text[start] == '>') {
                depth += opening;
                opening = false;
            } else if (text[start] == '/') {
                opening = false;
            } else if (text[start] == '<' && !text.substr(start).starts_with("<?")) {
                const bool closing = text.substr(start).starts_with("</");
                start += closing ? 2 : 1;
                const auto end = std::min(text.find_first_of(" \t/<>", start), text.size());
                const bool same = equalsIgnoringCase(text.substr(start, end - start), lower);
                opening = same && !closing;
                if (same && closing) {
                    if (depth > 0)
                        --depth;
                    else if (++excess > ancestors)
                        wanted = false;
                }
            }
        }
        return wanted;
    });
    return wanted ? name : std::string();
}

/// Si hasta el cursor solo hay sangría y un cierre a medio escribir, y su apertura está menos sangrada, el
/// cambio que lo alinea con ella y le pone el «>».
std::optional<std::pair<TextRange, std::string>> outdentedClosingTag(const Document &document, TextPosition caret)
{
    const std::string &line = document.buffer().line(caret.line);
    const auto indent = line.find_first_not_of(" \t");
    const auto column = static_cast<std::size_t>(caret.column);
    if (indent == std::string::npos || indent + 2 >= column || line.compare(indent, 2, "</") != 0
        || line.substr(indent + 2, column - indent - 2).find_first_of("<>/") != std::string::npos)
        return std::nullopt;
    const auto pair = tagPair(document, {caret.line, static_cast<int>(indent) + 2});
    if (!pair)
        return std::nullopt;
    const std::string &opening = document.buffer().line(pair->open.start.line);
    const std::string base = opening.substr(0, opening.find_first_not_of(" \t"));
    if (base.size() >= indent)
        return std::nullopt;
    return std::pair(TextRange{{caret.line, 0}, caret}, base + line.substr(indent, column - indent) + '>');
}

}

std::optional<Fold> Document::foldFrom(TextPosition anchor) const
{
    if (anchor.line < 0 || anchor.line >= m_buffer.lineCount()
        || (!language().empty() && (m_buffer.byteSize() > Syntax::maxBytes || m_buffer.lineCount() > Syntax::maxLines))
        || unreliable(*this, anchor.line))
        return std::nullopt;
    const std::string &text = m_buffer.line(anchor.line);
    const auto column = static_cast<std::size_t>(anchor.column);
    if (anchor.column < 0 || column >= text.size())
        return std::nullopt;
    const bool markup = language() == "html" || language() == "php";
    std::optional<Fold> fold;
    if (const auto kind = openers.find(text[column]); kind != std::string_view::npos) {
        if (isLiteral(syntaxSpans(anchor.line), text, column))
            return std::nullopt;
        constexpr std::string_view labels[] = {"{...}", "(...)", "[...]"};
        if (const auto pair = delimiterPair(*this, anchor.line, anchor.column))
            fold = Fold{anchor, {anchor, pair->close.end}, labels[kind]};
    } else if (markup && std::string_view(text).substr(column).starts_with("<!--")) {
        const auto spans = syntaxSpans(anchor.line);
        if (std::none_of(spans.begin(), spans.end(), [&](const SyntaxSpan &span) {
                return span.start == anchor.column && static_cast<SyntaxStyle>(span.style) == SyntaxStyle::Comment;
            }))
            return std::nullopt;
        for (int line = anchor.line; !fold && line < m_buffer.lineCount(); ++line) {
            const auto end = m_buffer.line(line).find("-->", line == anchor.line ? column + 4 : 0);
            if (end != std::string::npos)
                fold = Fold{anchor, {{anchor.line, anchor.column + 4}, {line, static_cast<int>(end)}}, "..."};
        }
    } else if (markup && text[column] == '<') {
        for (const Tag &tag : tagsIn(*this, anchor.line)) {
            if (tag.closing || tag.nameStart != anchor.column + 1 || !hasContent(*this, tag))
                continue;
            const auto pair = tagPair(*this, {anchor.line, tag.nameStart});
            if (!pair)
                break;
            // Lo que se esconde empieza tras el «>» de la apertura y acaba antes del «</».
            for (int line = anchor.line; !fold && line <= pair->close.start.line; ++line) {
                const std::string &source = m_buffer.line(line);
                for (const auto &span : syntaxSpans(line)) {
                    if (static_cast<SyntaxStyle>(span.style) == SyntaxStyle::Tag
                        && source[static_cast<std::size_t>(span.start)] == '>'
                        && (line > anchor.line || span.start >= tag.nameEnd)) {
                        fold = Fold{anchor, {{line, span.start + 1},
                                             {pair->close.start.line, pair->close.start.column - 2}}, "..."};
                        break;
                    }
                }
            }
        }
    }
    if (!fold || fold->hidden.end.line <= fold->hidden.start.line)
        return std::nullopt;
    return fold;
}

std::optional<Fold> Document::foldableAt(int line) const
{
    if (line < 0 || line >= m_buffer.lineCount())
        return std::nullopt;
    // Las flechas se piden en cada redibujado: el resultado vale mientras no cambie el texto.
    if (m_foldableRevision != m_revision || m_foldableLanguage != language() || m_foldable.size() > 20000) {
        m_foldable.clear();
        m_foldableRevision = m_revision;
        m_foldableLanguage = language();
    }
    if (const auto known = m_foldable.find(line); known != m_foldable.end())
        return known->second;
    std::optional<Fold> fold;
    for (const int column : openColumns(*this, line)) {
        if ((fold = foldFrom({line, column})))
            break;
    }
    m_foldable.emplace(line, fold);
    return fold;
}

bool Document::typeTagEnd()
{
    const bool markup = language() == "html" || language() == "php";
    // Cada cursor se analiza con los «>» de los anteriores ya puestos: sin ellos, lo que sigue a una apertura
    // se lee como parte de ella. Con varios se trabaja sobre una copia.
    std::optional<Document> copy;
    if (markup && m_selections.items.size() > 1)
        copy = *this;
    Document &probe = copy ? *copy : *this;

    std::vector<Replacement> changes;
    changes.reserve(m_selections.items.size());
    bool closed = false;
    int shiftedLine = -1;
    int shift = 0;
    for (std::size_t i = 0; i < m_selections.items.size(); ++i) {
        const Selection &item = m_selections.items[i];
        const bool empty = item.cursor == item.anchor;
        const bool forward = std::pair(item.anchor.line, item.anchor.column) <= std::pair(item.cursor.line, item.cursor.column);
        const TextRange range = forward ? TextRange{item.anchor, item.cursor} : TextRange{item.cursor, item.anchor};
        std::string text = ">";
        if (markup && empty) {
            if (item.cursor.line != shiftedLine) {
                shiftedLine = item.cursor.line;
                shift = 0;
            }
            const TextPosition at{item.cursor.line, item.cursor.column + shift};
            // Un cursor anterior en la misma línea cae dentro de la sangría: los dos cambios se pisarían.
            std::optional<std::pair<TextRange, std::string>> outdented;
            if (changes.empty() || changes.back().range.end.line != item.cursor.line)
                outdented = outdentedClosingTag(probe, at);
            const std::string name = outdented ? std::string() : closingNameFor(probe, probe.m_syntax, at);
            if (!name.empty()) {
                closed = true;
                text = "></" + name + '>';
            }
            if (copy) {
                // En la copia basta el «>»: la sangría no cambia cómo se leen las líneas siguientes.
                const std::string added = outdented ? ">" : text;
                copy->m_buffer.insert(at, added);
                copy->m_syntax.invalidate(at.line, 1, 1);
                shift += static_cast<int>(added.size());
            }
            if (outdented) {
                closed = true;
                const int caret = static_cast<int>(outdented->second.size());
                changes.push_back({outdented->first, std::move(outdented->second), i, caret});
                continue;
            }
        }
        changes.push_back({range, std::move(text), i, 1});
    }
    // Sin cierre que añadir ni línea que alinear es una escritura corriente, que se agrupa al deshacer.
    return closed ? applyBatch(std::move(changes)) : insertText(">");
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
