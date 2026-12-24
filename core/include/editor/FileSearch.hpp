#pragma once

#include "editor/Searcher.hpp"
#include "editor/Syntax.hpp"
#include "editor/TextBuffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace editor {

namespace fs = std::filesystem;

/// Copia inmutable de un documento con cambios sin guardar: se busca en ella en vez de en el disco.
struct UnsavedText {
    /// La identidad que da FileIO::key.
    fs::path path;
    std::uint64_t revision;
    std::shared_ptr<const TextBuffer> text;
};

/// Una línea con coincidencias. Los bytes se cuentan desde el principio de la línea real.
struct ContentRow {
    int line;
    /// La línea entera o, si es muy larga, el tramo alrededor de la primera coincidencia.
    std::string snippet;
    int snippetStart;
    /// Las coincidencias que caben en el tramo; la primera siempre está.
    std::vector<std::pair<int, int>> ranges;
    /// Resaltado del tramo, en bytes de la línea real y calculado con lo que el archivo trae antes.
    std::vector<SyntaxSpan> spans;
    /// Dónde termina la primera coincidencia; con un patrón de varias líneas, más abajo de «line».
    int endLine = 0;
    int endColumn = 0;
};

struct ContentFile {
    fs::path path;
    /// Ruta respecto a la raíz por la que se encontró.
    std::string relative;
    std::size_t root;
    /// Todas las apariciones, también las de líneas que ya no caben en «rows».
    std::size_t matches;
    std::size_t lines;
    std::vector<ContentRow> rows;
};

struct ContentTotals {
    std::size_t matches = 0;
    std::size_t files = 0;
    std::size_t lines = 0;
    /// Filas entregadas, como mucho las pedidas.
    std::size_t rows = 0;
    std::size_t binary = 0;
    /// No se pudieron leer, o el editor tampoco podría abrirlos.
    std::size_t unreadable = 0;
    /// La búsqueda en ellos superó el límite de PCRE2: el total es parcial.
    std::size_t tooExpensive = 0;
};

/// Las extensiones («*.php», en minúsculas) de los archivos bajo «roots», de la más a la menos frecuente.
/// Recorre lo mismo que la búsqueda y deja de contar tras «maxFiles».
std::vector<std::string> fileExtensions(const std::vector<fs::path> &roots, const std::atomic_bool &cancelled,
                                        std::size_t maxFiles = 20000);

/// Busca un texto en los archivos de unas carpetas, por tramos. Omite «.git», «node_modules» y los binarios,
/// salvo que la propia carpeta pedida esté dentro. No es seguro entre hilos: quien lo use lo llama desde uno.
class FileSearch {
public:
    static constexpr std::size_t kDefaultRows = 200;

    struct Request {
        /// Rutas canónicas.
        std::vector<fs::path> roots;
        std::string pattern;
        Searcher::Options options;
        std::vector<UnsavedText> unsaved;
        std::size_t maxRows = kDefaultRows;
        /// Nombres de archivo separados por comas, con «*» y «?»; los que empiezan por «!» excluyen. Vacía, todos.
        std::string mask;
        /// Al llenar «maxRows», «advance» deja de avanzar hasta «resume».
        bool pauseAtMaxRows = false;
    };

    /// «cancelled» puede activarse desde cualquier hilo. No toca el disco salvo para identificar las raíces.
    FileSearch(Request request, std::shared_ptr<const std::atomic_bool> cancelled);
    /// false si el patrón está vacío o no vale.
    bool valid() const { return m_searcher->valid(); }
    /// Procesa hasta «budget» carpetas o archivos. true cuando no queda nada; cancelado, devuelve false.
    bool advance(std::size_t budget);
    /// Los archivos con coincidencias encontrados desde la llamada anterior.
    std::vector<ContentFile> take();
    const ContentTotals &totals() const { return m_totals; }
    bool complete() const { return m_folders.empty() && m_files.empty() && m_unsaved.empty(); }
    /// Las filas están llenas y queda por recorrer: los totales son parciales.
    bool paused() const { return m_pauseAtMaxRows && m_totals.rows >= m_maxRows && !complete(); }
    /// Sigue hasta el final desde donde se paró, contando sin añadir filas.
    void resume() { m_pauseAtMaxRows = false; }

private:
    struct Pending {
        fs::path path;
        std::size_t root;
    };
    using Key = std::pair<std::uint64_t, std::uint64_t>;

    void readFolder(const Pending &folder);
    void searchFile(const Pending &file);
    void searchText(const Pending &file, const TextBuffer &text);
    void highlight(const fs::path &path, const TextBuffer &text, std::vector<ContentRow> &rows);
    /// Si el nombre pasa la máscara.
    bool wanted(const fs::path &name) const;
    bool insideRoots(const fs::path &path) const;
    void queueUnvisited();

    std::vector<fs::path> m_roots;
    std::shared_ptr<const std::atomic_bool> m_cancelled;
    std::unique_ptr<Searcher> m_searcher;
    std::size_t m_maxRows;
    bool m_pauseAtMaxRows;
    std::vector<std::string> m_included;
    std::vector<std::string> m_excluded;
    std::deque<Pending> m_folders;
    std::deque<Pending> m_files;
    /// Copias aún no buscadas; las que el recorrido no encuentre se buscan al final.
    std::vector<UnsavedText> m_unsaved;
    // Un mismo archivo o carpeta puede llegar por raíces solapadas o por enlaces.
    std::set<Key> m_seenFiles;
    std::set<Key> m_seenFolders;
    std::vector<ContentFile> m_found;
    ContentTotals m_totals;
};

}
