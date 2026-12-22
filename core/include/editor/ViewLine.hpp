#pragma once

#include "editor/Document.hpp"

#include <string>
#include <vector>

namespace editor {

/// Una fila lógica tal como se ve: una línea del texto o, con algo plegado, los trozos que quedan a la vista
/// unidos por el marcador. Las columnas son bytes UTF-8 de «text».
struct ViewLine {
    struct Piece {
        int column;
        int line;
        int from;
        int to;
    };
    struct Marker {
        int column;
        std::string_view label;
        TextPosition anchor;
    };
    std::string text;
    std::vector<Piece> pieces;
    std::vector<Marker> markers;
    /// El resaltado de los trozos en las columnas de «text»; el marcador, como un comentario.
    std::vector<SyntaxSpan> spans;

    /// La columna donde se ve una posición; una escondida cae en su marcador.
    int column(TextPosition position) const;
    /// La posición de una columna; dentro del marcador, el borde de lo plegado más cercano.
    TextPosition position(int column) const;
};

ViewLine viewLine(const Document &document, int line);

}
