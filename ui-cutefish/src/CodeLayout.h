#pragma once

#include "editor/Syntax.hpp"
#include "ui/painter.h"
#include "ui/text_layout.h"
#include "ui/view.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ui = cutefish::ui;

/// La geometría de una línea: la misma para dibujarla y para resolver clics.
/// Las columnas son bytes UTF-8.
class CodeLayout {
public:
    /// Sin `color`, el del texto del tema; `dark` fuerza los colores de un tema. `tabSize` es el ancho de una tabulación en dígitos.
    CodeLayout(std::string text, ui::TextLayoutMode mode, double zoom = 1, std::span<const editor::SyntaxSpan> spans = {},
               std::optional<ui::Color> color = {}, int tabSize = 4);

    /// Alto de una fila: 1,4 veces el de la fuente, como en text-editor de Cutefish.
    static double lineHeight(ui::TextLayoutMode mode, double zoom = 1);
    /// Espacio sobre el texto dentro de la fila, para centrarlo.
    static double lineInset(ui::TextLayoutMode mode, double zoom = 1);
    /// Lo que avanza un dígito.
    static double digitWidth(ui::TextLayoutMode mode, double zoom = 1);

    double width() const;
    /// El texto se coloca dentro de la fila (`lineInset`); `draw` recibe el borde superior de la fila.
    double cursorToX(std::size_t column) const;
    /// Siempre cae entre grafemas.
    std::size_t xToCursor(double x) const;
    void draw(ui::Painter &painter, ui::PointF origin);

    /// Las filas de una línea muy larga ya ajustada a ese ancho, o nada.
    const std::vector<int> *rowStarts(double wrapWidth) const;
    void keepRowStarts(double wrapWidth, const std::vector<int> &starts) const;

private:
    struct Data;
    /// Compartido entre quienes piden la misma línea larga.
    std::shared_ptr<Data> m_data;
};
