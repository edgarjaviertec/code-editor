#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace editor {

using DocumentId = std::uint64_t;
using WindowId = std::uint64_t;

/// Qué pestañas tiene cada ventana lógica. Un documento está en una sola.
class TabModel {
public:
    std::optional<WindowId> owner(DocumentId id) const;
    /// Añade al final; false si el documento ya tiene ventana.
    bool attach(WindowId window, DocumentId id);
    /// Cambia de ventana o de posición; false si no tiene ventana.
    bool move(DocumentId id, WindowId target, std::size_t index);
    void remove(DocumentId id);
    std::vector<DocumentId> tabs(WindowId window) const;

private:
    std::map<WindowId, std::vector<DocumentId>> m_windows;
};

}
