#pragma once

#include "editor/UndoStack.hpp"

#include <optional>

namespace editor {

struct Replacement {
    TextRange range;
    std::string text;
    std::size_t source;
    /// Dónde queda el cursor dentro de «text» (en bytes) al terminar el lote; -1 lo deja al final.
    int caret = -1;
    /// Con 0 o más, queda seleccionado desde este byte de «text» hasta «caret».
    int anchor = -1;
};

class EditBatch {
public:
    static Selections normalize(const TextBuffer &buffer, Selections input);
    /// Valida el lote y calcula las posiciones sin modificar el búfer.
    /// Los rangos usan coordenadas originales y el texto usa UTF-8 con saltos LF.
    static std::optional<UndoGroup> prepare(const TextBuffer &buffer,
                                          const Selections &before,
                                          std::vector<Replacement> changes);

private:
    friend class Document;
    static std::optional<UndoGroup> prepare(const TextBuffer &buffer,
                                          const Selections &before,
                                          std::vector<Replacement> changes,
                                          bool preserveSelections);
};

}
