#pragma once

#include "editor/Remote.hpp"

#include <atomic>
#include <cstddef>

/// Subir archivos a un servidor o bajarlos de él, de uno en uno. Igual para las dos interfaces.
namespace editor::remote {

/// Lo que hay en un extremo de la copia.
struct FileInfo {
    bool exists = false;
    bool folder = false;
    std::uint64_t size = 0;
    /// Segundos desde 1970 (UTC); no todos los servidores la dan.
    std::optional<std::int64_t> modified;
};

/// Un lote en una sola dirección, con su propia conexión. `scan`, `check` y `copy` bloquean y van en otro hilo,
/// sin solaparse; `cancel` y el progreso, desde cualquiera; lo demás, en el de la interfaz.
class Transfer {
public:
    enum class Direction { Upload, Download };
    struct Item {
        std::string local, remote;
        /// Lo pone `scan`.
        bool folder = false;
    };
    enum class Resolution { Replace, Skip };

    /// `session` es solo del lote.
    Transfer(std::unique_ptr<Session> session, Direction direction, std::vector<Item> items)
        : m_session(std::move(session)), m_direction(direction), m_items(std::move(items))
    {
    }

    Direction direction() const { return m_direction; }
    std::size_t count() const { return m_items.size(); }
    std::size_t index() const { return m_index; }
    /// Para el indicador: cuentan los archivos, salvo que el lote solo cree carpetas.
    std::size_t shownCount() const;
    std::size_t shownIndex() const;
    bool finished() const { return m_index >= m_items.size(); }
    const Item &item() const { return m_items[m_index]; }
    /// Pasa al siguiente. Con `failed`, el actual cuenta como no copiado y, si es una carpeta, se salta lo
    /// que iba dentro.
    void next(bool failed = false);
    /// Si al fallar el actual queda algo más que copiar.
    bool hasMore() const { return afterCurrent() < m_items.size(); }

    /// Recorre las carpetas del lote, antes del primer `check`. No toca los elementos: el resultado entra con
    /// `apply`, en el hilo de la interfaz, que es el que los lee mientras tanto.
    Status scan();
    void apply();
    /// Si alguno de los elementos es una carpeta.
    bool hasFolders() const { return m_hasFolders; }
    /// Enlaces simbólicos y nombres no válidos que no se copian.
    const std::vector<std::string> &skipped() const { return m_skipped; }
    /// Lo que quedó sin copiar; sin contar lo que se omitió por conflicto.
    std::vector<std::string> missing() const;

    /// Cómo están el origen y el destino del elemento actual. Falla si no hay origen. De una carpeta, el destino
    /// que ya es carpeta se da como inexistente, porque se combina sin preguntar.
    Status check(FileInfo &source, FileInfo &destination);
    /// Copia el elemento actual, reemplazando lo que haya: preguntar antes es cosa de quien llama. Si falla,
    /// el destino queda como estaba, salvo un fallo de red en el último renombrado.
    Status copy();

    /// Detiene el lote; lo ya copiado se queda.
    void cancel() { m_cancel = true; }
    bool cancelled() const { return m_cancel; }
    /// Del elemento actual. El total es 0 mientras no se conoce.
    std::uint64_t done() const { return m_done; }
    std::uint64_t total() const { return m_total; }

    /// Lo elegido «para todos los conflictos de esta transferencia».
    std::optional<Resolution> remembered;

private:
    std::size_t afterCurrent() const;
    Status list(const std::string &directory, std::vector<Entry> &entries);
    Status expand(const Item &folder, std::vector<Item> &items);

    std::unique_ptr<Session> m_session;
    Direction m_direction;
    std::vector<Item> m_items;
    std::size_t m_index = 0;
    std::vector<Item> m_scanned;
    std::vector<std::string> m_skipped, m_failed, m_unread;
    bool m_hasFolders = false;
    /// El actual ya está copiado aunque no se haya pasado al siguiente.
    bool m_copied = false;
    CancelFlag m_cancel = false;
    std::atomic<std::uint64_t> m_done = 0, m_total = 0;
};

/// 1: el origen es más nuevo; -1: lo es el destino; 0: no se puede saber o son de la misma fecha.
int newerSide(const FileInfo &source, const FileInfo &destination);

}
