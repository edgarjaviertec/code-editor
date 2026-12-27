import AppKit

/// El texto de un documento. Es el documentView de un NSScrollView: solo pide al
/// motor las líneas que dibuja.
final class CodeCanvasView: NSView, NSTextInputClient, NSMenuItemValidation {
    /// Los márgenes de text-editor: 14 a los lados y 6 arriba y 12 abajo.
    private static let inset = NSPoint(x: 14, y: 6)
    private static let bottomInset: CGFloat = 12

    private let engine: Engine
    let document: UInt64
    /// La de «Buscar en archivos»: sin flechas de plegado y con desplazamiento más allá del final.
    var isPreview = false
    /// Las coincidencias de una búsqueda, por línea. Cada una se marca mientras la línea conserve esos bytes.
    var matchMarks: [Int: [(range: Range<Int>, bytes: [UInt8])]] = [:] {
        didSet { needsDisplay = true }
    }
    /// El resultado elegido en «Buscar en archivos»: sus marcas llevan borde.
    var chosenMarks: (line: Int, ranges: [Range<Int>]) = (0, []) {
        didSet { needsDisplay = true }
    }
    /// Lo que busca la barra de buscar: se marcan sus coincidencias en las líneas que se ven.
    var search: (pattern: String, flags: UInt32)? {
        didSet { needsDisplay = true }
    }
    /// Si está puesto, Escape es suyo y el editor no hace nada con él.
    var onEscape: (() -> Void)?
    /// El usuario pulsó o tecleó en el editor.
    var onUserInput: (() -> Void)?
    var fontSize: CGFloat { style.font.pointSize }
    var lineHeight: CGFloat { style.lineHeight }
    /// La ruta de su archivo; vacía si aún no tiene.
    var path: String { (try? engine.path(of: document)) ?? "" }
    /// Se llama tras cada cambio del texto.
    var onChange: () -> Void = {}
    var openDropped: ([URL]) -> Void = { _ in }
    /// Se llama cuando cambia lo que muestra la barra de estado: cursor, selección, zoom o sangría.
    var onStateChanged: () -> Void = {}
    /// Escape sin nada más que cancelar cierra la barra de búsqueda; dice si estaba abierta.
    var dismissFind: () -> Bool = { false }
    /// Cierra la paleta si está abierta y dice si lo hizo. Un clic en el texto la cierra y Escape también,
    /// aunque el foco ya no esté en su campo, como en Sublime Text.
    var dismissPalette: () -> Bool = { false }
    var pasteboard = NSPasteboard.general

    /// El destino que se muestra mientras se escribe en «Ir a línea». Solo es de la vista: las selecciones
    /// y el historial del motor no cambian hasta confirmar.
    private(set) var previewPosition: TextPosition?
    /// Dónde estaba el desplazamiento antes de la primera vista previa.
    private var previewOrigin: NSPoint?
    private var selections = [TextSelection(TextPosition(line: 0, column: 0))]
    private var primary = 0
    private var selection: TextSelection { selections[primary] }
    private var dragSelecting = false
    private var blink: Timer?
    private var caretVisible = true
    private var style = TextLayout.standard
    private var indentation = Engine.Indentation(insertSpaces: false, tabSize: 4)
    private var lineCount = 1
    /// Dónde empieza el texto: el margen, o el canal de números de línea.
    private var textLeft = CodeCanvasView.inset.x
    /// Composición en curso: se ve aquí y no llega al motor hasta confirmarse.
    private var marked = ""
    private var markedSelection = NSRange(location: 0, length: 0)
    /// La columna en puntos que intentan conservar las flechas verticales.
    private var desiredX: CGFloat?
    /// El ancho crece con las líneas vistas: medirlas todas obligaría a copiarlas.
    private var widest: CGFloat = 0
    /// Con ajuste de línea o algo plegado, las filas de cada línea; si no, cada línea es una fila.
    private var rowMap: RowMap?
    /// El ancho con que se midieron las filas.
    private var measuredWidth: CGFloat = 0
    /// La composición cuenta filas de líneas que aún no existen: al acabar se mide otra vez.
    private var measuredComposing = false
    private var scrolledX: CGFloat = 0
    /// Hasta este tamaño se miden todas las líneas, y así no salta la vista al subir.
    private static let measuredLines = 5000
    private var wrapping = false
    /// Con el ratón sobre el margen se ven las flechas de plegado.
    private var gutterHovered = false
    var wraps: Bool {
        get { wrapping }
        set {
            guard newValue != wraps else { return }
            wrapping = newValue
            rowMap = nil
            measuredWidth = 0
            widest = 0
            reload()
            if newValue { scroll(origin: NSPoint(x: 0, y: enclosingScrollView?.contentView.bounds.minY ?? 0)) }
            revealCaret()
            needsDisplay = true
        }
    }

    init(engine: Engine, document: UInt64) {
        self.engine = engine
        self.document = document
        super.init(frame: .zero)
        registerForDraggedTypes([.fileURL])
        NotificationCenter.default.addObserver(
            self, selector: #selector(gutterChanged), name: LineGutter.didChange, object: nil)
        reload()
    }

    required init?(coder: NSCoder) {
        fatalError("La vista se crea solo desde código")
    }

    deinit {
        blink?.invalidate()
        NotificationCenter.default.removeObserver(self)
    }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    override func viewDidMoveToSuperview() {
        super.viewDidMoveToSuperview()
        NotificationCenter.default.removeObserver(self, name: NSView.frameDidChangeNotification, object: nil)
        NotificationCenter.default.removeObserver(self, name: NSView.boundsDidChangeNotification, object: nil)
        if let clip = superview as? NSClipView {
            clip.postsFrameChangedNotifications = true
            NotificationCenter.default.addObserver(
                self, selector: #selector(updateSize), name: NSView.frameDidChangeNotification, object: clip)
            clip.postsBoundsChangedNotifications = true
            NotificationCenter.default.addObserver(
                self, selector: #selector(scrolled), name: NSView.boundsDidChangeNotification, object: clip)
        }
        updateSize()
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        let center = NotificationCenter.default
        center.removeObserver(self, name: NSWindow.didBecomeKeyNotification, object: nil)
        center.removeObserver(self, name: NSWindow.didResignKeyNotification, object: nil)
        if let window = window {
            for name in [NSWindow.didBecomeKeyNotification, NSWindow.didResignKeyNotification] {
                center.addObserver(self, selector: #selector(windowFocusChanged), name: name, object: window)
            }
        }
        windowFocusChanged()
    }

    @objc private func windowFocusChanged() {
        if window?.isKeyWindow == true && window?.firstResponder === self {
            restartBlink()
        } else {
            blink?.invalidate()
            blink = nil
        }
        needsDisplay = true
    }

    private func restartBlink() {
        caretVisible = true
        blink?.invalidate()
        guard window?.isKeyWindow == true else { return }
        let timer = Timer(timeInterval: 0.5, repeats: true) { [weak self] _ in
            guard let self = self else { return }
            self.caretVisible.toggle()
            self.setNeedsDisplay(self.visibleRect)
        }
        blink = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    /// Tras recargar el documento del disco: el texto y las selecciones son otros.
    func documentReplaced() {
        desiredX = nil
        widest = 0
        reload()
        selectionChanged()
        inputContext?.invalidateCharacterCoordinates()
    }

    private func reloadSelections() {
        if let state = try? engine.selections(of: document) {
            selections = state.items
            primary = state.primary
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        needsDisplay = true
    }

    /// Relee del motor la selección y el tamaño.
    func reload() {
        reloadSelections()
        lineCount = (try? engine.lineCount(of: document)) ?? 1
        if let current = try? engine.indentation(of: document), current != indentation {
            // El ancho de la tabulación cambia dónde cae cada columna.
            if current.tabSize != indentation.tabSize {
                style = TextLayout.Style(size: style.font.pointSize, tabSize: current.tabSize)
                widest = 0
                rowMap?.reset()
            }
            indentation = current
        }
        textLeft = LineGutter.isShown
            ? LineGutter.width(lineCount: lineCount, font: style.font) : CodeCanvasView.inset.x
        updateSize()
        needsDisplay = true
        onStateChanged()
    }

    /// Los números no se desplazan en horizontal, así que al moverse hay que repintar entero.
    @objc private func scrolled() {
        let x = enclosingScrollView?.contentView.bounds.minX ?? 0
        if x != scrolledX {
            scrolledX = x
            needsDisplay = true
        }
    }

    @objc private func updateSize() {
        measureAll()
        let visible = enclosingScrollView?.contentSize ?? bounds.size
        let rows = currentRows()
        let end = isPreview ? max(CodeCanvasView.bottomInset, visible.height - style.lineHeight - CodeCanvasView.inset.y)
                            : CodeCanvasView.bottomInset
        let size = NSSize(
            width: rows == nil ? max(visible.width, widest + textLeft + CodeCanvasView.inset.x) : visible.width,
            height: max(visible.height, CGFloat(rows?.count ?? displayLineCount) * style.lineHeight
                        + CodeCanvasView.inset.y + end))
        if size != frame.size { setFrameSize(size) }
    }

    // MARK: - Ir a línea

    /// Como el motor, pero sin partir un grafema.
    func lineTarget(_ query: String) -> (status: Int, position: TextPosition) {
        guard var target = try? engine.lineTarget(query, in: document) else {
            return (Int(CE_LINE_BAD_FORMAT), documentStart)
        }
        if target.status == Int(CE_LINE_OK) {
            let line = TextLayout(documentLine(target.position.line))
            target.position.column = line.column(utf16: line.utf16(column: target.position.column))
        }
        return target
    }

    /// Muestra un destino sin mover el cursor. Con nil devuelve la vista a como estaba.
    func preview(_ position: TextPosition?) {
        guard let position = position else { return endPreview(restoringScroll: true) }
        if previewOrigin == nil { previewOrigin = enclosingScrollView?.contentView.bounds.origin }
        previewPosition = position
        engine.previewReveal(position, in: document)
        updateSize()
        needsDisplay = true
        center(position, at: 0.2)
    }

    func endPreview(restoringScroll: Bool) {
        if restoringScroll, let origin = previewOrigin { scroll(origin: origin) }
        previewOrigin = nil
        previewPosition = nil
        engine.endFoldPreview(in: document)
        updateSize()
        needsDisplay = true
    }

    /// La posición más cercana que existe: el texto pudo cambiar desde que se buscó.
    func clamped(_ position: TextPosition) -> TextPosition {
        let line = min(max(0, position.line), lineCount - 1)
        let text = TextLayout(documentLine(line))
        let column = min(max(0, position.column), text.text.utf8.count)
        return TextPosition(line: line, column: text.column(utf16: text.utf16(column: column)))
    }

    /// Deja un solo cursor en el destino, a media altura si hay sitio.
    func jump(to position: TextPosition) {
        endPreview(restoringScroll: false)
        select(TextSelection(position))
        center(position)
    }

    private func center(_ position: TextPosition, at height: CGFloat = 0.5) {
        widest = max(widest, layout(visibleStart(position.line)).width)
        updateSize()
        guard let clip = enclosingScrollView?.contentView else { return }
        let rect = caretRect(position)
        var origin = clip.bounds.origin
        origin.y = min(max(0, rect.midY - clip.bounds.height * height), max(0, frame.height - clip.bounds.height))
        // En horizontal se vuelve al principio salvo que el destino quede fuera.
        let right = rect.maxX + CodeCanvasView.inset.x
        origin.x = max(0, right - clip.bounds.width)
        scroll(origin: origin)
    }

    private func scroll(origin: NSPoint) {
        guard let scrollView = enclosingScrollView else { return }
        scrollView.contentView.scroll(to: origin)
        scrollView.reflectScrolledClipView(scrollView.contentView)
    }

    // MARK: - Lo que se ve

    private var composing: Bool { !marked.isEmpty }

    /// Las líneas tal como se ven: con la composición en el sitio de la selección.
    private var displayLineCount: Int {
        composing ? lineCount - (selection.end.line - selection.start.line) : lineCount
    }

    private func documentLine(_ index: Int) -> String {
        (try? engine.lines(index, count: 1, in: document))?.first ?? ""
    }

    private var composedLine: String {
        let head = documentLine(selection.start.line).utf8.prefix(selection.start.column)
        let tail = documentLine(selection.end.line).utf8.dropFirst(selection.end.column)
        return String(decoding: head, as: UTF8.self) + marked + String(decoding: tail, as: UTF8.self)
    }

    private func displayLines(_ range: Range<Int>) -> [String] {
        guard composing else {
            return (try? engine.lines(range.lowerBound, count: range.count, in: document)) ?? []
        }
        let removed = selection.end.line - selection.start.line
        return range.map { index in
            if index < selection.start.line { return documentLine(index) }
            if index == selection.start.line { return composedLine }
            return documentLine(index + removed)
        }
    }

    /// La fila visible que empieza en «index».
    private func viewLine(_ index: Int, text: String? = nil) -> ViewLine {
        // La composición se pinta sobre la línea tal cual: al empezar se abre lo que tuviera plegado.
        guard !(composing && index >= selection.start.line), engine.hasFolds(in: document) else {
            return ViewLine(line: index, text: text ?? displayLines(index..<index + 1).first ?? "")
        }
        let (pieces, markers) = engine.viewParts(index, in: document)
        guard pieces.count > 1 else {
            return ViewLine(line: index, text: text ?? documentLine(index))
        }
        var content: [UInt8] = []
        for (offset, piece) in pieces.enumerated() {
            content += Array(documentLine(piece.line).utf8)[piece.from..<piece.to]
            if offset < markers.count { content += Array(markers[offset].label.utf8) }
        }
        return ViewLine(pieces: pieces, markers: markers.map {
            ViewLine.Marker(column: $0.column, length: $0.label.utf8.count, anchor: $0.anchor)
        }, text: String(decoding: content, as: UTF8.self))
    }

    private func layout(_ view: ViewLine) -> TextLayout {
        // El texto provisional del IME aún no tiene coordenadas en el motor.
        if composing && view.first == selection.start.line {
            return TextLayout(view.text, style: style, darkAppearance: isDark)
        }
        let line = composing && view.first > selection.start.line
            ? view.first + selection.end.line - selection.start.line : view.first
        var spans: [CESpan] = []
        if view.pieces.isEmpty {
            spans = (try? engine.syntaxSpans(on: line, in: document)) ?? []
        } else {
            for (offset, piece) in view.pieces.enumerated() {
                for var span in (try? engine.syntaxSpans(on: piece.line, in: document)) ?? [] {
                    let start = max(Int(span.start), piece.from)
                    let end = min(Int(span.start + span.length), piece.to)
                    guard start < end else { continue }
                    span.start = numericCast(piece.column + start - piece.from)
                    span.length = numericCast(end - start)
                    spans.append(span)
                }
                if offset < view.markers.count {
                    var span = CESpan()
                    span.start = numericCast(view.markers[offset].column)
                    span.length = numericCast(view.markers[offset].length)
                    span.style = numericCast(CodeCanvasView.markerStyle)
                    spans.append(span)
                }
            }
        }
        return TextLayout(view.text, style: style, spans: spans, darkAppearance: isDark)
    }

    /// El marcador se pinta con el color de los comentarios.
    private static let markerStyle = 7

    private func layout(_ index: Int, text: String? = nil) -> TextLayout {
        layout(viewLine(index, text: text))
    }

    /// Una posición en la última línea de la fila visible del cursor.
    private func visibleEnd(_ position: TextPosition) -> TextPosition {
        let view = viewLine(visibleStart(position.line))
        return view.last == position.line ? position : TextPosition(line: view.last, column: 0)
    }

    private func visibleStart(_ line: Int) -> Int {
        composing ? line : engine.viewStart(line, in: document)
    }

    private var isDark: Bool { effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua }
    private var theme: EditorTheme { EditorTheme.current(dark: isDark) }
    /// En oscuro el color de selección del sistema es tan claro que el texto apenas se lee encima.
    private var selectionColor: NSColor {
        isDark ? NSColor.controlAccentColor.withAlphaComponent(0.22) : .selectedTextBackgroundColor
    }

    /// Dónde se dibuja el cursor: dentro de la composición si la hay.
    private var caret: TextPosition {
        guard composing else { return selection.cursor }
        let inside = TextLayout(marked).column(utf16: markedSelection.location + markedSelection.length)
        return TextPosition(line: selection.start.line, column: selection.start.column + inside)
    }

    // MARK: - Líneas y filas

    private var wrapWidth: CGFloat {
        max(1, (enclosingScrollView?.contentSize.width ?? bounds.width) - textLeft - CodeCanvasView.inset.x)
    }

    /// El mapa al día con el texto y el ancho.
    private func currentRows() -> RowMap? {
        guard wraps || engine.hasFolds(in: document) else {
            rowMap = nil
            return nil
        }
        if rowMap == nil {
            rowMap = RowMap()
            measuredWidth = 0
        }
        guard let rows = rowMap else { return nil }
        if (wraps && wrapWidth != measuredWidth) || (measuredComposing && !composing) {
            measuredWidth = wrapWidth
            rows.reset()
        }
        measuredComposing = composing
        rows.sync(engine, document: document)
        return rows
    }

    /// Las columnas donde empieza cada fila de la línea; anota cuántas son.
    private func breaks(_ line: Int, _ layout: TextLayout) -> [Int] {
        guard wraps, let rows = currentRows() else { return [0] }
        let columns = layout.rowStarts(width: wrapWidth)
        rows.set(line, rows: columns.count)
        return columns
    }

    /// Mide lo que falte de un documento que no es muy grande.
    private func measureAll() {
        guard wraps, !composing, lineCount <= CodeCanvasView.measuredLines, let rows = currentRows() else { return }
        let digit = ("0" as NSString).size(withAttributes: [.font: style.font]).width
        let lines = (0..<lineCount).filter { !rows.measured($0) }
        for line in lines {
            let text = viewLine(line).text
            // Si cabe aun contando cada byte como una columna, no hace falta componerla.
            let columns = text.utf8.reduce(0) { $0 + ($1 == 9 ? indentation.tabSize : 1) }
            let fits = CGFloat(columns) * digit <= wrapWidth
            rows.set(line, rows: fits ? 1 : TextLayout(text, style: style).rowStarts(width: wrapWidth).count)
        }
    }

    /// Cuánto se corre una fila respecto a donde caería la línea sin ajustar.
    private func shift(_ row: Int, _ starts: [Int], _ line: TextLayout) -> CGFloat {
        row == 0 ? 0 : line.continuationIndent(width: wrapWidth) - line.x(column: starts[row])
    }

    private func firstRow(_ line: Int) -> Int { currentRows()?.first(line) ?? line }

    /// La fila de la posición y su x desde donde empieza el texto.
    private func place(_ position: TextPosition) -> (row: Int, x: CGFloat) {
        let start = visibleStart(position.line)
        let view = viewLine(start)
        let line = layout(view)
        let column = view.column(position)
        let starts = breaks(start, line)
        let index = starts.lastIndex { $0 <= column } ?? 0
        return (firstRow(start) + index, line.x(column: column) + shift(index, starts, line))
    }

    private var rowCount: Int { currentRows()?.count ?? displayLineCount }

    /// La posición más cercana a «x» en esa fila.
    private func position(row: Int, x: CGFloat) -> TextPosition {
        let found = currentRows()?.at(row) ?? (line: min(max(row, 0), displayLineCount - 1), index: 0)
        let view = viewLine(found.line)
        let line = layout(view)
        let starts = breaks(found.line, line)
        let index = min(found.index, starts.count - 1)
        var column = max(line.column(x: x - shift(index, starts, line)), starts[index])
        // El final de una fila que sigue es el principio de la siguiente.
        if index + 1 < starts.count { column = min(column, line.column(before: starts[index + 1])) }
        return view.position(column)
    }

    private func point(of position: TextPosition) -> NSPoint {
        let at = place(position)
        return NSPoint(x: textLeft + at.x, y: CodeCanvasView.inset.y + CGFloat(at.row) * style.lineHeight)
    }

    private func caretRect(_ position: TextPosition) -> NSRect {
        NSRect(origin: point(of: position), size: NSSize(width: 1.5, height: style.lineHeight))
    }

    /// La posición del texto más cercana a un punto de la vista.
    func position(at point: NSPoint) -> TextPosition {
        // Bajo los números fijos no se pulsa el texto que tapan.
        let x = LineGutter.isShown && scrolledX > 0 ? max(point.x, scrolledX + textLeft) : point.x
        return position(row: Int(floor((point.y - CodeCanvasView.inset.y) / style.lineHeight)), x: x - textLeft)
    }

    private func displayedSelection(at index: Int) -> TextSelection {
        let item = selections[index]
        guard composing else { return item }
        if index == primary { return TextSelection(caret) }
        let start = selection.start
        let end = selection.end
        func translate(_ at: TextPosition) -> TextPosition {
            guard at >= end else { return at }
            let column = at.line == end.line ? at.column + start.column + marked.utf8.count - end.column
                                             : at.column
            return TextPosition(line: at.line - (end.line - start.line), column: column)
        }
        return TextSelection(anchor: translate(item.anchor), cursor: translate(item.cursor))
    }

    override func draw(_ dirtyRect: NSRect) {
        let theme = self.theme
        theme.background.setFill()
        dirtyRect.fill()

        let height = style.lineHeight
        var first = max(0, Int((dirtyRect.minY - CodeCanvasView.inset.y) / height))
        var last = min(displayLineCount, Int((dirtyRect.maxY - CodeCanvasView.inset.y) / height) + 2)
        if let rows = currentRows() {
            let bottom = Int((dirtyRect.maxY - CodeCanvasView.inset.y) / height) + 1
            first = rows.at(first).line
            first = visibleStart(first)
            // Se miden las líneas que se ven, de arriba abajo, hasta llenar la zona.
            last = first
            while last < displayLineCount && rows.first(last) <= bottom {
                if wraps { _ = breaks(last, layout(last)) }
                last += 1
            }
        }
        guard first < last else { return }
        let focused = window?.isKeyWindow == true && window?.firstResponder === self
        var low = 0
        var high = selections.count
        while low < high {
            let middle = low + (high - low) / 2
            if displayedSelection(at: middle).end.line < first { low = middle + 1 } else { high = middle }
        }
        var grew = false
        // Con una composición las columnas del motor no son las que se ven.
        let pair = composing ? [] : (try? engine.highlightedPair(in: document)) ?? []
        let folded = !composing && engine.hasFolds(in: document)
        // Con algo plegado no se copian las líneas escondidas.
        let texts = folded ? [] : displayLines(first..<last)
        // AppKit puede redibujar durante la animación de una ventana cuyo documento ya se cerró.
        guard folded || texts.count == last - first else { return }
        var next = first
        while next < last {
            let index = next
            let view = viewLine(index, text: folded ? nil : texts[index - first])
            next = view.last + 1
            let line = layout(view)
            let starts = breaks(index, line)
            func inView(_ position: TextPosition) -> Bool { position.line >= index && position.line <= view.last }
            let length = line.text.utf8.count
            let top = CodeCanvasView.inset.y + CGFloat(firstRow(index)) * height
            let whole = NSRect(x: 0, y: top, width: bounds.width, height: CGFloat(starts.count) * height)
            func tintPreview(_ rect: NSRect) {
                guard let target = previewPosition, inView(target) else { return }
                NSColor.selectedTextBackgroundColor.withAlphaComponent(0.4).setFill()
                rect.fill(using: .sourceOver)
            }
            tintPreview(whole)
            while low < selections.count && displayedSelection(at: low).end.line < index { low += 1 }
            var scanned = low
            while scanned < selections.count && displayedSelection(at: scanned).start.line <= view.last { scanned += 1 }
            // La vista previa de «Ir a línea» ya marca su línea: entonces no hay franja.
            var currentRowTop: CGFloat?
            // Con algo plegado o componiendo, las columnas no son las del motor.
            var found: [Range<Int>] = []
            if let search = search, view.pieces.isEmpty, !composing {
                found = engine.matches(search.pattern, flags: search.flags, on: index, in: document)
            }
            /// Las que además están seleccionadas: llevan borde en vez del color de la selección.
            var chosen: [Range<Int>] = []
            for selected in low..<scanned where !found.isEmpty {
                let item = displayedSelection(at: selected)
                guard item.start.line == index && item.end.line == index else { continue }
                let range = item.start.column..<item.end.column
                if found.contains(range) { chosen.append(range) }
            }
            for (row, start) in starts.enumerated() {
                let rowTop = top + CGFloat(row) * height
                if rowTop + height < dirtyRect.minY || rowTop > dirtyRect.maxY { continue }
                let isLast = row == starts.count - 1
                let end = isLast ? Int.max : starts[row + 1]
                let dx = textLeft + shift(row, starts, line)
                func x(_ column: Int) -> CGFloat { dx + line.x(column: column) }
                /// El trozo de [from, to) que cae en esta fila.
                func box(_ from: Int, _ to: Int, top: CGFloat, height: CGFloat) -> NSRect? {
                    let low = max(from, start)
                    let high = min(to, end)
                    guard low < high else { return nil }
                    return NSRect(x: x(low), y: top, width: x(min(high, length)) - x(low), height: height)
                }
                // Con ajuste de línea solo se marca la fila visual del cursor.
                if previewPosition == nil && inView(caret) && view.column(caret) >= start && view.column(caret) < end {
                    currentRowTop = rowTop
                    theme.currentLine.setFill()
                    NSRect(x: 0, y: rowTop, width: bounds.width, height: height).fill()
                }
                for selected in low..<scanned {
                    let item = displayedSelection(at: selected)
                    if item.isEmpty { continue }
                    if item.start.line == index && item.end.line == index
                        && chosen.contains(item.start.column..<item.end.column) { continue }
                    let from = max(item.start.line >= index ? view.column(item.start) : 0, start)
                    let to = item.end.line <= view.last ? view.column(item.end) : Int.max
                    if from >= end || (to < from) { continue }
                    // Un hueco al final de la línea marca que el salto entra en la selección.
                    let right = to < end ? x(to) : isLast ? x(length) + 6 : x(end)
                    (focused ? selectionColor : NSColor.unemphasizedSelectedTextBackgroundColor).setFill()
                    NSRect(x: x(from), y: rowTop, width: right - x(from), height: height).fill()
                }
                for marker in view.markers {
                    if let rect = box(marker.column, marker.column + marker.length, top: rowTop + 2, height: height - 4) {
                        theme.text.withAlphaComponent(0.1).setFill()
                        NSBezierPath(roundedRect: rect, xRadius: 3, yRadius: 3).fill()
                    }
                }
                // Las llaves que van dentro del marcador no se resaltan: parecería una selección.
                for part in pair where inView(part.start)
                    && !view.markers.contains(where: { $0.column == view.column(part.start) }) {
                    if let rect = box(view.column(part.start), view.column(part.end), top: rowTop + 1, height: height - 2) {
                        NSColor.labelColor.withAlphaComponent(0.22).setFill()
                        rect.fill()
                    }
                }
                // Después de la pareja de etiquetas, que si no oscurece la marca de la vista previa.
                let highlights = NSBezierPath()
                var outlines: [NSRect] = []
                for mark in matchMarks[index] ?? [] {
                    let bytes = line.text.utf8
                    guard view.pieces.isEmpty, mark.range.upperBound <= bytes.count,
                          bytes.dropFirst(mark.range.lowerBound).prefix(mark.range.count).elementsEqual(mark.bytes),
                          let rect = box(mark.range.lowerBound, mark.range.upperBound, top: rowTop + 2,
                                         height: height - 4) else { continue }
                    theme.matchMark.setFill()
                    NSBezierPath(roundedRect: rect, xRadius: 2, yRadius: 2).fill()
                    highlights.appendRect(rect)
                    if chosenMarks.line == index && chosenMarks.ranges.contains(mark.range) { outlines.append(rect) }
                }
                for match in found where match.upperBound > start && match.lowerBound < end {
                    // En una línea muy larga, casi todas quedan fuera de la vista.
                    guard let rect = box(match.lowerBound, match.upperBound, top: rowTop + 2, height: height - 4),
                          rect.intersects(dirtyRect) else { continue }
                    theme.matchMark.setFill()
                    NSBezierPath(roundedRect: rect, xRadius: 2, yRadius: 2).fill()
                    highlights.appendRect(rect)
                    if chosen.contains(match) { outlines.append(rect) }
                }
                if starts.count == 1 {
                    line.draw(at: NSPoint(x: dx, y: rowTop + style.textInset))
                } else {
                    // La línea entera, corrida y recortada: así las tabulaciones caen donde se midieron.
                    let left = row == 0 ? textLeft : x(start)
                    NSGraphicsContext.saveGraphicsState()
                    NSRect(x: left, y: rowTop, width: (isLast ? bounds.width : x(end)) - left, height: height).clip()
                    line.draw(at: NSPoint(x: dx, y: rowTop + style.textInset))
                    NSGraphicsContext.restoreGraphicsState()
                }
                // Encima de la marca, el mismo texto de un solo color.
                if !highlights.isEmpty {
                    NSGraphicsContext.saveGraphicsState()
                    highlights.addClip()
                    TextLayout(line.text, color: EditorTheme.matchInk, style: style).draw(at: NSPoint(x: dx, y: rowTop + style.textInset))
                    NSGraphicsContext.restoreGraphicsState()
                }
                for rect in outlines {
                    (isDark ? NSColor.white.withAlphaComponent(0.7) : NSColor.black.withAlphaComponent(0.4)).setStroke()
                    let outline = NSBezierPath(roundedRect: rect.insetBy(dx: -0.75, dy: -0.75), xRadius: 3, yRadius: 3)
                    outline.lineWidth = 1.5
                    outline.stroke()
                }
                if composing && index == selection.start.line,
                   let rect = box(selection.start.column, selection.start.column + marked.utf8.count,
                                  top: rowTop + height - 2, height: 1) {
                    theme.text.setFill()
                    rect.fill()
                }
                func isHere(_ column: Int) -> Bool { column >= start && column < end }
                if focused && (caretVisible || composing) {
                    theme.text.setFill()
                    for caretIndex in low..<scanned {
                        let cursor = displayedSelection(at: caretIndex).cursor
                        if inView(cursor) && isHere(view.column(cursor)) {
                            NSRect(x: x(view.column(cursor)), y: rowTop, width: 1.5, height: height).fill()
                        }
                    }
                }
                // El foco está en el campo: este cursor se dibuja igualmente y sin parpadeo.
                if let target = previewPosition, inView(target), isHere(view.column(target)) {
                    theme.text.setFill()
                    NSRect(x: x(view.column(target)), y: rowTop, width: 1.5, height: height).fill()
                }
            }
            if LineGutter.isShown {
                // Desplazado en horizontal, el canal tapa el texto que pasa por debajo.
                if scrolledX > 0 {
                    let gutter = NSRect(x: scrolledX, y: top, width: textLeft, height: whole.height)
                    theme.background.setFill()
                    gutter.fill()
                    if let currentRowTop {
                        theme.currentLine.setFill()
                        NSRect(x: scrolledX, y: currentRowTop, width: textLeft, height: height).fill()
                    }
                    tintPreview(gutter)
                }
                LineGutter.draw(number: index + 1, top: top + style.textInset, textLeft: scrolledX + textLeft,
                                font: style.font, current: inView(previewPosition ?? caret),
                                theme: theme)
                drawFoldArrow(index, top: top, theme: theme)
            }
            if !wraps && line.width > widest {
                widest = line.width
                grew = true
            }
        }
        // Cambiar el tamaño mientras se dibuja no está permitido.
        if grew { DispatchQueue.main.async { [weak self] in self?.updateSize() } }
    }

    override func becomeFirstResponder() -> Bool {
        restartBlink()
        needsDisplay = true
        return true
    }

    override func resignFirstResponder() -> Bool {
        unmarkText()
        finishTagWrap()
        blink?.invalidate()
        blink = nil
        needsDisplay = true
        return true
    }

    private func revealCaret() {
        let position = caret
        widest = max(widest, layout(visibleStart(position.line)).width)
        updateSize()
        scrollToVisible(caretRect(position).insetBy(dx: -textLeft, dy: -CodeCanvasView.inset.y))
    }

    // MARK: - Selección y edición

    func select(_ next: TextSelection, keepingX: Bool = false) {
        try? engine.select(next, in: document)
        selectionChanged(keepingX: keepingX)
    }

    func selectionChanged(keepingX: Bool = false) {
        reloadSelections()
        if !keepingX { desiredX = nil }
        restartBlink()
        needsDisplay = true
        updateSize()
        revealCaret()
        inputContext?.invalidateCharacterCoordinates()
        onStateChanged()
    }

    private func move(to position: TextPosition, extending: Bool, keepingX: Bool = false) {
        select(extending ? TextSelection(anchor: selection.anchor, cursor: position) : TextSelection(position),
               keepingX: keepingX)
    }

    /// Para ediciones que lanza otra vista, como el reemplazo de la barra de búsqueda: relee el texto y avisa
    /// del cambio aunque la operación falle a medias.
    func performEdit<T>(_ change: () throws -> T) rethrows -> T {
        defer {
            desiredX = nil
            reload()
            selectionChanged()
            onChange()
        }
        return try change()
    }

    private func edit(_ change: () throws -> Void) {
        do {
            try change()
        } catch {
            NSSound.beep()
        }
        desiredX = nil
        reload()
        selectionChanged()
        onChange()
    }

    private func previous(_ position: TextPosition) -> TextPosition {
        if position.column > 0 {
            let column = TextLayout(documentLine(position.line)).column(before: position.column)
            return TextPosition(line: position.line, column: column)
        }
        guard position.line > 0 else { return position }
        return TextPosition(line: position.line - 1, column: documentLine(position.line - 1).utf8.count)
    }

    private func next(_ position: TextPosition) -> TextPosition {
        let text = documentLine(position.line)
        if position.column < text.utf8.count {
            return TextPosition(line: position.line, column: TextLayout(text).column(after: position.column))
        }
        guard position.line + 1 < lineCount else { return position }
        return TextPosition(line: position.line + 1, column: 0)
    }

    private func previousWord(_ position: TextPosition) -> TextPosition {
        if position.column == 0 { return previous(position) }
        let column = TextLayout(documentLine(position.line)).wordStart(before: position.column)
        return TextPosition(line: position.line, column: column)
    }

    private func nextWord(_ position: TextPosition) -> TextPosition {
        let text = documentLine(position.line)
        if position.column >= text.utf8.count { return next(position) }
        return TextPosition(line: position.line, column: TextLayout(text).wordEnd(after: position.column))
    }

    private func lineStart(_ position: TextPosition) -> TextPosition {
        TextPosition(line: position.line, column: 0)
    }

    private func lineEnd(_ position: TextPosition) -> TextPosition {
        TextPosition(line: position.line, column: documentLine(position.line).utf8.count)
    }

    private var documentStart: TextPosition { TextPosition(line: 0, column: 0) }
    private var documentEnd: TextPosition {
        lineEnd(TextPosition(line: lineCount - 1, column: 0))
    }

    private func moveVertically(by rows: Int, extending: Bool) {
        let cursor = selection.cursor
        let from = place(cursor)
        let x = desiredX ?? from.x
        let row = from.row + rows
        let target: TextPosition
        if row < 0 {
            target = documentStart
        } else if row >= rowCount {
            target = documentEnd
        } else {
            target = position(row: row, x: x)
        }
        move(to: target, extending: extending, keepingX: true)
        desiredX = x
    }

    private var pageLines: Int {
        max(1, Int(visibleRect.height / style.lineHeight) - 1)
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        // Un atajo del menú actúa sobre el documento ya cerrado el envoltorio.
        if event.modifierFlags.contains(.command) || event.modifierFlags.contains(.control) { finishTagWrap() }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        onUserInput?()
        interpretKeyEvents([event])
    }

    override func doCommand(by selector: Selector) {
        if tagName != nil && tagWrapCommand(selector) { return }
        let cursor = selection.cursor
        let extending = NSStringFromSelector(selector).hasSuffix("AndModifySelection:")
        let name = NSStringFromSelector(selector).replacingOccurrences(of: "AndModifySelection:", with: ":")

        switch name {
        case "moveLeft:", "moveBackward:":
            move(to: !extending && !selection.isEmpty ? selection.start
                    : engine.skipFold(previous(cursor), forward: false, in: document), extending: extending)
        case "moveRight:", "moveForward:":
            move(to: !extending && !selection.isEmpty ? selection.end
                    : engine.skipFold(next(cursor), forward: true, in: document), extending: extending)
        case "moveUp:": moveVertically(by: -1, extending: extending)
        case "moveDown:": moveVertically(by: 1, extending: extending)
        case "pageUp:", "scrollPageUp:": moveVertically(by: -pageLines, extending: extending)
        case "pageDown:", "scrollPageDown:": moveVertically(by: pageLines, extending: extending)
        case "moveWordLeft:", "moveWordBackward:": move(to: engine.skipFold(previousWord(cursor), forward: false, in: document), extending: extending)
        case "moveWordRight:", "moveWordForward:": move(to: engine.skipFold(nextWord(cursor), forward: true, in: document), extending: extending)
        case "moveToBeginningOfLine:", "moveToLeftEndOfLine:", "moveToBeginningOfParagraph:":
            move(to: lineStart(TextPosition(line: visibleStart(cursor.line),
                                            column: visibleStart(cursor.line) == cursor.line ? cursor.column : 0)),
                 extending: extending)
        case "moveToEndOfLine:", "moveToRightEndOfLine:", "moveToEndOfParagraph:":
            move(to: lineEnd(visibleEnd(cursor)), extending: extending)
        case "moveToBeginningOfDocument:", "scrollToBeginningOfDocument:":
            move(to: documentStart, extending: extending)
        case "moveToEndOfDocument:", "scrollToEndOfDocument:":
            move(to: documentEnd, extending: extending)
        case "deleteBackward:":
            edit { _ = try engine.erase(to: selections.map { previous($0.cursor) },
                                        in: document, backward: true) }
        case "deleteForward:":
            edit { _ = try engine.erase(to: selections.map { next($0.cursor) },
                                        in: document, backward: false) }
        case "deleteWordBackward:": edit { try engine.erase(backward: true, word: true, in: document) }
        case "deleteWordForward:": edit { try engine.erase(backward: false, word: true, in: document) }
        case "deleteToBeginningOfLine:":
            edit { _ = try engine.erase(to: selections.map { lineStart($0.cursor) },
                                        in: document, backward: true) }
        case "insertNewline:": edit { _ = try engine.newline(in: document) }
        case "insertTab:":
            // Como en Sublime Text: con una abreviatura válida antes del cursor, Tab la expande; si no, sangra.
            if !expandEmmet() { edit { _ = try engine.indent(in: document, unindent: false) } }
        case "insertBacktab:":
            edit { _ = try engine.indent(in: document, unindent: true) }
        case "cancelOperation:":
            if let onEscape = onEscape, !composing { return onEscape() }
            // Escape con la paleta abierta solo la cierra: no toca el cursor ni la selección.
            if dismissPalette() { return }
            if composing {
                marked = ""
                inputContext?.discardMarkedText()
                reload()
            }
            if (try? engine.keepPrimary(in: document)) == true { selectionChanged() } else { _ = dismissFind() }
        default: break
        }
    }

    // MARK: - Plegado

    /// La flecha va entre el número y el texto: la de lo plegado, siempre; las demás, con el ratón en el margen.
    private func drawFoldArrow(_ line: Int, top: CGFloat, theme: EditorTheme) {
        // Componiendo, las columnas del motor solo valen antes de la línea que se escribe.
        guard !isPreview, !(composing && line >= selection.start.line) else { return }
        // «foldState» busca la pareja: solo se pregunta con el ratón en el margen.
        let folded = engine.isFolded(line, in: document)
        guard folded || (gutterHovered && engine.foldState(line, in: document) == 1) else { return }
        let x = scrolledX + textLeft - LineGutter.trailing / 2
        let y = top + style.lineHeight / 2
        let path = NSBezierPath()
        if folded {
            path.move(to: NSPoint(x: x - 2.5, y: y - 4))
            path.line(to: NSPoint(x: x + 3.5, y: y))
            path.line(to: NSPoint(x: x - 2.5, y: y + 4))
        } else {
            path.move(to: NSPoint(x: x - 4, y: y - 2.5))
            path.line(to: NSPoint(x: x + 4, y: y - 2.5))
            path.line(to: NSPoint(x: x, y: y + 3.5))
        }
        path.close()
        (folded ? theme.text : theme.gutterText).setFill()
        path.fill()
    }

    /// Tras plegar o abrir sin mover el cursor: no se desplaza la vista hasta él.
    private func foldsChanged() {
        reload()
        inputContext?.invalidateCharacterCoordinates()
    }

    private func line(atRow row: Int) -> Int {
        currentRows()?.at(row).line ?? min(max(row, 0), displayLineCount - 1)
    }

    /// Un clic en la flecha del margen o en un marcador. false si no cayó en ninguno.
    private func clickFold(_ point: NSPoint) -> Bool {
        let row = Int(floor((point.y - CodeCanvasView.inset.y) / style.lineHeight))
        guard row >= 0, row < rowCount else { return false }
        let start = line(atRow: row)
        if LineGutter.isShown && point.x - scrolledX < textLeft {
            guard !isPreview, point.x - scrolledX >= textLeft - LineGutter.trailing, firstRow(start) == row,
                  engine.toggleFold(start, in: document) else { return false }
            foldsChanged()
            return true
        }
        guard let (view, marker) = marker(at: point) else { return false }
        let target = view.position(marker.column)
        engine.unfold(marker.anchor, in: document)
        foldsChanged()
        select(TextSelection(target))
        return true
    }

    /// El marcador de pliegue bajo un punto del texto.
    private func marker(at point: NSPoint) -> (ViewLine, ViewLine.Marker)? {
        let row = Int(floor((point.y - CodeCanvasView.inset.y) / style.lineHeight))
        guard row >= 0, row < rowCount else { return nil }
        let start = line(atRow: row)
        let view = viewLine(start)
        guard !view.markers.isEmpty else { return nil }
        let shaped = layout(view)
        let starts = breaks(start, shaped)
        let index = min(row - firstRow(start), starts.count - 1)
        let x = point.x - textLeft - shift(index, starts, shaped)
        let found = view.markers.first {
            $0.column >= starts[index] && x >= shaped.x(column: $0.column) && x <= shaped.x(column: $0.column + $0.length)
        }
        return found.map { (view, $0) }
    }

    /// Mano donde un clic pliega o despliega, flecha en el resto del margen y cursor de texto en el código.
    func pointerShape(at point: NSPoint) -> NSCursor {
        guard LineGutter.isShown && point.x - scrolledX < textLeft else {
            return marker(at: point) != nil ? .pointingHand : .iBeam
        }
        let row = Int(floor((point.y - CodeCanvasView.inset.y) / style.lineHeight))
        guard !isPreview, point.x - scrolledX >= textLeft - LineGutter.trailing, row >= 0, row < rowCount else { return .arrow }
        let start = line(atRow: row)
        return firstRow(start) == row && engine.foldState(start, in: document) != 0 ? .pointingHand : .arrow
    }

    private func updatePointer(_ event: NSEvent) {
        // El área de seguimiento también avisa con la paleta u otra vista encima.
        guard window?.contentView?.hitTest(event.locationInWindow) === self else { return }
        pointerShape(at: convert(event.locationInWindow, from: nil)).set()
    }

    override func cursorUpdate(with event: NSEvent) {
        updatePointer(event)
    }

    @objc func foldBlock(_ sender: Any?) {
        guard !isPreview, window?.firstResponder === self, !composing, engine.foldAtCursor(in: document) else { return }
        foldsChanged()
        selectionChanged()
    }

    @objc func unfoldBlock(_ sender: Any?) {
        guard window?.firstResponder === self, !composing, engine.unfoldAtCursor(in: document) else { return }
        foldsChanged()
        selectionChanged()
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .cursorUpdate,
                                                              .activeInKeyWindow,
                                                              .inVisibleRect], owner: self, userInfo: nil))
    }

    private func hover(_ inside: Bool) {
        guard inside != gutterHovered else { return }
        gutterHovered = inside
        needsDisplay = true
    }

    override func mouseMoved(with event: NSEvent) {
        super.mouseMoved(with: event)
        let local = convert(event.locationInWindow, from: nil)
        hover(LineGutter.isShown && local.x - scrolledX < textLeft)
        updatePointer(event)
    }

    override func mouseExited(with event: NSEvent) {
        hover(false)
    }

    // MARK: - Ratón

    override func mouseDown(with event: NSEvent) {
        onUserInput?()
        // El clic cae donde se ve: la vista previa se descarta sin devolver el desplazamiento.
        endPreview(restoringScroll: false)
        finishTagWrap()
        _ = dismissPalette()
        window?.makeFirstResponder(self)
        if composing {
            unmarkText()
            inputContext?.discardMarkedText()
        }
        let local = convert(event.locationInWindow, from: nil)
        if clickFold(local) {
            dragSelecting = false
            return
        }
        // Un clic en el canal solo da el foco: no mueve el cursor.
        if LineGutter.isShown && local.x - scrolledX < textLeft - LineGutter.trailing / 2 { return }
        let hit = position(at: local)
        dragSelecting = !event.modifierFlags.contains(.command)
        if !dragSelecting {
            if (try? engine.toggleCaret(hit, in: document)) == true { selectionChanged() }
            return
        }
        switch event.clickCount {
        case 2:
            let word = TextLayout(documentLine(hit.line)).word(at: hit.column)
            select(TextSelection(anchor: TextPosition(line: hit.line, column: word.start),
                                 cursor: TextPosition(line: hit.line, column: word.end)))
        case 3:
            select(TextSelection(anchor: lineStart(TextPosition(line: visibleStart(hit.line), column: 0)),
                                 cursor: next(lineEnd(visibleEnd(hit)))))
        default:
            move(to: hit, extending: event.modifierFlags.contains(.shift))
        }
    }

    override func mouseDragged(with event: NSEvent) {
        guard dragSelecting else { return }
        autoscroll(with: event)
        move(to: position(at: convert(event.locationInWindow, from: nil)), extending: true)
    }

    // MARK: - Menú Edición

    /// Expande con Emmet la abreviatura antes de cada cursor. false, sin cambiar nada, si ninguna se reconoce.
    private func expandEmmet() -> Bool {
        guard !composing else { return false }
        let language = (try? engine.info(of: document))?.language ?? ""
        let indent = indentation.insertSpaces ? String(repeating: " ", count: indentation.tabSize) : "\t"
        guard (try? engine.expandAbbreviation(language: language, indent: indent, in: document)) == true else {
            return false
        }
        desiredX = nil
        reload()
        selectionChanged()
        onChange()
        return true
    }

    @objc func expandAbbreviation(_ sender: Any?) {
        guard window?.firstResponder === self else { return }
        if !expandEmmet() { NSSound.beep() }
    }

    @objc func selectNextOccurrence(_ sender: Any?) {
        guard window?.firstResponder === self, !composing else { return }
        if (try? engine.selectNext(in: document)) == true { selectionChanged() }
    }

    // MARK: - Envolver con…

    /// El nombre que se está escribiendo para envolver con una etiqueta.
    private var tagName: String?
    private var surroundPopover: NSPopover?
    private var menuObserver: NSObjectProtocol?
    private static var lastAbbreviation = ""

    @objc func surround(_ sender: Any?) {
        guard window?.firstResponder === self, !composing, (try? engine.canWrap(in: document)) == true else {
            NSSound.beep()
            return
        }
        let menu = NSMenu()
        for (title, action, key) in [(localized("Tag"), #selector(surroundWithTag(_:)), "t"),
                                     (localized("Emmet"), #selector(surroundWithEmmet(_:)), "e")] {
            let item = menu.addItem(withTitle: title, action: action, keyEquivalent: key)
            item.keyEquivalentModifierMask = []
            item.target = self
        }
        let start = caretRect(selection.start)
        menu.popUp(positioning: nil, at: NSPoint(x: start.minX, y: start.maxY + 2), in: self)
    }

    @objc func surroundWithTag(_ sender: Any?) {
        guard (try? engine.beginTagWrap(in: document)) == true else { return }
        tagName = ""
        // Elegir en la barra de menús no quita el foco a la vista: se cierra al abrirla.
        menuObserver = NotificationCenter.default.addObserver(
            forName: NSMenu.didBeginTrackingNotification, object: NSApp.mainMenu, queue: nil
        ) { [weak self] _ in self?.finishTagWrap() }
        refreshAfterWrap()
    }

    private func typeTagName(_ text: String) {
        guard let name = tagName else { return }
        // Tras el nombre se pueden escribir atributos.
        let allowed = text.allSatisfy { !"<>".contains($0) && !$0.isNewline }
        guard allowed else {
            NSSound.beep()
            return
        }
        showTagName(name + text)
    }

    private func showTagName(_ name: String) {
        tagName = name
        try? engine.setTagWrapName(name, in: document)
        refreshAfterWrap()
    }

    /// Devuelve false si la orden debe seguir su curso tras cerrar el envoltorio.
    private func tagWrapCommand(_ selector: Selector) -> Bool {
        switch NSStringFromSelector(selector) {
        case "deleteBackward:":
            showTagName(String((tagName ?? "").dropLast()))
        case "insertNewline:", "insertTab:":
            if (try? engine.commitTagWrap(in: document)) == .ok { endTagWrap() } else { NSSound.beep() }
        case "cancelOperation:":
            try? engine.cancelTagWrap(in: document)
            endTagWrap()
        default:
            finishTagWrap()
            return false
        }
        return true
    }

    /// Cierra lo que esté abierto: lo aplica si el nombre sirve y, si no, lo cancela.
    func finishTagWrap() {
        guard tagName != nil else { return }
        if (try? engine.commitTagWrap(in: document)) != .ok { try? engine.cancelTagWrap(in: document) }
        endTagWrap()
    }

    private func endTagWrap() {
        tagName = nil
        if let menuObserver { NotificationCenter.default.removeObserver(menuObserver) }
        menuObserver = nil
        refreshAfterWrap()
    }

    private func refreshAfterWrap() {
        desiredX = nil
        reload()
        selectionChanged()
        onChange()
    }

    @objc func surroundWithEmmet(_ sender: Any?) {
        guard let window else { return }
        let popover = NSPopover()
        popover.behavior = .transient
        let close = { [weak self, weak popover] in
            popover?.close()
            if let self { window.makeFirstResponder(self) }
        }
        let original = selection
        popover.contentViewController = SurroundField(
            initial: CodeCanvasView.lastAbbreviation,
            check: { [weak self] in
                guard let self else { return .unavailable }
                return (try? self.engine.checkWrap($0, in: self.document)) ?? .unavailable
            },
            accept: { [weak self] abbreviation in
                close()
                // Si el documento o la selección cambiaron, no se envuelve otra cosa.
                guard let self, self.selection == original else { return }
                CodeCanvasView.lastAbbreviation = abbreviation
                self.edit { _ = try self.engine.wrap(abbreviation, in: self.document) }
            },
            cancel: close)
        surroundPopover = popover
        let start = caretRect(selection.start)
        let end = caretRect(selection.end)
        popover.show(relativeTo: start.union(end), of: self, preferredEdge: .maxY)
    }

    @objc func jumpToMatchingPair(_ sender: Any?) {
        guard window?.firstResponder === self, !composing else { return }
        if (try? engine.jumpToMatchingPair(in: document)) == true { selectionChanged() }
    }

    func changeTextSize(_ size: CGFloat) {
        style = TextLayout.Style(size: min(32, max(8, size)), tabSize: indentation.tabSize)
        widest = 0
        rowMap?.reset()
        reload()
        revealCaret()
        inputContext?.invalidateCharacterCoordinates()
    }

    @objc private func gutterChanged() {
        reload()
        inputContext?.invalidateCharacterCoordinates()
    }

    @objc func toggleLineNumbers(_ sender: Any?) { LineGutter.isShown.toggle() }

    @objc func toggleWordWrap(_ sender: Any?) {
        finishTagWrap()
        wraps.toggle()
        inputContext?.invalidateCharacterCoordinates()
    }

    /// Lo que muestra la barra de estado. La columna cuenta las tabulaciones hasta su siguiente parada.
    func statusState() -> StatusBar.State {
        let cursor = selection.cursor
        var column = 0
        for byte in documentLine(cursor.line).utf8.prefix(cursor.column) {
            if byte == 0x09 { column += indentation.tabSize - column % indentation.tabSize }
            else if byte & 0xC0 != 0x80 { column += 1 }
        }
        var state = StatusBar.State(line: cursor.line + 1, column: column + 1)
        if !selection.isEmpty,
           let start = try? engine.utf16(selection.start, in: document),
           let end = try? engine.utf16(selection.end, in: document) {
            state.selected = end - start
        }
        state.zoomPercent = Int((style.font.pointSize / TextLayout.standard.font.pointSize * 100).rounded())
        let width = indentation.tabSize
        state.indentation = indentation.insertSpaces ? localized("Spaces: %ld", width) : localized("Tab Width: %ld", width)
        let info = try? engine.info(of: document)
        switch info?.language {
        case "cpp": state.language = "C++"
        case "html": state.language = "HTML"
        case "css": state.language = "CSS"
        case "js": state.language = "JavaScript"
        case "json": state.language = "JSON"
        case "php": state.language = "PHP"
        case "c": state.language = "C"
        default: state.language = localized("Plain Text")
        }
        state.lineEnding = (info?.lineEnding ?? .lf).shortName
        let name = engine.encodings.first { $0.id == info?.encoding }?.shortName ?? "UTF-8"
        state.encoding = info?.bom == true ? name + " BOM" : name
        return state
    }

    // MARK: - Menú Visualización › Sangría

    private func changeIndentation(_ change: (inout Engine.Indentation) -> Void) {
        var next = indentation
        change(&next)
        do { try engine.setIndentation(next, in: document) } catch { NSSound.beep() }
        reload()
        revealCaret()
        inputContext?.invalidateCharacterCoordinates()
    }

    /// La sangría del documento, para los menús que se llenan al abrirse.
    var currentIndentation: Engine.Indentation { indentation }

    func applyTabSize(_ size: Int) {
        changeIndentation { $0.tabSize = size }
    }

    @objc func toggleIndentWithSpaces(_ sender: Any?) {
        changeIndentation { $0.insertSpaces.toggle() }
    }

    /// El ancho viene en la etiqueta del elemento de menú.
    @objc func setTabSize(_ sender: NSMenuItem) {
        applyTabSize(sender.tag)
    }

    @objc func guessIndentation(_ sender: Any?) {
        _ = try? engine.detectIndentation(in: document)
        changeIndentation { _ in }
    }

    @objc func convertIndentationToSpaces(_ sender: Any?) {
        edit { _ = try engine.convertIndentation(toSpaces: true, in: document) }
    }

    @objc func convertIndentationToTabs(_ sender: Any?) {
        edit { _ = try engine.convertIndentation(toSpaces: false, in: document) }
    }

    @objc func zoomIn(_ sender: Any?) { changeTextSize(style.font.pointSize + 2) }
    @objc func zoomOut(_ sender: Any?) { changeTextSize(style.font.pointSize - 2) }
    @objc func resetZoom(_ sender: Any?) { changeTextSize(TextLayout.standard.font.pointSize) }

    /// Acompaña en el portapapeles a lo copiado sin selección: líneas enteras, que se pegan encima.
    private static let wholeLines = NSPasteboard.PasteboardType("io.github.edgarjaviertec.codeeditor.lines")

    @objc func copy(_ sender: Any?) {
        let lines = (try? engine.lineClipboardText(in: document)) ?? ""
        guard let text = lines.isEmpty ? try? engine.clipboardText(in: document) : lines, !text.isEmpty
        else { return }
        pasteboard.clearContents()
        pasteboard.setString(text, forType: .string)
        if !lines.isEmpty { pasteboard.setString("1", forType: CodeCanvasView.wholeLines) }
    }

    @objc func cut(_ sender: Any?) {
        copy(sender)
        if selections.contains(where: { !$0.isEmpty }) {
            edit { try engine.insert("", in: document) }
        } else {
            edit { _ = try engine.eraseLines(in: document) }
        }
    }

    @objc func paste(_ sender: Any?) {
        guard let text = pasteboard.string(forType: .string), !text.isEmpty else { return }
        let lines = pasteboard.string(forType: CodeCanvasView.wholeLines) != nil
        unmarkText()
        edit {
            if lines {
                _ = try engine.pasteLines(text, in: document)
            } else {
                try engine.insert(text, in: document)
            }
        }
    }

    @objc override func selectAll(_ sender: Any?) {
        unmarkText()
        select(TextSelection(anchor: documentStart, cursor: documentEnd))
    }

    @objc func undo(_ sender: Any?) {
        unmarkText()
        edit { try engine.undo(in: document) }
    }

    @objc func redo(_ sender: Any?) {
        unmarkText()
        edit { try engine.redo(in: document) }
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(foldBlock(_:)) || item.action == #selector(unfoldBlock(_:)) { return !composing }
        if item.action == #selector(toggleWordWrap(_:)) { item.state = wraps ? .on : .off }
        switch item.action {
        case #selector(paste(_:)): return pasteboard.string(forType: .string) != nil
        case #selector(surround(_:)): return (try? engine.canWrap(in: document)) == true
        case #selector(toggleIndentWithSpaces(_:)):
            item.state = indentation.insertSpaces ? .on : .off
            return true
        case #selector(setTabSize(_:)):
            item.state = indentation.tabSize == item.tag ? .on : .off
            return true
        case #selector(toggleLineNumbers(_:)):
            item.state = LineGutter.isShown ? .on : .off
            return true
        default: return true
        }
    }

    // MARK: - NSTextInputClient

    private func offset(_ position: TextPosition) -> Int {
        (try? engine.utf16(position, in: document)) ?? 0
    }

    /// Los índices que ve el método de entrada incluyen la composición en curso.
    private func textRange(_ range: NSRange) -> TextSelection? {
        guard range.location != NSNotFound,
              let start = try? engine.position(utf16: range.location, in: document),
              let end = try? engine.position(utf16: NSMaxRange(range), in: document) else { return nil }
        return TextSelection(anchor: start, cursor: end)
    }

    private func plain(_ string: Any) -> String {
        (string as? NSAttributedString)?.string ?? string as? String ?? ""
    }

    func insertText(_ string: Any, replacementRange: NSRange) {
        let text = plain(string)
        if tagName != nil {
            marked = ""
            typeTagName(text)
            return
        }
        // Con composición, lo confirmado ocupa su sitio, que es el de la selección.
        if !composing, let range = textRange(replacementRange),
           range.start != selection.start || range.end != selection.end {
            try? engine.select(range, in: document)
        }
        // Lo que confirma una composición se conserva tal cual; solo la tecla puede emparejar, quitar sangría o
        // cerrar etiquetas.
        let typed = !composing && !text.isEmpty
        marked = ""
        edit {
            if typed { try engine.type(text, in: document) } else { try engine.insert(text, in: document) }
        }
    }

    func setMarkedText(_ string: Any, selectedRange: NSRange, replacementRange: NSRange) {
        if !composing, let range = textRange(replacementRange),
           range.start != selection.start || range.end != selection.end {
            select(range)
        }
        if !composing && engine.hasFolds(in: document) {
            for marker in viewLine(visibleStart(selection.start.line)).markers {
                engine.unfold(marker.anchor, in: document)
            }
        }
        marked = plain(string)
        markedSelection = selectedRange.location == NSNotFound
            ? NSRange(location: marked.utf16.count, length: 0) : selectedRange
        updateSize()
        needsDisplay = true
        revealCaret()
    }

    func unmarkText() {
        guard composing else { return }
        let text = marked
        marked = ""
        edit { try engine.insert(text, in: document) }
    }

    func hasMarkedText() -> Bool { composing }

    func markedRange() -> NSRange {
        composing ? NSRange(location: offset(selection.start), length: marked.utf16.count)
                  : NSRange(location: NSNotFound, length: 0)
    }

    func selectedRange() -> NSRange {
        let start = offset(selection.start)
        if composing {
            return NSRange(location: start + markedSelection.location, length: markedSelection.length)
        }
        return NSRange(location: start, length: offset(selection.end) - start)
    }

    private var textLength: Int {
        let end = offset(documentEnd)
        return composing ? end - (offset(selection.end) - offset(selection.start)) + marked.utf16.count : end
    }

    /// La posición en lo que se ve de un índice UTF-16 del texto con la composición.
    private func displayPosition(_ index: Int) -> TextPosition {
        let at = { (offset: Int) in
            (try? self.engine.position(utf16: offset, in: self.document)) ?? self.documentStart
        }
        guard composing else { return at(index) }
        let start = offset(selection.start)
        let length = marked.utf16.count
        if index <= start { return at(index) }
        if index <= start + length {
            let inside = TextLayout(marked).column(utf16: index - start)
            return TextPosition(line: selection.start.line, column: selection.start.column + inside)
        }
        // Detrás de la composición: se traduce al texto del motor y se vuelve a situar.
        var position = at(index - length + offset(selection.end) - start)
        if position.line == selection.end.line {
            position.column += selection.start.column + marked.utf8.count - selection.end.column
        }
        position.line -= selection.end.line - selection.start.line
        return position
    }

    func attributedSubstring(forProposedRange range: NSRange,
                             actualRange: NSRangePointer?) -> NSAttributedString? {
        let length = textLength
        guard range.location != NSNotFound, range.location <= length else { return nil }
        let start = displayPosition(range.location)
        let end = displayPosition(range.location + min(range.length, length - range.location))
        var lines = displayLines(start.line..<end.line + 1)
        guard !lines.isEmpty else { return nil }
        lines[lines.count - 1] = String(decoding: lines[lines.count - 1].utf8.prefix(end.column), as: UTF8.self)
        lines[0] = String(decoding: lines[0].utf8.dropFirst(start.column), as: UTF8.self)
        let text = lines.joined(separator: "\n")
        actualRange?.pointee = NSRange(location: composing ? range.location : offset(start),
                                       length: text.utf16.count)
        return TextLayout(text, style: style, darkAppearance: isDark).attributed
    }

    func validAttributesForMarkedText() -> [NSAttributedString.Key] {
        []
    }

    func firstRect(forCharacterRange range: NSRange, actualRange: NSRangePointer?) -> NSRect {
        guard let window = window, range.location != NSNotFound else { return .zero }
        let start = displayPosition(range.location)
        var end = displayPosition(NSMaxRange(range))
        // Solo la primera línea del rango.
        if end.line != start.line { end = TextPosition(line: start.line, column: documentLine(start.line).utf8.count) }
        var rect = caretRect(start)
        rect.size.width = max(rect.width, point(of: end).x - rect.minX)
        actualRange?.pointee = range
        return window.convertToScreen(convert(rect, to: nil))
    }

    func characterIndex(for point: NSPoint) -> Int {
        guard let window = window else { return NSNotFound }
        let local = convert(window.convertPoint(fromScreen: point), from: nil)
        let hit = position(at: local)
        guard composing else { return offset(hit) }
        let start = selection.start
        if hit.line < start.line || (hit.line == start.line && hit.column <= start.column) { return offset(hit) }
        if hit.line == start.line && hit.column <= start.column + marked.utf8.count {
            let inside = TextLayout(marked).utf16(column: hit.column - start.column)
            return offset(start) + inside
        }
        return offset(start) + marked.utf16.count
    }

    // MARK: - Archivos arrastrados

    private func files(_ info: NSDraggingInfo) -> [URL] {
        let options: [NSPasteboard.ReadingOptionKey: Any] = [.urlReadingFileURLsOnly: true]
        return info.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: options) as? [URL] ?? []
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        files(sender).isEmpty ? [] : .copy
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        let urls = files(sender)
        openDropped(urls)
        return !urls.isEmpty
    }
}
