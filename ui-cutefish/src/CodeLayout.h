#pragma once

#include "editor/Syntax.hpp"
#include "ui/painter.h"
#include "ui/text_layout.h"

#include <cstddef>
#include <string>

namespace ui = cutefish::ui;

/// La geometría de una línea: la misma para dibujarla y para resolver clics.
/// Las columnas son bytes UTF-8.
class CodeLayout {
public:
    CodeLayout(std::string text, double scale, double zoom = 1, std::span<const editor::SyntaxSpan> spans = {});

    static double lineHeight(double scale, double zoom = 1);

    double width() const;
    double cursorToX(std::size_t column) const;
    /// Siempre cae entre grafemas.
    std::size_t xToCursor(double x) const;
    void draw(ui::Painter &painter, ui::PointF origin);

private:
    ui::TextLayout m_layout;
};
