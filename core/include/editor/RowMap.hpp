#pragma once

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace editor {

class Document;

/// En qué columna empieza cada fila de una línea ajustada; la primera es siempre 0. «fit(from)» dice hasta qué
/// frontera de grafema cabe una fila que empieza en «from», con la medida y la fuente de cada interfaz. Se parte
/// tras un espacio si lo hay; los espacios que no caben se quedan en la fila que acaban.
std::vector<int> wrapColumns(std::string_view line, const std::function<int(int from)> &fit);

/// Cuántas filas visibles ocupa cada línea. Las que no se han medido cuentan como una: solo se miden las que
/// se ven, así que el total se afina al recorrer el documento.
class RowMap {
public:
    /// Olvida las medidas, como al cambiar el ancho, la fuente o las tabulaciones.
    void reset(int lines);
    /// Sigue los cambios del texto desde la última llamada: solo las líneas tocadas vuelven a quedar sin medir.
    /// Las que esconde un plegado no ocupan filas; las filas de la que lo abre son las de toda la fila visible.
    void sync(const Document &document);

    int lineCount() const { return static_cast<int>(m_rows.size()); }
    int rowCount() const;
    bool measured(int line) const { return m_rows[static_cast<std::size_t>(line)] != 0; }
    void setRows(int line, int rows);
    int rows(int line) const;
    int firstRow(int line) const;
    struct Row {
        int line;
        /// La fila dentro de la línea, desde cero.
        int index;
    };
    /// Una fila fuera del documento se ajusta a la primera o a la última.
    Row rowAt(int row) const;

private:
    void rebuild();
    void followText(const Document &document);
    /// Filas medidas de cada línea; 0 es sin medir y -1, escondida.
    std::vector<int> m_rows;
    /// Árbol de Fenwick de las filas, para sumar y buscar sin recorrer el documento.
    std::vector<int> m_sums;
    std::uint64_t m_changes = 0;
    std::uint64_t m_revision = 0;
    std::uint64_t m_foldVersion = 0;
    /// Tras olvidar las medidas hay que volver a esconder.
    bool m_stale = true;
};

}
