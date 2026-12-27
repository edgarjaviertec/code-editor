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
    /// Dónde termina la primera coincidencia, si sigue en otras líneas.
    var endLine = 0
    var endColumn = 0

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
    /// Las filas están llenas y queda por recorrer: hay más de lo contado.
    var isPaused = false

    var text: String {
        if matches == 0 { return localized("No results") }
        let found = isPaused ? counted("%ld+ matches", matches)
            : matches == 1 ? localized("1 match") : counted("%ld matches", matches)
        let places = isPaused ? counted("in %ld+ files", files)
            : files == 1 ? localized("in 1 file") : counted("in %ld files", files)
        var parts = found + " " + places
        if isPartial { parts += " · " + localized("partial") }
        return parts
    }

    /// «204+ en 17+», para cuando «text» no cabe.
    var shortText: String {
        if matches == 0 { return text }
        let more = isPaused ? "+" : ""
        let parts = localized("%@ in %@", "\(matches)\(more)", "\(files)\(more)")
        return isPartial ? parts + " · " + localized("partial") : parts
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
    /// Todos los archivos con coincidencias hasta ahora, tengan fila o no. Del hilo principal.
    private(set) var files: [URL] = []

    /// Cuánto se juntan las filas antes de entregarlas. La primera tanda sale en cuanto existe.
    private static let batch: TimeInterval = 0.05

    /// «handle» viene de ce_search_create y pasa a ser de este objeto.
    init(handle: OpaquePointer) { self.handle = handle }

    deinit { ce_search_destroy(handle) }

    func start() { step(delivered: false) }

    /// Parada: con las filas llenas o porque se pidió. Se sigue con «resume».
    private(set) var isPaused = false
    /// Cada arranque tiene la suya: un tramo de antes entrega lo que halló, pero ya no encadena otro.
    private var generation = 0

    func resume() {
        guard isPaused else { return }
        isPaused = false
        generation += 1
        // En la cola: el motor no se toca desde dos hilos.
        queue.async { [self] in ce_search_resume(handle) }
        step(delivered: true)
    }

    func pause() {
        generation += 1
        isPaused = true
    }

    func cancel() {
        cancelled = true
        onBatch = nil
        ce_search_cancel(handle)
    }

    /// Un tramo por bloque: la cola retiene el objeto, así que el motor no se libera mientras lo usa.
    private func step(delivered: Bool) {
        let mine = generation
        queue.async { [self] in
            let start = Date()
            var complete: Int32 = 0
            var code = Int32(CE_OK)
            var rows: [ContentMatch] = []
            var found: [URL] = []
            var totals = CESearchTotals()
            repeat {
                code = ce_search_advance(handle, 1, &complete)
                rows += takeRows(files: &found)
                _ = ce_search_totals(handle, &totals)
            } while code == Int32(CE_OK) && complete == 0 && totals.paused == 0
                && (delivered || rows.isEmpty) && Date().timeIntervalSince(start) < ContentSearch.batch
            let summary = ContentSummary(matches: totals.matches, files: totals.files, lines: totals.lines,
                                         rows: totals.rows, isPartial: totals.too_expensive > 0,
                                         isPaused: totals.paused != 0)
            let done = complete != 0 || code != Int32(CE_OK)
            DispatchQueue.main.async { [self] in
                guard !cancelled else { return }
                files += found
                if mine == generation && summary.isPaused { isPaused = true }
                if done { isPaused = false }
                // Antes de avisar: quien escucha puede reanudar, y eso abre su propio tramo.
                let again = !done && mine == generation && !summary.isPaused
                onBatch?(rows, summary, done)
                if again && mine == generation { step(delivered: delivered || !rows.isEmpty) }
            }
        }
    }

    /// Solo en la cola.
    private func takeRows(files: inout [URL]) -> [ContentMatch] {
        var count = 0
        guard ce_search_take(handle, &count) == Int32(CE_OK) else { return [] }
        for index in 0..<ce_search_file_count(handle) {
            var path = CEBytes(data: nil, size: 0)
            if ce_search_file(handle, index, &path) == Int32(CE_OK) {
                files.append(fileURL(Data(bytes: path.data, count: path.size)))
            }
        }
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
                                },
                                endLine: Int(row.end_line), endColumn: Int(row.end_column))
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

    private var shown: (match: ContentMatch, label: String, fontSize: CGFloat, selected: Bool)?

    /// La celda se rellena antes de estar en la ventana y aún no sabe si el tema es oscuro.
    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        if let shown = shown { show(shown.match, label: shown.label, fontSize: shown.fontSize, selected: shown.selected) }
    }

    func show(_ match: ContentMatch, label: String, fontSize: CGFloat, selected: Bool) {
        shown = (match, label, fontSize, selected)
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let theme = EditorTheme.current(dark: dark)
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
            var attributes: [NSAttributedString.Key: Any] = [
                .font: font, .foregroundColor: marked ? EditorTheme.matchInk : selected ? .white : color, .paragraphStyle: paragraph]
            if marked { attributes[.backgroundColor] = theme.matchMark }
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
