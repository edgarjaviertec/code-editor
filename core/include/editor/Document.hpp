#pragma once

#include "editor/FileIO.hpp"
#include "editor/UndoStack.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace editor {

/// Cómo se guarda un documento. Sin ruta mientras no tenga archivo.
struct FileInfo {
    fs::path path;
    std::optional<FileStamp> stamp;
    bool bom = false;
    bool crlf = false;
};

/// Texto, selección e historial. De momento las órdenes de edición actúan sobre la
/// selección principal y dejan un solo cursor.
class Document {
public:
    /// «initial» debe ser UTF-8 válido.
    explicit Document(std::string_view initial);

    const TextBuffer &buffer() const { return m_buffer; }
    const Selections &selections() const { return m_selections; }
    /// Ajusta las posiciones al texto. Ignora una lista vacía o un principal fuera de ella.
    void setSelections(Selections next);

    /// Sustituye la selección. CR y CRLF se convierten en LF.
    /// Devuelve false, sin tocar el historial, si el texto no cambia o no es UTF-8.
    bool insertText(std::string_view utf8);
    /// Borra la selección o, si está vacía, un carácter o una palabra.
    bool erase(bool backward, bool word);
    /// Borra la selección o, si está vacía, hasta «other»: la interfaz, que conoce
    /// los grafemas, decide cuánto ocupa un carácter.
    bool eraseTo(TextPosition other, bool backward);
    bool undo();
    bool redo();

    const FileInfo &file() const { return m_file; }
    void setFile(FileInfo file) { m_file = std::move(file); }

    bool modified() const { return !m_undo.isClean(); }
    /// Marca el estado actual como el guardado.
    void markClean() { m_undo.setClean(); }
    /// Para marcar después como guardado el texto de ahora, aunque se siga editando.
    std::uint64_t checkpoint() { return m_undo.checkpoint(); }
    void markClean(std::uint64_t checkpoint) { m_undo.setClean(checkpoint); }
    /// Sube una vez por cada orden que cambia el texto.
    std::uint64_t revision() const { return m_revision; }

private:
    bool replace(TextRange range, std::string_view inserted, UndoGroup::Kind kind);
    void apply(const EditStep &step, bool reverse);

    TextBuffer m_buffer;
    Selections m_selections{{Selection{{0, 0}, {0, 0}}}, 0};
    UndoStack m_undo;
    std::uint64_t m_revision = 0;
    FileInfo m_file;
};

}
