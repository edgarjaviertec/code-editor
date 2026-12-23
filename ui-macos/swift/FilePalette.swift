import AppKit

struct FileMatch {
    let url: URL
    let relative: String
    var name: String { url.lastPathComponent }
}

/// Rutas de bytes del motor a URL, sin pasar por texto: un nombre no tiene por qué ser UTF-8 válido.
func fileURL(_ path: Data) -> URL {
    path.withUnsafeBytes { buffer in
        var bytes = buffer.bindMemory(to: CChar.self).map { $0 }
        bytes.append(0)
        return URL(fileURLWithFileSystemRepresentation: bytes, isDirectory: false, relativeTo: nil)
    }
}

/// Índice de nombres de archivo de las raíces de una ventana. El motor solo se toca desde su
/// cola serial; los resultados vuelven al hilo principal ya copiados.
final class FileIndexer {
    /// Revisión de las raíces con que se creó: si cambia, el índice está viejo.
    let revision: UInt64
    private(set) var isComplete = false
    var onResults: (([FileMatch], Bool) -> Void)?
    private let queue = DispatchQueue(label: "code-editor.file-index", qos: .userInitiated)
    // Solo se tocan en la cola.
    private var handle: OpaquePointer?
    private var finished = false
    // Los lee la cola y los escribe el hilo principal.
    private let lock = NSLock()
    private var query = ""
    private var token = 0
    private var active = false

    static let limit = 100
    /// Carpetas por tramo: lo bastante pequeño para atender pronto la última consulta.
    static let directoriesPerStep = 32

    /// Captura las raíces en el hilo principal, que es el que usa el espacio de trabajo.
    init?(workspace: OpaquePointer, revision: UInt64) {
        guard let created = ce_index_create(workspace) else { return nil }
        handle = created
        self.revision = revision
    }

    deinit {
        // Puede quedar un tramo en vuelo: se libera detrás de él, en su misma cola.
        let doomed = handle
        queue.async { ce_index_destroy(doomed) }
    }

    /// Empieza o continúa el recorrido y publica resultados de `query` en cada tramo.
    func resume(query: String) {
        lock.lock()
        self.query = query
        token += 1
        active = true
        lock.unlock()
        step()
    }

    /// Detiene los tramos futuros y descarta lo que aún no se entregó. Conserva el índice.
    func pause() {
        lock.lock()
        active = false
        token += 1
        lock.unlock()
    }

    func search(_ text: String) {
        lock.lock()
        query = text
        token += 1
        let mine = token
        lock.unlock()
        queue.async { [self] in
            let found = topMatches(text)
            DispatchQueue.main.async { [self] in deliver(found, token: mine) }
        }
    }

    private func step() {
        queue.async { [self] in
            if !finished {
                var complete: Int32 = 0
                _ = ce_index_advance(handle, FileIndexer.directoriesPerStep, &complete)
                finished = complete != 0
            }
            lock.lock()
            let (text, mine) = (query, token)
            lock.unlock()
            let found = topMatches(text)
            let done = finished
            DispatchQueue.main.async { [self] in
                isComplete = done
                deliver(found, token: mine)
                lock.lock()
                let again = active
                lock.unlock()
                if again && !done { step() }
            }
        }
    }

    private func deliver(_ found: [FileMatch], token mine: Int) {
        lock.lock()
        let current = token == mine && active
        lock.unlock()
        if current { onResults?(found, isComplete) }
    }

    /// Solo en la cola. Copia los resultados antes de que el motor pueda cambiarlos.
    private func topMatches(_ text: String) -> [FileMatch] {
        var hits = [CEHit](repeating: CEHit(), count: FileIndexer.limit)
        var count = 0
        let code = Array(text.utf8).withUnsafeBufferPointer { bytes in
            hits.withUnsafeMutableBufferPointer { out in
                ce_index_top(handle, CEBytes(data: bytes.baseAddress, size: bytes.count),
                             out.baseAddress, out.count, &count)
            }
        }
        guard code == Int32(CE_OK) else { return [] }
        return hits.prefix(count).map { hit in
            FileMatch(url: fileURL(Data(bytes: hit.path.data, count: hit.path.size)),
                      relative: String(decoding: UnsafeBufferPointer(start: hit.relative.data, count: hit.relative.size),
                                       as: UTF8.self))
        }
    }
}

/// La selección como la de Spotlight: color de selección del sistema, esquinas redondeadas y separada de los bordes.
private final class PaletteRowView: NSTableRowView {
    /// 9 y no 8: el borde de 1 px del panel ocupa uno, y a la vista quedan 8.
    static let sideInset: CGFloat = 9
    override func drawSelection(in dirtyRect: NSRect) {
        guard isSelected else { return }
        NSColor.selectedContentBackgroundColor.setFill()
        NSBezierPath(roundedRect: bounds.insetBy(dx: PaletteRowView.sideInset, dy: 1), xRadius: 5, yRadius: 5).fill()
    }
}

/// Una etiqueta centrada en vertical: la de una celda se dibuja pegada arriba.
private final class PaletteCellView: NSView {
    let label = NSTextField(labelWithString: "")
    /// Selección (9) más aire hasta el texto (10).
    static let inset: CGFloat = 19

    override init(frame: NSRect) {
        super.init(frame: frame)
        label.lineBreakMode = .byTruncatingMiddle
        addSubview(label)
    }

    required init?(coder: NSCoder) { fatalError("La celda se crea solo desde código") }

    override func layout() {
        super.layout()
        let height = label.intrinsicContentSize.height
        let width = max(0, bounds.width - 2 * PaletteCellView.inset)
        label.frame = NSRect(x: PaletteCellView.inset, y: ((bounds.height - height) / 2).rounded(),
                             width: width, height: height)
    }
}

/// Goto Anything: un campo y una lista de archivos de las carpetas de la ventana.
final class FilePalette: NSVisualEffectView, NSSearchFieldDelegate, NSTableViewDataSource, NSTableViewDelegate {
    var project: ProjectWorkspace?
    var openFile: ((URL) -> Void)?
    var addFolder: (() -> Void)?
    /// El texto elegido en el documento, si es de una sola línea.
    var selectedText: (() -> String?)?
    var openMatch: ((ContentMatch, String) -> Void)?
    /// Se busca dentro de los archivos en vez de por su nombre.
    private(set) var isContentMode = false
    private(set) var contentMatches: [ContentMatch] = []
    private var contentSearch: ContentSearch?
    private var contentRevision: UInt64 = 0
    /// Las filas son de una consulta anterior: se ven, pero no se pueden abrir.
    private var isStale = false
    /// Aviso que acompaña al recuento hasta que cambia la consulta.
    private var notice: String?
    /// La fila a la que volver si la búsqueda la encuentra y el usuario no se ha movido.
    private var wanted: (url: URL, line: Int)?
    let controls = ContentControls()
    let preview = ContentPreviewView(frame: .zero)
    /// El documento abierto con ese archivo, si lo hay.
    var openSource: ((URL) -> PreviewSource?)?
    /// El último archivo leído para la vista previa: moverse dentro de él no vuelve a leer.
    private var previewCache: (url: URL, source: PreviewSource)?
    private var pendingPreview: DispatchWorkItem?
    private var previewToken = 0
    private static let previewDelay: TimeInterval = 0.08
    private static let filterHeight: CGFloat = 28
    private static let previewLines = 7
    private static let shortPreviewLines = 3
    private let title = NSTextField(labelWithString: localized("Find in Files"))
    private let clear = ClearButton(frame: .zero)
    private weak var canvas: CodeCanvasView?
    private let field = NSSearchField()
    private let status = NSTextField(labelWithString: "")
    private let scroll = NSScrollView()
    private let table = NSTableView()
    /// Lo que muestra la lista, de mejor a peor.
    private(set) var matches: [FileMatch] = []
    private var offersFolder = false
    private var shownSelection: [Int] = []
    private var indexer: FileIndexer?
    private var pendingQuery: DispatchWorkItem?
    /// El campo pide una línea, «25:10» o «:25:10», y no hay lista.
    private(set) var isLineMode = false
    /// Abierta como «Ir a línea»: borrar el «:» no la convierte en la paleta de archivos.
    private var lineOnly = false
    private var lineQuery = ""
    /// «línea:columna» del cursor con que se abrió «Ir a línea»; dejarla igual no mueve nada.
    private var currentLine = ""
    var query: String { field.stringValue }
    var statusText: String { status.stringValue }
    var querySelection: NSRange? { field.currentEditor()?.selectedRange }
    /// Por qué no vale lo escrito; vacío si vale o está a medias.
    private(set) var lineError = ""

    /// Del borde del panel al campo, medidos a la vista: el borde del campo queda alineado con la selección.
    private static let marginX: CGFloat = 8
    private static let marginY: CGFloat = 8
    private static let fieldHeight: CGFloat = 28
    private static let statusHeight: CGFloat = 24
    private static let rowHeight: CGFloat = 26
    /// Del campo a la lista, y aire dentro de la lista arriba de la primera fila y debajo de la última.
    /// Del campo a la selección hay 8: 0 de separación, 6 de aire en la lista, 1 de la fila y 1 del borde del campo.
    private static let listGap: CGFloat = 0
    private static let listTopPadding: CGFloat = 6
    /// Sin aire abajo: la fila ya deja 1 pt y el contador ~7 más, que suman 8 hasta su texto.
    private static let listBottomPadding: CGFloat = 0
    /// Del campo al contador cuando no hay filas.
    private static let emptyGap: CGFloat = 10
    /// Filas visibles: hasta 5, y nunca menos de 3 mientras haya resultados que mostrar.
    private static let visibleRows = 5
    private static let minimumRows = 2
    /// Cuánto espera el campo antes de consultar: agrupa varias pulsaciones.
    private static let debounce: TimeInterval = 0.04
    /// Buscar en el contenido cuesta más que filtrar nombres.
    private static let contentDebounce: TimeInterval = 0.15
    private static let headerHeight: CGFloat = 28
    private static let contentRowHeight: CGFloat = 22

    /// Dentro del fondo translúcido el campo hereda una apariencia «vibrante» y se dibujaba gris oscuro. Se le fija
    /// la apariencia normal de la ventana, clara u oscura, para que se vea como los campos de la barra de búsqueda.
    private func matchFieldAppearance() {
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        field.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        matchFieldAppearance()
    }

    init(canvas: CodeCanvasView) {
        self.canvas = canvas
        super.init(frame: .zero)
        material = .menu
        blendingMode = .withinWindow
        state = .active
        wantsLayer = true
        layer?.cornerRadius = 10
        layer?.borderWidth = 1
        layer?.borderColor = NSColor.separatorColor.cgColor
        layer?.masksToBounds = true
        setAccessibilityIdentifier("editor:palette")

        // Grande (28 pt): el alto que ya reserva el marco.
        field.controlSize = .large
        // Sin anillo de foco: el campo es el único control y nace con el foco (decisión del usuario).
        field.focusRingType = .none
        matchFieldAppearance()
        field.placeholderString = localized("Go to File")
        field.setAccessibilityLabel(localized("Go to File"))
        field.setAccessibilityIdentifier("editor:paletteQuery")
        field.delegate = self
        addSubview(field)

        status.textColor = .secondaryLabelColor
        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        addSubview(status)

        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("file"))
        table.addTableColumn(column)
        table.headerView = nil
        // El estilo inset de macOS 11 añade unos 10 pt arriba y abajo.
        table.style = .plain
        table.backgroundColor = .clear
        table.rowHeight = FilePalette.rowHeight
        table.intercellSpacing = NSSize(width: 0, height: 0)
        table.allowsEmptySelection = true
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.action = #selector(rowClicked)
        table.setAccessibilityLabel(localized("Files"))
        // Sin ajuste automático (bajo la barra de título añadiría margen) y con aire propio arriba y abajo.
        scroll.automaticallyAdjustsContentInsets = false
        scroll.contentInsets = NSEdgeInsets(top: FilePalette.listTopPadding, left: 0,
                                            bottom: FilePalette.listBottomPadding, right: 0)
        scroll.documentView = table
        // Sin barra: la clásica del sistema reserva ~16 pt a la derecha y la selección
        // quedaría más lejos del borde derecho que del izquierdo. Se desplaza con rueda y flechas.
        scroll.hasVerticalScroller = false
        scroll.drawsBackground = false
        addSubview(scroll)
        title.font = .systemFont(ofSize: 12, weight: .semibold)
        title.isHidden = true
        addSubview(title)
        clear.target = self
        clear.action = #selector(clearQuery)
        clear.isHidden = true
        addSubview(clear)
        for view in controls.views + [preview] {
            view.isHidden = true
            addSubview(view)
        }
        controls.onChange = { [weak self] in self?.optionsChanged() }
        controls.defaultDirectory = { [weak self] in self?.project?.firstRootPath ?? "" }
        controls.onCommand = { [weak self] selector in self?.command(selector) ?? false }
        table.doubleAction = #selector(rowDoubleClicked)
        isHidden = true
    }

    required init?(coder: NSCoder) { fatalError("La paleta se crea solo desde código") }

    var isOpen: Bool { !isHidden }
    var selectedRow: Int { table.selectedRow }

    /// Alto que pide el contenido, sin pasar de `available`: si no caben 5 filas se muestran
    /// menos, hasta 3. La lista se desplaza por dentro.
    func preferredHeight(available: CGFloat) -> CGFloat {
        if isContentMode { return contentHeight(available: available) }
        if isLineMode {
            return FilePalette.marginY + FilePalette.fieldHeight
                + (lineError.isEmpty ? FilePalette.marginY : FilePalette.statusHeight)
        }
        let fixed = FilePalette.marginY + FilePalette.fieldHeight + FilePalette.listGap
            + FilePalette.listTopPadding + FilePalette.listBottomPadding + FilePalette.statusHeight
        let fitting = Int(max(0, available - fixed) / FilePalette.rowHeight)
        let limit = min(max(fitting, FilePalette.minimumRows), FilePalette.visibleRows)
        let rows = min(rowCount, limit)
        let list = rows == 0 ? FilePalette.emptyGap
            : FilePalette.listGap + FilePalette.listTopPadding + FilePalette.listBottomPadding
                + CGFloat(rows) * FilePalette.rowHeight
        return FilePalette.marginY + FilePalette.fieldHeight + list + FilePalette.statusHeight
    }

    override func layout() {
        super.layout()
        title.isHidden = !isContentMode
        clear.isHidden = !isContentMode || field.stringValue.isEmpty
        if isContentMode { return layoutContent() }
        field.frame = NSRect(x: FilePalette.marginX, y: bounds.height - FilePalette.marginY - FilePalette.fieldHeight,
                             width: bounds.width - 2 * FilePalette.marginX, height: FilePalette.fieldHeight)
        // En la misma columna que los nombres de archivo.
        let height: CGFloat = 16
        status.frame = NSRect(x: PaletteCellView.inset, y: ((FilePalette.statusHeight - height) / 2).rounded(),
                              width: max(0, bounds.width - 2 * PaletteCellView.inset), height: height)
        scroll.isHidden = rowCount == 0
        status.isHidden = isLineMode && lineError.isEmpty
        let top = field.frame.minY - FilePalette.listGap
        scroll.frame = NSRect(x: 0, y: FilePalette.statusHeight, width: bounds.width,
                              height: max(0, top - FilePalette.statusHeight))
        table.tableColumns[0].width = scroll.contentSize.width
    }

    func open() {
        guard let project = project else { return }
        // Buscar en el documento y esta paleta no capturan texto a la vez.
        canvas?.unmarkText()
        pendingQuery?.cancel()
        leaveContentMode()
        leaveLineMode()
        lineOnly = false
        currentLine = ""
        field.stringValue = ""
        matches = []
        offersFolder = !project.hasRoots
        isHidden = false
        attachIndexer(query: "")
        reloadList()
        window?.makeFirstResponder(field)
    }

    /// «Ir a línea»: no necesita carpetas ni índice.
    func openLine() {
        canvas?.unmarkText()
        stopSearching()
        leaveContentMode()
        leaveLineMode()
        lineOnly = true
        matches = []
        offersFolder = false
        isHidden = false
        let cursor = canvas?.statusState()
        currentLine = cursor.map { "\($0.line):\($0.column)" } ?? ""
        field.stringValue = currentLine
        updateQuery(currentLine)
        reloadList()
        window?.makeFirstResponder(field)
        // Todo seleccionado: lo que se escriba sustituye la posición actual.
        field.currentEditor()?.selectedRange = NSRange(location: 0, length: currentLine.utf16.count)
    }

    private func stopSearching() {
        pendingQuery?.cancel()
        indexer?.pause()
        indexer?.onResults = nil
        indexer = nil
    }

    /// Sin lupa ni botón de borrar mientras pide una línea.
    private func setPlainField(_ plain: Bool) {
        guard let cell = field.cell as? NSSearchFieldCell else { return }
        if plain {
            cell.searchButtonCell = nil
            cell.cancelButtonCell = nil
        } else {
            cell.resetSearchButtonCell()
            cell.resetCancelButtonCell()
        }
        let hint = localized(plain ? "Line:column" : "Go to File")
        field.placeholderString = hint
        field.setAccessibilityLabel(hint)
        field.needsDisplay = true
    }

    private func leaveLineMode() {
        if isLineMode { canvas?.preview(nil) }
        isLineMode = false
        lineError = ""
        setPlainField(false)
    }

    private func showLine(_ query: String) {
        lineQuery = query
        lineError = ""
        let target = canvas?.lineTarget(query)
        // Sin cambiar el destino del cursor no hay nada que mostrar: la vista se queda donde estaba.
        switch query == currentLine ? nil : target?.status {
        case Int(CE_LINE_OK): canvas?.preview(target?.position)
        case Int(CE_LINE_NO_SUCH_LINE): lineError = localized("That line does not exist")
        case Int(CE_LINE_BAD_FORMAT): lineError = localized("Type line or line:column")
        default: break
        }
        // Con «25:» se sigue viendo la 25; sin número o con un error, la vista vuelve.
        if !lineError.isEmpty || query.isEmpty || query == ":" || query == currentLine { canvas?.preview(nil) }
        status.stringValue = lineError
        superview?.needsLayout = true
        needsLayout = true
    }

    func close(restoreFocus: Bool) {
        leaveContentMode()
        leaveLineMode()
        pendingQuery?.cancel()
        indexer?.pause()
        indexer?.onResults = nil
        indexer = nil
        isHidden = true
        superview?.needsLayout = true
        if restoreFocus, let canvas = canvas { window?.makeFirstResponder(canvas) }
    }

    func updateQuery(_ query: String) {
        pendingQuery?.cancel()
        if isContentMode {
            if field.stringValue != query { field.stringValue = query }
            return scheduleContentSearch()
        }
        if lineOnly || query.hasPrefix(":") {
            if !isLineMode {
                isLineMode = true
                setPlainField(true)
                indexer?.pause()
                matches = []
                offersFolder = false
                reloadList()
            }
            showLine(query)
            return
        }
        if isLineMode {
            leaveLineMode()
            offersFolder = !(project?.hasRoots ?? false)
            status.stringValue = ""
            attachIndexer(query: query)
            reloadList()
            return
        }
        let work = DispatchWorkItem { [weak self] in self?.indexer?.search(query) }
        pendingQuery = work
        DispatchQueue.main.asyncAfter(deadline: .now() + FilePalette.debounce, execute: work)
    }

    func moveSelection(_ delta: Int) {
        guard rowCount > 0 else { return }
        let next = min(max(table.selectedRow + delta, 0), rowCount - 1)
        table.selectRowIndexes(IndexSet(integer: next), byExtendingSelection: false)
        table.scrollRowToVisible(next)
    }

    func accept() {
        if isContentMode { return acceptContent() }
        if isLineMode {
            // Enter sin escribir nada solo cierra: no quita los demás cursores.
            if lineQuery == currentLine { return close(restoreFocus: true) }
            let target = canvas?.lineTarget(lineQuery)
            guard let position = target?.position, target?.status == Int(CE_LINE_OK) else {
                if !lineError.isEmpty { NSSound.beep() }
                return
            }
            canvas?.endPreview(restoringScroll: false)
            close(restoreFocus: true)
            canvas?.jump(to: position)
            return
        }
        if offersFolder {
            close(restoreFocus: true)
            addFolder?()
            return
        }
        let row = table.selectedRow
        guard matches.indices.contains(row) else { return }
        let url = matches[row].url
        var isDirectory: ObjCBool = false
        // El índice puede conservar un archivo que ya no existe.
        guard FileManager.default.fileExists(atPath: url.path, isDirectory: &isDirectory), !isDirectory.boolValue else {
            NSSound.beep()
            status.stringValue = localized("“%@” no longer exists", url.lastPathComponent)
            return
        }
        close(restoreFocus: true)
        openFile?(url)
    }

    private var rowCount: Int { offersFolder ? 1 : isContentMode ? contentMatches.count : matches.count }

    private func attachIndexer(query: String) {
        indexer?.onResults = nil
        indexer?.pause()
        guard let project = project, !offersFolder else { indexer = nil; return }
        indexer = project.fileIndexer()
        indexer?.onResults = { [weak self] found, complete in self?.receive(found, complete: complete) }
        indexer?.resume(query: query)
    }

    private func receive(_ found: [FileMatch], complete: Bool) {
        // Las carpetas cambiaron mientras estaba abierta: se indexa de nuevo.
        if let project = project, let current = indexer, project.revision != current.revision {
            attachIndexer(query: field.stringValue)
            return
        }
        if isLineMode { return }
        matches = found
        status.stringValue = !complete ? localized("Indexing folders…") : found.isEmpty ? localized("No results") : found.count == 1 ? localized("1 file") : localized("%ld files", found.count)
        reloadList()
    }

    private func reloadList() {
        table.reloadData()
        if rowCount > 0 { table.selectRowIndexes(IndexSet(integer: 0), byExtendingSelection: false) }
        if offersFolder { status.stringValue = localized("No folders open") }
        superview?.needsLayout = true
        needsLayout = true
    }

    @objc private func rowClicked() {
        // Con contenido, un clic solo elige y enseña; el doble clic abre.
        if isContentMode && !offersFolder {
            window?.makeFirstResponder(field)
            return
        }
        if table.clickedRow >= 0 {
            table.selectRowIndexes(IndexSet(integer: table.clickedRow), byExtendingSelection: false)
            accept()
        }
    }

    @objc private func rowDoubleClicked() {
        if isContentMode && table.clickedRow >= 0 { accept() }
    }

    func numberOfRows(in tableView: NSTableView) -> Int { rowCount }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let id = NSUserInterfaceItemIdentifier("cell")
        let cell = (tableView.makeView(withIdentifier: id, owner: self) as? PaletteCellView) ?? {
            let created = PaletteCellView(frame: .zero)
            created.identifier = id
            return created
        }()
        let selected = tableView.selectedRow == row
        // Sobre la selección, el texto va en blanco; la ruta, atenuada.
        let primary = selected ? NSColor.white : NSColor.labelColor
        let secondary = selected ? NSColor.white.withAlphaComponent(0.75) : NSColor.secondaryLabelColor
        func attributes(size: CGFloat, color: NSColor) -> [NSAttributedString.Key: Any] {
            [.font: NSFont.systemFont(ofSize: size), .foregroundColor: color]
        }
        if offersFolder {
            cell.label.attributedStringValue = NSAttributedString(string: localized("Open Folder…"),
                                                                  attributes: attributes(size: 13, color: primary))
            cell.needsLayout = true
            return cell
        }
        if isContentMode { return contentCell(tableView, row: row, selected: selected) }
        let match = matches[row]
        let text = NSMutableAttributedString(string: match.name, attributes: attributes(size: 13, color: primary))
        let folder = (match.relative as NSString).deletingLastPathComponent
        if !folder.isEmpty {
            text.append(NSAttributedString(string: "  " + folder, attributes: attributes(size: 11, color: secondary)))
        }
        cell.label.attributedStringValue = text
        cell.needsLayout = true
        return cell
    }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? {
        PaletteRowView()
    }

    // El color del texto depende de la selección: se vuelven a enlazar las filas que cambian.
    func tableViewSelectionDidChange(_ notification: Notification) {
        var changed = IndexSet(shownSelection)
        shownSelection = table.selectedRow >= 0 ? [table.selectedRow] : []
        changed.formUnion(IndexSet(shownSelection))
        changed.remove(integersIn: rowCount..<Int.max)
        table.reloadData(forRowIndexes: changed, columnIndexes: IndexSet(integer: 0))
        if isContentMode { schedulePreview() }
    }

    func controlTextDidChange(_ notification: Notification) {
        updateQuery(field.stringValue)
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        command(selector)
    }

    /// Las teclas de la lista, desde cualquiera de los campos.
    private func command(_ selector: Selector) -> Bool {
        switch NSStringFromSelector(selector) {
        case "moveDown:": moveSelection(1)
        case "moveUp:": moveSelection(-1)
        case "insertNewline:": accept()
        case "cancelOperation:": close(restoreFocus: true)
        default: return false
        }
        return true
    }

    // MARK: - Buscar en archivos

    func openContent(with query: String? = nil, notice: String? = nil, directory: String? = nil) {
        guard let project = project else { return }
        canvas?.unmarkText()
        let selection = query ?? selectedText?()
        stopSearching()
        leaveContentMode()
        leaveLineMode()
        lineOnly = false
        currentLine = ""
        matches = []
        offersFolder = !project.hasRoots
        isContentMode = true
        isHidden = false
        var options = project.searchOptions
        if let directory = directory {
            options.inDirectory = true
            options.directory = directory
        }
        project.searchOptions = options
        controls.show(options)
        offersFolder = !project.hasRoots && !options.inDirectory
        setContentField()
        let last = project.lastSearch
        field.stringValue = selection ?? last?.query ?? ""
        if let last = last, last.query == field.stringValue, let url = last.url { wanted = (url, last.line) }
        reloadList()
        status.stringValue = offersFolder ? localized("No folders open") : ""
        window?.makeFirstResponder(field)
        field.currentEditor()?.selectAll(nil)
        self.notice = notice
        startContentSearch()
    }

    /// La × nativa se sustituye por la propia, que va a la izquierda del borde.
    private func setContentField() {
        (field.cell as? NSSearchFieldCell)?.cancelButtonCell = nil
        field.placeholderString = localized("Text to find")
        field.setAccessibilityLabel(localized("Find in Files"))
        table.rowHeight = FilePalette.contentRowHeight
        table.setAccessibilityLabel(localized("Matches"))
        scroll.contentInsets.top = 0
        needsLayout = true
    }

    private func leaveContentMode() {
        guard isContentMode else { return }
        rememberPosition()
        contentSearch?.cancel()
        contentSearch = nil
        pendingQuery?.cancel()
        dropPreview()
        previewCache = nil
        contentMatches = []
        wanted = nil
        isStale = false
        isContentMode = false
        status.stringValue = ""
        table.rowHeight = FilePalette.rowHeight
        table.setAccessibilityLabel(localized("Files"))
        scroll.contentInsets.top = FilePalette.listTopPadding
        setPlainField(false)
        title.isHidden = true
        clear.isHidden = true
        for view in controls.views + [preview] { view.isHidden = true }
        table.reloadData()
    }

    private func rememberPosition() {
        let row = table.selectedRow
        let found = contentMatches.indices.contains(row) ? contentMatches[row] : nil
        project?.lastSearch = (field.stringValue, found?.url, found?.line ?? 0)
        project?.searchOptions = controls.options
    }

    private func optionsChanged() {
        guard let project = project, isContentMode else { return }
        project.searchOptions = controls.options
        offersFolder = !project.hasRoots && !controls.options.inDirectory
        table.reloadData()
        superview?.needsLayout = true
        needsLayout = true
        scheduleContentSearch()
    }

    @objc private func clearQuery() {
        field.stringValue = ""
        window?.makeFirstResponder(field)
        updateQuery("")
    }

    private func scheduleContentSearch() {
        wanted = nil
        notice = nil
        isStale = true
        contentSearch?.cancel()
        contentSearch = nil
        needsLayout = true
        // Sin texto no hay nada que esperar.
        if field.stringValue.isEmpty { return startContentSearch() }
        let work = DispatchWorkItem { [weak self] in self?.startContentSearch() }
        pendingQuery = work
        DispatchQueue.main.asyncAfter(deadline: .now() + FilePalette.contentDebounce, execute: work)
    }

    private func startContentSearch() {
        contentSearch?.cancel()
        contentSearch = nil
        previewCache = nil
        controls.clearButton.isHidden = true
        guard let project = project, !offersFolder else { return }
        let query = field.stringValue
        let options = controls.options
        contentRevision = project.revision
        var isDirectory: ObjCBool = false
        if options.inDirectory && !(FileManager.default.fileExists(atPath: options.directoryPath,
                                                                   isDirectory: &isDirectory) && isDirectory.boolValue) {
            return showContent([], status: localized("That folder does not exist"))
        }
        guard !query.isEmpty else { return showContent([], status: "") }
        guard let search = project.contentSearch(for: query, options: options) else {
            return showContent([], status: options.regex ? localized("Invalid regular expression") : localized("No results"))
        }
        contentSearch = search
        status.stringValue = localized("Searching…")
        var fresh = true
        search.onBatch = { [weak self] found, summary, done in
            guard let self = self, let project = self.project else { return }
            // Las carpetas cambiaron a media búsqueda: se repite.
            if project.revision != self.contentRevision { return self.startContentSearch() }
            var counted = done || summary.matches > 0 ? summary.text : localized("Searching…")
            // Sin resultados se nombra lo que puede haberlos quitado y se ofrece quitarlo.
            let filters = done && summary.matches == 0 ? self.controls.options.activeFilters : []
            if !filters.isEmpty { counted += " · " + filters.joined(separator: ", ") }
            self.controls.clearButton.isHidden = filters.isEmpty
            let text = [self.notice, counted].compactMap { $0 }.joined(separator: " · ")
            if fresh {
                // Las filas anteriores se quedan hasta tener algo que poner: sin parpadeo al escribir.
                guard done || !found.isEmpty else { return }
                fresh = false
                self.showContent(found, status: text)
            } else {
                self.appendContent(found, status: text)
            }
        }
        search.start()
    }

    private func showContent(_ found: [ContentMatch], status text: String) {
        contentMatches = found
        isStale = false
        status.stringValue = text
        table.reloadData()
        if !found.isEmpty { table.selectRowIndexes(IndexSet(integer: 0), byExtendingSelection: false) }
        table.scrollRowToVisible(0)
        restoreWanted(from: 0)
        schedulePreview()
        superview?.needsLayout = true
        needsLayout = true
    }

    private func appendContent(_ found: [ContentMatch], status text: String) {
        status.stringValue = text
        if !found.isEmpty {
            let start = contentMatches.count
            contentMatches += found
            table.insertRows(at: IndexSet(integersIn: start..<contentMatches.count), withAnimation: [])
            restoreWanted(from: start)
            superview?.needsLayout = true
        }
        needsLayout = true
    }

    private func restoreWanted(from start: Int) {
        guard let target = wanted, let row = contentMatches.indices.dropFirst(start).first(where: {
            contentMatches[$0].url == target.url && contentMatches[$0].line == target.line
        }) else { return }
        wanted = nil
        table.selectRowIndexes(IndexSet(integer: row), byExtendingSelection: false)
        table.scrollRowToVisible(row)
    }

    private func acceptContent() {
        if offersFolder {
            close(restoreFocus: true)
            addFolder?()
            return
        }
        let row = table.selectedRow
        guard !isStale, contentMatches.indices.contains(row) else { return }
        let match = contentMatches[row]
        let query = field.stringValue
        close(restoreFocus: true)
        openMatch?(match, query)
    }

    /// La ruta relativa; con varias carpetas, con el nombre de la suya delante.
    private func place(of match: ContentMatch) -> String {
        guard let project = project, project.rootCount > 1 else { return match.relative }
        var root = match.url
        for _ in match.relative.split(separator: "/") { root.deleteLastPathComponent() }
        return root.lastPathComponent + "/" + match.relative
    }

    private func contentCell(_ tableView: NSTableView, row: Int, selected: Bool) -> NSView {
        let id = NSUserInterfaceItemIdentifier("content")
        let cell = (tableView.makeView(withIdentifier: id, owner: self) as? ContentRowView) ?? {
            let created = ContentRowView(frame: .zero)
            created.identifier = id
            return created
        }()
        let match = contentMatches[row]
        cell.show(match, label: place(of: match), selected: selected)
        return cell
    }

    // MARK: - Vista previa

    private func dropPreview() {
        pendingPreview?.cancel()
        previewToken += 1
        preview.show(nil, match: nil, title: "", marks: [:])
    }

    private func schedulePreview() {
        pendingPreview?.cancel()
        previewToken += 1
        let row = table.selectedRow
        guard isContentMode, contentMatches.indices.contains(row) else { return dropPreview() }
        let work = DispatchWorkItem { [weak self] in self?.loadPreview() }
        pendingPreview = work
        DispatchQueue.main.asyncAfter(deadline: .now() + FilePalette.previewDelay, execute: work)
    }

    private func loadPreview() {
        let row = table.selectedRow
        guard isContentMode, contentMatches.indices.contains(row) else { return }
        let match = contentMatches[row]
        if let open = openSource?(match.url) { return showPreview(open, match: match) }
        if let cached = previewCache, cached.url == match.url { return showPreview(cached.source, match: match) }
        let token = previewToken
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let source = FilePreviewSource(url: match.url, line: match.line)
            DispatchQueue.main.async {
                guard let self = self, self.previewToken == token, self.isContentMode, let source = source else { return }
                self.previewCache = (match.url, source)
                self.showPreview(source, match: match)
            }
        }
    }

    private func showPreview(_ source: PreviewSource, match: ContentMatch) {
        guard match.line < source.lineCount else { return dropPreview() }
        var marks: [Int: [Range<Int>]] = [:]
        for other in contentMatches where other.url == match.url { marks[other.line] = other.ranges }
        preview.show(source, match: match, title: place(of: match), marks: marks)
    }

    /// Cuántas filas y líneas de vista previa caben: en poco alto se recorta antes la vista previa que la lista.
    private func shape(available: CGFloat) -> (rows: Int, lines: Int) {
        let room = available - fixedContentHeight - FilePalette.listTopPadding
        let row = FilePalette.contentRowHeight
        func previewHeight(_ lines: Int) -> CGFloat {
            lines == 0 ? 0 : ContentPreviewView.headerHeight + CGFloat(lines) * ContentPreviewView.lineHeight
        }
        if room >= CGFloat(FilePalette.visibleRows) * row + previewHeight(FilePalette.previewLines) {
            return (FilePalette.visibleRows, FilePalette.previewLines)
        }
        for lines in [FilePalette.shortPreviewLines, 1, 0] {
            let rows = Int((room - previewHeight(lines)) / row)
            if rows >= FilePalette.minimumRows + 1 || lines == 0 {
                return (min(max(rows, FilePalette.minimumRows), FilePalette.visibleRows), lines)
            }
        }
        return (FilePalette.minimumRows, 0)
    }

    private var fixedContentHeight: CGFloat {
        FilePalette.headerHeight + FilePalette.fieldHeight + FilePalette.filterHeight
            + (controls.options.inDirectory ? FilePalette.filterHeight : 0) + FilePalette.marginY
    }

    private func contentHeight(available: CGFloat) -> CGFloat {
        let shape = self.shape(available: available)
        let rows = min(rowCount, shape.rows)
        guard rows > 0 else { return fixedContentHeight }
        let previewHeight = shape.lines == 0 || offersFolder ? 0
            : ContentPreviewView.headerHeight + CGFloat(shape.lines) * ContentPreviewView.lineHeight
        return fixedContentHeight + FilePalette.listTopPadding + CGFloat(rows) * FilePalette.contentRowHeight
            + previewHeight
    }

    private func layoutContent() {
        let width = bounds.width, margin = FilePalette.marginX
        // En una paleta estrecha el título cede su sitio al recuento.
        let narrow = width < 450
        let titleSize = title.intrinsicContentSize
        title.isHidden = narrow
        title.frame = NSRect(x: PaletteCellView.inset - 4, y: bounds.height - 6 - titleSize.height,
                             width: narrow ? 0 : ceil(titleSize.width), height: titleSize.height)

        // Cabecera: la máscara, corta, a la derecha; el recuento ocupa lo que queda.
        let headerMid = bounds.height - FilePalette.headerHeight / 2
        let maskWidth: CGFloat = narrow ? 92 : 130
        controls.maskField.frame = NSRect(x: width - margin - maskWidth, y: headerMid - 10, width: maskWidth, height: 20)
        let check = controls.maskCheck.intrinsicContentSize
        controls.maskCheck.frame = NSRect(x: controls.maskField.frame.minX - check.width - 6,
                                          y: headerMid - check.height / 2, width: check.width, height: check.height)
        status.isHidden = false
        status.frame = NSRect(x: title.frame.maxX + (narrow ? 0 : 8), y: title.frame.minY,
                              width: max(0, controls.maskCheck.frame.minX - title.frame.maxX - 14), height: 14)
        status.lineBreakMode = .byTruncatingTail
        status.toolTip = status.stringValue

        var top = bounds.height - FilePalette.headerHeight - FilePalette.fieldHeight
        field.frame = NSRect(x: margin, y: top, width: width - 2 * margin, height: FilePalette.fieldHeight)
        // Cc, W y .* dentro del campo, a la derecha; la × antes.
        var x = field.frame.maxX - 6
        for button in controls.toggles.reversed() {
            x -= 30
            button.frame = NSRect(x: x, y: field.frame.midY - 9, width: 30, height: 18)
        }
        clear.frame = NSRect(x: x - 22, y: field.frame.midY - 9, width: 18, height: 18)
        // El texto no debe pasar por debajo de los botones.
        (field.cell as? NSSearchFieldCell)?.lineBreakMode = .byTruncatingTail

        top -= FilePalette.filterHeight
        var left = margin
        for button in [controls.projectButton, controls.directoryButton] {
            let size = button.intrinsicContentSize
            button.frame = NSRect(x: left, y: top + 2, width: size.width, height: size.height)
            left += size.width + 6
        }
        let clearSize = controls.clearButton.intrinsicContentSize
        controls.clearButton.frame = NSRect(x: width - margin - clearSize.width, y: top, width: clearSize.width, height: 22)

        let inDirectory = controls.options.inDirectory
        controls.directoryField.isHidden = !inDirectory
        controls.chooseButton.isHidden = !inDirectory
        if inDirectory {
            top -= FilePalette.filterHeight
            controls.chooseButton.frame = NSRect(x: width - margin - 32, y: top + 2, width: 32, height: 22)
            controls.directoryField.frame = NSRect(x: margin + 2, y: top + 4,
                                                   width: width - 2 * margin - 40, height: 20)
        }
        for view in controls.toggles + [controls.projectButton, controls.directoryButton, controls.maskCheck,
                                        controls.maskField] {
            view.isHidden = false
        }

        let shape = self.shape(available: superview.map { $0.safeAreaRect.maxY - 16 } ?? bounds.height)
        let rows = min(rowCount, shape.rows)
        let listHeight = CGFloat(rows) * FilePalette.contentRowHeight
        scroll.isHidden = rows == 0
        scroll.frame = NSRect(x: 0, y: max(FilePalette.marginY, top - FilePalette.listTopPadding - listHeight),
                              width: width, height: listHeight)
        table.tableColumns[0].width = scroll.contentSize.width
        // Con menos alto, la fila elegida puede haber quedado fuera.
        if table.selectedRow >= 0 && rows > 0 { table.scrollRowToVisible(table.selectedRow) }
        preview.isHidden = rows == 0 || shape.lines == 0 || offersFolder
        preview.frame = NSRect(x: 1, y: FilePalette.marginY, width: width - 2,
                               height: max(0, scroll.frame.minY - FilePalette.marginY))
    }
}
