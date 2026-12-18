#pragma once

#include "editor/EditBatch.hpp"
#include "editor/FileIO.hpp"
#include "editor/Syntax.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace editor {

class Searcher;

/// Cómo se guarda un documento. Sin ruta mientras no tenga archivo.
struct FileInfo {
    fs::path path;
    std::optional<FileStamp> stamp;
    bool bom = false;
    bool crlf = false;
};

/// Texto, selecciones e historial de un documento.
class Document {
public:
    /// «initial» debe ser UTF-8 válido.
    explicit Document(std::string_view initial);

    const TextBuffer &buffer() const { return m_buffer; }
    const Selections &selections() const { return m_selections; }
    /// Ajusta y normaliza las posiciones. Ignora una lista vacía o un principal fuera de ella.
    void setSelections(Selections next);

    /// Sustituye todas las selecciones. CR y CRLF se convierten en LF.
    /// Devuelve false, sin tocar el historial, si el texto no cambia o no es UTF-8.
    bool insertText(std::string_view utf8);
    /// Borra cada selección o, si está vacía, un carácter o una palabra.
    bool erase(bool backward, bool word);
    /// Borra la selección o, si está vacía, hasta «other»: la interfaz, que conoce
    /// los grafemas, decide cuánto ocupa un carácter. Actúa sobre la selección principal.
    bool eraseTo(TextPosition other, bool backward);
    /// Cada posición corresponde a una selección en el orden de selections().
    bool eraseToAll(const std::vector<TextPosition> &others, bool backward);
    bool toggleCaret(TextPosition position);
    bool selectNextOccurrence();
    void keepPrimary();
    std::string clipboardText() const;
    TextRange primaryRange() const;
    bool findNext(const Searcher &query, bool backwards, std::optional<TextRange> scope = std::nullopt);
    std::size_t selectAllMatches(const Searcher &query, std::optional<TextRange> scope);
    /// Cuenta sin tocar las selecciones.
    std::size_t countMatches(const Searcher &query, std::optional<TextRange> scope) const;
    /// Aplica los reemplazos en coordenadas originales. Cada origen es un índice de selecciones().
    bool applyBatch(std::vector<Replacement> changes);
    bool insertNewline(bool autoIndent);
    /// Aumenta o reduce la sangría una vez por cada línea alcanzada por las selecciones.
    bool indent(bool unindent);
    bool undo();
    bool redo();

    const FileInfo &file() const { return m_file; }
    void setFile(FileInfo file);
    std::span<const SyntaxSpan> syntaxSpans(int line) const { return m_syntax.spanView(m_buffer, line); }

    bool modified() const { return !m_undo.isClean(); }
    /// Marca el estado actual como el guardado.
    void markClean() { m_undo.setClean(); }
    /// Para marcar después como guardado el texto de ahora, aunque se siga editando.
    std::uint64_t checkpoint() { return m_undo.checkpoint(); }
    void markClean(std::uint64_t checkpoint) { m_undo.setClean(checkpoint); }
    /// Sube una vez por cada orden que cambia el texto.
    std::uint64_t revision() const { return m_revision; }

private:
    TextRange searchScope(std::optional<TextRange> scope) const;
    bool applyBatch(std::vector<Replacement> changes, UndoGroup::Kind kind, bool preserveSelections = false);
    void apply(const EditStep &step, bool reverse);

    TextBuffer m_buffer;
    Selections m_selections{{Selection{{0, 0}, {0, 0}}}, 0};
    UndoStack m_undo;
    std::uint64_t m_revision = 0;
    FileInfo m_file;
    mutable Syntax m_syntax;
};

}
