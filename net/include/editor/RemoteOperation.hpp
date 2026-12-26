#pragma once

#include "editor/RemoteTree.hpp"

/// Nuevo, renombrar, duplicar y eliminar en el servidor. Igual para las dos interfaces.
namespace editor::remote {

/// Cuántos bytes del nombre quedan seleccionados al renombrar: todo menos la extensión. En «.htaccess», todo.
std::size_t stemLength(std::string_view name);

/// Se crea en el hilo de la interfaz y `run` va en otro. Ninguna operación sobrescribe: si el destino existe,
/// falla con `Error::Exists`.
class Operation {
public:
    enum class Kind { NewFile, NewFolder, Rename, Duplicate, Delete };

    /// `target` es la ruta nueva; en `NewFile`, `NewFolder` y `Delete` solo cuenta `path`.
    Operation(std::shared_ptr<Browser> browser, Kind kind, std::string path, std::string target = {})
        : m_browser(std::move(browser)), m_kind(kind), m_path(std::move(path)), m_target(std::move(target))
    {
    }

    Status run();

private:
    std::shared_ptr<Browser> m_browser;
    Kind m_kind;
    std::string m_path, m_target;
};

}
