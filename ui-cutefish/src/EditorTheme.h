// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
//
// Adaptado de syntaxtheme.cpp y colors.cpp de text-editor de Cutefish: la misma
// paleta One Light y One Dark, para que el editor se vea igual que él.

#pragma once

#include "ui/color_provider.h"
#include "ui/geometry.h"

#include <cstdint>

namespace ui = cutefish::ui;

/// Los colores del área de texto, en claro u oscuro según el tema del sistema.
struct EditorTheme {
    ui::Color background;
    ui::Color text;
    ui::Color gutterText;
    ui::Color currentGutterText;
    ui::Color selection;
    /// La franja de la fila donde está el cursor principal.
    ui::Color currentLine;
    /// El fondo de las coincidencias de «Buscar en archivos», opaco. El texto que va encima es todo de «matchInk».
    ui::Color matchMark;
    /// El borde de la coincidencia actual.
    ui::Color matchOutline;
    /// La fila elegida de paletas y diálogos, sin acento para que las coincidencias marcadas se lean encima.
    ui::Color chosenRow;
    /// Uno por estilo semántico del motor (`editor::SyntaxStyle`); el cero es el texto.
    ui::Color styles[15];

    /// El tema de ahora, con el color de acento para la selección.
    static EditorTheme current();
    static ui::Color matchInk();
    /// El fondo del área de texto, que también toma la ventana.
    static ui::Color windowBackground(bool dark);
};

enum class EditorColor : uint16_t {
    WindowBackground = uint16_t(ui::ColorId::ApplicationFirst),
};

void addEditorColors(ui::ColorMixer &mixer, const ui::Theme &theme);

// Se añade antes de `main` en todo programa que nombre uno de estos colores.
[[maybe_unused]] inline const bool editorColorsAdded = (ui::ColorProvider::addMixer(addEditorColors), true);
