#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace editor {

namespace fs = std::filesystem;

/// 0 nunca identifica un nodo, y un identificador no se reutiliza.
using NodeId = std::uint64_t;

struct Entry {
    fs::path path;
    bool directory;
};

struct Listing {
    std::vector<Entry> entries;
    std::error_code error;
};

struct TreeRow {
    NodeId id;
    NodeId root;
    fs::path path;
    int depth;
    bool expanded;
    bool directory;
    /// Fallo de la última lectura de la carpeta.
    std::error_code error;
    /// Desplegada, ya leída y sin nada dentro.
    bool empty;
};

/// Carpetas raíz de una ventana. No lee el disco al expandir: quien llama ejecuta
/// readChildren, donde quiera, y entrega el resultado con accept.
class Workspace {
public:
    /// Si la carpeta ya es una raíz, devuelve la que había.
    NodeId addRoot(const fs::path &path, std::error_code &ec);
    bool removeRoot(NodeId root);
    bool contains(NodeId node) const;
    /// Rutas canónicas de las raíces, en el orden en que se agregaron.
    std::vector<fs::path> roots() const;
    /// Cambia al agregar o quitar una raíz y al refrescar una rama: invalida lo indexado.
    std::uint64_t revision() const { return m_revision; }
    /// Generación de la lectura que hay que hacer; 0 si no hace falta ninguna.
    std::uint64_t expand(NodeId node);
    void collapse(NodeId node);
    /// Olvida los hijos de la rama. Para releerla hay que volver a llamar a expand.
    void refresh(NodeId node);
    /// Solo los hijos inmediatos. No toca ningún Workspace: sirve en cualquier hilo.
    static Listing readChildren(const fs::path &path, const std::atomic_bool &cancel);
    /// false si el resultado llega tarde y se descarta.
    bool accept(NodeId node, std::uint64_t generation, Listing result);
    /// Filas visibles; la referencia vale, pero su contenido cambia con el árbol.
    const std::vector<TreeRow> &rows() const { return m_rows; }

private:
    enum class State { Unloaded, Loading, Ready, Failed };
    struct Node {
        NodeId root;
        fs::path path;
        int depth;
        bool directory;
        bool expanded = false;
        State state = State::Unloaded;
        std::uint64_t generation = 0;
        std::error_code error;
        std::vector<NodeId> children;
    };

    void discardChildren(Node &node);
    void rebuildRows();
    void appendRows(NodeId id);

    std::unordered_map<NodeId, Node> m_nodes;
    std::vector<NodeId> m_roots;
    std::vector<TreeRow> m_rows;
    NodeId m_lastNode = 0;
    std::uint64_t m_lastGeneration = 0;
    std::uint64_t m_revision = 0;
};

}
