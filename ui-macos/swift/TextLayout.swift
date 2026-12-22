import AppKit
import CoreText

/// La geometría de una línea: la misma para dibujarla y para resolver clics.
/// Las columnas son bytes UTF-8 y siempre caen entre grafemas.
struct TextLayout {
    struct Style {
        let font: NSFont
        let lineHeight: CGFloat
        /// Cuánto baja el texto para quedar centrado en su fila.
        let textInset: CGFloat
        let paragraph: NSParagraphStyle

        /// `tabSize` es el ancho, en espacios, de una tabulación.
        init(size: CGFloat, tabSize: Int = 4) {
            font = NSFont.monospacedSystemFont(ofSize: size, weight: .regular)
            // 1,4 veces la altura de la fuente, como text-editor.
            let natural = ceil(font.ascender - font.descender + font.leading)
            lineHeight = ceil(natural * 1.4)
            textInset = floor((lineHeight - natural) / 2)
            let style = NSMutableParagraphStyle()
            style.tabStops = []
            style.defaultTabInterval = CGFloat(tabSize) * ("0" as NSString).size(withAttributes: [.font: font]).width
            paragraph = style
        }
    }

    static let standard = Style(size: 14)
    static let lineHeight = standard.lineHeight

    let text: String
    let attributed: NSAttributedString
    private let line: CTLine

    init(_ text: String, color: NSColor? = nil, style: Style = TextLayout.standard,
         spans: [CESpan] = [], darkAppearance: Bool = false) {
        self.text = text
        let string = NSMutableAttributedString(string: text, attributes: [
            .font: style.font, .foregroundColor: color ?? EditorTheme.current(dark: darkAppearance).text,
            .paragraphStyle: style.paragraph,
        ])
        if !spans.isEmpty {
            let palette = EditorTheme.current(dark: darkAppearance).styles
            let utf8 = text.utf8
            var cursor = utf8.startIndex
            var bytes = 0
            var units = 0
            // Los intervalos vienen ordenados en bytes. Se convierte la línea en un solo recorrido.
            func utf16Offset(_ end: Int) -> Int {
                while bytes < end && cursor < utf8.endIndex {
                    let byte = utf8[cursor]
                    if byte >= 0xF0 { units += 2 }
                    else if byte < 0x80 || byte >= 0xC0 { units += 1 }
                    bytes += 1
                    utf8.formIndex(after: &cursor)
                }
                return units
            }
            for span in spans {
                let index = Int(span.style)
                guard index > 0 && index < palette.count else { continue }
                let start = utf16Offset(Int(span.start))
                let end = utf16Offset(Int(span.start) + Int(span.length))
                string.addAttribute(.foregroundColor, value: palette[index],
                                    range: NSRange(location: start, length: end - start))
            }
        }
        attributed = string
        line = CTLineCreateWithAttributedString(attributed)
    }

    var width: CGFloat { CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil)) }

    func x(column: Int) -> CGFloat {
        CTLineGetOffsetForStringIndex(line, utf16(column: column), nil)
    }

    func column(x: CGFloat) -> Int {
        let index = CTLineGetStringIndexForPosition(line, CGPoint(x: x, y: 0))
        return index == kCFNotFound ? 0 : column(utf16: index)
    }

    /// Lo que se repite de la sangría en las filas de continuación; nunca más de media fila.
    func continuationIndent(width: CGFloat) -> CGFloat {
        let blank = text.utf8.prefix { $0 == 32 || $0 == 9 }.count
        return min(x(column: blank), floor(width / 2))
    }

    /// Las columnas donde empieza cada fila al ajustar a «width». Convierte la línea una sola vez: medir cada
    /// fila desde el principio sería cuadrático en una línea muy larga.
    func rowStarts(width: CGFloat) -> [Int] {
        var columns = [0]
        var units = [0]
        for character in text {
            columns.append(columns[columns.count - 1] + character.utf8.count)
            units.append(units[units.count - 1] + character.utf16.count)
        }
        func offset(_ index: Int) -> CGFloat { CTLineGetOffsetForStringIndex(line, units[index], nil) }
        /// El último índice que cumple «holds», que se cumple hasta cierto punto y luego ya no.
        func last(from: Int, _ holds: (Int) -> Bool) -> Int {
            var low = from
            var high = columns.count - 1
            while low < high {
                let middle = (low + high + 1) / 2
                if holds(middle) { low = middle } else { high = middle - 1 }
            }
            return low
        }
        let indent = continuationIndent(width: width)
        return RowMap.columns(text) { from in
            let index = last(from: 0) { columns[$0] <= from }
            let limit = offset(index) + (from == 0 ? width : width - indent)
            return columns[last(from: index) { offset($0) <= limit }]
        }
    }

    func utf16(column: Int) -> Int {
        let end = text.utf8.index(text.startIndex, offsetBy: column, limitedBy: text.endIndex) ?? text.endIndex
        return text.utf16.distance(from: text.startIndex, to: end)
    }

    /// Un índice dentro de un grafema, o de un par sustituto, pasa a su inicio.
    func column(utf16 offset: Int) -> Int {
        var column = 0
        var units = 0
        for character in text {
            units += character.utf16.count
            if units > offset { break }
            column += character.utf8.count
        }
        return column
    }

    func column(before column: Int) -> Int {
        var start = 0
        for character in text {
            if start + character.utf8.count >= column { break }
            start += character.utf8.count
        }
        return start
    }

    func column(after column: Int) -> Int {
        var end = 0
        for character in text {
            end += character.utf8.count
            if end > column { break }
        }
        return end
    }

    private static func isWord(_ character: Character) -> Bool {
        character.isLetter || character.isNumber || character == "_"
    }

    /// Los grafemas con la columna donde empieza cada uno.
    private var starts: [(column: Int, character: Character)] {
        var column = 0
        return text.map { character in
            defer { column += character.utf8.count }
            return (column, character)
        }
    }

    func wordStart(before column: Int) -> Int {
        var rest = starts.filter { $0.column < column }
        while let last = rest.last, !TextLayout.isWord(last.character) { rest.removeLast() }
        while let last = rest.last, TextLayout.isWord(last.character) { rest.removeLast() }
        return rest.last.map { $0.column + $0.character.utf8.count } ?? 0
    }

    func wordEnd(after column: Int) -> Int {
        var rest = ArraySlice(starts.filter { $0.column >= column })
        while let first = rest.first, !TextLayout.isWord(first.character) { rest = rest.dropFirst() }
        while let first = rest.first, TextLayout.isWord(first.character) { rest = rest.dropFirst() }
        return rest.first?.column ?? text.utf8.count
    }

    /// La palabra, o el carácter suelto, que hay en una columna.
    func word(at column: Int) -> (start: Int, end: Int) {
        let all = starts
        guard let index = all.lastIndex(where: { $0.column <= column }) else { return (0, 0) }
        var first = index
        var last = index
        if TextLayout.isWord(all[index].character) {
            while first > 0 && TextLayout.isWord(all[first - 1].character) { first -= 1 }
            while last + 1 < all.count && TextLayout.isWord(all[last + 1].character) { last += 1 }
        }
        return (all[first].column, all[last].column + all[last].character.utf8.count)
    }

    func draw(at point: NSPoint) {
        attributed.draw(at: point)
    }
}
