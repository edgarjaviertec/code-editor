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
    private let long: LongLine?

    /// A partir de estos bytes, pedir a CoreText cada posición o dibujar la línea entera bloquea la interfaz.
    private static let longBytes = 4000
    /// Las últimas líneas largas compuestas: cada parpadeo del cursor las vuelve a pedir.
    private static var recent: [(key: LongLine.Key, layout: TextLayout)] = []

    init(_ text: String, color: NSColor? = nil, style: Style = TextLayout.standard,
         spans: [CESpan] = [], darkAppearance: Bool = false) {
        let key = text.utf8.count <= TextLayout.longBytes ? nil : LongLine.Key(
            text: text, color: color, font: style.font, tab: style.paragraph.defaultTabInterval,
            spans: spans.flatMap { [Int($0.start), Int($0.length), Int($0.style)] }, dark: darkAppearance)
        if let key = key, let found = TextLayout.recent.first(where: { $0.key == key }) {
            self = found.layout
            return
        }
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
        if key != nil { long = LongLine(text, line: line) } else { long = nil }
        if let key = key {
            TextLayout.recent = [(key, self)] + TextLayout.recent.prefix(3)
        }
    }

    var width: CGFloat { CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil)) }

    func x(column: Int) -> CGFloat { x(utf16: utf16(column: column)) }

    private func x(utf16 index: Int) -> CGFloat {
        long?.offsets[index] ?? CTLineGetOffsetForStringIndex(line, index, nil)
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
        if let long = long, long.wrapWidth == width { return long.rowStarts }
        var columns = [0]
        var units = [0]
        for character in text {
            columns.append(columns[columns.count - 1] + character.utf8.count)
            units.append(units[units.count - 1] + character.utf16.count)
        }
        func offset(_ index: Int) -> CGFloat { x(utf16: units[index]) }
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
        let starts = RowMap.columns(text) { from in
            let index = last(from: 0) { columns[$0] <= from }
            let limit = offset(index) + (from == 0 ? width : width - indent)
            return columns[last(from: index) { offset($0) <= limit }]
        }
        long?.wrapWidth = width
        long?.rowStarts = starts
        return starts
    }

    func utf16(column: Int) -> Int {
        if let long = long { return Int(long.units[min(max(column, 0), long.units.count - 1)]) }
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
        guard let long = long, let context = NSGraphicsContext.current?.cgContext else {
            return attributed.draw(at: point)
        }
        // Solo lo que cae en la zona de dibujo, en trozos sin tabulaciones colocados donde se midieron.
        let clip = context.boundingBoxOfClipPath
        /// El primer índice cuya posición pasa de «x».
        func index(after x: CGFloat) -> Int {
            var low = 0
            var high = long.offsets.count - 1
            while low < high {
                let middle = (low + high) / 2
                if long.offsets[middle] <= x { low = middle + 1 } else { high = middle }
            }
            return low
        }
        let string = attributed.string as NSString
        var from = max(0, index(after: clip.minX - point.x) - 2)
        let to = min(string.length, index(after: clip.maxX - point.x) + 1)
        if from < string.length { from = string.rangeOfComposedCharacterSequence(at: from).location }
        while from < to {
            let tab = string.range(of: "\t", range: NSRange(location: from, length: to - from)).location
            var end = tab == NSNotFound ? to : tab
            if end < string.length { end = max(end, string.rangeOfComposedCharacterSequence(at: end).location) }
            if end > from {
                attributed.attributedSubstring(from: NSRange(location: from, length: end - from))
                    .draw(at: NSPoint(x: point.x + long.offsets[from], y: point.y))
            }
            from = tab == NSNotFound ? to : tab + 1
        }
    }
}

/// Lo que se calcula una sola vez de una línea muy larga.
private final class LongLine {
    struct Key: Equatable {
        let text: String
        let color: NSColor?
        let font: NSFont
        let tab: CGFloat
        let spans: [Int]
        let dark: Bool
    }

    /// La x de cada índice UTF-16.
    let offsets: [CGFloat]
    /// El índice UTF-16 de cada byte; dentro de un carácter, el que le sigue.
    let units: [Int32]
    var wrapWidth: CGFloat = 0
    var rowStarts: [Int] = []

    init(_ text: String, line: CTLine) {
        var units = [Int32]()
        units.reserveCapacity(text.utf8.count + 1)
        var count: Int32 = 0
        for scalar in text.unicodeScalars {
            units.append(count)
            count += Int32(scalar.utf16.count)
            for _ in 1..<scalar.utf8.count { units.append(count) }
        }
        units.append(count)
        self.units = units
        var offsets = [CGFloat](repeating: -1, count: Int(count) + 1)
        // De los glifos: CTLineEnumerateCaretOffsets tarda muchísimo si la línea mezcla fuentes.
        for run in CTLineGetGlyphRuns(line) as! [CTRun] {
            let count = CTRunGetGlyphCount(run)
            var positions = [CGPoint](repeating: .zero, count: count)
            var advances = [CGSize](repeating: .zero, count: count)
            var indices = [CFIndex](repeating: 0, count: count)
            CTRunGetPositions(run, CFRange(), &positions)
            CTRunGetAdvances(run, CFRange(), &advances)
            CTRunGetStringIndices(run, CFRange(), &indices)
            // De derecha a izquierda, el cursor va delante del glifo: en su borde derecho.
            let reversed = CTRunGetStatus(run).contains(.rightToLeft)
            for glyph in 0..<count where offsets[indices[glyph]] < 0 {
                offsets[indices[glyph]] = positions[glyph].x + (reversed ? advances[glyph].width : 0)
            }
        }
        offsets[Int(count)] = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        // Los índices sin posición propia (medio par sustituto, dentro de un grafema) toman la anterior.
        var last: CGFloat = 0
        for index in offsets.indices {
            if offsets[index] < 0 { offsets[index] = last } else { last = offsets[index] }
        }
        self.offsets = offsets
    }
}
