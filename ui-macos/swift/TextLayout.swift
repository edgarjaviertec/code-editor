import AppKit
import CoreText

/// La geometría de una línea: la misma para dibujarla y para resolver clics.
/// Las columnas son bytes UTF-8 y siempre caen entre grafemas.
struct TextLayout {
    struct Style {
        let font: NSFont
        let lineHeight: CGFloat
        let paragraph: NSParagraphStyle

        init(size: CGFloat) {
            font = NSFont.monospacedSystemFont(ofSize: size, weight: .regular)
            lineHeight = ceil(font.ascender - font.descender + font.leading) + 2
            let style = NSMutableParagraphStyle()
            style.tabStops = []
            style.defaultTabInterval = 4 * ("0" as NSString).size(withAttributes: [.font: font]).width
            paragraph = style
        }
    }

    static let standard = Style(size: 14)
    static let lineHeight = standard.lineHeight

    let text: String
    let attributed: NSAttributedString
    private let line: CTLine

    init(_ text: String, color: NSColor = .textColor, style: Style = TextLayout.standard) {
        self.text = text
        attributed = NSAttributedString(string: text, attributes: [
            .font: style.font, .foregroundColor: color, .paragraphStyle: style.paragraph,
        ])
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
