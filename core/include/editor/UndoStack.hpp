// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include "editor/TextBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

struct Selection {
    TextPosition cursor;
    TextPosition anchor;
    friend bool operator==(const Selection &, const Selection &) = default;
};

struct Selections {
    std::vector<Selection> items;
    std::size_t primary;
    friend bool operator==(const Selections &, const Selections &) = default;
};

/// «removed» estaba en «at» e «inserted» ocupó su lugar.
struct EditStep {
    TextPosition at;
    std::string removed;
    std::string inserted;
};

struct UndoGroup {
    /// Solo la escritura y el borrado sueltos pueden unirse al grupo anterior.
    enum class Kind { Other, Typing, Backspace, Delete };

    std::vector<EditStep> steps;
    Selections before;
    Selections after;
    Kind kind = Kind::Other;
    /// Milisegundos de un reloj monotónico.
    std::int64_t time = 0;
    /// Lo asigna el historial.
    std::uint64_t id = 0;
};

/// Historial agrupado: la escritura y el borrado por palabras, lo demás acción a acción.
class UndoStack {
public:
    /// Descarta lo que se podía rehacer.
    void push(UndoGroup group);
    /// Impide que el siguiente push() se una al último grupo.
    void seal() { m_sealed = true; }
    /// Devuelve nullptr si no hay nada. El puntero vence con el siguiente push().
    const UndoGroup *undo();
    const UndoGroup *redo();
    /// Identifica el estado actual y lo cierra para que nada se una a él.
    std::uint64_t checkpoint();
    void setClean(std::uint64_t checkpoint) { m_clean = checkpoint; }
    void setClean() { setClean(checkpoint()); }
    bool isClean() const { return m_clean == state(); }

private:
    bool canMerge(const UndoGroup &group) const;
    /// El id del último grupo aplicado; 0 es el texto inicial.
    std::uint64_t state() const { return m_index == 0 ? 0 : m_groups[m_index - 1].id; }

    std::vector<UndoGroup> m_groups;
    std::size_t m_index = 0;
    std::uint64_t m_clean = 0;
    std::uint64_t m_lastId = 0;
    bool m_sealed = false;
};

}
