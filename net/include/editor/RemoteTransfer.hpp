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

/// Un lote en una sola dirección, con su propia conexión. `check` y `copy` bloquean y van en otro hilo, sin
/// solaparse; `cancel` y el progreso, desde cualquiera; lo demás, en el de la interfaz.
class Transfer {
public:
    enum class Direction { Upload, Download };
    struct Item {
        std::string local, remote;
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
    bool finished() const { return m_index >= m_items.size(); }
    const Item &item() const { return m_items[m_index]; }
    void next();

    /// Cómo están el origen y el destino del elemento actual. Falla si no hay origen.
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
    std::unique_ptr<Session> m_session;
    Direction m_direction;
    std::vector<Item> m_items;
    std::size_t m_index = 0;
    CancelFlag m_cancel = false;
    std::atomic<std::uint64_t> m_done = 0, m_total = 0;
};

/// 1: el origen es más nuevo; -1: lo es el destino; 0: no se puede saber o son de la misma fecha.
int newerSide(const FileInfo &source, const FileInfo &destination);

}
