// Aceptación: el mismo guion de órdenes, ejecutado por el motor en C++ y por la API C del puente,
// debe dejar el mismo estado después de cada paso. Solo se compila con el puente habilitado.
#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/FileIndex.hpp"
#include "editor/Searcher.hpp"
#include "editor/ViewLine.hpp"
#include "editor/Workspace.hpp"
#include "editor_c_api.h"

#include <array>
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

namespace {

namespace fs = std::filesystem;

CEBytes bytes(std::string_view text)
{
    return {reinterpret_cast<const uint8_t *>(text.data()), text.size()};
}

std::string toString(CEBytes value)
{
    return std::string(reinterpret_cast<const char *>(value.data), value.size);
}

struct Find {
    std::string query;
    bool caseSensitive = false;
    bool wholeWords = false;
    bool regex = false;
    bool all = false;
    bool backward = false;
};

struct SelectionState {
    int cursorLine, cursorColumn, anchorLine, anchorColumn;
    friend bool operator==(const SelectionState &, const SelectionState &) = default;
};

/// Todo lo observable de un documento. Si dos sesiones difieren aquí, las APIs no son equivalentes.
struct State {
    std::string text;
    std::vector<SelectionState> selections;
    std::size_t primary = 0;
    bool modified = false;
    std::uint64_t revision = 0;
    std::string clipboard;
    friend bool operator==(const State &, const State &) = default;
};

/// Una orden devuelve 0 si cambió algo y 4 (CE_NO_CHANGE) si no tenía nada que hacer.
constexpr int changed = CE_OK;
constexpr int unchanged = CE_NO_CHANGE;

class Session {
public:
    virtual ~Session() = default;
    virtual int insert(std::string_view text) = 0;
    virtual int erase(bool backward, bool word) = 0;
    virtual int eraseTo(int line, int column, bool backward) = 0;
    virtual int newline(bool autoIndent) = 0;
    virtual int indent(bool unindent) = 0;
    virtual int typeClosingBrace() = 0;
    /// Estado, línea y columna de una entrada de «Ir a línea».
    virtual std::array<int, 3> lineTarget(std::string_view query) = 0;
    virtual int undo() = 0;
    virtual int redo() = 0;
    virtual int setSelections(const std::vector<SelectionState> &items, std::size_t primary) = 0;
    virtual int toggleCaret(int line, int column) = 0;
    virtual int selectNext() = 0;
    virtual int keepPrimary() = 0;
    virtual int find(const Find &request, std::size_t &count) = 0;
    virtual std::size_t countMatches(const Find &request) = 0;
    virtual int expand(std::string_view language, std::string_view indent) = 0;
    virtual int convertIndentation(bool toSpaces) = 0;
    virtual State state() = 0;
};

class CppSession : public Session {
public:
    explicit CppSession(std::string_view initial) : m_id(m_engine.newDocument(initial)) {}

    int insert(std::string_view text) override { return code(document().insertText(text)); }
    int erase(bool backward, bool word) override { return code(document().erase(backward, word)); }
    int eraseTo(int line, int column, bool backward) override
    {
        return code(document().eraseTo({line, column}, backward));
    }
    int newline(bool autoIndent) override { return code(document().insertNewline(autoIndent)); }
    int indent(bool unindent) override { return code(document().indent(unindent)); }
    int typeClosingBrace() override { return code(document().typeClosingBrace()); }
    std::array<int, 3> lineTarget(std::string_view query) override
    {
        const auto target = document().lineTarget(query);
        return {static_cast<int>(target.status), target.position.line, target.position.column};
    }
    int undo() override { return code(document().undo()); }
    int redo() override { return code(document().redo()); }
    int setSelections(const std::vector<SelectionState> &items, std::size_t primary) override
    {
        editor::Selections next{{}, primary};
        for (const auto &item : items)
            next.items.push_back({{item.cursorLine, item.cursorColumn}, {item.anchorLine, item.anchorColumn}});
        document().setSelections(next);
        return changed;
    }
    int toggleCaret(int line, int column) override { return code(document().toggleCaret({line, column})); }
    int selectNext() override { return code(document().selectNextOccurrence()); }
    int keepPrimary() override
    {
        // Igual que el puente: con una sola selección no hay nada que hacer.
        if (document().selections().items.size() == 1)
            return unchanged;
        document().keepPrimary();
        return changed;
    }
    int find(const Find &request, std::size_t &count) override
    {
        const editor::Searcher search = searcher(request);
        count = request.all ? document().selectAllMatches(search, std::nullopt)
                            : static_cast<std::size_t>(document().findNext(search, request.backward, std::nullopt));
        return count ? changed : unchanged;
    }
    std::size_t countMatches(const Find &request) override
    {
        return document().countMatches(searcher(request), std::nullopt);
    }
    int expand(std::string_view language, std::string_view indent) override
    {
        document().expandAbbreviation(language, indent);
        return changed; // El puente devuelve CE_OK aunque no expanda.
    }
    int convertIndentation(bool toSpaces) override { return code(document().convertIndentation(toSpaces)); }
    State state() override
    {
        const editor::Document &doc = document();
        State result;
        const editor::TextBuffer &buffer = doc.buffer();
        const int last = buffer.lineCount() - 1;
        result.text = buffer.text({{0, 0}, {last, static_cast<int>(buffer.line(last).size())}});
        for (const auto &item : doc.selections().items)
            result.selections.push_back({item.cursor.line, item.cursor.column, item.anchor.line, item.anchor.column});
        result.primary = doc.selections().primary;
        result.modified = doc.modified();
        result.revision = doc.revision();
        result.clipboard = doc.clipboardText();
        return result;
    }

private:
    static int code(bool didChange) { return didChange ? changed : unchanged; }
    static editor::Searcher searcher(const Find &request)
    {
        return editor::Searcher(request.query, {.caseSensitive = request.caseSensitive,
                                                .wholeWords = request.wholeWords,
                                                .regularExpression = request.regex});
    }
    editor::Document &document() { return *m_engine.document(m_id); }

    editor::EditorEngine m_engine;
    editor::DocumentId m_id;
};

class CSession : public Session {
public:
    explicit CSession(std::string_view initial) : m_engine(ce_create())
    {
        EXPECT_EQ(ce_new_document(m_engine, bytes(initial), &m_id), CE_OK);
    }
    ~CSession() override { ce_destroy(m_engine); }

    int insert(std::string_view text) override { return ce_insert(m_engine, m_id, bytes(text)); }
    int erase(bool backward, bool word) override { return ce_erase(m_engine, m_id, backward, word); }
    int eraseTo(int line, int column, bool backward) override
    {
        return ce_erase_to(m_engine, m_id, {line, column}, backward);
    }
    int newline(bool autoIndent) override { return ce_newline(m_engine, m_id, autoIndent); }
    int indent(bool unindent) override { return ce_indent(m_engine, m_id, unindent); }
    int typeClosingBrace() override { return ce_type_closing_brace(m_engine, m_id); }
    std::array<int, 3> lineTarget(std::string_view query) override
    {
        int status = -1;
        CEPosition position{0, 0};
        EXPECT_EQ(ce_line_target(m_engine, m_id, bytes(query), &status, &position), CE_OK);
        return {status, position.line, position.column};
    }
    int undo() override { return ce_undo(m_engine, m_id); }
    int redo() override { return ce_redo(m_engine, m_id); }
    int setSelections(const std::vector<SelectionState> &items, std::size_t primary) override
    {
        std::vector<CESelection> raw;
        for (const auto &item : items)
            raw.push_back({{item.cursorLine, item.cursorColumn}, {item.anchorLine, item.anchorColumn}});
        return ce_set_selections(m_engine, m_id, raw.data(), raw.size(), primary);
    }
    int toggleCaret(int line, int column) override { return ce_toggle_caret(m_engine, m_id, {line, column}); }
    int selectNext() override { return ce_select_next(m_engine, m_id); }
    int keepPrimary() override { return ce_keep_primary(m_engine, m_id); }
    int find(const Find &request, std::size_t &count) override
    {
        return ce_find(m_engine, m_id, bytes(request.query), flags(request), &count);
    }
    std::size_t countMatches(const Find &request) override
    {
        std::size_t count = 0;
        EXPECT_EQ(ce_count_matches(m_engine, m_id, bytes(request.query), flags(request), nullptr, &count), CE_OK);
        return count;
    }
    int expand(std::string_view language, std::string_view indent) override
    {
        int expanded = 0;
        return ce_expand_abbreviation(m_engine, m_id, bytes(language), bytes(indent), &expanded);
    }
    int convertIndentation(bool toSpaces) override { return ce_convert_indentation(m_engine, m_id, toSpaces); }
    State state() override
    {
        State result;
        int lines = 0;
        EXPECT_EQ(ce_line_count(m_engine, m_id, &lines), CE_OK);
        for (int line = 0; line < lines; ++line) {
            CEBytes value;
            EXPECT_EQ(ce_line(m_engine, m_id, line, &value), CE_OK);
            if (line)
                result.text += '\n';
            result.text += toString(value);
        }
        std::size_t count = 0;
        EXPECT_EQ(ce_selections(m_engine, m_id, nullptr, 0, &count, &result.primary), CE_OK);
        std::vector<CESelection> raw(count);
        EXPECT_EQ(ce_selections(m_engine, m_id, raw.data(), raw.size(), &count, &result.primary), CE_OK);
        for (const auto &item : raw)
            result.selections.push_back({item.cursor.line, item.cursor.column, item.anchor.line, item.anchor.column});
        int modified = 0;
        EXPECT_EQ(ce_modified(m_engine, m_id, &modified), CE_OK);
        result.modified = modified != 0;
        EXPECT_EQ(ce_revision(m_engine, m_id, &result.revision), CE_OK);
        CEBytes clipboard;
        EXPECT_EQ(ce_clipboard_text(m_engine, m_id, &clipboard), CE_OK);
        result.clipboard = toString(clipboard);
        return result;
    }

private:
    static std::uint32_t flags(const Find &request)
    {
        return (request.caseSensitive ? CE_FIND_CASE_SENSITIVE : 0) | (request.wholeWords ? CE_FIND_WHOLE_WORDS : 0)
            | (request.regex ? CE_FIND_REGEX : 0) | (request.all ? CE_FIND_ALL : 0)
            | (request.backward ? CE_FIND_BACKWARD : 0);
    }

    CEEngine *m_engine;
    CEDocument m_id = 0;
};

struct Step {
    const char *name;
    /// Lo que devuelve la orden; el guion lo compara entre las dos APIs.
    std::function<int(Session &)> run;
};

// Texto de partida con lo que más estropea una conversión: acentos, un emoji (4 bytes UTF-8,
// 2 unidades UTF-16), sangría con tabulaciones y espacios, y palabras repetidas con mayúsculas.
const char *initialText = "function sumar(a, b) {\n"
                          "\treturn a + b;\n"
                          "}\n"
                          "const saludo = 'ñandú 😀';\n"
                          "foo foo Foo bar\n"
                          "    cuatro espacios\n";

/// Vuelve al texto de partida sin perder el historial: así cada grupo de pasos tiene un punto de
/// partida conocido y sus órdenes actúan sobre una posición que importa (con una selección
/// activa, borrar una palabra o un carácter daría lo mismo y la prueba no vería la diferencia).
int reset(Session &s)
{
    s.setSelections({{999, 0, 0, 0}}, 0); // Se ajusta al final del texto.
    return s.insert(initialText);
}

std::vector<Step> script()
{
    return {
        {"insertar al inicio", [](Session &s) { return s.insert("// "); }},

        {"varios cursores", [](Session &s) {
             reset(s);
             return s.setSelections({{1, 1, 1, 1}, {2, 0, 2, 0}, {3, 15, 3, 15}}, 0);
         }},
        {"emoji en tres cursores", [](Session &s) { return s.insert("😀"); }},
        {"deshacer el emoji", [](Session &s) { return s.undo(); }},
        {"rehacer el emoji", [](Session &s) { return s.redo(); }},
        {"deshacer otra vez", [](Session &s) { return s.undo(); }},

        {"salto con sangría", [](Session &s) {
             reset(s);
             s.setSelections({{1, 14, 1, 14}}, 0);
             return s.newline(true);
         }},
        {"salto sin sangría", [](Session &s) {
             s.setSelections({{1, 3, 1, 3}}, 0);
             return s.newline(false);
         }},
        {"sangrar", [](Session &s) { return s.indent(false); }},
        {"quitar sangría", [](Session &s) { return s.indent(true); }},

        {"palabra bajo el cursor", [](Session &s) {
             reset(s);
             return s.setSelections({{4, 3, 4, 0}}, 0);
         }},
        {"siguiente coincidencia 1", [](Session &s) { return s.selectNext(); }},
        {"siguiente coincidencia 2", [](Session &s) { return s.selectNext(); }},
        {"escribir en las coincidencias", [](Session &s) { return s.insert("baz"); }},
        {"un solo deshacer", [](Session &s) { return s.undo(); }},
        {"solo la principal", [](Session &s) { return s.keepPrimary(); }},
        {"solo la principal otra vez", [](Session &s) { return s.keepPrimary(); }},
        {"alternar cursor", [](Session &s) { return s.toggleCaret(5, 4); }},
        {"alternar el mismo cursor", [](Session &s) { return s.toggleCaret(5, 4); }},
        {"alternar fuera del texto", [](Session &s) { return s.toggleCaret(99, 99); }},

        {"salto entre llaves", [](Session &s) {
             reset(s);
             s.setSelections({{999, 0, 999, 0}}, 0);
             s.insert("{}");
             s.setSelections({{6, 1, 6, 1}}, 0);
             return s.newline(true);
         }},
        {"deshacer el salto entre llaves", [](Session &s) { return s.undo(); }},
        {"llave de cierre en la sangría", [](Session &s) {
             reset(s);
             s.setSelections({{5, 4, 5, 4}}, 0);
             return s.typeClosingBrace();
         }},
        {"deshacer la llave de cierre", [](Session &s) { return s.undo(); }},

        {"borrar palabra atrás", [](Session &s) {
             reset(s);
             s.setSelections({{4, 7, 4, 7}}, 0);
             return s.erase(true, true);
         }},
        {"borrar palabra adelante", [](Session &s) {
             s.setSelections({{4, 0, 4, 0}}, 0);
             return s.erase(false, true);
         }},
        {"borrar carácter atrás", [](Session &s) {
             s.setSelections({{3, 22, 3, 22}}, 0); // Justo después del emoji.
             return s.erase(true, false);
         }},
        {"borrar carácter adelante", [](Session &s) {
             s.setSelections({{3, 15, 3, 15}}, 0);
             return s.erase(false, false);
         }},
        {"borrar selección", [](Session &s) {
             s.setSelections({{0, 8, 0, 3}}, 0);
             return s.erase(true, true);
         }},
        {"borrar hasta una posición", [](Session &s) {
             reset(s);
             s.setSelections({{4, 2, 4, 2}}, 0);
             return s.eraseTo(4, 12, false);
         }},
        {"borrar hasta una posición atrás", [](Session &s) {
             s.setSelections({{4, 8, 4, 8}}, 0);
             return s.eraseTo(4, 1, true);
         }},

        {"borrar hasta adelante y luego atrás", [](Session &s) {
             reset(s);
             // Letras, no espacios: así un borrado hacia atrás se fusionaría con el anterior si
             // las dos órdenes fueran del mismo tipo, y el deshacer de abajo lo delata.
             s.setSelections({{4, 5, 4, 5}}, 0);
             s.eraseTo(4, 6, false);
             s.setSelections({{4, 5, 4, 5}}, 0);
             return s.eraseTo(4, 4, true);
         }},
        {"un deshacer: ¿se agrupan?", [](Session &s) { return s.undo(); }},
        {"otro deshacer", [](Session &s) { return s.undo(); }},

        {"dos borrados atrás seguidos", [](Session &s) {
             reset(s);
             s.setSelections({{4, 6, 4, 6}}, 0);
             s.eraseTo(4, 5, true);
             s.setSelections({{4, 5, 4, 5}}, 0);
             return s.eraseTo(4, 4, true);
         }},
        {"un deshacer: ¿se fusionan?", [](Session &s) { return s.undo(); }},

        {"cursor principal distinto del primero", [](Session &s) {
             reset(s);
             return s.setSelections({{1, 1, 1, 1}, {2, 0, 2, 0}, {3, 15, 3, 15}}, 2);
         }},
        {"escribir con la principal en tercer lugar", [](Session &s) { return s.insert("X"); }},
        {"solo la principal en tercer lugar", [](Session &s) { return s.keepPrimary(); }},

        {"buscar siguiente sin mayúsculas", [](Session &s) {
             reset(s);
             s.setSelections({{0, 0, 0, 0}}, 0);
             std::size_t n = 0;
             return s.find({.query = "foo"}, n);
         }},
        {"buscar hacia atrás", [](Session &s) {
             std::size_t n = 0;
             return s.find({.query = "foo", .backward = true}, n);
         }},
        {"buscar todo con mayúsculas", [](Session &s) {
             std::size_t n = 0;
             const int r = s.find({.query = "Foo", .caseSensitive = true, .all = true}, n);
             return r == changed ? static_cast<int>(n) : -1;
         }},
        {"buscar todo sin mayúsculas", [](Session &s) {
             std::size_t n = 0;
             const int r = s.find({.query = "foo", .all = true}, n);
             return r == changed ? static_cast<int>(n) : -1;
         }},
        {"buscar todo con expresión", [](Session &s) {
             std::size_t n = 0;
             const int r = s.find({.query = "[a-z]+ñ?", .regex = true, .all = true}, n);
             return r == changed ? static_cast<int>(n) : -1;
         }},
        {"escribir en todas", [](Session &s) { return s.insert("*"); }},
        {"contar letras", [](Session &s) {
             reset(s); // «escribir en todas» dejó solo asteriscos.
             return static_cast<int>(s.countMatches({.query = "o"}));
         }},
        {"contar palabras enteras", [](Session &s) {
             return static_cast<int>(s.countMatches({.query = "foo", .wholeWords = true}));
         }},
        {"contar fragmentos sin palabra entera", [](Session &s) {
             return static_cast<int>(s.countMatches({.query = "fo", .wholeWords = true}));
         }},
        {"contar fragmentos", [](Session &s) { return static_cast<int>(s.countMatches({.query = "fo"})); }},
        {"contar con mayúsculas", [](Session &s) {
             return static_cast<int>(s.countMatches({.query = "foo", .caseSensitive = true}));
         }},
        {"contar con expresión", [](Session &s) {
             return static_cast<int>(s.countMatches({.query = "\\b\\w{3}\\b", .regex = true}));
         }},

        {"abreviatura", [](Session &s) {
             reset(s);
             s.setSelections({{999, 0, 999, 0}}, 0);
             s.insert("ul>li*2");
             return s.expand("html", "  ");
         }},
        {"un deshacer tras Emmet", [](Session &s) { return s.undo(); }},
        {"abreviatura desconocida", [](Session &s) {
             s.insert("hello");
             return s.expand("html", "  ");
         }},

        {"convertir a espacios", [](Session &s) {
             reset(s);
             return s.convertIndentation(true);
         }},
        {"convertir a tabulaciones", [](Session &s) { return s.convertIndentation(false); }},
    };
}

void expectEqual(const State &cpp, const State &c, const std::string &when)
{
    EXPECT_EQ(cpp.text, c.text) << when;
    EXPECT_EQ(cpp.selections, c.selections) << when;
    EXPECT_EQ(cpp.primary, c.primary) << when;
    EXPECT_EQ(cpp.modified, c.modified) << when;
    EXPECT_EQ(cpp.revision, c.revision) << when;
    EXPECT_EQ(cpp.clipboard, c.clipboard) << when;
}

TEST(AcceptanceTest, SameCommandsSameState)
{
    CppSession cpp(initialText);
    CSession c(initialText);
    expectEqual(cpp.state(), c.state(), "estado inicial");

    int steps = 0, changedState = 0;
    for (const Step &step : script()) {
        const State before = cpp.state();
        const int fromCpp = step.run(cpp);
        const int fromC = step.run(c);
        EXPECT_EQ(fromCpp, fromC) << "resultado de «" << step.name << "»";
        expectEqual(cpp.state(), c.state(), std::string("después de «") + step.name + "»");
        ++steps;
        changedState += cpp.state() != before;
    }
    // Un guion donde casi nada cambia el estado no compara nada.
    EXPECT_GE(changedState * 10, steps * 8) << changedState << " de " << steps << " pasos cambiaron el estado";

    // El historial completo: deshacer hasta el principio y rehacer hasta el final por las dos vías.
    std::vector<State> undone;
    for (int i = 0; i < 200; ++i) {
        const int fromCpp = cpp.undo();
        const int fromC = c.undo();
        ASSERT_EQ(fromCpp, fromC) << "deshacer " << i;
        expectEqual(cpp.state(), c.state(), "deshacer " + std::to_string(i));
        if (fromCpp != changed)
            break;
    }
    EXPECT_EQ(cpp.state().text, initialText);
    for (int i = 0; i < 200; ++i) {
        const int fromCpp = cpp.redo();
        const int fromC = c.redo();
        ASSERT_EQ(fromCpp, fromC) << "rehacer " << i;
        expectEqual(cpp.state(), c.state(), "rehacer " + std::to_string(i));
        if (fromCpp != changed)
            break;
    }
}

TEST(AcceptanceTest, DocumentIdentityAndErrors)
{
    CEEngine *engine = ce_create();
    CEDocument first = 0, second = 0;
    ASSERT_EQ(ce_new_document(engine, bytes("a"), &first), CE_OK);
    ASSERT_EQ(ce_new_document(engine, bytes("a"), &second), CE_OK);
    EXPECT_NE(first, 0u);
    EXPECT_NE(first, second);

    editor::EditorEngine cpp;
    const editor::DocumentId a = cpp.newDocument("a");
    const editor::DocumentId b = cpp.newDocument("a");
    EXPECT_NE(a, b);
    // Un documento ajeno o inexistente es «no encontrado» y no toca nada.
    CEBytes line;
    EXPECT_EQ(ce_line(engine, 0, 0, &line), CE_NOT_FOUND);
    EXPECT_EQ(cpp.document(0), nullptr);
    EXPECT_EQ(cpp.document(9999), nullptr);
    EXPECT_EQ(ce_line(engine, 9999, 0, &line), CE_NOT_FOUND);
    ce_destroy(engine);
}

/// Carpeta temporal con la forma  r/{a.txt, src/{main.cpp, util/x.h}, vacia/}.
struct Tree {
    Tree()
    {
        // En macOS /var es un enlace a /private/var, y el espacio de trabajo guarda rutas canónicas.
        root = fs::canonical(fs::temp_directory_path()) / ("acceptance-" + std::to_string(::getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "src" / "util");
        fs::create_directories(root / "vacia");
        std::ofstream(root / "a.txt") << "x";
        std::ofstream(root / "src" / "main.cpp") << "x";
        std::ofstream(root / "src" / "util" / "x.h") << "x";
    }
    ~Tree() { fs::remove_all(root); }
    fs::path root;
};

struct RowView {
    std::string path;
    int depth;
    bool expanded;
    bool directory;
    friend bool operator==(const RowView &, const RowView &) = default;
};

std::vector<RowView> rowsOf(const editor::Workspace &workspace)
{
    std::vector<RowView> rows;
    for (const auto &row : workspace.rows())
        rows.push_back({row.path.string(), row.depth, row.expanded, row.directory});
    return rows;
}

std::vector<RowView> rowsOf(const CEWorkspace *workspace)
{
    std::size_t count = 0;
    EXPECT_EQ(ce_rows(workspace, nullptr, 0, &count), CE_OK);
    std::vector<CERow> raw(count);
    EXPECT_EQ(ce_rows(workspace, raw.data(), raw.size(), &count), CE_OK);
    std::vector<RowView> rows;
    for (const auto &row : raw)
        rows.push_back({toString(row.path), row.depth, row.expanded != 0, row.directory != 0});
    return rows;
}

TEST(AcceptanceTest, RootsAndListingsMatch)
{
    const Tree tree;
    editor::Workspace cpp;
    CEWorkspace *c = ce_workspace_create();
    ASSERT_NE(c, nullptr);

    std::error_code ec;
    const editor::NodeId cppRoot = cpp.addRoot(tree.root, ec);
    ASSERT_FALSE(ec);
    uint64_t cRoot = 0;
    const std::string rootPath = tree.root.string();
    ASSERT_EQ(ce_add_root(c, bytes(rootPath), &cRoot), CE_OK);
    EXPECT_EQ(rowsOf(cpp), rowsOf(c));

    // Agregar la misma carpeta no duplica la raíz y da la que había.
    uint64_t again = 0;
    EXPECT_EQ(ce_add_root(c, bytes(rootPath), &again), CE_NO_CHANGE);
    EXPECT_EQ(again, cRoot);
    EXPECT_EQ(cpp.addRoot(tree.root, ec), cppRoot);

    // Expandir la raíz y luego «src», por las dos vías.
    const auto expandBoth = [&](editor::NodeId cppNode, uint64_t cNode, const fs::path &path) {
        const std::uint64_t cppGeneration = cpp.expand(cppNode);
        uint64_t cGeneration = 0;
        EXPECT_EQ(ce_expand(c, cNode, &cGeneration), cppGeneration ? CE_OK : CE_NO_CHANGE);
        const std::atomic_bool cancel{false};
        EXPECT_TRUE(cpp.accept(cppNode, cppGeneration, editor::Workspace::readChildren(path, cancel)));
        CEListing *listing = nullptr;
        const std::string text = path.string();
        EXPECT_EQ(ce_read_children(bytes(text), &listing), CE_OK);
        EXPECT_EQ(ce_accept(c, cNode, cGeneration, listing), CE_OK);
        ce_listing_destroy(listing);
    };
    expandBoth(cppRoot, cRoot, tree.root);
    const auto rows = rowsOf(cpp);
    ASSERT_EQ(rows, rowsOf(c));
    ASSERT_GE(rows.size(), 4u); // raíz, a.txt, src, vacia

    // Los ids de nodo no tienen por qué coincidir entre implementaciones; el orden y el contenido sí.
    std::size_t srcIndex = 0;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].path == (tree.root / "src").string())
            srcIndex = i;
    ASSERT_NE(srcIndex, 0u);
    std::vector<CERow> raw(rows.size());
    std::size_t count = 0;
    ASSERT_EQ(ce_rows(c, raw.data(), raw.size(), &count), CE_OK);
    expandBoth(cpp.rows()[srcIndex].id, raw[srcIndex].id, tree.root / "src");
    EXPECT_EQ(rowsOf(cpp), rowsOf(c));

    cpp.collapse(cppRoot);
    EXPECT_EQ(ce_collapse(c, cRoot), CE_OK);
    EXPECT_EQ(rowsOf(cpp), rowsOf(c));

    EXPECT_TRUE(cpp.removeRoot(cppRoot));
    EXPECT_EQ(ce_remove_root(c, cRoot), CE_OK);
    EXPECT_TRUE(rowsOf(cpp).empty());
    EXPECT_TRUE(rowsOf(c).empty());
    ce_workspace_destroy(c);
}

TEST(AcceptanceTest, FileIndexMatches)
{
    const Tree tree;
    editor::FileIndex cpp;
    cpp.start({tree.root});
    const std::atomic_bool cancel{false};
    while (!cpp.complete())
        cpp.advance(8, cancel);

    CEWorkspace *workspace = ce_workspace_create();
    uint64_t root = 0;
    const std::string rootPath = tree.root.string();
    ASSERT_EQ(ce_add_root(workspace, bytes(rootPath), &root), CE_OK);
    CEIndex *index = ce_index_create(workspace);
    ASSERT_NE(index, nullptr);
    int complete = 0;
    while (!complete)
        ASSERT_EQ(ce_index_advance(index, 8, &complete), CE_OK);

    for (const char *query : {"main", "x", "txt", "src", "zzz"}) {
        const auto expected = cpp.top(query, 10);
        CEHit hits[10];
        std::size_t count = 0;
        ASSERT_EQ(ce_index_top(index, bytes(query), hits, 10, &count), CE_OK);
        ASSERT_EQ(count, expected.size()) << query;
        for (std::size_t i = 0; i < count; ++i)
            EXPECT_EQ(toString(hits[i].path), expected[i].path.string()) << query << " #" << i;
    }
    ce_index_destroy(index);
    ce_workspace_destroy(workspace);
}

} // namespace

TEST(AcceptanceTest, LineTargetMatches)
{
    CppSession cpp("uno\n\tñandú\n");
    CSession c("uno\n\tñandú\n");
    for (const char *query : {":", ":2", ":2:6", ":2:99", ":0", ":9", ":2:", "x"})
        EXPECT_EQ(cpp.lineTarget(query), c.lineTarget(query)) << query;
}

TEST(AcceptanceTest, HighlightedPairThroughTheBridge)
{
    CEEngine *engine = ce_create();
    CEDocument id = 0;
    ASSERT_EQ(ce_new_document(engine, bytes("f(ñ)"), &id), CE_OK);
    int found = -1;
    CERange ranges[2] = {};
    ASSERT_EQ(ce_highlighted_pair(engine, id, &found, ranges), CE_OK);
    EXPECT_EQ(found, 0);
    CESelection caret{{0, 1}, {0, 1}};
    ASSERT_EQ(ce_set_selections(engine, id, &caret, 1, 0), CE_OK);
    ASSERT_EQ(ce_highlighted_pair(engine, id, &found, ranges), CE_OK);
    ASSERT_EQ(found, 1);
    EXPECT_EQ(ranges[0].start.column, 1);
    EXPECT_EQ(ranges[1].start.column, 4);
    ce_destroy(engine);
}

TEST(AcceptanceTest, JumpToMatchingPairThroughTheBridge)
{
    CEEngine *engine = ce_create();
    CEDocument id = 0;
    ASSERT_EQ(ce_new_document(engine, bytes("(a)"), &id), CE_OK);
    ASSERT_EQ(ce_jump_to_matching_pair(engine, id), CE_OK);
    CESelection caret{{9, 9}, {9, 9}};
    std::size_t count = 0, primary = 0;
    ASSERT_EQ(ce_selections(engine, id, &caret, 1, &count, &primary), CE_OK);
    EXPECT_EQ(caret.cursor.column, 2);
    ASSERT_EQ(ce_new_document(engine, bytes("a"), &id), CE_OK);
    EXPECT_EQ(ce_jump_to_matching_pair(engine, id), CE_NO_CHANGE);
    ce_destroy(engine);
}

TEST(AcceptanceTest, FoldingMatchesThroughTheBridge)
{
    const std::string text = "uno {\n    if (a) {\n        b\n    }\n}\nfin";
    editor::Document document(text);
    CEEngine *engine = ce_create();
    CEDocument id = 0;
    ASSERT_EQ(ce_new_document(engine, bytes(text), &id), CE_OK);
    const auto compare = [&](const char *step) {
        for (int line = 0; line < document.buffer().lineCount(); ++line) {
            SCOPED_TRACE(std::string(step) + ", línea " + std::to_string(line));
            const editor::ViewLine view = editor::viewLine(document, line);
            CEViewPiece pieces[8];
            CEViewMarker markers[8];
            const int count = ce_view_line(engine, id, line, pieces, markers, 8);
            ASSERT_EQ(count, static_cast<int>(view.pieces.size()));
            for (int i = 0; i < count; ++i) {
                EXPECT_EQ(pieces[i].column, view.pieces[i].column);
                EXPECT_EQ(pieces[i].line, view.pieces[i].line);
            }
            EXPECT_EQ(ce_view_start(engine, id, line), document.viewStart(line));
        }
        EXPECT_EQ(ce_has_folds(engine, id) != 0, !document.folds().empty()) << step;
    };
    ASSERT_TRUE(document.toggleFold(1));
    ASSERT_EQ(ce_toggle_fold(engine, id, 1), 1);
    compare("plegar el interior");
    EXPECT_EQ(ce_fold_state(engine, id, 0), 1);
    EXPECT_EQ(ce_fold_state(engine, id, 1), 2);
    EXPECT_EQ(ce_is_folded(engine, id, 1), 1);
    ASSERT_TRUE(document.foldAtCursor());
    ASSERT_EQ(ce_fold_at_cursor(engine, id), 1);
    compare("plegar en el cursor");
    ASSERT_TRUE(document.unfoldAtCursor());
    ASSERT_EQ(ce_unfold_at_cursor(engine, id), 1);
    compare("desplegar en el cursor");
    ce_destroy(engine);
}

TEST(AcceptanceTest, EditingActionsKeepCrlfAndUndoInOneStep)
{
    const fs::path file = fs::temp_directory_path() / ("editor-crlf-" + std::to_string(::getpid()) + ".html");
    const std::string original = "<p>uno</p>\r\n<div\r\nfin\r\n";
    const auto read = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::ofstream(file, std::ios::binary) << original;

    CEEngine *engine = ce_create();
    CEDocument id = 0;
    ASSERT_EQ(ce_open(engine, bytes(file.string()), &id), CE_OK);
    const auto select = [&](CESelection selection) { ASSERT_EQ(ce_set_selections(engine, id, &selection, 1, 0), CE_OK); };

    select({{1, 4}, {1, 4}});
    ASSERT_EQ(ce_type_tag_end(engine, id), CE_OK);
    ASSERT_EQ(ce_save(engine, id), CE_OK);
    EXPECT_EQ(read(), "<p>uno</p>\r\n<div></div>\r\nfin\r\n");
    ASSERT_EQ(ce_undo(engine, id), CE_OK);
    ASSERT_EQ(ce_save(engine, id), CE_OK);
    EXPECT_EQ(read(), original);

    select({{0, 3}, {0, 6}});
    int status = -1;
    ASSERT_EQ(ce_wrap(engine, id, bytes("ul>li"), &status), CE_OK);
    ASSERT_EQ(ce_save(engine, id), CE_OK);
    const std::string wrapped = read();
    EXPECT_NE(wrapped.find("<li>uno</li>"), std::string::npos) << wrapped;
    for (std::size_t at = wrapped.find('\n'); at != std::string::npos; at = wrapped.find('\n', at + 1))
        EXPECT_EQ(wrapped[at - 1], '\r') << "un salto sin CR: " << wrapped;
    ASSERT_EQ(ce_undo(engine, id), CE_OK);
    ASSERT_EQ(ce_save(engine, id), CE_OK);
    EXPECT_EQ(read(), original);
    CESelection restored{};
    std::size_t count = 0, primary = 0;
    ASSERT_EQ(ce_selections(engine, id, &restored, 1, &count, &primary), CE_OK);
    EXPECT_EQ(restored.cursor.column, 3);
    EXPECT_EQ(restored.anchor.column, 6);
    ce_destroy(engine);
    fs::remove(file);
}
