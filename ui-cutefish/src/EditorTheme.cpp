// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
//
// Adaptado de syntaxtheme.cpp y colors.cpp de text-editor de Cutefish.

#include "EditorTheme.h"

#include "ui/theme.h"

namespace {

struct Palette {
    uint32_t background;
    uint32_t text;
    uint32_t comment;
    uint32_t keyword;
    uint32_t type;
    uint32_t constant;
    uint32_t string;
    uint32_t function;
    uint32_t preprocessor;
    uint32_t variable;
};

// One Light y One Dark, como los define su autor.
constexpr Palette lightPalette{0xFFFFFF, 0x323238, 0xA0A1A7, 0xA626A4, 0x0184BC, 0x986801,
                               0x50A14F, 0x4078F2, 0xC18401, 0xE45649};
constexpr Palette darkPalette{0x232325, 0xE6E6E6, 0x9CA2AD, 0xC678DD, 0x56B6C2, 0xD19A66,
                              0x98C379, 0x61AFEF, 0xE5C07B, 0xE06C75};

}

ui::Color EditorTheme::windowBackground(bool dark)
{
    return ui::Color::rgb((dark ? darkPalette : lightPalette).background);
}

ui::Color EditorTheme::matchInk()
{
    return ui::Color::rgb(0x1e1f22);
}

EditorTheme EditorTheme::current()
{
    const ui::Theme &system = ui::Theme::current();
    const bool dark = system.darkMode;
    const Palette &p = dark ? darkPalette : lightPalette;
    EditorTheme t;
    t.background = ui::Color::rgb(p.background);
    t.text = ui::Color::rgb(p.text);
    t.gutterText = ui::Color::rgb(dark ? 0x5C626E : 0xAEB3C2);
    t.currentGutterText = ui::Color::rgb(dark ? 0xA1A3AB : 0x767A8A);
    t.currentLine = ui::Color::rgb(dark ? 0x2B2E35 : 0xEFF1F6);
    t.matchMark = ui::Color::rgb(dark ? 0xba9752 : 0xfee6b1);
    t.matchOutline = dark ? ui::Color{255, 255, 255, 179} : ui::Color{0, 0, 0, 102};
    t.chosenRow = ui::Color::rgb(dark ? 0x4a4a50 : 0xcbccd3);
    t.selection = system.highlight.withAlpha(dark ? 0.22 : 0.25);
    // Mismo reparto de estilos que text-editor: Escape usa el tipo y Number la constante.
    t.styles[0] = t.text;
    t.styles[1] = ui::Color::rgb(p.keyword);
    t.styles[2] = ui::Color::rgb(p.type);
    t.styles[3] = ui::Color::rgb(p.constant);
    t.styles[4] = ui::Color::rgb(p.string);
    t.styles[5] = ui::Color::rgb(p.type);
    t.styles[6] = ui::Color::rgb(p.constant);
    t.styles[7] = ui::Color::rgb(p.comment);
    t.styles[8] = ui::Color::rgb(p.preprocessor);
    t.styles[9] = ui::Color::rgb(p.function);
    // Etiqueta y variable en rojo, atributo en la constante y clave en la función. La propiedad (CSS)
    // no existe en text-editor y usa el color del tipo.
    t.styles[10] = ui::Color::rgb(p.variable);
    t.styles[11] = ui::Color::rgb(p.constant);
    t.styles[12] = ui::Color::rgb(p.variable);
    t.styles[13] = ui::Color::rgb(p.type);
    t.styles[14] = ui::Color::rgb(p.function);
    return t;
}

void addEditorColors(ui::ColorMixer &mixer, const ui::Theme &theme)
{
    mixer[EditorColor::WindowBackground] = EditorTheme::windowBackground(theme.darkMode);
}
