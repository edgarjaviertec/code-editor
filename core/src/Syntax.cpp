// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Syntax.hpp"
#include "editor/RegExp.hpp"
#include "editor/TextBuffer.hpp"
#include "editor/Unicode.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <new>
#include <unordered_set>

namespace editor {
namespace {

using Words = std::unordered_set<std::string_view>;

Words words(std::string_view list)
{
    Words result;
    while (!list.empty()) {
        const auto end = list.find(' ');
        result.insert(list.substr(0, end));
        if (end == std::string_view::npos)
            break;
        list.remove_prefix(end + 1);
    }
    return result;
}

const Words &cKeywords()
{
    static const auto set = words(
        "break case const continue default do else enum extern for goto if inline register restrict "
        "return sizeof static struct switch typedef union volatile while _Atomic _Generic "
        "_Noreturn _Static_assert _Thread_local alignas alignof static_assert thread_local typeof typeof_unqual");
    return set;
}

const Words &cppKeywords()
{
    static const auto set = words(
        "and and_eq asm bitand bitor catch class co_await co_return co_yield compl concept consteval constexpr constinit "
        "const_cast decltype delete dynamic_cast explicit export final friend mutable namespace new noexcept not not_eq "
        "operator or or_eq override private protected public reinterpret_cast requires static_cast template this throw "
        "try typeid typename using virtual xor xor_eq");
    return set;
}

const Words &types()
{
    static const auto set = words(
        "void bool _Bool char short int long float double signed unsigned auto size_t ssize_t "
        "int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t wchar_t char8_t char16_t char32_t "
        "intptr_t uintptr_t ptrdiff_t FILE");
    return set;
}

const Words &constants()
{
    static const auto set = words("NULL true false EOF stdin stdout stderr nullptr");
    return set;
}

bool asciiSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

std::size_t next(std::string_view text, std::size_t at)
{
    ++at;
    while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80)
        ++at;
    return at;
}

bool identifier(std::string_view text, std::size_t at, bool first)
{
    const auto c = static_cast<unsigned char>(text[at]);
    if (c < 0x80)
        return letter(text[at]) || (!first && digit(text[at]));
    static thread_local const RegExp start(R"(\A\p{XID_Start}\z)");
    static thread_local const RegExp continuation(R"(\A\p{XID_Continue}\z)");
    return (first ? start : continuation).find(text.substr(at, next(text, at) - at), 0).has_value();
}

const Words &jsKeywords()
{
    static const auto set = words(
        "async await break case catch class const continue debugger default delete do else export extends finally "
        "for function if import in instanceof let new return super switch this throw try typeof var void while with yield");
    return set;
}

/// Palabras que solo son clave según el contexto: «set» y «from» también son nombres corrientes.
const Words &jsContextualKeywords()
{
    static const auto set = words("as from get of set static");
    return set;
}

const Words &jsConstants()
{
    static const auto set = words("true false null undefined NaN Infinity console window document globalThis");
    return set;
}

/// Tras estas palabras un «/» abre una expresión regular, no una división.
const Words &jsRegexKeywords()
{
    static const auto set = words("return typeof case in of delete void throw new else do yield await instanceof");
    return set;
}

bool jsIdentStart(char c)
{
    return letter(c) || c == '$' || static_cast<unsigned char>(c) >= 0x80;
}

bool jsIdentChar(char c)
{
    return jsIdentStart(c) || digit(c);
}

bool equalsNoCase(std::string_view a, std::string_view lowerB)
{
    return a.size() == lowerB.size() && std::equal(a.begin(), a.end(), lowerB.begin(), [](char x, char y) {
        return (x >= 'A' && x <= 'Z' ? static_cast<char>(x + 'a' - 'A') : x) == y;
    });
}

/// El lenguaje de un <script> según su atributo type. Sin type o con un tipo de JavaScript es JavaScript; los
/// de datos JSON (incluido importmap) se resaltan como JSON; cualquier otro (plantillas, por ejemplo) se deja
/// como texto, porque no es código que el motor conozca.
std::uint8_t scriptKindOf(std::string_view type)
{
    while (!type.empty() && asciiSpace(type.front()))
        type.remove_prefix(1);
    while (!type.empty() && asciiSpace(type.back()))
        type.remove_suffix(1);
    constexpr std::string_view javascript[] = {
        "", "module", "text/javascript", "application/javascript", "text/ecmascript", "application/ecmascript",
        "application/x-javascript", "text/jsx",
    };
    for (const auto known : javascript) {
        if (equalsNoCase(type, known))
            return 1;
    }
    if (equalsNoCase(type, "importmap") || equalsNoCase(type, "speculationrules") || equalsNoCase(type, "application/json")
        || (type.size() > 5 && equalsNoCase(type.substr(type.size() - 5), "+json")))
        return 3;
    return 4;
}

/// PHP no distingue mayúsculas en sus palabras clave: «IF» y «if» son lo mismo.
const Words &phpKeywords()
{
    static const auto set = words(
        "abstract and array as break callable case catch class clone const continue declare default die do echo else "
        "elseif empty enddeclare endfor endforeach endif endswitch endwhile enum eval exit extends final finally fn for "
        "foreach function global goto if implements include include_once instanceof insteadof interface isset list match "
        "namespace new or print private protected public readonly require require_once return static switch throw trait "
        "try unset use var while xor yield");
    return set;
}

const Words &phpTypes()
{
    static const auto set = words("int float string bool mixed void never object iterable self parent");
    return set;
}

/// Tras estas palabras sigue el nombre de una clase.
const Words &phpClassKeywords()
{
    static const auto set = words("new extends implements instanceof class interface trait enum");
    return set;
}

bool phpIdentStart(char c)
{
    return letter(c) || static_cast<unsigned char>(c) >= 0x80;
}

bool phpIdentChar(char c)
{
    return phpIdentStart(c) || digit(c);
}

std::string lowerCase(std::string_view word)
{
    std::string result(word);
    for (auto &c : result) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 'a' - 'A');
    }
    return result;
}

/// Un nombre en mayúsculas, como ABSPATH, WP_DEBUG o __LINE__, es una constante.
bool phpConstantName(std::string_view word)
{
    int letters = 0;
    for (const char c : word) {
        if (c >= 'A' && c <= 'Z')
            ++letters;
        else if (c != '_' && !digit(c))
            return false;
    }
    return letters > 0 && word.size() >= 2 && !digit(word.front());
}

/// La etiqueta de un heredoc viaja en el estado como un hash, porque el estado cabe en pocos bytes.
std::uint32_t labelHash(std::string_view label)
{
    std::uint32_t hash = 2166136261u;
    for (const char c : label)
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    return hash;
}

bool cssIdentStart(char c)
{
    return letter(c) || c == '-' || static_cast<unsigned char>(c) >= 0x80;
}

bool cssIdentChar(char c)
{
    return cssIdentStart(c) || digit(c);
}

bool hexDigit(char c)
{
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/// Las reglas @ cuyo bloque contiene otras reglas y no declaraciones.
bool cssContainerRule(std::string_view name)
{
    // @-webkit-keyframes y similares llevan prefijo de fabricante.
    return name == "@media" || name == "@supports" || name == "@layer" || name == "@container" || name == "@document"
        || name == "@scope" || name == "@starting-style" || name.ends_with("keyframes");
}

std::size_t numberEnd(std::string_view text, std::size_t at, bool cpp)
{
    const bool hex = text.substr(at, 2) == "0x" || text.substr(at, 2) == "0X";
    const std::string_view exponent = hex ? "pP" : "eE";
    for (auto i = at + 1; i < text.size(); ++i) {
        const char c = text[i];
        const bool exponentSign = (c == '+' || c == '-') && exponent.find(text[i - 1]) != exponent.npos;
        const bool separator = cpp && c == '\'' && i + 1 < text.size()
            && (digit(text[i + 1]) || letter(text[i + 1]));
        if (!letter(c) && !digit(c) && c != '.' && !separator && !exponentSign)
            return i;
    }
    return text.size();
}

void add(std::vector<SyntaxSpan> *spans, std::size_t start, std::size_t end, SyntaxStyle style)
{
    if (spans && end > start)
        spans->push_back({static_cast<int>(start), static_cast<int>(end - start), static_cast<std::uint32_t>(style)});
}

}

std::string_view Syntax::languageForExtension(std::string_view extension)
{
    if (extension == ".C" || extension == ".H")
        return "cpp";
    std::array<char, 5> lower{};
    if (extension.size() > lower.size())
        return {};
    std::transform(extension.begin(), extension.end(), lower.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c;
    });
    extension = std::string_view(lower.data(), extension.size());
    if (extension == ".c" || extension == ".h")
        return "c";
    static constexpr std::string_view cpp[] = {
        ".cpp", ".cc", ".cxx", ".c++", ".hpp", ".hh", ".hxx", ".h++", ".ipp", ".tpp", ".inl",
    };
    if (std::find(std::begin(cpp), std::end(cpp), extension) != std::end(cpp))
        return "cpp";
    if (extension == ".html" || extension == ".htm")
        return "html";
    if (extension == ".css")
        return "css";
    if (extension == ".js" || extension == ".mjs" || extension == ".cjs" || extension == ".jsx")
        return "js";
    if (extension == ".json")
        return "json";
    return extension == ".php" ? "php" : "";
}

void Syntax::setLanguage(std::string_view id)
{
    const Language language = id == "c"      ? Language::C
                              : id == "cpp"  ? Language::Cpp
                              : id == "html" ? Language::Html
                              : id == "css"  ? Language::Css
                              : id == "js"   ? Language::Js
                              : id == "json" ? Language::Json
                              : id == "php"  ? Language::Php
                                             : Language::Plain;
    if (language == m_language)
        return;
    m_language = language;
    clear();
}

std::string_view Syntax::language() const
{
    switch (m_language) {
    case Language::C: return "c";
    case Language::Cpp: return "cpp";
    case Language::Html: return "html";
    case Language::Css: return "css";
    case Language::Js: return "js";
    case Language::Json: return "json";
    case Language::Php: return "php";
    case Language::Plain: break;
    }
    return "";
}

Syntax::State Syntax::makeState(Mode mode, std::uint8_t sub, std::uint32_t data, std::uint8_t inner, std::uint64_t host)
{
    State state;
    state.mode = mode;
    state.sub = sub;
    state.inner = inner;
    state.data = data;
    state.host = host;
    return state;
}

Syntax::State Syntax::initialState() const
{
    switch (m_language) {
    case Language::Html:
    case Language::Php: return makeState(Mode::Markup, 0);
    case Language::Css: return makeState(Mode::Css, 0);
    case Language::Js: return makeState(Mode::Js, 0);
    case Language::Json: return makeState(Mode::Json, 0);
    case Language::C:
    case Language::Cpp:
    case Language::Plain: break;
    }
    return makeState(Mode::Code, 0);
}

Syntax::State Syntax::highlight(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const
{
    // En un .php el texto de fuera de los bloques PHP es HTML: todo pasa por el despachador de plantillas.
    if (m_language == Language::Php)
        return highlightPhpTemplate(text, incoming, spans);
    switch (incoming.mode) {
    case Mode::Markup: return highlightMarkup(text, incoming, spans);
    case Mode::Css: return highlightCss(text, incoming, spans);
    case Mode::Js: return highlightJs(text, incoming, spans);
    case Mode::Json: return highlightJson(text, incoming, spans);
    case Mode::Php: return highlightPhpTemplate(text, incoming, spans);
    case Mode::Code:
    case Mode::Unknown: break;
    }
    return highlightCode(text, incoming, spans);
}

void Syntax::clear()
{
    m_states.clear();
    m_spans.clear();
    m_firstDirty = 0;
    m_lastChanged = -1;
}

void Syntax::invalidate(int firstLine, int removed, int added)
{
    const int known = static_cast<int>(m_states.size());
    if (firstLine < 0 || firstLine >= known || removed < 0 || added < 0)
        return;
    if (removed == 1 && added == 1) {
        if (!m_spans.empty()) {
            auto &cached = m_spans[static_cast<std::size_t>(firstLine) % m_spans.size()];
            if (cached.line == firstLine)
                cached.line = -1;
        }
    } else {
        ++m_generation;
    }

    // Si otro recorrido quedó a medias, solo se puede converger a partir de su frontera.
    if (m_firstDirty < known)
        m_lastChanged = std::max(m_lastChanged, m_firstDirty - 1);
    m_firstDirty = std::min(m_firstDirty, firstLine);
    if (removed >= known - firstLine) {
        // Más allá de la última línea conocida no hay estados que desplazar.
        m_states.resize(firstLine);
        m_lastChanged = std::min(m_lastChanged, firstLine - 1);
        return;
    }
    auto begin = m_states.begin() + firstLine;
    if (added > removed) {
        try {
            m_states.insert(begin + removed, added - removed, LineState{});
        } catch (const std::bad_alloc &) {
            // Perder la caché es recuperable; la edición del búfer ya se aplicó.
            clear();
            return;
        }
    } else if (removed > added) {
        m_states.erase(begin + added, begin + removed);
    }
    std::fill_n(m_states.begin() + firstLine, added, LineState{});

    const int oldEnd = firstLine + removed;
    if (m_lastChanged >= oldEnd)
        m_lastChanged += added - removed;
    else if (m_lastChanged >= firstLine)
        m_lastChanged = firstLine + added - 1;
    m_lastChanged = std::max(m_lastChanged, firstLine + added - 1);
}

Syntax::State Syntax::highlightCode(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const
{
    // El subestado del modo Code; un estado de otro modo empieza como texto normal.
    std::uint8_t state = incoming.mode == Mode::Code ? incoming.sub : std::uint8_t{CodeNormal};
    const auto code = [](std::uint8_t sub) { return makeState(Mode::Code, sub); };
    const auto size = text.size();
    const bool cpp = m_language == Language::Cpp;
    const bool continued = !text.empty() && text.back() == '\\';
    const auto skipSpace = [&](std::size_t i) {
        while (i < size && asciiSpace(text[i]))
            ++i;
        return i;
    };
    const auto skipWord = [&](std::size_t i) {
        while (i < size && identifier(text, i, false))
            i = next(text, i);
        return i;
    };
    const auto scanQuote = [&](std::size_t start, std::size_t &i, char quote) -> std::uint8_t {
        while (i < size) {
            if (text[i] == quote) {
                add(spans, start, ++i, SyntaxStyle::String);
                return CodeNormal;
            }
            if (text[i] == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i == size) {
                    add(spans, escape, i, SyntaxStyle::Escape);
                    return quote == '"' ? DoubleQuote : SingleQuote;
                }
                i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        return CodeNormal;
    };

    std::size_t i = 0;
    if (state == LineComment) {
        add(spans, 0, size, SyntaxStyle::Comment);
        return code(continued ? LineComment : CodeNormal);
    }
    if (state == DoubleQuote || state == SingleQuote) {
        state = scanQuote(0, i, state == DoubleQuote ? '"' : '\'');
        if (state != CodeNormal)
            return code(state);
    }
    if (state == CodeNormal && i == 0) {
        i = skipSpace(0);
        if (i < size && text[i] == '#') {
            const auto start = i;
            const auto directive = skipSpace(i + 1);
            i = skipWord(directive);
            add(spans, start, i, SyntaxStyle::Preprocessor);
            const auto name = text.substr(directive, i - directive);
            if (name == "include" || name == "include_next" || name == "import") {
                const auto open = skipSpace(i);
                if (open < size && text[open] == '<') {
                    const auto close = text.find('>', open + 1);
                    if (close != text.npos) {
                        i = close + 1;
                        add(spans, open, i, SyntaxStyle::String);
                    }
                }
            }
        }
    }

    while (i < size || state == BlockComment) {
        const auto start = i;
        if (state == BlockComment || text.substr(i, 2) == "/*") {
            const auto close = text.find("*/", i + (state == BlockComment ? 0 : 2));
            if (close == text.npos) {
                add(spans, start, size, SyntaxStyle::Comment);
                return code(BlockComment);
            }
            i = close + 2;
            add(spans, start, i, SyntaxStyle::Comment);
            state = CodeNormal;
        } else if (text.substr(i, 2) == "//") {
            add(spans, i, size, SyntaxStyle::Comment);
            return code(continued ? LineComment : CodeNormal);
        } else if (text[i] == '"' || text[i] == '\'') {
            const char quote = text[i++];
            state = scanQuote(start, i, quote);
            if (state != CodeNormal)
                return code(state);
        } else if (digit(text[i]) || (text[i] == '.' && i + 1 < size && digit(text[i + 1]))) {
            i = numberEnd(text, i, cpp);
            add(spans, start, i, SyntaxStyle::Number);
        } else if (identifier(text, i, true)) {
            i = skipWord(i);
            if (!spans)
                continue;
            const auto word = text.substr(start, i - start);
            const auto after = skipSpace(i);
            if (cKeywords().contains(word) || (cpp && cppKeywords().contains(word)))
                add(spans, start, i, SyntaxStyle::Keyword);
            else if (types().contains(word))
                add(spans, start, i, SyntaxStyle::Type);
            else if (constants().contains(word))
                add(spans, start, i, SyntaxStyle::Constant);
            else if (after < size && text[after] == '(')
                add(spans, start, i, SyntaxStyle::Function);
        } else {
            i = next(text, i);
        }
    }
    return code(CodeNormal);
}

/// HTML por líneas: etiquetas, atributos, cadenas de atributo, comentarios, CDATA y entidades.
/// Adaptado de highlightMarkup de text-editor. Una etiqueta, un comentario o una cadena de atributo
/// pueden seguir abiertos en la línea siguiente, y eso es lo que devuelve.
Syntax::State Syntax::highlightMarkup(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued) const
{
    const bool resumed = incoming.mode == Mode::Markup;
    std::uint8_t state = resumed ? incoming.sub & MarkupStateMask : std::uint8_t{MarkupNormal};
    std::uint8_t flags = resumed ? incoming.sub & ~MarkupStateMask : 0;
    std::uint8_t innerSub = resumed ? incoming.inner : 0;
    std::uint32_t innerData = resumed ? incoming.data : 0;
    const auto markup = [&](std::uint8_t sub) {
        return makeState(Mode::Markup, static_cast<std::uint8_t>(sub | flags), innerData, innerSub);
    };
    const auto kindOf = [&] { return static_cast<std::uint8_t>((flags & MarkupKindMask) >> MarkupKindShift); };
    const auto setKind = [&](std::uint8_t kind) {
        flags = static_cast<std::uint8_t>((flags & ~MarkupKindMask) | (kind << MarkupKindShift));
    };
    const auto size = text.size();
    // Un nombre sigue mientras haya letras, cifras o alguno de estos signos.
    const auto nameContinues = [&](std::size_t at, std::string_view signs) {
        return identifier(text, at, false) || signs.find(text[at]) != signs.npos;
    };

    // El cierre del bloque: </script o </style, sin distinguir mayúsculas y seguido de espacio, «/» o «>».
    // Un navegador cierra el bloque en el primero que encuentra, aunque esté dentro de una cadena.
    const auto findClose = [&](std::size_t from, std::string_view name) {
        for (auto at = text.find("</", from); at != text.npos; at = text.find("</", at + 2)) {
            if (at + 2 + name.size() > size || !equalsNoCase(text.substr(at + 2, name.size()), name))
                continue;
            const auto after = at + 2 + name.size();
            if (after == size || asciiSpace(text[after]) || text[after] == '/' || text[after] == '>')
                return at;
        }
        return text.npos;
    };

    std::size_t i = 0;
    while (i < size) {
        if (state == MarkupEmbedded) {
            const auto kind = kindOf();
            const auto end = findClose(i, kind == EmbedCss ? "style" : "script");
            const auto stop = end == text.npos ? size : end;
            const auto first = spans ? spans->size() : 0;
            const auto piece = text.substr(i, stop - i);
            if (kind == EmbedJs) {
                const auto result = highlightJs(piece, makeState(Mode::Js, innerSub, innerData), spans, continued && end == text.npos);
                innerSub = result.sub;
                innerData = result.data;
            } else if (kind == EmbedCss) {
                const auto result = highlightCss(piece, makeState(Mode::Css, innerSub, innerData), spans, continued && end == text.npos);
                innerSub = result.sub;
                innerData = result.data;
            } else if (kind == EmbedJson) {
                innerSub = highlightJson(piece, makeState(Mode::Json, innerSub), spans, continued && end == text.npos).sub;
            }
            // Los intervalos salen relativos a la pieza: se llevan a la línea entera.
            if (spans) {
                for (auto at = first; at < spans->size(); ++at)
                    (*spans)[at].start += static_cast<int>(i);
            }
            if (end == text.npos)
                return markup(state);
            i = stop;
            state = MarkupNormal;
            setKind(EmbedNone);
            innerSub = 0;
            innerData = 0;
            continue;
        }
        if (state == MarkupComment || state == MarkupCData) {
            const std::string_view close = state == MarkupComment ? "-->" : "]]>";
            const auto end = text.find(close, i);
            const auto stop = end == text.npos ? size : end + close.size();
            add(spans, i, stop, state == MarkupComment ? SyntaxStyle::Comment : SyntaxStyle::String);
            if (end == text.npos)
                return markup(state);
            i = stop;
            state = MarkupNormal;
            continue;
        }
        if (state == MarkupDoubleQuote || state == MarkupSingleQuote) {
            const auto end = text.find(state == MarkupDoubleQuote ? '"' : '\'', i);
            const auto stop = end == text.npos ? size : end + 1;
            add(spans, i, stop, SyntaxStyle::String);
            if (end == text.npos)
                return markup(state);
            i = stop;
            state = MarkupTag;
            continue;
        }

        const char c = text[i];
        if (state == MarkupTag) {
            if (c == '>' || ((c == '/' || c == '?') && i + 1 < size && text[i + 1] == '>')) {
                const std::size_t length = c == '>' ? 1 : 2;
                add(spans, i, i + length, SyntaxStyle::Tag);
                i += length;
                state = MarkupNormal;
                if (flags & MarkupPendingTag) {
                    // <script> y <style> abren un bloque; <script/> no, como en HTML.
                    if (c == '>')
                        state = MarkupEmbedded;
                    else
                        setKind(EmbedNone);
                    flags &= static_cast<std::uint8_t>(~(MarkupPendingTag | MarkupAwaitType));
                }
            } else if (c == '"' || c == '\'') {
                if (flags & MarkupAwaitType) {
                    // El valor de type decide el lenguaje del <script>, si cierra en la misma línea.
                    const auto close = text.find(c, i + 1);
                    if (close != text.npos)
                        setKind(scriptKindOf(text.substr(i + 1, close - i - 1)));
                    flags &= static_cast<std::uint8_t>(~MarkupAwaitType);
                }
                state = c == '"' ? MarkupDoubleQuote : MarkupSingleQuote;
                add(spans, i, i + 1, SyntaxStyle::String);
                ++i;
            } else if (identifier(text, i, true) || c == ':') {
                auto end = next(text, i);
                while (end < size && nameContinues(end, "-:."))
                    end = next(text, end);
                add(spans, i, end, SyntaxStyle::Attribute);
                if (flags & MarkupPendingTag) {
                    const bool isType = kindOf() != EmbedCss && equalsNoCase(text.substr(i, end - i), "type");
                    flags = isType ? flags | MarkupAwaitType : flags & static_cast<std::uint8_t>(~MarkupAwaitType);
                }
                i = end;
            } else {
                i = next(text, i);
            }
            continue;
        }

        if (text.substr(i, 4) == "<!--") {
            state = MarkupComment;
            add(spans, i, i + 4, SyntaxStyle::Comment);
            i += 4;
        } else if (text.substr(i, 9) == "<![CDATA[") {
            state = MarkupCData;
            add(spans, i, i + 9, SyntaxStyle::String);
            i += 9;
        } else if (c == '<' && i + 1 < size
                   && (identifier(text, i + 1, true) || text[i + 1] == '/' || text[i + 1] == '!' || text[i + 1] == '?')) {
            auto end = i + 1;
            while (end < size && nameContinues(end, "/!?-:."))
                end = next(text, end);
            add(spans, i, end, SyntaxStyle::Tag);
            const auto name = text.substr(i + 1, end - i - 1);
            if (equalsNoCase(name, "script") || equalsNoCase(name, "style")) {
                flags |= MarkupPendingTag;
                setKind(name.size() == 6 ? EmbedJs : EmbedCss);
            }
            i = end;
            state = MarkupTag;
        } else if (c == '&') {
            // Una entidad cabe en doce unidades UTF-16, como en text-editor: el «;» se busca solo en las
            // primeras 48 bytes, para que una línea con miles de «&» no se recorra entera por cada uno.
            const auto window = text.substr(i, 48).find(';');
            const auto end = window == text.npos ? text.npos : i + window;
            if (end != text.npos && end > i && Unicode::utf16Length(text.substr(i, end - i)) < 12) {
                add(spans, i, end + 1, SyntaxStyle::Escape);
                i = end + 1;
            } else {
                ++i;
            }
        } else {
            i = next(text, i);
        }
    }
    return markup(state);
}

/// CSS por líneas. Lo que una línea deja abierto para la siguiente es un comentario, una cadena con «\» al final,
/// la profundidad de llaves y qué bloques son de declaraciones (propiedades) o de reglas (selectores).
Syntax::State Syntax::highlightCss(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued) const
{
    std::uint8_t sub = incoming.mode == Mode::Css ? incoming.sub : std::uint8_t{CssNormal};
    std::uint32_t data = incoming.mode == Mode::Css ? incoming.data : 0;
    const auto size = text.size();
    const auto result = [&] { return makeState(Mode::Css, sub, data); };
    const auto setKind = [&](std::uint8_t kind) { sub = static_cast<std::uint8_t>((sub & ~CssKindMask) | kind); };
    const auto clearStatement = [&] { sub &= static_cast<std::uint8_t>(~(CssInValue | CssAtPrelude | CssContainer)); };
    // data: bits 0-4 son la profundidad; el bit 5+n dice si el bloque de nivel n+1 es de declaraciones.
    constexpr std::uint32_t maxDepth = 24;
    const auto depth = [&] { return data & 31u; };
    const auto inDeclaration = [&] { return depth() > 0 && ((data >> (5 + depth() - 1)) & 1u) != 0; };
    const auto push = [&](bool declarations) {
        if (depth() >= maxDepth)
            return;
        data = declarations ? data | (1u << (5 + depth())) : data & ~(1u << (5 + depth()));
        ++data;
    };
    const auto pop = [&] {
        if (depth() == 0)
            return;
        data &= ~(1u << (5 + depth() - 1));
        --data;
    };
    const auto skipSpace = [&](std::size_t i) {
        while (i < size && asciiSpace(text[i]))
            ++i;
        return i;
    };
    // Una cadena sin cerrar termina con la línea, salvo que acabe en «\».
    const auto scanString = [&](std::size_t start, std::size_t &i, char quote) {
        while (i < size) {
            if (text[i] == quote) {
                add(spans, start, ++i, SyntaxStyle::String);
                return false;
            }
            if (text[i] == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i == size) {
                    add(spans, escape, i, SyntaxStyle::Escape);
                    return true;
                }
                i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        // Si el texto sigue tras un bloque PHP, la cadena sigue abierta en la pieza siguiente.
        return continued;
    };

    // Una línea vacía cierra una cadena que venía con «\» al final.
    if (size == 0 && (sub & CssKindMask) >= CssDoubleQuote)
        setKind(CssNormal);

    std::size_t i = 0;
    bool inBracket = false;
    while (i < size) {
        const auto kind = static_cast<std::uint8_t>(sub & CssKindMask);
        if (kind == CssComment) {
            const auto close = text.find("*/", i);
            if (close == text.npos) {
                add(spans, i, size, SyntaxStyle::Comment);
                return result();
            }
            add(spans, i, close + 2, SyntaxStyle::Comment);
            i = close + 2;
            setKind(CssNormal);
            continue;
        }
        if (kind != CssNormal) {
            if (scanString(i, i, kind == CssDoubleQuote ? '"' : '\''))
                return result();
            setKind(CssNormal);
            continue;
        }

        const char c = text[i];
        const bool inValue = (sub & (CssInValue | CssAtPrelude)) != 0;
        const bool selector = !inValue && !inDeclaration();
        const auto start = i;
        if (text.substr(i, 2) == "/*") {
            add(spans, i, i + 2, SyntaxStyle::Comment);
            i += 2;
            setKind(CssComment);
        } else if (c == '"' || c == '\'') {
            ++i;
            if (scanString(start, i, c)) {
                setKind(c == '"' ? CssDoubleQuote : CssSingleQuote);
                return result();
            }
        } else if (c == '@') {
            ++i;
            while (i < size && cssIdentChar(text[i]))
                ++i;
            add(spans, start, i, SyntaxStyle::Keyword);
            clearStatement();
            sub |= CssAtPrelude;
            if (cssContainerRule(text.substr(start, i - start)))
                sub |= CssContainer;
        } else if (c == '{') {
            push((sub & CssContainer) == 0);
            clearStatement();
            ++i;
        } else if (c == '}') {
            pop();
            clearStatement();
            ++i;
        } else if (c == ';') {
            clearStatement();
            ++i;
        } else if (text.substr(i, 10) == "!important") {
            i += 10;
            add(spans, start, i, SyntaxStyle::Keyword);
        } else if (digit(c) || (c == '.' && i + 1 < size && digit(text[i + 1]))
                   || ((c == '-' || c == '+') && i + 1 < size
                       && (digit(text[i + 1]) || (text[i + 1] == '.' && i + 2 < size && digit(text[i + 2]))))) {
            // Un número con su unidad: 10px, -2.5em, 50%, .5s.
            i += 1;
            while (i < size && (digit(text[i]) || text[i] == '.'))
                ++i;
            while (i < size && (letter(text[i]) || text[i] == '%'))
                ++i;
            add(spans, start, i, SyntaxStyle::Number);
        } else if (c == '#') {
            ++i;
            if (selector) {
                while (i < size && cssIdentChar(text[i]))
                    ++i;
                if (i > start + 1)
                    add(spans, start, i, SyntaxStyle::Function);
            } else {
                auto end = i;
                while (end < size && hexDigit(text[end]))
                    ++end;
                const auto length = end - i;
                if ((length == 3 || length == 4 || length == 6 || length == 8) && (end == size || !cssIdentChar(text[end]))) {
                    add(spans, start, end, SyntaxStyle::Constant);
                    i = end;
                }
            }
        } else if (c == '.' && selector && i + 1 < size && cssIdentStart(text[i + 1])) {
            ++i;
            while (i < size && cssIdentChar(text[i]))
                ++i;
            add(spans, start, i, SyntaxStyle::Attribute);
        } else if (c == ':') {
            ++i;
            if (selector) {
                // :hover, ::before y :not(...)
                if (i < size && text[i] == ':')
                    ++i;
                const auto name = i;
                while (i < size && cssIdentChar(text[i]))
                    ++i;
                if (i > name)
                    add(spans, start, i, SyntaxStyle::Type);
            } else if (inDeclaration() && !inValue) {
                sub |= CssInValue;
            }
        } else if (c == '[' || c == ']') {
            inBracket = c == '[';
            ++i;
        } else if (cssIdentStart(c)) {
            while (i < size && cssIdentChar(text[i]))
                ++i;
            const auto word = text.substr(start, i - start);
            const auto after = skipSpace(i);
            if (inValue && text.substr(i, 1) == "(") {
                add(spans, start, i, SyntaxStyle::Function);
                // url(sin comillas) puede contener «;» y «:»: se toma entero hasta «)».
                if (word == "url" || word == "URL") {
                    const auto content = skipSpace(i + 1);
                    if (content < size && text[content] != '"' && text[content] != '\'') {
                        const auto close = text.find(')', content);
                        const auto end = close == text.npos ? size : close;
                        add(spans, content, end, SyntaxStyle::String);
                        i = end;
                    }
                }
            } else if ((sub & CssInValue) && word.starts_with("--")) {
                add(spans, start, i, SyntaxStyle::Variable);
            } else if (inDeclaration() && !inValue && after < size && text[after] == ':') {
                add(spans, start, i, SyntaxStyle::Property);
            } else if (selector) {
                add(spans, start, i, inBracket ? SyntaxStyle::Attribute : SyntaxStyle::Tag);
            }
        } else {
            i = next(text, i);
        }
    }
    return result();
}

/// JavaScript por líneas. Deja abierto para la siguiente un comentario, una plantilla con comillas invertidas
/// (que abarca líneas), una cadena con «\» al final y las interpolaciones «${ }» pendientes: cuántas hay en el
/// subestado y, en `data`, un cuarteto por cada una con las llaves que lleva abiertas.
Syntax::State Syntax::highlightJs(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued) const
{
    std::uint8_t sub = incoming.mode == Mode::Js ? incoming.sub : std::uint8_t{JsNormal};
    std::uint32_t data = incoming.mode == Mode::Js ? incoming.data : 0;
    const auto size = text.size();
    const auto result = [&] { return makeState(Mode::Js, sub, data); };
    const auto kindOf = [&] { return static_cast<std::uint8_t>(sub & JsKindMask); };
    const auto setKind = [&](std::uint8_t kind) { sub = static_cast<std::uint8_t>((sub & ~JsKindMask) | kind); };
    const auto levels = [&] { return static_cast<unsigned>(sub >> JsLevelShift); };
    constexpr unsigned maxLevels = 7;
    const auto skipSpace = [&](std::size_t i) {
        while (i < size && asciiSpace(text[i]))
            ++i;
        return i;
    };
    // Una cadena sin cerrar termina con la línea, salvo que acabe en «\».
    const auto scanString = [&](std::size_t start, std::size_t &i, char quote) {
        while (i < size) {
            if (text[i] == quote) {
                add(spans, start, ++i, SyntaxStyle::String);
                return false;
            }
            if (text[i] == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i == size) {
                    add(spans, escape, i, SyntaxStyle::Escape);
                    return true;
                }
                i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        // Si el texto sigue tras un bloque PHP, la cadena sigue abierta en la pieza siguiente.
        return continued;
    };
    enum class Template { Closed, EndOfLine, Interpolation };
    // El texto de una plantilla desde `i`, que ya está dentro de ella. Se detiene al cerrarla, al abrir «${» o
    // al acabar la línea, porque una plantilla sigue en la línea siguiente.
    const auto scanTemplate = [&](std::size_t start, std::size_t &i) {
        while (i < size) {
            if (text[i] == '`') {
                add(spans, start, ++i, SyntaxStyle::String);
                return Template::Closed;
            }
            if (text[i] == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i < size)
                    i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else if (text.substr(i, 2) == "${" && levels() < maxLevels) {
                add(spans, start, i, SyntaxStyle::String);
                add(spans, i, i + 2, SyntaxStyle::Escape);
                i += 2;
                return Template::Interpolation;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        return Template::EndOfLine;
    };
    // Qué ocurre tras leer parte de una plantilla. Devuelve true si la línea terminó dentro de ella.
    const auto afterTemplate = [&](Template outcome) {
        if (outcome == Template::Closed) {
            setKind(JsNormal);
        } else if (outcome == Template::Interpolation) {
            sub = static_cast<std::uint8_t>(sub + (1 << JsLevelShift));
            data <<= 4;
            setKind(JsNormal);
        }
        return outcome == Template::EndOfLine;
    };
    // ¿Un «/» aquí abre una expresión regular? Depende de lo que haya antes, y es una aproximación.
    const auto regexAllowedAt = [&](std::size_t at) {
        while (at > 0 && asciiSpace(text[at - 1]))
            --at;
        if (at == 0)
            return true;
        const char before = text[at - 1];
        if (jsIdentChar(before)) {
            auto begin = at;
            while (begin > 0 && jsIdentChar(text[begin - 1]))
                --begin;
            return jsRegexKeywords().contains(text.substr(begin, at - begin));
        }
        return std::string_view("(,=:[!&|?{;+-*%<>~^").find(before) != std::string_view::npos;
    };

    // Una línea vacía cierra una cadena que venía con «\» al final.
    if (size == 0 && kindOf() >= JsDoubleQuote)
        setKind(JsNormal);

    std::size_t i = 0;
    while (i < size) {
        const auto kind = kindOf();
        if (kind == JsBlockComment) {
            const auto close = text.find("*/", i);
            if (close == text.npos) {
                add(spans, i, size, SyntaxStyle::Comment);
                return result();
            }
            add(spans, i, close + 2, SyntaxStyle::Comment);
            i = close + 2;
            setKind(JsNormal);
            continue;
        }
        if (kind == JsTemplate) {
            if (afterTemplate(scanTemplate(i, i)))
                return result();
            continue;
        }
        if (kind != JsNormal) {
            if (scanString(i, i, kind == JsDoubleQuote ? '"' : '\''))
                return result();
            setKind(JsNormal);
            continue;
        }

        const char c = text[i];
        const auto start = i;
        if (asciiSpace(c)) {
            ++i;
        } else if (text.substr(i, 2) == "//") {
            add(spans, i, size, SyntaxStyle::Comment);
            return result();
        } else if (text.substr(i, 2) == "/*") {
            add(spans, i, i + 2, SyntaxStyle::Comment);
            i += 2;
            setKind(JsBlockComment);
        } else if (c == '/' && regexAllowedAt(i)) {
            // Una expresión regular cabe en la línea: /.../ con banderas. Los corchetes pueden llevar un «/».
            // La búsqueda del cierre se acota: sin límite, una línea larga con muchos «/» sin cierre la
            // recorrería entera desde cada uno y el costo sería cuadrático.
            constexpr std::size_t maxRegexBytes = 512;
            const auto limit = std::min(size, i + 1 + maxRegexBytes);
            auto end = i + 1;
            bool inClass = false;
            while (end < limit && (inClass || text[end] != '/')) {
                if (text[end] == '\\' && end + 1 < size)
                    ++end;
                else if (text[end] == '[')
                    inClass = true;
                else if (text[end] == ']')
                    inClass = false;
                ++end;
            }
            if (end < limit && end > i + 1) {
                ++end;
                while (end < size && letter(text[end]))
                    ++end;
                add(spans, start, end, SyntaxStyle::Escape);
                i = end;
            } else {
                ++i;
            }
        } else if (c == '"' || c == '\'') {
            ++i;
            if (scanString(start, i, c)) {
                setKind(c == '"' ? JsDoubleQuote : JsSingleQuote);
                return result();
            }
        } else if (c == '`') {
            ++i;
            setKind(JsTemplate);
            if (afterTemplate(scanTemplate(start, i)))
                return result();
        } else if (digit(c) || (c == '.' && i + 1 < size && digit(text[i + 1]))) {
            i = numberEnd(text, i, false);
            add(spans, start, i, SyntaxStyle::Number);
        } else if (c == '{') {
            // Las llaves de dentro de una interpolación se cuentan para saber cuál es la que la cierra.
            if (levels() > 0 && (data & 15u) < 15u)
                ++data;
            ++i;
        } else if (c == '}') {
            if (levels() > 0 && (data & 15u) == 0) {
                add(spans, i, i + 1, SyntaxStyle::Escape);
                ++i;
                sub = static_cast<std::uint8_t>(sub - (1 << JsLevelShift));
                data >>= 4;
                setKind(JsTemplate);
            } else {
                if (levels() > 0 && (data & 15u) < 15u)
                    --data;
                ++i;
            }
        } else if (jsIdentStart(c)) {
            while (i < size && jsIdentChar(text[i]))
                ++i;
            if (!spans)
                continue;
            const auto word = text.substr(start, i - start);
            const auto after = skipSpace(i);
            auto before = start;
            while (before > 0 && asciiSpace(text[before - 1]))
                --before;
            // Tras un punto es una propiedad: «x.set(1)» no es la palabra clave set.
            const bool property = before > 0 && text[before - 1] == '.';
            const char following = after < size ? text[after] : '\0';
            if (!property && jsKeywords().contains(word))
                add(spans, start, i, SyntaxStyle::Keyword);
            else if (!property && jsConstants().contains(word))
                add(spans, start, i, SyntaxStyle::Constant);
            else if (!property && jsContextualKeywords().contains(word)
                     && (jsIdentStart(following) || following == '"' || following == '\'' || following == '`'
                         || following == '{' || following == '*' || following == '['))
                add(spans, start, i, SyntaxStyle::Keyword);
            else if (following == '(')
                add(spans, start, i, SyntaxStyle::Function);
        } else {
            i = next(text, i);
        }
    }
    return result();
}

/// JSON por líneas. Nada queda abierto para la siguiente: una cadena sin cerrar termina con la línea, y por eso
/// el estado es siempre el mismo. Una cadena seguida de «:» es una clave.
/// JSON por líneas. Nada queda abierto para la siguiente: una cadena sin cerrar termina con la línea. La
/// excepción es una cadena que atraviesa un bloque PHP (`continued`), que sigue abierta en la pieza siguiente.
/// Una cadena seguida de «:» es una clave.
Syntax::State Syntax::highlightJson(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued) const
{
    const auto size = text.size();
    bool open = false;
    // Un valor entre comillas: los escapes (\n, \" y \u00e9) se destacan dentro de la cadena.
    const auto emitString = [&](std::size_t segment, std::size_t from, std::size_t end) {
        auto i = from;
        while (i < end) {
            if (text[i] != '\\') {
                i = next(text, i);
                continue;
            }
            add(spans, segment, i, SyntaxStyle::String);
            const auto escape = i;
            i = std::min(end, i + 2);
            if (i < end && text[i - 1] == 'u') {
                for (int digits = 0; digits < 4 && i < end && hexDigit(text[i]); ++digits)
                    ++i;
            }
            add(spans, escape, i, SyntaxStyle::Escape);
            segment = i;
        }
        add(spans, segment, end, SyntaxStyle::String);
    };
    const auto findClose = [&](std::size_t from) {
        auto close = from;
        while (close < size && text[close] != '"')
            close = text[close] == '\\' ? std::min(size, close + 2) : next(text, close);
        return close;
    };

    std::size_t i = 0;
    if (incoming.mode == Mode::Json && incoming.sub == 1) {
        // Sigue la cadena que quedó abierta antes de un bloque PHP.
        const auto close = findClose(0);
        const auto end = close < size ? close + 1 : size;
        emitString(0, 0, end);
        open = close >= size && continued;
        i = end;
    }
    while (i < size) {
        const char c = text[i];
        const auto start = i;
        if (c == '"') {
            const auto close = findClose(i + 1);
            const bool closed = close < size;
            auto after = closed ? close + 1 : size;
            while (after < size && asciiSpace(text[after]))
                ++after;
            if (closed && after < size && text[after] == ':') {
                add(spans, start, close + 1, SyntaxStyle::Key);
                i = close + 1;
                continue;
            }
            const auto end = closed ? close + 1 : size;
            emitString(start, start + 1, end);
            open = !closed && continued;
            i = end;
        } else if (digit(c) || (c == '-' && i + 1 < size && digit(text[i + 1]))) {
            i = numberEnd(text, c == '-' ? i + 1 : i, false);
            add(spans, start, i, SyntaxStyle::Number);
        } else if (letter(c)) {
            while (i < size && letter(text[i]))
                ++i;
            const auto word = text.substr(start, i - start);
            if (word == "true" || word == "false" || word == "null")
                add(spans, start, i, SyntaxStyle::Constant);
        } else {
            i = next(text, i);
        }
    }
    return makeState(Mode::Json, static_cast<std::uint8_t>(open ? 1 : 0));
}

std::uint64_t Syntax::packState(State state)
{
    return static_cast<std::uint64_t>(state.mode) | static_cast<std::uint64_t>(state.sub) << 8
        | static_cast<std::uint64_t>(state.inner) << 16 | static_cast<std::uint64_t>(state.data) << 24;
}

Syntax::State Syntax::unpackState(std::uint64_t packed)
{
    return makeState(static_cast<Mode>(packed & 0xFF), static_cast<std::uint8_t>(packed >> 8 & 0xFF),
                     static_cast<std::uint32_t>(packed >> 24), static_cast<std::uint8_t>(packed >> 16 & 0xFF));
}

/// Un archivo .php: HTML (con sus bloques <script> y <style>) y, en cualquier punto, bloques <?php … ?> y <?= … ?>.
/// El estado es el del HTML mientras se está fuera de un bloque PHP; al abrirse uno, el del HTML se guarda en
/// `host` y el estado pasa a ser el del código PHP, hasta que el «?>» lo devuelve. Un bloque puede abrirse a
/// mitad de una etiqueta, un atributo o una cadena de JavaScript, y el texto siguiente continúa donde iba.
Syntax::State Syntax::highlightPhpTemplate(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const
{
    State state = incoming.mode == Mode::Php || incoming.mode == Mode::Markup ? incoming : makeState(Mode::Markup, 0);
    const auto size = text.size();
    std::size_t i = 0;
    while (i < size) {
        if (state.mode == Mode::Php) {
            auto sub = state.sub;
            auto data = state.data;
            const bool closed = scanPhp(text, i, sub, data, spans);
            state.sub = sub;
            state.data = data;
            if (!closed)
                return state;
            state = unpackState(state.host);
            continue;
        }
        // La apertura: <?php seguido de espacio o fin de línea, o <?=. <?xml y similares son texto.
        std::size_t found = text.npos, length = 0;
        for (auto at = text.find("<?", i); at != text.npos; at = text.find("<?", at + 2)) {
            if (text.substr(at, 3) == "<?=") {
                found = at;
                length = 3;
                break;
            }
            if (at + 5 <= size && equalsNoCase(text.substr(at + 2, 3), "php") && (at + 5 == size || asciiSpace(text[at + 5]))) {
                found = at;
                length = 5;
                break;
            }
        }
        const auto stop = found == text.npos ? size : found;
        if (stop > i) {
            const auto first = spans ? spans->size() : 0;
            state = highlightMarkup(text.substr(i, stop - i), state, spans, found != text.npos);
            // Los intervalos de la pieza son relativos a ella: se llevan a la línea entera.
            if (spans) {
                for (auto at = first; at < spans->size(); ++at)
                    (*spans)[at].start += static_cast<int>(i);
            }
        }
        if (found == text.npos)
            return state;
        add(spans, found, found + length, SyntaxStyle::Preprocessor);
        state = makeState(Mode::Php, PhpCode, 0, 0, packState(state));
        i = found + length;
    }
    return state;
}

/// El código PHP de un bloque <?php … ?>. Deja abierto para la siguiente línea un comentario de bloque, una
/// cadena o un heredoc; de este último se guarda un hash de su etiqueta para reconocer la línea que lo cierra.
/// Un «?>» cierra el bloque incluso dentro de un comentario de línea, pero no dentro de una cadena.
bool Syntax::scanPhp(std::string_view text, std::size_t &i, std::uint8_t &sub, std::uint32_t &data,
                     std::vector<SyntaxSpan> *spans) const
{
    const auto size = text.size();
    const auto skipSpace = [&](std::size_t i) {
        while (i < size && asciiSpace(text[i]))
            ++i;
        return i;
    };
    // Entre comillas simples solo \' y \\ son escapes. Devuelve false si la cadena sigue en la línea siguiente.
    const auto scanSingle = [&](std::size_t start, std::size_t &i) {
        while (i < size) {
            if (text[i] == '\'') {
                add(spans, start, ++i, SyntaxStyle::String);
                return true;
            }
            if (text[i] == '\\' && i + 1 < size && (text[i + 1] == '\'' || text[i + 1] == '\\')) {
                add(spans, start, i, SyntaxStyle::String);
                add(spans, i, i + 2, SyntaxStyle::Escape);
                i += 2;
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        return false;
    };
    // Entre comillas dobles y en un heredoc hay escapes y variables. `closer` es la comilla que la cierra;
    // un heredoc no tiene (0) y llega siempre al final de la línea.
    const auto scanInterpolated = [&](std::size_t start, std::size_t &i, char closer) {
        while (i < size) {
            const char c = text[i];
            if (closer != '\0' && c == closer) {
                add(spans, start, ++i, SyntaxStyle::String);
                return true;
            }
            if (c == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i < size)
                    i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else if (c == '$' && i + 1 < size && phpIdentStart(text[i + 1])) {
                add(spans, start, i, SyntaxStyle::String);
                const auto variable = i++;
                while (i < size && phpIdentChar(text[i]))
                    ++i;
                add(spans, variable, i, SyntaxStyle::Variable);
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        return false;
    };

    while (i < size) {
        const auto kind = static_cast<std::uint8_t>(sub);
        if (kind == PhpBlockComment) {
            const auto close = text.find("*/", i);
            if (close == text.npos) {
                add(spans, i, size, SyntaxStyle::Comment);
                return false;
            }
            add(spans, i, close + 2, SyntaxStyle::Comment);
            i = close + 2;
            sub = PhpCode;
            continue;
        }
        if (kind == PhpSingleQuote) {
            if (!scanSingle(i, i))
                return false;
            sub = PhpCode;
            continue;
        }
        if (kind == PhpDoubleQuote) {
            if (!scanInterpolated(i, i, '"'))
                return false;
            sub = PhpCode;
            continue;
        }
        if (kind == PhpHeredoc || kind == PhpNowdoc) {
            if (i == 0) {
                // La línea que cierra: sangría opcional y la etiqueta, y lo que siga ya es código.
                const auto begin = skipSpace(0);
                auto end = begin;
                while (end < size && phpIdentChar(text[end]))
                    ++end;
                if (end > begin && labelHash(text.substr(begin, end - begin)) == data) {
                    add(spans, begin, end, SyntaxStyle::Preprocessor);
                    i = end;
                    sub = PhpCode;
                    data = 0;
                    continue;
                }
            }
            if (kind == PhpNowdoc)
                add(spans, 0, size, SyntaxStyle::String);
            else
                scanInterpolated(0, i, '\0');
            return false;
        }

        const char c = text[i];
        const auto start = i;
        if (asciiSpace(c)) {
            ++i;
        } else if (c == '?' && i + 1 < size && text[i + 1] == '>') {
            add(spans, i, i + 2, SyntaxStyle::Preprocessor);
            i += 2;
            return true;
        } else if (text.substr(i, 2) == "//" || (c == '#' && text.substr(i, 2) != "#[")) {
            // Un comentario de línea acaba en el salto de línea o en un ?>, lo primero que llegue.
            const auto close = text.find("?>", i);
            const auto stop = close == text.npos ? size : close;
            add(spans, i, stop, SyntaxStyle::Comment);
            i = stop;
        } else if (text.substr(i, 2) == "/*") {
            const auto close = text.find("*/", i + 2);
            if (close == text.npos) {
                add(spans, i, size, SyntaxStyle::Comment);
                sub = PhpBlockComment;
                return false;
            }
            add(spans, i, close + 2, SyntaxStyle::Comment);
            i = close + 2;
        } else if (c == '\'') {
            ++i;
            if (!scanSingle(start, i)) {
                sub = PhpSingleQuote;
                return false;
            }
        } else if (c == '"') {
            ++i;
            if (!scanInterpolated(start, i, '"')) {
                sub = PhpDoubleQuote;
                return false;
            }
        } else if (text.substr(i, 3) == "<<<") {
            // <<<ETIQUETA, <<<"ETIQUETA" (heredoc) o <<<'ETIQUETA' (nowdoc), y nada más en la línea.
            auto at = skipSpace(i + 3);
            const char quote = at < size && (text[at] == '"' || text[at] == '\'') ? text[at++] : '\0';
            const auto label = at;
            while (at < size && phpIdentChar(text[at]))
                ++at;
            const auto labelEnd = at;
            if (quote != '\0' && at < size && text[at] == quote)
                ++at;
            else if (quote != '\0')
                at = size + 1;
            if (labelEnd > label && at <= size && skipSpace(at) == size) {
                add(spans, i, at, SyntaxStyle::Preprocessor);
                data = labelHash(text.substr(label, labelEnd - label));
                sub = quote == '\'' ? PhpNowdoc : PhpHeredoc;
                return false;
            }
            ++i;
        } else if (digit(c) || (c == '.' && i + 1 < size && digit(text[i + 1]))) {
            i = numberEnd(text, i, false);
            add(spans, start, i, SyntaxStyle::Number);
        } else if (c == '$') {
            auto at = i + 1;
            while (at < size && text[at] == '$')
                ++at;
            if (at < size && phpIdentStart(text[at])) {
                while (at < size && phpIdentChar(text[at]))
                    ++at;
                add(spans, start, at, SyntaxStyle::Variable);
                i = at;
            } else {
                ++i;
            }
        } else if (phpIdentStart(c)) {
            while (i < size && phpIdentChar(text[i]))
                ++i;
            if (!spans)
                continue;
            const auto word = text.substr(start, i - start);
            const auto after = skipSpace(i);
            const char following = after < size ? text[after] : '\0';
            auto before = start;
            while (before > 0 && asciiSpace(text[before - 1]))
                --before;
            // Tras -> o :: es un miembro de un objeto o una clase: «$a->list()» no es la palabra list.
            const bool member = before >= 2
                && ((text[before - 1] == '>' && text[before - 2] == '-') || (text[before - 1] == ':' && text[before - 2] == ':'));
            if (member) {
                if (following == '(')
                    add(spans, start, i, SyntaxStyle::Function);
                else if (phpConstantName(word))
                    add(spans, start, i, SyntaxStyle::Constant);
                continue;
            }
            const auto lower = lowerCase(word);
            if (phpKeywords().contains(lower)) {
                add(spans, start, i, SyntaxStyle::Keyword);
            } else if (phpTypes().contains(lower)) {
                add(spans, start, i, SyntaxStyle::Type);
            } else if (lower == "true" || lower == "false" || lower == "null") {
                add(spans, start, i, SyntaxStyle::Constant);
            } else {
                // La palabra anterior, para saber si esto es el nombre de una clase (new Foo, extends Bar).
                auto previousEnd = before;
                auto previousBegin = previousEnd;
                while (previousBegin > 0 && phpIdentChar(text[previousBegin - 1]))
                    --previousBegin;
                const bool className = phpClassKeywords().contains(lowerCase(text.substr(previousBegin, previousEnd - previousBegin)));
                if (className || text.substr(after, 2) == "::")
                    add(spans, start, i, SyntaxStyle::Type);
                else if (following == '(')
                    add(spans, start, i, SyntaxStyle::Function);
                else if (phpConstantName(word))
                    add(spans, start, i, SyntaxStyle::Constant);
            }
        } else {
            i = next(text, i);
        }
    }
    return false;
}

void Syntax::updateStates(const TextBuffer &buffer, int line)
{
    while (m_firstDirty <= line) {
        const int index = m_firstDirty;
        const auto incoming = index == 0 ? initialState() : m_states[index - 1].outgoing;
        const int known = static_cast<int>(m_states.size());
        if (index == known) {
            m_states.push_back({incoming, highlight(buffer.line(index), incoming, nullptr)});
        } else if (m_states[index].incoming != incoming) {
            m_states[index] = {incoming, highlight(buffer.line(index), incoming, nullptr)};
        } else if (index > m_lastChanged) {
            // La entrada vuelve a coincidir y no quedan ediciones en el sufijo conocido.
            m_firstDirty = known;
            continue;
        }
        ++m_firstDirty;
    }
    if (m_firstDirty > m_lastChanged)
        m_lastChanged = -1;
}

bool Syntax::insideHtmlHeredoc(const TextBuffer &buffer, int line)
{
    if (m_language != Language::Php || line < 0 || line >= buffer.lineCount() || buffer.byteSize() > maxBytes
        || buffer.lineCount() > maxLines)
        return false;
    updateStates(buffer, line);
    const auto &[incoming, outgoing] = m_states[static_cast<std::size_t>(line)];
    // La línea que cierra entra en el heredoc y sale en código.
    return incoming.mode == Mode::Php && (incoming.sub == PhpHeredoc || incoming.sub == PhpNowdoc)
        && incoming.data == labelHash("HTML") && outgoing.mode == incoming.mode && outgoing.sub == incoming.sub
        && outgoing.data == incoming.data;
}

std::span<const SyntaxSpan> Syntax::spanView(const TextBuffer &buffer, int line)
{
    if (m_language == Language::Plain || line < 0 || line >= buffer.lineCount())
        return {};
    if (buffer.byteSize() > maxBytes || buffer.lineCount() > maxLines) {
        clear();
        return {};
    }
    // La entrada de la línea visible depende de la anterior; esta se resalta una sola vez al pintarla.
    updateStates(buffer, line - 1);
    const auto incoming = line == 0 ? initialState() : m_states[line - 1].outgoing;
    constexpr std::size_t cachedLines = 256;
    if (m_spans.empty())
        m_spans.resize(cachedLines);
    auto &cached = m_spans[static_cast<std::size_t>(line) % cachedLines];
    if (cached.line == line && cached.generation == m_generation && cached.incoming == incoming)
        return cached.spans;

    const auto &text = buffer.line(line);
    const bool coloring = text.size() <= maxLineUnits || Unicode::utf16Length(text) <= maxLineUnits;
    cached.line = -1;
    cached.spans.clear();
    const auto outgoing = highlight(text, incoming, coloring ? &cached.spans : nullptr);
    cached.line = line;
    cached.generation = m_generation;
    cached.incoming = incoming;
    if (m_firstDirty == line) {
        const int known = static_cast<int>(m_states.size());
        if (line == known) {
            m_states.push_back({incoming, outgoing});
            ++m_firstDirty;
        } else if (line > m_lastChanged && m_states[line].incoming == incoming) {
            m_firstDirty = known;
        } else {
            m_states[line] = {incoming, outgoing};
            ++m_firstDirty;
        }
        if (m_firstDirty > m_lastChanged)
            m_lastChanged = -1;
    }
    return cached.spans;
}

void Syntax::preview(const TextBuffer &buffer, int line, std::string_view text, int count,
                     const std::function<bool(int, std::string_view, std::span<const SyntaxSpan>)> &visit)
{
    if (m_language == Language::Plain || line < 0 || line >= buffer.lineCount() || buffer.byteSize() > maxBytes
        || buffer.lineCount() > maxLines)
        return;
    updateStates(buffer, line - 1);
    State state = line == 0 ? initialState() : m_states[line - 1].outgoing;
    std::vector<SyntaxSpan> spans;
    for (int at = line; at < buffer.lineCount() && at - line < count; ++at) {
        const std::string_view current = at == line ? text : std::string_view(buffer.line(at));
        // Sin resaltar una línea enorme no se sabe en qué estado deja la siguiente.
        if (current.size() > maxLineUnits)
            return;
        spans.clear();
        state = highlight(current, state, &spans);
        if (!visit(at, current, spans))
            return;
    }
}

std::vector<SyntaxSpan> Syntax::spans(const TextBuffer &buffer, int line)
{
    const auto result = spanView(buffer, line);
    return {result.begin(), result.end()};
}

}
