#include "editor/Emmet.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

// Implementación propia de un subconjunto de Emmet (https://emmet.io, licencia MIT). Las reglas de
// formato —qué etiquetas van en línea, cuándo se parte una línea, las etiquetas implícitas— se
// tomaron de observar su comportamiento; no se copió código.

namespace editor::emmet {
namespace {

constexpr int maxRepeat = 500;
constexpr int maxNodes = 5000;
/// Tres hermanos en línea seguidos se reparten en líneas, como hace Emmet.
constexpr int inlineBreak = 3;

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isSpace(char c) { return c == ' ' || c == '\t'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; }

std::string lowered(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        c = lower(c);
    return out;
}

template <std::size_t N>
bool contains(const std::array<std::string_view, N> &list, std::string_view word)
{
    return std::find(list.begin(), list.end(), word) != list.end();
}

constexpr auto inlineTags = std::to_array<std::string_view>({
    "a", "abbr", "acronym", "applet", "b", "basefont", "bdo", "big", "br", "button", "cite", "code", "del", "dfn",
    "em", "font", "i", "iframe", "img", "input", "ins", "kbd", "label", "map", "object", "q", "s", "samp", "select",
    "small", "span", "strike", "strong", "sub", "sup", "textarea", "tt"});
// «u» y «var» también son de línea; van aparte para no tocar el tamaño de la lista anterior.
bool isInlineTag(std::string_view name)
{
    return contains(inlineTags, name) || name == "u" || name == "var";
}

constexpr auto voidTags = std::to_array<std::string_view>({"area", "base", "br", "col", "embed", "hr", "img", "input",
                                                          "link", "meta", "param", "source", "track", "wbr"});

constexpr auto booleanAttributes = std::to_array<std::string_view>({
    "contenteditable", "seamless", "async", "autofocus", "autoplay", "checked", "controls", "defer", "disabled",
    "formnovalidate", "hidden", "ismap", "loop", "multiple", "muted", "novalidate", "readonly", "required",
    "reversed", "selected", "typemustmatch"});

// Etiquetas que se expanden aunque se escriban sueltas.
constexpr auto knownTags = std::to_array<std::string_view>({
    "a", "abbr", "address", "area", "article", "aside", "audio", "b", "base", "bdi", "bdo", "blockquote", "body",
    "br", "button", "canvas", "caption", "cite", "code", "col", "colgroup", "data", "datalist", "dd", "del",
    "details", "dfn", "dialog", "div", "dl", "dt", "em", "embed", "fieldset", "figcaption", "figure", "footer",
    "form", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hgroup", "hr", "html", "i", "iframe", "img",
    "input", "ins", "kbd", "label", "legend", "li", "link", "main", "map", "mark", "menu", "meta", "meter", "nav",
    "noscript", "object", "ol", "optgroup", "option", "output", "p", "param", "picture", "pre", "progress", "q",
    "rp", "rt", "ruby", "s", "samp", "script", "section", "select", "slot", "small", "source", "span", "strong",
    "style", "sub", "summary", "sup", "svg", "table", "tbody", "td", "template", "textarea", "tfoot", "th", "thead",
    "time", "title", "tr", "track", "u", "ul", "var", "video", "wbr"});

/// Etiqueta de un hijo sin nombre según su padre: `ul>.x` es `li`.
std::string implicitName(std::string_view parent)
{
    struct Pair { std::string_view parent, child; };
    static constexpr auto map = std::to_array<Pair>({{"p", "span"},       {"ul", "li"},        {"ol", "li"},
                                               {"table", "tr"},     {"tr", "td"},        {"tbody", "tr"},
                                               {"thead", "tr"},     {"tfoot", "tr"},     {"colgroup", "col"},
                                               {"select", "option"}, {"optgroup", "option"}, {"audio", "source"},
                                               {"video", "source"}, {"object", "param"}, {"map", "area"}});
    for (const auto &pair : map)
        if (pair.parent == parent)
            return std::string(pair.child);
    return isInlineTag(parent) ? "span" : "div";
}

// ---------------------------------------------------------------------------------------------
// HTML: análisis de la abreviatura

struct Attribute {
    std::string name;
    std::string value;
    bool hasValue = false;
};

struct Node {
    bool group = false;
    std::string name;
    std::vector<Attribute> attributes;
    bool hasText = false;
    std::string text;
    /// 0 = sin `*`.
    int repeat = 0;
    std::vector<Node> children;
};

class Parser {
public:
    explicit Parser(std::string_view text) : m_text(text) {}

    std::optional<std::vector<Node>> parse()
    {
        auto nodes = levelWithClimbs();
        if (m_failed || m_pos != m_text.size() || nodes.empty())
            return std::nullopt;
        return nodes;
    }

private:
    char peek() const { return m_pos < m_text.size() ? m_text[m_pos] : '\0'; }

    /// Una lista de hermanos. «up» devuelve cuántos `^` cerraron el nivel.
    std::vector<Node> level(int &up)
    {
        std::vector<Node> nodes;
        up = 0;
        bool needItem = true;
        for (;;) {
            if (needItem) {
                Node node = item();
                if (m_failed)
                    return nodes;
                nodes.push_back(std::move(node));
                needItem = false;
            }
            const char c = peek();
            if (c == '+') {
                ++m_pos;
                needItem = true;
            } else if (c == '>') {
                ++m_pos;
                if (nodes.back().group) {
                    m_failed = true;
                    return nodes;
                }
                int childUp = 0;
                nodes.back().children = level(childUp);
                if (m_failed)
                    return nodes;
                if (childUp > 1) {
                    up = childUp - 1;
                    return nodes;
                }
                // Con un solo `^` se vuelve a este nivel y sigue un hermano sin `+`.
                needItem = childUp == 1;
            } else if (c == '^') {
                int count = 0;
                while (peek() == '^') {
                    ++m_pos;
                    ++count;
                }
                up = count;
                return nodes;
            } else {
                return nodes;
            }
        }
    }

    /// En la raíz o dentro de un grupo, un `^` sin nivel que cerrar solo separa hermanos.
    std::vector<Node> levelWithClimbs()
    {
        int up = 0;
        auto nodes = level(up);
        while (!m_failed && up > 0 && m_pos < m_text.size()) {
            auto more = level(up);
            for (auto &node : more)
                nodes.push_back(std::move(node));
        }
        return nodes;
    }

    Node item()
    {
        Node node;
        if (peek() == '(') {
            ++m_pos;
            node.children = levelWithClimbs();
            if (m_failed || peek() != ')' || node.children.empty()) {
                m_failed = true;
                return node;
            }
            ++m_pos;
            node.group = true;
        } else {
            element(node);
            if (m_failed)
                return node;
        }
        if (peek() == '*') {
            ++m_pos;
            int count = 0;
            int digits = 0;
            while (isDigit(peek()) && digits < 6) {
                count = count * 10 + (peek() - '0');
                ++m_pos;
                ++digits;
            }
            if (digits == 0 || count < 1 || count > maxRepeat) {
                m_failed = true;
                return node;
            }
            node.repeat = count;
        }
        return node;
    }

    std::string token()
    {
        const std::size_t start = m_pos;
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if (isLetter(c) || isDigit(c) || c == '-' || c == '_' || c == ':' || c == '$') {
                ++m_pos;
            } else if (c == '@' && m_pos > start && m_text[m_pos - 1] == '$') {
                // Modificador de numeración: `$@3` o `$@-`.
                ++m_pos;
                if (peek() == '-')
                    ++m_pos;
                while (isDigit(peek()))
                    ++m_pos;
            } else {
                break;
            }
        }
        return std::string(m_text.substr(start, m_pos - start));
    }

    static void addAttribute(Node &node, Attribute attribute)
    {
        for (auto &existing : node.attributes) {
            if (existing.name != attribute.name)
                continue;
            if (attribute.name == "class" && !existing.value.empty() && !attribute.value.empty())
                existing.value += ' ' + attribute.value;
            else
                existing.value = attribute.value;
            existing.hasValue = existing.hasValue || attribute.hasValue;
            return;
        }
        node.attributes.push_back(std::move(attribute));
    }

    void element(Node &node)
    {
        node.name = token();
        bool consumed = !node.name.empty();
        for (;;) {
            const char c = peek();
            if (c == '#' || c == '.') {
                ++m_pos;
                std::string value = token();
                // Como PhpStorm, «{…}» que no puede ser texto forma parte del nombre.
                while (peek() == '{' && (value.empty() || value.back() == '-' || value.back() == '_')) {
                    const std::string group = braces();
                    if (group.empty())
                        break;
                    value += group + token();
                }
                if (value.empty()) {
                    m_failed = true;
                    return;
                }
                addAttribute(node, {c == '#' ? "id" : "class", std::move(value), true});
            } else if (c == '[') {
                ++m_pos;
                attributes(node);
                if (m_failed)
                    return;
            } else if (c == '{') {
                ++m_pos;
                text(node);
                if (m_failed)
                    return;
            } else {
                break;
            }
            consumed = true;
        }
        if (!consumed)
            m_failed = true;
    }

    void attributes(Node &node)
    {
        for (;;) {
            while (isSpace(peek()))
                ++m_pos;
            if (peek() == ']') {
                ++m_pos;
                return;
            }
            const std::size_t start = m_pos;
            while (m_pos < m_text.size() && !isSpace(m_text[m_pos]) && m_text[m_pos] != '=' && m_text[m_pos] != ']')
                ++m_pos;
            Attribute attribute;
            attribute.name = std::string(m_text.substr(start, m_pos - start));
            if (attribute.name.empty()) {
                m_failed = true;
                return;
            }
            if (peek() == '=') {
                ++m_pos;
                attribute.hasValue = true;
                const char quote = peek();
                if (quote == '"' || quote == '\'') {
                    ++m_pos;
                    const std::size_t from = m_pos;
                    while (m_pos < m_text.size() && m_text[m_pos] != quote)
                        ++m_pos;
                    if (m_pos >= m_text.size()) {
                        m_failed = true;
                        return;
                    }
                    attribute.value = std::string(m_text.substr(from, m_pos - from));
                    ++m_pos;
                } else {
                    const std::size_t from = m_pos;
                    while (m_pos < m_text.size() && !isSpace(m_text[m_pos]) && m_text[m_pos] != ']')
                        ++m_pos;
                    attribute.value = std::string(m_text.substr(from, m_pos - from));
                }
            }
            if (m_pos >= m_text.size()) {
                m_failed = true;
                return;
            }
            addAttribute(node, std::move(attribute));
        }
    }

    /// Un grupo «{…}» completo, con sus llaves; vacío, y marcado el fallo, si no se cierra.
    std::string braces()
    {
        const std::size_t start = m_pos;
        int depth = 0;
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos++];
            if (c == '{')
                ++depth;
            else if (c == '}' && --depth == 0)
                return std::string(m_text.substr(start, m_pos - start));
        }
        m_failed = true;
        return {};
    }

    void text(Node &node)
    {
        std::string value;
        int depth = 0;
        while (m_pos < m_text.size() && (m_text[m_pos] != '}' || depth > 0)) {
            if (m_text[m_pos] == '{')
                ++depth;
            else if (m_text[m_pos] == '}')
                --depth;
            if (m_text[m_pos] == '\\' && m_pos + 1 < m_text.size() && (m_text[m_pos + 1] == '}' || m_text[m_pos + 1] == '\\'))
                ++m_pos;
            value += m_text[m_pos++];
        }
        if (m_pos >= m_text.size()) {
            m_failed = true;
            return;
        }
        ++m_pos;
        node.hasText = true;
        node.text += value;
    }

    std::string_view m_text;
    std::size_t m_pos = 0;
    bool m_failed = false;
};

// ---------------------------------------------------------------------------------------------
// HTML: repeticiones, numeración y atributos por defecto

struct Attr {
    std::string name;
    std::string value;
    /// Sin valor: el atributo queda vacío con el cursor dentro.
    bool empty = false;
};

struct Element {
    /// Vacío: un nodo de solo texto.
    std::string name;
    std::vector<Attr> attributes;
    bool hasText = false;
    std::string text;
    std::vector<Element> children;
    /// El nodo del que salió: las repeticiones de «*» lo comparten.
    const Node *source = nullptr;
};

struct Counter {
    int index = 1;
    int count = 1;
};

/// Sustituye `$`, `$$` (con ceros), `$@N` (desde N) y `$@-` (descendente) por el número del elemento.
std::string substitute(std::string_view text, Counter counter)
{
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '$') {
            out += text[i++];
            continue;
        }
        std::size_t width = 0;
        while (i < text.size() && text[i] == '$') {
            ++width;
            ++i;
        }
        bool descending = false;
        int start = 1;
        if (i < text.size() && text[i] == '@') {
            ++i;
            if (i < text.size() && text[i] == '-') {
                descending = true;
                ++i;
            }
            int value = 0;
            bool any = false;
            while (i < text.size() && isDigit(text[i]) && value < 100000) {
                value = value * 10 + (text[i++] - '0');
                any = true;
            }
            if (any)
                start = value;
        }
        const int number = descending ? start + counter.count - counter.index : start + counter.index - 1;
        std::string digits = std::to_string(number);
        if (digits.size() < width)
            digits.insert(0, width - digits.size(), '0');
        out += digits;
    }
    return out;
}

struct DefaultAttribute {
    std::string_view tag, name, value;
};

constexpr auto defaultAttributes = std::to_array<DefaultAttribute>({
    {"a", "href", ""},          {"img", "src", ""},         {"img", "alt", ""},       {"input", "type", "text"},
    {"link", "rel", "stylesheet"}, {"link", "href", ""},    {"form", "action", ""},   {"label", "for", ""},
    {"iframe", "src", ""},      {"iframe", "frameborder", "0"}, {"textarea", "name", ""}, {"textarea", "id", ""},
    {"base", "href", ""},       {"select", "name", ""},     {"select", "id", ""},     {"option", "value", ""},
    {"area", "shape", ""},      {"area", "coords", ""},     {"area", "href", ""},     {"area", "alt", ""},
    {"video", "src", ""},       {"audio", "src", ""},       {"object", "data", ""},   {"object", "type", ""},
    {"embed", "src", ""},       {"embed", "type", ""},      {"param", "name", ""},    {"param", "value", ""},
    {"abbr", "title", ""},      {"bdo", "dir", ""},         {"source", "src", ""},    
    {"track", "src", ""},
});

class Expander {
public:
    bool run(const std::vector<Node> &nodes, std::vector<Element> &out)
    {
        return expand(nodes, {}, "", out);
    }

private:
    bool expand(const std::vector<Node> &nodes, Counter counter, const std::string &parent, std::vector<Element> &out)
    {
        for (const Node &node : nodes) {
            const int repeats = node.repeat > 0 ? node.repeat : 1;
            for (int i = 1; i <= repeats; ++i) {
                const Counter current = node.repeat > 0 ? Counter{i, repeats} : counter;
                if (node.group) {
                    if (!expand(node.children, current, parent, out))
                        return false;
                    continue;
                }
                if (--m_budget < 0)
                    return false;
                out.push_back(build(node, current, parent));
                Element &element = out.back();
                element.source = &node;
                if (!expand(node.children, current, lowered(element.name), element.children))
                    return false;
            }
        }
        return true;
    }

    static Element build(const Node &node, Counter counter, const std::string &parent)
    {
        Element element;
        element.name = substitute(node.name, counter);
        if (element.name.empty() && !node.attributes.empty())
            element.name = implicitName(parent);
        element.hasText = node.hasText;
        element.text = substitute(node.text, counter);
        if (element.name.empty())
            return element;

        const std::string tag = lowered(element.name);
        for (const auto &def : defaultAttributes)
            if (def.tag == tag)
                element.attributes.push_back({std::string(def.name), std::string(def.value), def.value.empty()});
        for (const Attribute &attribute : node.attributes) {
            Attr attr{substitute(attribute.name, counter), substitute(attribute.value, counter), false};
            attr.empty = attr.value.empty();
            if (attr.empty && contains(booleanAttributes, lowered(attr.name))) {
                attr.value = attr.name;
                attr.empty = false;
            }
            auto existing = std::find_if(element.attributes.begin(), element.attributes.end(),
                                         [&](const Attr &a) { return a.name == attr.name; });
            if (existing != element.attributes.end())
                *existing = std::move(attr);
            else
                element.attributes.push_back(std::move(attr));
        }
        return element;
    }

    int m_budget = maxNodes;
};

// ---------------------------------------------------------------------------------------------
// HTML: salida con formato

struct Output {
    std::string text;
    int level = 0;
    int caret = -1;
    std::string_view indent;

    void newline(int atLevel)
    {
        text += '\n';
        for (int i = 0; i < atLevel; ++i)
            text += indent;
    }
    void field()
    {
        if (caret < 0)
            caret = static_cast<int>(text.size());
    }
};

bool isInline(const Element &element)
{
    // Un nodo de solo texto cuenta como en línea.
    return element.name.empty() ? element.hasText : isInlineTag(lowered(element.name));
}

bool isInlineAt(const std::vector<Element> &items, long index)
{
    return index >= 0 && index < static_cast<long>(items.size()) && isInline(items[static_cast<std::size_t>(index)]);
}

bool shouldFormat(const Element &element, std::size_t index, const std::vector<Element> &items, bool hasParent)
{
    if (index == 0 && !hasParent)
        return false;
    if (!isInline(element))
        return true;
    if (index == 0) {
        for (const Element &sibling : items)
            if (!isInline(sibling))
                return true;
    } else if (!isInline(items[index - 1])) {
        return true;
    }
    int adjacent = 1;
    for (long before = static_cast<long>(index) - 1; isInlineAt(items, before); --before)
        ++adjacent;
    for (long after = static_cast<long>(index) + 1; isInlineAt(items, after); ++after)
        ++adjacent;
    if (adjacent >= inlineBreak)
        return true;
    for (std::size_t i = 0; i < element.children.size(); ++i)
        if (shouldFormat(element.children[i], i, element.children, hasParent))
            return true;
    return false;
}

std::string quoted(const std::string &value)
{
    if (value.find('"') != std::string::npos && value.find('\'') == std::string::npos)
        return "'" + value + "'";
    return "\"" + value + "\"";
}

void emit(const Element &element, std::size_t index, const std::vector<Element> &items, const Element *parent, Output &out)
{
    const bool format = shouldFormat(element, index, items, parent != nullptr);
    // Los hijos de `html` no se sangran.
    const int step = parent && lowered(parent->name) != "html" ? 1 : 0;
    out.level += step;
    if (format)
        out.newline(out.level);

    if (!element.name.empty()) {
        const std::string tag = lowered(element.name);
        out.text += '<' + element.name;
        for (const Attr &attr : element.attributes) {
            out.text += ' ' + attr.name + '=';
            if (attr.empty) {
                out.text += '"';
                out.field();
                out.text += '"';
            } else {
                out.text += quoted(attr.value);
            }
        }
        const bool isVoid = contains(voidTags, tag);
        if (isVoid && element.children.empty() && !element.hasText) {
            out.text += '>';
        } else {
            out.text += '>';
            if (element.hasText)
                out.text += element.text;
            for (std::size_t i = 0; i < element.children.size(); ++i)
                emit(element.children[i], i, element.children, &element, out);
            if (!element.hasText && element.children.empty()) {
                if (tag == "body") {
                    out.newline(++out.level);
                    out.field();
                    out.newline(--out.level);
                } else {
                    out.field();
                }
            }
            out.text += "</" + element.name + '>';
        }
    } else {
        out.text += element.text;
    }

    if (format && index + 1 == items.size() && parent)
        out.newline(std::max(0, out.level - 1));
    out.level -= step;
}

std::optional<Expansion> expandHtml(std::string_view abbreviation, std::string_view indent)
{
    if (abbreviation == "!") {
        Output out;
        out.indent = indent;
        out.text = "<!DOCTYPE html>\n<html lang=\"en\">\n<head>";
        out.newline(1);
        out.text += "<meta charset=\"UTF-8\">";
        out.newline(1);
        out.text += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">";
        out.newline(1);
        out.text += "<title>Document</title>\n</head>\n<body>";
        out.newline(1);
        const int caret = static_cast<int>(out.text.size());
        out.text += "\n</body>\n</html>";
        return Expansion{std::move(out.text), caret};
    }

    // «{{ … }}» sola es de las plantillas (Vue, Blade): leerla como texto le quitaría una llave.
    if (abbreviation.starts_with("{{"))
        return std::nullopt;

    auto parsed = Parser(abbreviation).parse();
    if (!parsed)
        return std::nullopt;

    // Una palabra suelta solo se expande si es una etiqueta conocida (o un elemento propio con guion).
    const bool bare = std::all_of(abbreviation.begin(), abbreviation.end(), [](char c) {
        return isLetter(c) || isDigit(c) || c == '-' || c == ':';
    });
    if (bare) {
        const std::string name = lowered(abbreviation);
        if (!contains(knownTags, name) && name.find('-') == std::string::npos)
            return std::nullopt;
    }

    std::vector<Element> elements;
    if (!Expander().run(*parsed, elements) || elements.empty())
        return std::nullopt;

    Output out;
    out.indent = indent;
    for (std::size_t i = 0; i < elements.size(); ++i)
        emit(elements[i], i, elements, nullptr, out);
    const int caret = out.caret >= 0 ? out.caret : static_cast<int>(out.text.size());
    return Expansion{std::move(out.text), caret};
}

// ---------------------------------------------------------------------------------------------
// CSS

struct CssProperty {
    std::string_view abbreviation;
    std::string_view property;
    /// Palabras clave que se escriben con sus iniciales o un prefijo (`df` → `flex`, `dib` → `inline-block`).
    std::string_view keywords;
    bool unitless;
};

constexpr auto lengthKeywords = std::string_view("auto");

const std::vector<CssProperty> &cssProperties()
{
    static const std::vector<CssProperty> table{
        {"m", "margin", "auto", false},          {"mt", "margin-top", "auto", false},
        {"mr", "margin-right", "auto", false},   {"mb", "margin-bottom", "auto", false},
        {"ml", "margin-left", "auto", false},    {"p", "padding", "", false},
        {"pt", "padding-top", "", false},        {"pr", "padding-right", "", false},
        {"pb", "padding-bottom", "", false},     {"pl", "padding-left", "", false},
        {"w", "width", lengthKeywords, false},   {"h", "height", lengthKeywords, false},
        {"miw", "min-width", "", false},         {"mih", "min-height", "", false},
        {"maw", "max-width", "none", false},     {"mah", "max-height", "none", false},
        {"d", "display", "block flex grid inline inline-block inline-flex inline-grid none table table-cell table-row contents", false},
        {"pos", "position", "static relative absolute fixed sticky", false},
        {"t", "top", lengthKeywords, false},     {"r", "right", lengthKeywords, false},
        {"b", "bottom", lengthKeywords, false},  {"l", "left", lengthKeywords, false},
        {"z", "z-index", "auto", true},          {"zi", "z-index", "auto", true},
        {"fl", "float", "left right none", false}, {"cl", "clear", "both left right none", false},
        {"ov", "overflow", "hidden auto scroll visible", false},
        {"ovx", "overflow-x", "hidden auto scroll visible", false},
        {"ovy", "overflow-y", "hidden auto scroll visible", false},
        {"bxz", "box-sizing", "border-box content-box", false},
        {"c", "color", "", false},               {"bg", "background", "none", false},
        {"bgc", "background-color", "transparent", false}, {"bgi", "background-image", "none", false},
        {"bgr", "background-repeat", "no-repeat repeat repeat-x repeat-y", false},
        {"bgp", "background-position", "center top bottom left right", false},
        {"bgs", "background-size", "cover contain auto", false},
        {"bga", "background-attachment", "fixed scroll", false},
        {"bd", "border", "none solid dashed dotted double", false},
        {"bdt", "border-top", "none solid dashed dotted double", false},
        {"bdr", "border-right", "none solid dashed dotted double", false},
        {"bdb", "border-bottom", "none solid dashed dotted double", false},
        {"bdl", "border-left", "none solid dashed dotted double", false},
        {"bdw", "border-width", "", false},      {"bds", "border-style", "solid dashed dotted none double", false},
        {"bdc", "border-color", "transparent", false}, {"bdrs", "border-radius", "", false},
        {"ol", "outline", "none", false},
        {"fz", "font-size", "", false},          {"ff", "font-family", "", false},
        {"fw", "font-weight", "bold normal bolder lighter", true},
        {"fs", "font-style", "italic normal oblique", false},
        {"lh", "line-height", "normal", true},   {"ls", "letter-spacing", "normal", false},
        {"ta", "text-align", "left center right justify", false},
        {"td", "text-decoration", "none underline line-through overline", false},
        {"tt", "text-transform", "uppercase lowercase capitalize none", false},
        {"ti", "text-indent", "", false},
        {"ws", "white-space", "nowrap normal pre pre-wrap pre-line", false},
        {"wb", "word-break", "break-all keep-all normal break-word", false},
        {"va", "vertical-align", "top middle bottom baseline text-top text-bottom sub super", false},
        {"tov", "text-overflow", "ellipsis clip", false},
        {"op", "opacity", "", true},             {"v", "visibility", "hidden visible collapse", false},
        {"cur", "cursor", "pointer default move text wait not-allowed grab crosshair", false},
        {"pe", "pointer-events", "none auto", false},
        {"us", "user-select", "none auto text all", false},
        {"fx", "flex", "auto none", true},       {"fxg", "flex-grow", "", true},
        {"fxs", "flex-shrink", "", true},        {"fxb", "flex-basis", "auto", false},
        {"fxd", "flex-direction", "row column row-reverse column-reverse", false},
        {"fxw", "flex-wrap", "wrap nowrap wrap-reverse", false},
        {"jc", "justify-content", "center flex-start flex-end space-between space-around space-evenly", false},
        {"ai", "align-items", "center flex-start flex-end stretch baseline", false},
        {"ac", "align-content", "center flex-start flex-end stretch space-between space-around", false},
        {"as", "align-self", "center flex-start flex-end stretch baseline auto", false},
        {"ord", "order", "", true},              {"gap", "gap", "", false},
        {"gtc", "grid-template-columns", "", false}, {"gtr", "grid-template-rows", "", false},
        {"trs", "transition", "none", false},    {"trf", "transform", "none", false},
        {"an", "animation", "none", false},      {"bxsh", "box-shadow", "none", false},
        {"tsh", "text-shadow", "none", false},   {"ct", "content", "none", false},
        {"lis", "list-style", "none", false},
    };
    return table;
}

bool isHex(char c)
{
    return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexValue(char c)
{
    if (isDigit(c))
        return c - '0';
    return lower(c) - 'a' + 10;
}

/// Una palabra clave se escribe con un prefijo o con las iniciales de sus partes: `ib` es `inline-block`.
std::optional<std::string> matchKeyword(std::string_view typed, std::string_view keywords)
{
    const auto words = [](std::string_view list) {
        std::vector<std::string_view> out;
        while (!list.empty()) {
            const auto space = list.find(' ');
            out.push_back(list.substr(0, space));
            list = space == std::string_view::npos ? std::string_view() : list.substr(space + 1);
        }
        return out;
    };
    const auto candidates = words(keywords);
    for (const auto word : candidates)
        if (word == typed)
            return std::string(word);
    for (const auto word : candidates)
        if (word.substr(0, typed.size()) == typed)
            return std::string(word);
    for (const auto word : candidates) {
        std::string initials;
        bool start = true;
        for (const char c : word) {
            if (start)
                initials += c;
            start = c == '-';
        }
        if (initials == typed)
            return std::string(word);
    }
    return std::nullopt;
}

std::optional<std::string> cssColor(std::string_view text)
{
    // «text» empieza en `#`; después vienen los dígitos y, opcionalmente, `.alfa`.
    std::size_t i = 1;
    std::string digits;
    while (i < text.size() && isHex(text[i]))
        digits += text[i++];
    std::string alpha;
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (i < text.size() && isDigit(text[i]))
            alpha += text[i++];
        if (alpha.empty())
            return std::nullopt;
    }
    if (i != text.size() || digits.empty())
        return std::nullopt;
    if (digits.size() == 1)
        digits = std::string(3, digits[0]);
    else if (digits.size() == 2)
        digits = digits + digits + digits;
    else if (digits.size() != 3 && digits.size() != 6)
        return std::nullopt;
    if (alpha.empty())
        return "#" + digits;
    if (digits.size() == 3)
        digits = std::string{digits[0], digits[0], digits[1], digits[1], digits[2], digits[2]};
    std::string out = "rgba(";
    for (int channel = 0; channel < 3; ++channel) {
        const int value = hexValue(digits[static_cast<std::size_t>(channel) * 2]) * 16
            + hexValue(digits[static_cast<std::size_t>(channel) * 2 + 1]);
        out += std::to_string(value) + ", ";
    }
    return out + "0." + alpha + ")";
}

std::optional<std::string> cssNumber(std::string_view text, bool unitless)
{
    std::size_t i = 0;
    std::string number;
    if (i < text.size() && text[i] == '-')
        number += text[i++];
    bool isFloat = false;
    bool digits = false;
    while (i < text.size() && (isDigit(text[i]) || (text[i] == '.' && !isFloat))) {
        if (text[i] == '.') {
            isFloat = true;
            if (!digits)
                number += '0';
        } else {
            digits = true;
        }
        number += text[i++];
    }
    if (!digits)
        return std::nullopt;
    std::string unit(text.substr(i));
    if (unit.empty()) {
        if (!unitless && number != "0" && number != "-0")
            number += isFloat ? "em" : "px";
        return number;
    }
    if (unit == "p")
        unit = "%";
    else if (unit == "e")
        unit = "em";
    else if (unit == "x")
        unit = "ex";
    else if (unit == "r")
        unit = "rem";
    else if (!std::all_of(unit.begin(), unit.end(), [](char c) { return isLetter(c) || c == '%'; }))
        return std::nullopt;
    return number + unit;
}

std::optional<std::string> cssValues(std::string_view text, const CssProperty &property)
{
    std::string out;
    std::size_t i = 0;
    bool first = true;
    while (i < text.size()) {
        if (!first && text[i] == '-') {
            ++i;
            if (i >= text.size())
                return std::nullopt;
        } else if (!first && text[i] != '#') {
            return std::nullopt;
        }
        std::size_t end = i;
        std::optional<std::string> value;
        if (text[i] == '#') {
            ++end;
            while (end < text.size() && (isHex(text[end]) || text[end] == '.'))
                ++end;
            value = cssColor(text.substr(i, end - i));
        } else if (text[i] == '-' || text[i] == '.' || isDigit(text[i])) {
            if (text[end] == '-')
                ++end;
            while (end < text.size() && (isDigit(text[end]) || text[end] == '.'))
                ++end;
            while (end < text.size() && (isLetter(text[end]) || text[end] == '%'))
                ++end;
            value = cssNumber(text.substr(i, end - i), property.unitless);
        } else if (isLetter(text[i])) {
            while (end < text.size() && isLetter(text[end]))
                ++end;
            const std::string_view typed = text.substr(i, end - i);
            value = matchKeyword(typed, property.keywords);
            if (!value)
                value = matchKeyword(typed, "auto inherit initial unset none");
        }
        if (!value)
            return std::nullopt;
        if (!out.empty())
            out += ' ';
        out += *value;
        i = end;
        first = false;
    }
    return out;
}

std::optional<Expansion> expandCss(std::string_view abbreviation)
{
    bool important = false;
    if (!abbreviation.empty() && abbreviation.back() == '!') {
        important = true;
        abbreviation.remove_suffix(1);
    }
    if (abbreviation.empty() || !isLetter(abbreviation.front()))
        return std::nullopt;

    // Con la clave más larga que deje un valor válido: `bdrs` antes que `bdr`.
    const CssProperty *best = nullptr;
    std::string bestValue;
    for (const CssProperty &property : cssProperties()) {
        if (abbreviation.substr(0, property.abbreviation.size()) != property.abbreviation)
            continue;
        if (best && property.abbreviation.size() <= best->abbreviation.size())
            continue;
        const auto rest = abbreviation.substr(property.abbreviation.size());
        const auto value = cssValues(rest, property);
        if (!value)
            continue;
        best = &property;
        bestValue = *value;
    }
    if (!best)
        return std::nullopt;

    std::string text = std::string(best->property) + ": ";
    const int caretWhenEmpty = static_cast<int>(text.size());
    text += bestValue;
    if (important)
        text += " !important";
    text += ';';
    const int caret = bestValue.empty() && !important ? caretWhenEmpty : static_cast<int>(text.size());
    return Expansion{std::move(text), caret};
}

// ---------------------------------------------------------------------------------------------
// Dónde empieza la abreviatura y en qué lenguaje se está

bool isHtmlAbbreviationChar(char c)
{
    return isLetter(c) || isDigit(c) || c == '-' || c == '_' || c == ':' || c == '$' || c == '@' || c == '#' || c == '.'
        || c == '>' || c == '+' || c == '^' || c == '*' || c == '!' || c == '|';
}

std::size_t htmlAbbreviationStart(std::string_view line)
{
    std::size_t i = line.size();
    int depth = 0;
    while (i > 0) {
        const char c = line[i - 1];
        if (c == ']' || c == '}' || c == ')') {
            ++depth;
        } else if (c == '[' || c == '{' || c == '(') {
            if (depth == 0)
                break;
            --depth;
        } else if (depth > 0) {
            // Dentro de corchetes, llaves o paréntesis vale cualquier carácter.
        } else if (c == '>') {
            // Fin de una etiqueta (`<div class="x">`) y no el operador de hijo.
            const auto open = line.rfind('<', i - 1);
            if (open != std::string_view::npos && open + 1 < i
                && (isLetter(line[open + 1]) || line[open + 1] == '/' || line[open + 1] == '!')
                && line.substr(open + 1, i - open - 2).find('>') == std::string_view::npos)
                break;
        } else if (!isHtmlAbbreviationChar(c)) {
            break;
        }
        --i;
    }
    // Un operador no puede abrir la abreviatura.
    while (i < line.size() && (line[i] == '>' || line[i] == '+' || line[i] == '*' || line[i] == '^' || line[i] == '.'
                               || line[i] == '-' || line[i] == '|')) {
        if (line[i] == '.' && i + 1 < line.size() && isLetter(line[i + 1]))
            break;
        ++i;
    }
    return i;
}

std::size_t cssAbbreviationStart(std::string_view line)
{
    std::size_t i = line.size();
    while (i > 0) {
        const char c = line[i - 1];
        if (isLetter(c) || isDigit(c) || c == '#' || c == '%' || c == '.' || c == '!' || c == '-')
            --i;
        else
            break;
    }
    while (i < line.size() && !isLetter(line[i]))
        ++i;
    return i;
}

bool startsWithNoCase(std::string_view text, std::string_view lowercasePrefix)
{
    if (text.size() < lowercasePrefix.size())
        return false;
    for (std::size_t i = 0; i < lowercasePrefix.size(); ++i) {
        if (lower(text[i]) != lowercasePrefix[i])
            return false;
    }
    return true;
}

/// «<style» abre un bloque; «<styles», no.
bool opensTag(std::string_view text, std::string_view tag)
{
    if (!startsWithNoCase(text, tag))
        return false;
    if (text.size() == tag.size())
        return true;
    const char next = text[tag.size()];
    return next == '>' || next == '/' || next == '\n' || isSpace(next);
}

}

std::optional<Expansion> expand(std::string_view abbreviation, std::string_view language, std::string_view indent)
{
    if (abbreviation.empty() || abbreviation.size() > 4096)
        return std::nullopt;
    if (language == "html")
        return expandHtml(abbreviation, indent);
    if (language == "css")
        return expandCss(abbreviation);
    return std::nullopt;
}

namespace {

bool startsPhpName(std::string_view text, std::size_t at)
{
    return at < text.size() && (isLetter(text[at]) || text[at] == '_' || static_cast<unsigned char>(text[at]) >= 0x80);
}

/// Cambia cada variable de PHP por una palabra que Emmet copia tal cual, y la anota en «variables».
std::string hideVariables(std::string_view text, std::vector<std::string> &variables)
{
    std::string out;
    int depth = 0;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        std::size_t end = i;
        // `{$x}` es de PHP dentro de `[]` o `{}`, o donde Emmet no admite texto; en `p{$x}`, las llaves son de Emmet.
        if (c == '{' && i + 1 < text.size() && text[i + 1] == '$' && startsPhpName(text, i + 2)
            && (depth > 0 || (i > 0 && std::string_view(".#=-_").find(text[i - 1]) != std::string_view::npos))) {
            int open = 0;
            for (std::size_t j = i; j < text.size() && end == i; ++j) {
                if (text[j] == '{')
                    ++open;
                else if (text[j] == '}' && --open == 0)
                    end = j + 1;
            }
        } else if (c == '$' && startsPhpName(text, i + 1)) {
            end = i + 2;
            while (end < text.size() && (startsPhpName(text, end) || isDigit(text[end])))
                ++end;
        }
        if (end > i) {
            out += "Qv" + std::to_string(variables.size()) + "vQ";
            variables.emplace_back(text.substr(i, end - i));
            i = end;
            continue;
        }
        if (c == '[' || c == '{')
            ++depth;
        else if (c == ']' || c == '}')
            --depth;
        out += c;
        ++i;
    }
    return out;
}

std::string showVariables(std::string text, const std::vector<std::string> &variables)
{
    for (std::size_t i = 0; i < variables.size(); ++i) {
        const std::string mark = "Qv" + std::to_string(i) + "vQ";
        for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark, at + variables[i].size()))
            text.replace(at, mark.size(), variables[i]);
    }
    return text;
}

}

std::optional<Expansion> expandInPhpString(std::string_view abbreviation, std::string_view language,
                                           std::string_view indent)
{
    if (abbreviation.starts_with("{$") || (abbreviation.starts_with('$') && startsPhpName(abbreviation, 1)))
        return std::nullopt;
    std::vector<std::string> variables;
    const std::string hidden = hideVariables(abbreviation, variables);
    if (variables.empty())
        return expand(abbreviation, language, indent);
    // En CSS no hay dónde conservarlas.
    if (language != "html")
        return std::nullopt;
    auto result = expand(hidden, language, indent);
    if (!result)
        return std::nullopt;
    const auto before = result->text.substr(0, static_cast<std::size_t>(result->caret));
    result->caret = static_cast<int>(showVariables(before, variables).size());
    result->text = showVariables(std::move(result->text), variables);
    return result;
}

namespace {
/// Deja la marca del contenido en el elemento más interior del último hermano y en sus repeticiones.
void markContent(std::vector<Element> &level, bool &afterContent)
{
    const Node *last = level.back().source;
    for (std::size_t i = level.size(); i-- > 0;) {
        if (level[i].source != last)
            continue;
        Element &element = level[i];
        if (!element.children.empty()) {
            markContent(element.children, afterContent);
        } else if (!element.name.empty() && isVoidElement(element.name) && !element.hasText) {
            Element content;
            content.hasText = true;
            content.text = Wrapping::contentMark;
            afterContent = true;
            level.insert(level.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(content));
        } else {
            element.hasText = true;
            element.text += Wrapping::contentMark;
        }
    }
}
}

std::optional<Wrapping> wrap(std::string_view abbreviation, std::string_view indent)
{
    while (!abbreviation.empty() && abbreviation.back() == '>')
        abbreviation.remove_suffix(1);
    if (abbreviation.empty() || abbreviation.size() > 4096
        || std::any_of(abbreviation.begin(), abbreviation.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
        return std::nullopt;
    const auto parsed = Parser(abbreviation).parse();
    std::vector<Element> elements;
    if (!parsed || !Expander().run(*parsed, elements) || elements.empty())
        return std::nullopt;

    Wrapping result;
    markContent(elements, result.afterContent);
    Output out;
    out.indent = indent;
    for (std::size_t i = 0; i < elements.size(); ++i)
        emit(elements[i], i, elements, nullptr, out);
    result.text = std::move(out.text);
    result.field = out.caret;
    return result;
}

std::size_t abbreviationLength(std::string_view lineBeforeCursor, std::string_view language)
{
    std::size_t start = lineBeforeCursor.size();
    if (language == "html")
        start = htmlAbbreviationStart(lineBeforeCursor);
    else if (language == "css")
        start = cssAbbreviationStart(lineBeforeCursor);
    return lineBeforeCursor.size() - start;
}

bool isVoidElement(std::string_view name)
{
    return contains(voidTags, lowered(name));
}

void LanguageContext::advance(std::string_view text)
{
    for (auto at = text.find('<'); at != std::string_view::npos; at = text.find('<', at + 1)) {
        const auto rest = text.substr(at);
        if (opensTag(rest, "<style"))
            m_style = true;
        else if (startsWithNoCase(rest, "</style"))
            m_style = false;
        else if (opensTag(rest, "<script"))
            m_script = true;
        else if (startsWithNoCase(rest, "</script"))
            m_script = false;
    }
    if (m_fileLanguage != "php")
        return;
    for (auto at = text.find('?'); at != std::string_view::npos; at = text.find('?', at + 1)) {
        const auto rest = text.substr(at);
        if (at > 0 && text[at - 1] == '<' && (startsWithNoCase(rest, "?php") || startsWithNoCase(rest, "?=")))
            m_php = true;
        else if (startsWithNoCase(rest, "?>"))
            m_php = false;
    }
}

std::string_view LanguageContext::language() const
{
    if (m_fileLanguage == "css")
        return "css";
    if ((m_fileLanguage != "html" && m_fileLanguage != "php") || m_php)
        return {};
    return markupLanguage();
}

std::string_view LanguageContext::markupLanguage() const
{
    if (m_style)
        return "css";
    return m_script ? std::string_view{} : "html";
}

std::string_view languageAt(std::string_view textBeforeCursor, std::string_view fileLanguage)
{
    LanguageContext context(fileLanguage);
    context.advance(textBeforeCursor);
    return context.language();
}

}
