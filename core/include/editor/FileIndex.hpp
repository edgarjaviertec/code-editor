#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace editor {

namespace fs = std::filesystem;

struct FileHit {
    fs::path path;
    /// Ruta respecto a su raíz: distingue dos archivos con el mismo nombre.
    std::string relative;
    int score;
};

/// Nombres de archivo de unas raíces, para buscar por nombre o ruta. Solo guarda rutas:
/// no lee contenido. No es seguro entre hilos; quien lo use serializa advance y top.
class FileIndex {
public:
    /// Reinicia el índice con raíces ya canónicas. No toca el disco.
    void start(std::vector<fs::path> roots);
    /// Recorre hasta directoryBudget carpetas, por niveles y alternando raíces.
    /// true cuando no queda nada por recorrer. Con cancel activo se detiene antes de la
    /// siguiente carpeta y devuelve false.
    bool advance(std::size_t directoryBudget, const std::atomic_bool &cancel);
    /// Los mejores resultados, de mayor a menor puntuación. Consulta vacía: los más cortos.
    /// Compara sin distinguir mayúsculas ASCII; el resto de bytes se compara tal cual.
    std::vector<FileHit> top(std::string_view query, std::size_t limit) const;
    std::size_t size() const { return m_files.size(); }
    bool complete() const { return m_pending.empty(); }

private:
    struct File {
        fs::path path;
        std::string relative;
        std::string lower;
        std::size_t nameStart;
    };
    struct Pending {
        fs::path path;
        std::size_t root;
    };
    using Key = std::pair<std::uint64_t, std::uint64_t>;

    std::vector<fs::path> m_roots;
    std::deque<Pending> m_pending;
    std::vector<File> m_files;
    // Un mismo archivo o carpeta puede llegar por raíces solapadas o por enlaces.
    std::set<Key> m_seenFiles;
    std::set<Key> m_seenDirectories;
};

}
