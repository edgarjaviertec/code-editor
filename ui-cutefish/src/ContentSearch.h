#pragma once

#include "base/thread_pool.h"
#include "editor/FileSearch.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

/// Lo que acota una búsqueda en archivos. Se recuerda por ventana.
struct ContentOptions {
    bool caseSensitive = false;
    bool wholeWords = false;
    bool regex = false;
    /// false: todas las carpetas de la ventana.
    bool inDirectory = false;
    std::string directory;
    bool maskEnabled = false;
    std::string mask;

    friend bool operator==(const ContentOptions &, const ContentOptions &) = default;
};

/// Una línea con coincidencias. Las columnas son bytes de la línea real.
struct ContentMatch {
    std::filesystem::path path;
    std::string relative;
    editor::ContentRow row;

    int column() const { return row.ranges.empty() ? 0 : row.ranges.front().first; }
    /// Si `line`, el texto actual, conserva la primera coincidencia donde se encontró.
    bool stillMatches(const std::string &line) const;
};

/// Una búsqueda en las carpetas, en segundo plano. Entrega las filas por lotes en el hilo de la interfaz;
/// destruirla la cancela y descarta lo que falte.
class ContentSearch {
public:
    using Batch = std::function<void(std::vector<ContentMatch>, const editor::ContentTotals &, bool done)>;

    ContentSearch(editor::FileSearch::Request request, Batch onBatch);
    ~ContentSearch();
    ContentSearch(const ContentSearch &) = delete;
    ContentSearch &operator=(const ContentSearch &) = delete;

    bool valid() const { return m_search->valid(); }
    void start() { step(false); }
    /// Los archivos con coincidencias hasta ahora, también los que ya no tienen sitio para filas.
    const std::vector<std::filesystem::path> &files() const { return m_files; }

private:
    struct Result {
        std::vector<ContentMatch> rows;
        std::vector<std::filesystem::path> files;
        editor::ContentTotals totals;
        bool done = false;
    };

    void step(bool delivered);

    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
    /// Lo comparte el tramo en vuelo, que puede acabar después de destruido este objeto.
    std::shared_ptr<editor::FileSearch> m_search;
    Batch m_onBatch;
    std::vector<std::filesystem::path> m_files;
    cutefish::base::Job m_job;
    /// La entrega puede destruir esta búsqueda para empezar otra.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

/// El recuento, con el aviso de filas no mostradas y de resultado parcial.
std::string contentSummary(const editor::ContentTotals &totals);
