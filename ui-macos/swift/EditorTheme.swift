// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
//
// Adaptado de syntaxtheme.cpp y colors.cpp de text-editor de Cutefish.

import AppKit

/// Los colores del texto: One Light y One Dark, como los define su autor.
/// Los mismos valores y el mismo reparto de estilos que el cliente de Cutefish.
struct EditorTheme {
    let background: NSColor
    let text: NSColor
    /// Los números de línea que no son el de la línea actual.
    let gutterText: NSColor
    let currentGutterText: NSColor
    /// La franja de la fila donde está el cursor principal.
    let currentLine: NSColor
    /// El fondo de las coincidencias de «Buscar en archivos», opaco. El texto que va encima es todo de «matchInk».
    let matchMark: NSColor
    /// Un color por estilo semántico del motor; el cero es el texto.
    let styles: [NSColor]

    private static func color(_ rgb: UInt32) -> NSColor {
        NSColor(srgbRed: CGFloat((rgb >> 16) & 255) / 255, green: CGFloat((rgb >> 8) & 255) / 255,
                blue: CGFloat(rgb & 255) / 255, alpha: 1)
    }

    private init(background: UInt32, text: UInt32, comment: UInt32, keyword: UInt32, type: UInt32,
                 constant: UInt32, string: UInt32, function: UInt32, preprocessor: UInt32, variable: UInt32,
                 gutter: UInt32, currentNumber: UInt32, currentLine: UInt32, matchMark: UInt32) {
        self.currentLine = EditorTheme.color(currentLine)
        self.background = EditorTheme.color(background)
        self.text = EditorTheme.color(text)
        self.matchMark = EditorTheme.color(matchMark)
        gutterText = EditorTheme.color(gutter)
        currentGutterText = EditorTheme.color(currentNumber)
        // Un color por `editor::SyntaxStyle`, en su orden. Escape usa el tipo, Number la constante, la
        // etiqueta y la variable el rojo, el atributo la constante y la clave la función, como en
        // text-editor. La propiedad (CSS) no existe allí y usa el color del tipo.
        let colors = [text, keyword, type, constant, string, type, constant, comment, preprocessor, function,
                      variable, constant, variable, type, function]
        styles = colors.map { EditorTheme.color($0) }
    }

    static let light = EditorTheme(background: 0xFFFFFF, text: 0x323238, comment: 0xA0A1A7, keyword: 0xA626A4,
                                   type: 0x0184BC, constant: 0x986801, string: 0x50A14F, function: 0x4078F2,
                                   preprocessor: 0xC18401, variable: 0xE45649, gutter: 0xAEB3C2, currentNumber: 0x767A8A,
                                   currentLine: 0xE3EDFD,
                                   matchMark: 0xFEE6B1)
    static let dark = EditorTheme(background: 0x232325, text: 0xE6E6E6, comment: 0x9CA2AD, keyword: 0xC678DD,
                                  type: 0x56B6C2, constant: 0xD19A66, string: 0x98C379, function: 0x61AFEF,
                                  preprocessor: 0xE5C07B, variable: 0xE06C75, gutter: 0x5C626E, currentNumber: 0xA1A3AB,
                                  currentLine: 0x2A2E36, matchMark: 0xBA9752)

    static let matchInk = color(0x1E1F22)

    static func current(dark: Bool) -> EditorTheme { dark ? .dark : .light }
}
