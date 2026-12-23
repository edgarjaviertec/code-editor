import AppKit

/// Una línea con coincidencias, ya copiada del motor. Las columnas son bytes de la línea real.
struct ContentMatch {
    let url: URL
    let relative: String
    let line: Int
    let snippet: [UInt8]
    let snippetStart: Int
    let ranges: [Range<Int>]
    /// Resaltado de sintaxis del tramo, en bytes de la línea real.
    var spans: [(range: Range<Int>, style: Int)] = []

    var column: Int { ranges.first?.lowerBound ?? 0 }

    /// Si «line», el texto actual, conserva la primera coincidencia donde se encontró.
    func stillMatches(_ line: String) -> Bool {
        guard let found = ranges.first else { return false }
        let bytes = Array(line.utf8)
        let inSnippet = (found.lowerBound - snippetStart)..<(found.upperBound - snippetStart)
        guard found.upperBound <= bytes.count, inSnippet.lowerBound >= 0, inSnippet.upperBound <= snippet.count
        else { return false }
        return bytes[found] == snippet[inSnippet]
    }
}

struct ContentSummary {
    var matches = 0
    var files = 0
    var lines = 0
    var rows = 0
    var isPartial = false

    var text: String {
        if matches == 0 { return localized("No results") }
        var parts = [matches == 1 ? localized("1 match") : localized("%ld matches", matches),
                     files == 1 ? localized("in 1 file") : localized("in %ld files", files)].joined(separator: " ")
        if rows < lines { parts += " · " + localized("showing %ld of %ld lines", rows, lines) }
        if isPartial { parts += " · " + localized("partial") }
        return parts
    }
}

/// Una búsqueda en las carpetas, en su propia cola. Entrega las filas por lotes en el hilo principal y deja de
/// entregar en cuanto se cancela.
final class ContentSearch {
    var onBatch: (([ContentMatch], ContentSummary, Bool) -> Void)?
    private let handle: OpaquePointer
    private let queue = DispatchQueue(label: "code-editor.content-search", qos: .userInitiated)
    /// Solo se toca en el hilo principal.
    private var cancelled = false

    /// Cuánto se juntan las filas antes de entregarlas. La primera tanda sale en cuanto existe.
    private static let batch: TimeInterval = 0.05

    /// «handle» viene de ce_search_create y pasa a ser de este objeto.
    init(handle: OpaquePointer) { self.handle = handle }

    deinit { ce_search_destroy(handle) }

    func start() { step(delivered: false) }

    func cancel() {
        cancelled = true
        onBatch = nil
        ce_search_cancel(handle)
    }

    /// Un tramo por bloque: la cola retiene el objeto, así que el motor no se libera mientras lo usa.
    private func step(delivered: Bool) {
        queue.async { [self] in
            let start = Date()
            var complete: Int32 = 0
            var code = Int32(CE_OK)
            var rows: [ContentMatch] = []
            repeat {
                code = ce_search_advance(handle, 1, &complete)
                rows += takeRows()
            } while code == Int32(CE_OK) && complete == 0
                && (delivered || rows.isEmpty) && Date().timeIntervalSince(start) < ContentSearch.batch
            var totals = CESearchTotals()
            _ = ce_search_totals(handle, &totals)
            let summary = ContentSummary(matches: totals.matches, files: totals.files, lines: totals.lines,
                                         rows: totals.rows, isPartial: totals.too_expensive > 0)
            let done = complete != 0 || code != Int32(CE_OK)
            DispatchQueue.main.async { [self] in
                guard !cancelled else { return }
                onBatch?(rows, summary, done)
                if !done { step(delivered: delivered || !rows.isEmpty) }
            }
        }
    }

    /// Solo en la cola.
    private func takeRows() -> [ContentMatch] {
        var count = 0
        guard ce_search_take(handle, &count) == Int32(CE_OK) else { return [] }
        return (0..<count).compactMap { index in
            var row = CESearchRow()
            guard ce_search_row(handle, index, &row) == Int32(CE_OK) else { return nil }
            let ranges = UnsafeBufferPointer(start: row.ranges, count: row.range_count)
            return ContentMatch(url: fileURL(Data(bytes: row.path.data, count: row.path.size)),
                                relative: String(decoding: UnsafeBufferPointer(start: row.relative.data,
                                                                               count: row.relative.size), as: UTF8.self),
                                line: Int(row.line),
                                snippet: Array(UnsafeBufferPointer(start: row.snippet.data, count: row.snippet.size)),
                                snippetStart: Int(row.snippet_start),
                                ranges: ranges.map { Int($0.start)..<Int($0.end) },
                                spans: UnsafeBufferPointer(start: row.spans, count: row.span_count).map {
                                    (Int($0.start)..<Int($0.start + $0.length), Int($0.style))
                                })
        }
    }
}

/// Fila de resultado: el código a la izquierda, con las coincidencias marcadas, y «archivo:línea» a la derecha.
final class ContentRowView: NSView {
    private let code = NSTextField(labelWithString: "")
    private let place = NSTextField(labelWithString: "")
    private static let inset: CGFloat = 16
    private static let gap: CGFloat = 12

    override init(frame: NSRect) {
        super.init(frame: frame)
        code.lineBreakMode = .byTruncatingTail
        code.maximumNumberOfLines = 1
        place.lineBreakMode = .byTruncatingHead
        place.alignment = .right
        addSubview(code)
        addSubview(place)
    }

    required init?(coder: NSCoder) { fatalError("La celda se crea solo desde código") }

    func show(_ match: ContentMatch, label: String, fontSize: CGFloat, selected: Bool) {
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let theme = EditorTheme.current(dark: dark)
        // Sobre el color de acento la marca va opaca, en amarillo pastel, y conserva los colores de sintaxis.
        let mark = selected ? ContentRowView.solid(theme.matchMark, dark: dark) : theme.matchMark
        // Colores fijos: dentro de la fila elegida, los del sistema se volverían blancos sobre el amarillo.
        let plain = dark ? NSColor(white: 0.92, alpha: 1) : NSColor(white: 0.1, alpha: 1)
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineBreakMode = .byTruncatingTail
        let font = NSFont.monospacedSystemFont(ofSize: fontSize, weight: .regular)
        let bytes = match.snippet
        let base = match.snippetStart
        func local(_ range: Range<Int>) -> Range<Int> {
            let low = min(max(range.lowerBound - base, 0), bytes.count)
            return low..<max(low, min(range.upperBound - base, bytes.count))
        }
        let marks = match.ranges.map(local)
        let spans = match.spans.map { (range: local($0.range), style: $0.style) }
        // La sangría no aporta en una lista y empujaría el texto fuera de la fila.
        var at = 0
        while at < min(marks.first?.lowerBound ?? 0, bytes.count) && (bytes[at] == 32 || bytes[at] == 9) { at += 1 }
        var cuts: Set<Int> = [at, bytes.count]
        for range in marks + spans.map({ $0.range }) {
            cuts.insert(max(at, range.lowerBound))
            cuts.insert(max(at, range.upperBound))
        }
        let text = NSMutableAttributedString(string: base > 0 ? "…" : "", attributes: [
            .font: font, .foregroundColor: selected ? NSColor.white : theme.gutterText, .paragraphStyle: paragraph])
        let ordered = cuts.sorted()
        for (from, to) in zip(ordered, ordered.dropFirst()) {
            let style = spans.first { $0.range.contains(from) }?.style ?? 0
            let color = style > 0 && style < theme.styles.count ? theme.styles[style] : NSColor.labelColor
            let marked = marks.contains { $0.contains(from) }
            let syntax = style > 0 && style < theme.styles.count ? color : plain
            var attributes: [NSAttributedString.Key: Any] = [
                .font: font, .foregroundColor: selected ? (marked ? syntax : .white) : color, .paragraphStyle: paragraph]
            if marked { attributes[.backgroundColor] = mark }
            let piece = String(decoding: bytes[from..<to], as: UTF8.self).replacingOccurrences(of: "\t", with: "    ")
            text.append(NSAttributedString(string: piece, attributes: attributes))
        }
        code.attributedStringValue = text
        place.stringValue = "\(label):\(match.line + 1)"
        place.font = .systemFont(ofSize: 11)
        place.textColor = selected ? NSColor.white.withAlphaComponent(0.8) : .secondaryLabelColor
        setAccessibilityLabel("\(place.stringValue) \(text.string)")
        needsLayout = true
    }

    /// El color de la marca ya mezclado con el fondo del editor: sin transparencia.
    private static func solid(_ color: NSColor, dark: Bool) -> NSColor {
        let base: CGFloat = dark ? 0.12 : 1
        guard let rgb = color.usingColorSpace(.sRGB) else { return color }
        let alpha = rgb.alphaComponent
        func mix(_ value: CGFloat) -> CGFloat { value * alpha + base * (1 - alpha) }
        return NSColor(srgbRed: mix(rgb.redComponent), green: mix(rgb.greenComponent), blue: mix(rgb.blueComponent),
                       alpha: 1)
    }

    override func layout() {
        super.layout()
        let width = max(0, bounds.width - 2 * ContentRowView.inset)
        // El campo pide unos puntos más que su texto; con el ancho justo lo recortaría.
        let placeWidth = min(ceil(place.attributedStringValue.size().width) + 6, width * 0.4)
        let placeHeight = place.intrinsicContentSize.height
        let codeHeight = code.intrinsicContentSize.height
        place.frame = NSRect(x: bounds.width - ContentRowView.inset - placeWidth,
                             y: ((bounds.height - placeHeight) / 2).rounded(), width: placeWidth, height: placeHeight)
        // La etiqueta deja 2 pt a cada lado de su texto.
        code.frame = NSRect(x: ContentRowView.inset - 2, y: ((bounds.height - codeHeight) / 2).rounded(),
                            width: max(0, width - placeWidth - ContentRowView.gap), height: codeHeight)
    }
}

/// Un botón que puede quedar encima de un campo de texto y conserva la flecha.
class ArrowButton: NSButton {
    private var pointerArea: NSTrackingArea?

    // Encima del campo de texto los rectángulos de puntero de AppKit no bastan: se pone a cada movimiento.
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let area = pointerArea { removeTrackingArea(area) }
        let area = NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .cursorUpdate,
                                                         .activeInKeyWindow, .inVisibleRect], owner: self)
        addTrackingArea(area)
        pointerArea = area
    }

    override func mouseMoved(with event: NSEvent) { NSCursor.arrow.set() }
    override func mouseEntered(with event: NSEvent) { NSCursor.arrow.set() }
    override func cursorUpdate(with event: NSEvent) { NSCursor.arrow.set() }
}

/// La × para vaciar el campo: sin fondo en reposo y dentro de un círculo gris muy claro con el puntero encima.
final class ClearButton: ArrowButton {
    private var isHovered = false

    override init(frame: NSRect) {
        super.init(frame: frame)
        isBordered = false
        imagePosition = .imageOnly
        refusesFirstResponder = true
        contentTintColor = .secondaryLabelColor
        setAccessibilityLabel(localized("Clear"))
        image = NSImage(systemSymbolName: "xmark", accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 10, weight: .medium))
    }

    required init?(coder: NSCoder) { fatalError("El botón se crea solo desde código") }

    override func mouseEntered(with event: NSEvent) {
        super.mouseEntered(with: event)
        isHovered = true
        needsDisplay = true
    }

    override func mouseExited(with event: NSEvent) {
        isHovered = false
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        if isHovered {
            NSColor.labelColor.withAlphaComponent(0.09).setFill()
            NSBezierPath(ovalIn: bounds).fill()
        }
        super.draw(dirtyRect)
    }
}
