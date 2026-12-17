#pragma once

#include "editor/UndoStack.hpp"

#include <cstdint>
#include <string_view>

namespace editor {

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
    bool undo();
    bool redo();

    bool modified() const { return !m_undo.isClean(); }
    /// Marca el estado actual como el guardado.
    void markClean() { m_undo.setClean(); }
    /// Sube una vez por cada orden que cambia el texto.
    std::uint64_t revision() const { return m_revision; }

private:
    bool replace(TextRange range, std::string_view inserted, UndoGroup::Kind kind);
    void apply(const EditStep &step, bool reverse);

    TextBuffer m_buffer;
    Selections m_selections{{Selection{{0, 0}, {0, 0}}}, 0};
    UndoStack m_undo;
    std::uint64_t m_revision = 0;
};

}
