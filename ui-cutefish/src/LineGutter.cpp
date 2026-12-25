#include "LineGutter.h"

#include "CodeLayout.h"
#include "EditorTheme.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace {

bool shown = true;

/// Dos cifras como mínimo, para que el texto no se mueva al pasar de 9 a 10 líneas.
int digits(int lineCount)
{
    return std::max(2, static_cast<int>(std::to_string(lineCount).size()));
}

/// El número de la línea del cursor lleva el color del texto; los demás, el atenuado.
ui::Color numberColor(bool current)
{
    const EditorTheme theme = EditorTheme::current();
    return current ? theme.currentGutterText : theme.gutterText;
}

}

bool LineGutter::isShown()
{
    return shown;
}

void LineGutter::setShown(bool next)
{
    shown = next;
}

double LineGutter::width(int lineCount, ui::TextLayoutMode mode, double zoom)
{
    const double width = padding + digits(lineCount) * CodeLayout::digitWidth(mode, zoom) + padding;
    return std::ceil(width * mode.scale) / mode.scale;
}

void LineGutter::draw(ui::Painter &painter, int number, double textLeft, double top, ui::TextLayoutMode mode,
                      double zoom, bool current)
{
    CodeLayout label(std::to_string(number), mode, zoom, {}, numberColor(current));
    const double right = textLeft - padding;
    // Los píxeles físicos enteros evitan que el número se vea borroso.
    const double x = std::round((right - label.width()) * mode.scale) / mode.scale;
    const double y = std::floor(top * mode.scale + 0.5 + 1e-4) / mode.scale;
    label.draw(painter, {x, y});
}
