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
    var openMatch: ((ContentMatch, String, Bool) -> Void)?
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
    /// Quien abre los documentos de la vista previa.
    var previewHost: PreviewHost? {
        get { preview.host }
        set { preview.host = newValue }
    }
    private var pendingPreview: DispatchWorkItem?
    private var previewToken = 0
    private static let previewDelay: TimeInterval = 0.08
    private let clear = ClearButton(frame: .zero)
    private weak var canvas: CodeCanvasView?
    /// Quien coloca la paleta: se le avisa al abrirse, cerrarse o cambiar de alto.
    var onRelayout: (() -> Void)?
    /// El alto que puede pedir en la ventana que la coloca.
    var availableHeight: (() -> CGFloat?)?
    private let field = PaletteSearchField()
    private let status = NSTextField(labelWithString: "")
    private let scroll = NSScrollView()
    private let table = NSTableView()
    /// Lo que muestra la lista, de mejor a peor.
    private(set) var matches: [FileMatch] = []
    private var offersFolder = false
    /// Lo que se dice en lugar de la lista; los dos textos vacíos si el motivo ya está junto a su campo.
    private var emptyState: (title: String, detail: String)?
    private let emptyTitle = NSTextField(labelWithString: "")
    private let emptyDetail = NSTextField(labelWithString: "")
    /// Las carpetas cuyas extensiones ofrece la máscara, y la revisión con que se leyeron.
    private var extensionsKey = ""
    private var extensionsToken = 0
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
    private static let scopeHeight: CGFloat = 22
    private static let directoryHeight: CGFloat = 26
    private static let footerHeight: CGFloat = 32
    private static let contentRows = 5
    private static let previewLines = 5
    /// La zona que ocupa «No results» o queda libre bajo un error.
    private static let emptyHeight: CGFloat = 140
    /// Sin contador debajo: el aire que separa la lista de la vista previa y el final del panel.
    private static let tightGap: CGFloat = 4

    /// Dentro del fondo translúcido el campo hereda una apariencia «vibrante» y se dibujaba gris oscuro. Se le fija
    /// la apariencia normal de la ventana, clara u oscura, para que se vea como los campos de la barra de búsqueda.
    private func matchFieldAppearance() {
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        for view in [field, controls.maskField, controls.directoryField] {
            view.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
        }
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
        clear.target = self
        clear.action = #selector(clearQuery)
        clear.isHidden = true
        addSubview(clear)
        for label in [emptyTitle, emptyDetail] {
            label.alignment = .center
            label.lineBreakMode = .byTruncatingMiddle
            label.textColor = .secondaryLabelColor
        }
        emptyTitle.font = .systemFont(ofSize: NSFont.systemFontSize)
        emptyDetail.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        for view in controls.views + [preview, emptyTitle, emptyDetail] {
            view.isHidden = true
            addSubview(view)
        }
        controls.onChange = { [weak self] in self?.optionsChanged() }
        controls.defaultDirectory = { [weak self] in self?.proposedDirectory ?? "" }
        preview.onEscape = { [weak self] in self?.close(restoreFocus: true) }
        controls.onCommand = { [weak self] selector in self?.command(selector) ?? false }
        table.doubleAction = #selector(rowDoubleClicked)
        isHidden = true
    }

    required init?(coder: NSCoder) { fatalError("La paleta se crea solo desde código") }

    var isOpen: Bool { !isHidden }
    /// La ventana que la coloca tiene que estar a la vista antes de dar el foco al campo.
    private func focusField() {
        relayoutWindow()
        window?.makeKey()
        window?.makeFirstResponder(field)
    }

    private func relayoutWindow() {
        superview?.needsLayout = true
        onRelayout?()
    }
    var selectedRow: Int { table.selectedRow }

    /// Alto que pide el contenido, sin pasar de `available`: si no caben 5 filas se muestran
    /// menos, hasta 3. La lista se desplaza por dentro.
    func preferredHeight(available: CGFloat) -> CGFloat {
        if isContentMode { return contentHeight }
        if isLineMode {
            return FilePalette.marginY + FilePalette.fieldHeight + FilePalette.marginY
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
        clear.isHidden = !isContentMode || field.stringValue.isEmpty
        if isContentMode { return layoutContent() }
        field.frame = NSRect(x: FilePalette.marginX, y: bounds.height - FilePalette.marginY - FilePalette.fieldHeight,
                             width: bounds.width - 2 * FilePalette.marginX, height: FilePalette.fieldHeight)
        // En la misma columna que los nombres de archivo.
        let height: CGFloat = 16
        status.frame = NSRect(x: PaletteCellView.inset, y: ((FilePalette.statusHeight - height) / 2).rounded(),
                              width: max(0, bounds.width - 2 * PaletteCellView.inset), height: height)
        scroll.isHidden = rowCount == 0
        // En «Ir a línea» el motivo va en un globo sobre el campo.
        status.isHidden = isLineMode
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
        focusField()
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
        focusField()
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
        FieldError.hide(on: field)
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
        mark(lineError.isEmpty ? nil : lineError, on: field)
        relayoutWindow()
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
        relayoutWindow()
        if restoreFocus, let canvas = canvas { canvas.window?.makeFirstResponder(canvas) }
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
        relayoutWindow()
        needsLayout = true
    }

    @objc private func rowClicked() {
        // Con contenido, un clic solo elige y enseña; el doble clic abre.
        if isContentMode && !offersFolder {
            focusField()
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
        let chosen = ContentControls.chosenInDirectory
        options.inDirectory = chosen ?? !project.hasRoots
        if let directory = directory {
            options.inDirectory = true
            options.directory = directory
        } else if options.inDirectory && (chosen == nil || options.directory.isEmpty) {
            options.directory = proposedDirectory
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
        focusField()
        field.currentEditor()?.selectAll(nil)
        self.notice = notice
        startContentSearch()
        loadExtensions()
    }

    /// La × nativa se sustituye por la propia, que va a la izquierda del borde.
    private func setContentField() {
        (field.cell as? NSSearchFieldCell)?.cancelButtonCell = nil
        field.placeholderString = localized("Find in Files")
        // Cc, W, .* y la × van dentro del campo, a la derecha.
        field.trailingReserve = 118
        field.setAccessibilityLabel(localized("Find in Files"))
        // Antes de tocar márgenes o alto: al recolocarse, la tabla pide las filas que cree tener.
        table.reloadData()
        table.rowHeight = contentRowHeight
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
        contentMatches = []
        wanted = nil
        isStale = false
        isContentMode = false
        status.stringValue = ""
        table.reloadData()
        table.rowHeight = FilePalette.rowHeight
        table.setAccessibilityLabel(localized("Files"))
        scroll.contentInsets.top = FilePalette.listTopPadding
        setPlainField(false)
        field.trailingReserve = 0
        status.lineBreakMode = .byWordWrapping
        clear.isHidden = true
        emptyState = nil
        for view in [field, controls.maskField, controls.directoryField] { FieldError.hide(on: view) }
        for view in controls.views + [preview, emptyTitle, emptyDetail] { view.isHidden = true }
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
        relayoutWindow()
        needsLayout = true
        scheduleContentSearch()
        loadExtensions()
    }

    /// Las máscaras que ofrece el desplegable: las extensiones de donde se va a buscar.
    private func loadExtensions() {
        guard let project = project, isContentMode else { return }
        let options = controls.options
        let directory = options.inDirectory ? options.directoryPath : ""
        let key = "\(project.revision) \(directory)"
        // Mientras la carpeta escrita no exista se conserva la lista anterior.
        var isDirectory: ObjCBool = false
        if options.inDirectory && !(FileManager.default.fileExists(atPath: directory, isDirectory: &isDirectory)
                                    && isDirectory.boolValue) { return }
        guard key != extensionsKey else { return }
        extensionsKey = key
        extensionsToken += 1
        let token = extensionsToken
        project.extensions(in: directory) { [weak self] found in
            guard let self = self, token == self.extensionsToken else { return }
            self.controls.maskField.removeAllItems()
            self.controls.maskField.addItems(withObjectValues: found)
        }
    }

    private func mark(_ message: String?, on view: NSView) {
        if let message = message { FieldError.show(message, on: view) } else { FieldError.hide(on: view) }
    }

    @objc private func clearQuery() {
        field.stringValue = ""
        focusField()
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
        guard let project = project, !offersFolder else { return }
        let query = field.stringValue
        let options = controls.options
        contentRevision = project.revision
        var isDirectory: ObjCBool = false
        // Sin carpeta escrita no hay dónde buscar, pero tampoco un error que señalar.
        let noDirectory = options.inDirectory && options.directory.isEmpty
        let badDirectory = options.inDirectory && !noDirectory
            && !(FileManager.default.fileExists(atPath: options.directoryPath, isDirectory: &isDirectory)
                 && isDirectory.boolValue)
        mark(badDirectory ? localized("That folder does not exist") : nil, on: controls.directoryField)
        mark(options.hasMaskError ? localized("Separate masks with commas") : nil, on: controls.maskField)
        if badDirectory { return showFailure(localized("That folder does not exist"), on: nil) }
        if options.hasMaskError { return showFailure(localized("Separate masks with commas"), on: nil) }
        guard !query.isEmpty, !noDirectory else {
            FieldError.hide(on: field)
            return showContent([], status: "")
        }
        guard let search = project.contentSearch(for: query, options: options) else {
            guard options.regex else {
                FieldError.hide(on: field)
                return showContent([], status: localized("No results"), empty: (localized("No results"), ""))
            }
            return showFailure(localized("Invalid regular expression"), on: field)
        }
        FieldError.hide(on: field)
        contentSearch = search
        status.stringValue = localized("Searching…")
        var fresh = true
        search.onBatch = { [weak self] found, summary, done in
            guard let self = self, let project = self.project else { return }
            // Las carpetas cambiaron a media búsqueda: se repite.
            if project.revision != self.contentRevision { return self.startContentSearch() }
            var counted = done || summary.matches > 0 ? summary.text : localized("Searching…")
            // Sin resultados se nombra lo que puede haberlos quitado y se ofrece quitarlo.
            var empty: (String, String)?
            if done && summary.matches == 0 {
                let filters = self.controls.options.activeFilters.joined(separator: ", ")
                empty = ([self.notice, summary.text].compactMap { $0 }.joined(separator: " · "), filters)
                if !filters.isEmpty { counted += " · " + filters }
            }
            let text = [self.notice, counted].compactMap { $0 }.joined(separator: " · ")
            if fresh {
                // Las filas anteriores se quedan hasta tener algo que poner: sin parpadeo al escribir.
                guard done || !found.isEmpty else { return }
                fresh = false
                self.showContent(found, status: text, empty: empty)
            } else if let empty = empty {
                self.showContent([], status: text, empty: empty)
            } else {
                self.appendContent(found, status: text)
            }
        }
        search.start()
    }

    /// Un error: la zona de resultados queda libre y el motivo va junto al campo que lo causa.
    private func showFailure(_ message: String, on view: NSView?) {
        if let view = view { mark(message, on: view) } else { FieldError.hide(on: field) }
        showContent([], status: message, empty: ("", ""))
    }

    private func showContent(_ found: [ContentMatch], status text: String, empty: (String, String)? = nil) {
        emptyState = empty
        controls.clearButton.isHidden = empty?.1.isEmpty ?? true
        emptyTitle.stringValue = empty?.0 ?? ""
        emptyDetail.stringValue = empty?.1 ?? ""
        contentMatches = found
        isStale = false
        status.stringValue = text
        table.reloadData()
        if !found.isEmpty { table.selectRowIndexes(IndexSet(integer: 0), byExtendingSelection: false) }
        table.scrollRowToVisible(0)
        restoreWanted(from: 0)
        schedulePreview()
        relayoutWindow()
        needsLayout = true
    }

    private func appendContent(_ found: [ContentMatch], status text: String) {
        status.stringValue = text
        if !found.isEmpty {
            let start = contentMatches.count
            contentMatches += found
            table.insertRows(at: IndexSet(integersIn: start..<contentMatches.count), withAnimation: [])
            restoreWanted(from: start)
            relayoutWindow()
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
        let edited = preview.editedURLs.contains(match.url)
        close(restoreFocus: true)
        openMatch?(match, query, edited)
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
        cell.show(match, label: place(of: match), fontSize: canvas?.fontSize ?? TextLayout.standard.font.pointSize,
                  selected: selected)
        return cell
    }

    // MARK: - Vista previa

    private func dropPreview() {
        pendingPreview?.cancel()
        previewToken += 1
        preview.clear()
    }

    private func schedulePreview() {
        pendingPreview?.cancel()
        previewToken += 1
        let row = table.selectedRow
        guard isContentMode, contentMatches.indices.contains(row) else {
            // Mientras se vuelve a buscar no se toca lo que se ve.
            if !isStale { dropPreview() }
            return
        }
        let work = DispatchWorkItem { [weak self] in self?.loadPreview() }
        pendingPreview = work
        DispatchQueue.main.asyncAfter(deadline: .now() + FilePalette.previewDelay, execute: work)
    }

    private func loadPreview() {
        let row = table.selectedRow
        guard isContentMode, contentMatches.indices.contains(row) else { return }
        let match = contentMatches[row]
        if preview.url == match.url, let shown = preview.canvas { return showPreview(shown.document, match: match) }
        let token = previewToken
        previewHost?.loadPreview(match.url, while: { [weak self] in
            self?.previewToken == token && self?.isContentMode == true
        }, done: { [weak self] document in
            guard let self = self else { return }
            guard let document = document else { return self.preview.clear() }
            self.showPreview(document, match: match)
        })
    }

    private func showPreview(_ document: UInt64, match: ContentMatch) {
        preview.show(document, url: match.url, match: match, title: place(of: match), matches: contentMatches,
                     like: canvas)
    }

    /// Al elegir «Carpeta» sin haber escrito ninguna: la del archivo activo o, si no tiene, la primera abierta.
    private var proposedDirectory: String {
        let path = canvas?.path ?? ""
        return path.isEmpty ? project?.firstRootPath ?? "" : (path as NSString).deletingLastPathComponent
    }

    private var contentRowHeight: CGFloat { canvas?.lineHeight ?? TextLayout.lineHeight }

    /// Del borde superior a donde empieza la lista.
    private var fixedContentHeight: CGFloat {
        FilePalette.marginY + FilePalette.fieldHeight + FilePalette.marginY + FilePalette.scopeHeight
            + FilePalette.marginY
            + (controls.options.inDirectory ? FilePalette.directoryHeight + FilePalette.marginY : 0)
    }

    private var showsFooter: Bool { emptyState == nil && !status.stringValue.isEmpty }

    private var contentHeight: CGFloat {
        let rows = min(rowCount, FilePalette.contentRows)
        let footer = showsFooter ? FilePalette.footerHeight : 0
        guard rows > 0 else { return fixedContentHeight + (emptyState == nil ? footer : FilePalette.emptyHeight) }
        var height = fixedContentHeight + CGFloat(rows) * contentRowHeight
        if !offersFolder {
            height += (showsFooter ? FilePalette.marginY : FilePalette.tightGap)
                + ContentPreviewView.headerHeight + CGFloat(FilePalette.previewLines) * contentRowHeight
        }
        return height + (showsFooter ? footer : FilePalette.tightGap)
    }

    private func layoutContent() {
        let width = bounds.width, margin = FilePalette.marginX
        var top = bounds.height - FilePalette.marginY - FilePalette.fieldHeight
        field.frame = NSRect(x: margin, y: top, width: width - 2 * margin, height: FilePalette.fieldHeight)
        // Cc, W y .* dentro del campo, a la derecha; la × antes.
        var x = field.frame.maxX - 6
        for button in controls.toggles.reversed() {
            x -= 24
            button.frame = NSRect(x: x, y: field.frame.midY - 9, width: 24, height: 18)
            x -= 4
        }
        clear.frame = NSRect(x: x - 22, y: field.frame.midY - 9, width: 18, height: 18)

        // Ámbito a la izquierda y máscara a la derecha.
        top -= FilePalette.marginY + FilePalette.scopeHeight
        let narrow = width < 500
        var left = margin
        for button in [controls.projectButton, controls.directoryButton] {
            let size = button.intrinsicContentSize
            button.frame = NSRect(x: left, y: top + ((FilePalette.scopeHeight - size.height) / 2).rounded(),
                                  width: size.width, height: size.height)
            left += size.width + 4
        }
        let maskWidth: CGFloat = narrow ? 100 : 160
        controls.maskField.frame = NSRect(x: width - margin - maskWidth, y: top, width: maskWidth,
                                          height: FilePalette.scopeHeight)
        let check = controls.maskCheck.intrinsicContentSize
        controls.maskCheck.frame = NSRect(x: controls.maskField.frame.minX - check.width - 8,
                                          y: top + ((FilePalette.scopeHeight - check.height) / 2).rounded(),
                                          width: check.width, height: check.height)

        let inDirectory = controls.options.inDirectory
        controls.directoryField.isHidden = !inDirectory
        controls.chooseButton.isHidden = !inDirectory
        if inDirectory {
            top -= FilePalette.marginY + FilePalette.directoryHeight
            // El botón, del alto del campo: su estilo dibuja el borde 1 pt por dentro del marco.
            let height = FilePalette.scopeHeight, y = top + ((FilePalette.directoryHeight - height) / 2).rounded()
            controls.chooseButton.frame = NSRect(x: width - margin - 32, y: y - 1, width: 32, height: height + 2)
            controls.directoryField.frame = NSRect(x: margin, y: y, width: width - 2 * margin - 36, height: height)
        }
        for view in controls.toggles + [controls.projectButton, controls.directoryButton, controls.maskCheck,
                                        controls.maskField] {
            view.isHidden = false
        }
        top -= FilePalette.marginY

        let rows = min(rowCount, FilePalette.contentRows)
        let listHeight = CGFloat(rows) * contentRowHeight
        scroll.isHidden = rows == 0
        scroll.frame = NSRect(x: 0, y: top - listHeight, width: width, height: listHeight)
        table.tableColumns[0].width = scroll.contentSize.width
        // Con menos alto, la fila elegida puede haber quedado fuera.
        if table.selectedRow >= 0 && rows > 0 { table.scrollRowToVisible(table.selectedRow) }

        let footer = showsFooter
        status.isHidden = !footer
        status.lineBreakMode = .byTruncatingTail
        status.toolTip = status.stringValue
        status.frame = NSRect(x: 2 * margin - 2, y: 9, width: max(0, width - 3 * margin), height: 14)

        let empty = rows == 0 && emptyState != nil
        emptyTitle.isHidden = !empty || emptyTitle.stringValue.isEmpty
        emptyDetail.isHidden = !empty || emptyDetail.stringValue.isEmpty
        if !empty { controls.clearButton.isHidden = true }
        // Centrado en su zona: el título solo, o los tres renglones cuando hay filtros que quitar.
        let middle = (top / 2).rounded(), offset: CGFloat = emptyDetail.stringValue.isEmpty ? -9 : 14
        emptyTitle.frame = NSRect(x: margin, y: middle + offset, width: width - 2 * margin, height: 18)
        emptyDetail.frame = NSRect(x: margin, y: middle - 6, width: width - 2 * margin, height: 16)
        // Con bordes, el marco es mayor que el tamaño intrínseco.
        controls.clearButton.sizeToFit()
        let clearSize = controls.clearButton.frame.size
        controls.clearButton.frame = NSRect(x: ((width - clearSize.width) / 2).rounded(), y: middle - 36,
                                            width: clearSize.width, height: clearSize.height)

        preview.isHidden = rows == 0 || offersFolder
        let bottom = footer ? FilePalette.footerHeight : FilePalette.tightGap
        let gap = footer ? FilePalette.marginY : FilePalette.tightGap
        preview.frame = NSRect(x: 1, y: bottom, width: width - 2,
                               height: max(0, scroll.frame.minY - gap - bottom))
    }
}

/// El campo de la paleta: el texto no pasa por debajo de los botones que lleva dentro.
/// La paleta flota en una ventana propia para no encogerse con la del editor. Va centrada
/// arriba de esa ventana, puede salirse de ella y se cierra con un clic fuera o al cambiar de aplicación.
final class PaletteWindow: NSPanel {
    private let palette: FilePalette
    private weak var anchor: NSView?
    private var clickMonitor: Any?
    private var observers: [NSObjectProtocol] = []
    private static let width: CGFloat = 600
    private static let margin: CGFloat = 8
    /// Lo que sobra de ventana, entre los dos lados, cuando la paleta se estrecha.
    private static let windowInset: CGFloat = 120

    init(palette: FilePalette, anchor: NSView) {
        self.palette = palette
        self.anchor = anchor
        super.init(contentRect: NSRect(x: 0, y: 0, width: PaletteWindow.width, height: 100),
                   styleMask: [.borderless], backing: .buffered, defer: true)
        isReleasedWhenClosed = false
        hidesOnDeactivate = false
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        animationBehavior = .none
        palette.blendingMode = .behindWindow
        // Con el fondo detrás de la ventana, las esquinas de la capa no recortan el desenfoque.
        palette.maskImage = PaletteWindow.mask(radius: 10)
        contentView?.addSubview(palette)
        palette.onRelayout = { [weak self] in self?.place() }
        palette.availableHeight = { [weak self] in self?.screenArea.map { $0.height - 2 * PaletteWindow.margin } }
    }

    override var canBecomeKey: Bool { true }

    /// ⌘W cierra la paleta, no el documento de detrás. Se atiende aquí porque AppKit deja
    /// «Cerrar pestaña» desactivado en una ventana sin botón de cerrar.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if event.modifierFlags.intersection(.deviceIndependentFlagsMask) == .command,
           event.charactersIgnoringModifiers == "w" {
            palette.close(restoreFocus: true)
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    private var screenArea: NSRect? {
        (anchor?.window?.screen ?? NSScreen.main)?.visibleFrame
    }

    func place() {
        guard palette.isOpen, let anchor = anchor, let host = anchor.window, let screen = screenArea else {
            return dismiss()
        }
        let margin = PaletteWindow.margin
        let top = host.convertToScreen(anchor.convert(anchor.safeAreaRect, to: nil)).maxY - margin
        // En ventanas estrechas cede ancho para no quedar a ras de sus bordes.
        let width = min(PaletteWindow.width, host.frame.width - PaletteWindow.windowInset,
                        screen.width - 2 * margin)
        let height = palette.preferredHeight(available: screen.height - 2 * margin)
        let x = min(max(host.frame.midX - width / 2, screen.minX + margin), screen.maxX - margin - width)
        // Si no cabe hacia abajo, sube.
        let y = max(top - height, screen.minY + margin)
        setFrame(NSRect(x: x.rounded(), y: y.rounded(), width: width, height: height), display: false)
        palette.frame = NSRect(x: 0, y: 0, width: width, height: height)
        palette.needsLayout = true
        invalidateShadow()
        if parent == nil {
            host.addChildWindow(self, ordered: .above)
            makeKey()
            watch(host)
        }
    }

    private func watch(_ host: NSWindow) {
        clickMonitor = NSEvent.addLocalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown]) {
            [weak self, weak host] event in
            if let host = host, event.window === host { self?.palette.close(restoreFocus: false) }
            return event
        }
        let center = NotificationCenter.default
        observers = [
            // Otra ventana o pestaña con el teclado la cierra; la hoja para elegir carpeta es suya.
            center.addObserver(forName: NSWindow.didBecomeKeyNotification, object: nil, queue: nil) { [weak self] note in
                guard let self = self, let key = note.object as? NSWindow,
                      key !== self, key.sheetParent !== self else { return }
                // Los clics en la ventana del documento ya la cerraron: si esta recibe el teclado con la
                // paleta abierta (tras la hoja de carpeta o una pestaña nueva), hay que devolvérselo.
                if key === self.parent {
                    DispatchQueue.main.async { if self.parent != nil { self.makeKey() } }
                } else {
                    self.palette.close(restoreFocus: false)
                }
            },
            // Como en Cutefish. Con la hoja de carpeta abierta se queda, para no perder la elección.
            center.addObserver(forName: NSApplication.didResignActiveNotification, object: nil, queue: nil) {
                [weak self] _ in
                guard let self = self, self.attachedSheet == nil else { return }
                self.palette.close(restoreFocus: true)
            },
            center.addObserver(forName: NSWindow.didResizeNotification, object: host, queue: nil) { [weak self] _ in
                self?.place()
            }
        ]
    }

    private func dismiss() {
        guard let host = parent else { return }
        if let monitor = clickMonitor { NSEvent.removeMonitor(monitor) }
        clickMonitor = nil
        observers.forEach(NotificationCenter.default.removeObserver)
        observers = []
        let wasKey = isKeyWindow
        host.removeChildWindow(self)
        orderOut(nil)
        if wasKey { host.makeKey() }
    }

    private static func mask(radius: CGFloat) -> NSImage {
        let side = 2 * radius + 1
        let image = NSImage(size: NSSize(width: side, height: side), flipped: false) { rect in
            NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius).fill()
            return true
        }
        image.capInsets = NSEdgeInsets(top: radius, left: radius, bottom: radius, right: radius)
        image.resizingMode = .stretch
        return image
    }
}

private final class PaletteSearchField: NSSearchField {
    override class var cellClass: AnyClass? {
        get { PaletteSearchCell.self }
        set {}
    }
    var trailingReserve: CGFloat {
        get { (cell as? PaletteSearchCell)?.trailingReserve ?? 0 }
        set {
            (cell as? PaletteSearchCell)?.trailingReserve = newValue
            needsDisplay = true
        }
    }
}

private final class PaletteSearchCell: NSSearchFieldCell {
    var trailingReserve: CGFloat = 0

    private func trimmed(_ rect: NSRect) -> NSRect {
        NSRect(x: rect.minX, y: rect.minY, width: max(0, rect.width - trailingReserve), height: rect.height)
    }

    // El editor de texto pone su puntero allí donde llega, aunque haya un botón encima: se le recorta a él.
    override func select(withFrame rect: NSRect, in controlView: NSView, editor textObj: NSText, delegate: Any?,
                         start selStart: Int, length selLength: Int) {
        super.select(withFrame: trimmed(rect), in: controlView, editor: textObj, delegate: delegate,
                     start: selStart, length: selLength)
    }

    override func edit(withFrame rect: NSRect, in controlView: NSView, editor textObj: NSText, delegate: Any?,
                       event: NSEvent?) {
        super.edit(withFrame: trimmed(rect), in: controlView, editor: textObj, delegate: delegate, event: event)
    }

    override func searchTextRect(forBounds rect: NSRect) -> NSRect {
        var text = super.searchTextRect(forBounds: rect)
        text.size.width = max(0, min(text.width, rect.maxX - trailingReserve - text.minX))
        return text
    }

    // Sin editor, el campo pondría el puntero de texto en todo su ancho.
    override func resetCursorRect(_ cellFrame: NSRect, in controlView: NSView) {
        super.resetCursorRect(trimmed(cellFrame), in: controlView)
    }
}
