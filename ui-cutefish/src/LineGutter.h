#pragma once

#include "ui/painter.h"
#include "ui/view.h"

namespace ui = cutefish::ui;

/// El canal de números de línea: la preferencia, que comparten todas las
/// ventanas del proceso, y su geometría. El número es el índice de línea más uno.
/// Medidas, fuente y colores como en text-editor de Cutefish.
namespace LineGutter {

/// Margen a cada lado del número, que también es el margen del texto sin canal.
/// 14 es el que `EditorPage` fija en text-editor (su valor por defecto es 12).
constexpr double padding = 14;

/// Activo por defecto.
bool isShown();
void setShown(bool shown);

/// Dónde empieza el texto, contando el canal.
double width(int lineCount, ui::TextLayoutMode mode, double zoom);

/// Dibuja el número pegado al borde derecho del canal. `top` es el borde superior de la fila.
void draw(ui::Painter &painter, int number, double textLeft, double top, ui::TextLayoutMode mode, double zoom,
          bool current);

}
