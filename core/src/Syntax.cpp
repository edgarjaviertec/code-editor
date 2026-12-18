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
    return std::find(std::begin(cpp), std::end(cpp), extension) != std::end(cpp) ? "cpp" : "";
}

void Syntax::setLanguage(std::string_view id)
{
    const Language language = id == "c" ? Language::C : id == "cpp" ? Language::Cpp : Language::Plain;
    if (language == m_language)
        return;
    m_language = language;
    clear();
}

std::string_view Syntax::language() const
{
    return m_language == Language::C ? "c" : m_language == Language::Cpp ? "cpp" : "";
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

Syntax::State Syntax::highlight(std::string_view text, State state, std::vector<SyntaxSpan> *spans) const
{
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
    const auto scanQuote = [&](std::size_t start, std::size_t &i, char quote) {
        while (i < size) {
            if (text[i] == quote) {
                add(spans, start, ++i, SyntaxStyle::String);
                return State::Normal;
            }
            if (text[i] == '\\') {
                add(spans, start, i, SyntaxStyle::String);
                const auto escape = i++;
                if (i == size) {
                    add(spans, escape, i, SyntaxStyle::Escape);
                    return quote == '"' ? State::DoubleQuote : State::SingleQuote;
                }
                i = next(text, i);
                add(spans, escape, i, SyntaxStyle::Escape);
                start = i;
            } else {
                i = next(text, i);
            }
        }
        add(spans, start, i, SyntaxStyle::String);
        return State::Normal;
    };

    std::size_t i = 0;
    if (state == State::LineComment) {
        add(spans, 0, size, SyntaxStyle::Comment);
        return continued ? State::LineComment : State::Normal;
    }
    if (state == State::DoubleQuote || state == State::SingleQuote) {
        state = scanQuote(0, i, state == State::DoubleQuote ? '"' : '\'');
        if (state != State::Normal)
            return state;
    }
    if (state == State::Normal && i == 0) {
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

    while (i < size || state == State::BlockComment) {
        const auto start = i;
        if (state == State::BlockComment || text.substr(i, 2) == "/*") {
            const auto close = text.find("*/", i + (state == State::BlockComment ? 0 : 2));
            if (close == text.npos) {
                add(spans, start, size, SyntaxStyle::Comment);
                return State::BlockComment;
            }
            i = close + 2;
            add(spans, start, i, SyntaxStyle::Comment);
            state = State::Normal;
        } else if (text.substr(i, 2) == "//") {
            add(spans, i, size, SyntaxStyle::Comment);
            return continued ? State::LineComment : State::Normal;
        } else if (text[i] == '"' || text[i] == '\'') {
            const char quote = text[i++];
            state = scanQuote(start, i, quote);
            if (state != State::Normal)
                return state;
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
    return State::Normal;
}

void Syntax::updateStates(const TextBuffer &buffer, int line)
{
    while (m_firstDirty <= line) {
        const int index = m_firstDirty;
        const auto incoming = index == 0 ? State::Normal : m_states[index - 1].outgoing;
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

std::span<const SyntaxSpan> Syntax::spanView(const TextBuffer &buffer, int line)
{
    if (m_language == Language::Plain || line < 0 || line >= buffer.lineCount())
        return {};
    if (buffer.byteSize() > maxBytes) {
        clear();
        return {};
    }
    // La entrada de la línea visible depende de la anterior; esta se resalta una sola vez al pintarla.
    updateStates(buffer, line - 1);
    const auto incoming = line == 0 ? State::Normal : m_states[line - 1].outgoing;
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

std::vector<SyntaxSpan> Syntax::spans(const TextBuffer &buffer, int line)
{
    const auto result = spanView(buffer, line);
    return {result.begin(), result.end()};
}

}
