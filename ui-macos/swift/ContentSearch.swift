import AppKit

/// Una línea con coincidencias, ya copiada del motor. Las columnas son bytes de la línea real.
struct ContentMatch {
    let url: URL
    let relative: String
    let line: Int
    let snippet: [UInt8]
    let snippetStart: Int
    let ranges: [Range<Int>]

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
                                ranges: ranges.map { Int($0.start)..<Int($0.end) })
        }
    }
}

/// Fila de resultado: el código a la izquierda, con las coincidencias marcadas, y «archivo:línea» a la derecha.
final class ContentRowView: NSView {
    private let code = NSTextField(labelWithString: "")
    private let place = NSTextField(labelWithString: "")
    private static let inset: CGFloat = 19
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

    func show(_ match: ContentMatch, label: String, selected: Bool) {
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let mark = selected ? NSColor.white.withAlphaComponent(0.3)
            : dark ? NSColor(srgbRed: 0.71, green: 0.54, blue: 0.16, alpha: 0.55)
            : NSColor(srgbRed: 1, green: 0.85, blue: 0.4, alpha: 0.75)
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineBreakMode = .byTruncatingTail
        let plain: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 12, weight: .regular),
            .foregroundColor: selected ? NSColor.white : NSColor.labelColor, .paragraphStyle: paragraph]
        var marked = plain
        marked[.backgroundColor] = mark
        let bytes = match.snippet
        func piece(_ range: Range<Int>) -> String {
            String(decoding: bytes[range], as: UTF8.self).replacingOccurrences(of: "\t", with: "    ")
        }
        // La sangría no aporta en una lista y empujaría el texto fuera de la fila.
        let first = match.ranges.first.map { $0.lowerBound - match.snippetStart } ?? 0
        var at = 0
        while at < min(first, bytes.count) && (bytes[at] == 32 || bytes[at] == 9) { at += 1 }
        let text = NSMutableAttributedString(string: match.snippetStart > 0 ? "…" : "", attributes: plain)
        for range in match.ranges {
            let start = max(at, range.lowerBound - match.snippetStart)
            let end = min(bytes.count, range.upperBound - match.snippetStart)
            guard start < end else { continue }
            text.append(NSAttributedString(string: piece(at..<start), attributes: plain))
            text.append(NSAttributedString(string: piece(start..<end), attributes: marked))
            at = end
        }
        text.append(NSAttributedString(string: piece(at..<bytes.count), attributes: plain))
        code.attributedStringValue = text
        place.stringValue = "\(label):\(match.line + 1)"
        place.font = .systemFont(ofSize: 11)
        place.textColor = selected ? NSColor.white.withAlphaComponent(0.75) : .secondaryLabelColor
        setAccessibilityLabel("\(place.stringValue) \(text.string)")
        needsLayout = true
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
        code.frame = NSRect(x: ContentRowView.inset, y: ((bounds.height - codeHeight) / 2).rounded(),
                            width: max(0, width - placeWidth - ContentRowView.gap), height: codeHeight)
    }
}

/// La × para vaciar el campo: sin fondo en reposo y dentro de un círculo con el puntero encima.
final class ClearButton: NSButton {
    override init(frame: NSRect) {
        super.init(frame: frame)
        isBordered = false
        imagePosition = .imageOnly
        refusesFirstResponder = true
        contentTintColor = .secondaryLabelColor
        setAccessibilityLabel(localized("Clear"))
        toolTip = localized("Clear")
        show(hovered: false)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    required init?(coder: NSCoder) { fatalError("El botón se crea solo desde código") }

    private func show(hovered: Bool) {
        image = NSImage(systemSymbolName: hovered ? "xmark.circle.fill" : "xmark", accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: hovered ? 13 : 10, weight: .medium))
    }

    override func mouseEntered(with event: NSEvent) { show(hovered: true) }
    override func mouseExited(with event: NSEvent) { show(hovered: false) }

    // El campo de debajo pondría el cursor de texto.
    override func resetCursorRects() { addCursorRect(bounds, cursor: .arrow) }
}
