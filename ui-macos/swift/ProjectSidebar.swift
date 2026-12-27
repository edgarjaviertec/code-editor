import AppKit

/// Una pestaña de la ventana, tal como la lista la barra.
/// De un archivo remoto: publicado, con algo por subir o subiendo.
enum UploadState { case clean, pending, uploading }

struct OpenDocument: Equatable {
    let id: UInt64
    let title: String
    let modified: Bool
    /// El de la pestaña que se está viendo.
    let active: Bool
    /// Vacío si aún no se ha guardado.
    var path: String? = nil
    /// Solo en los remotos.
    var upload: UploadState? = nil
    /// Un remoto que aún se está trayendo: ocupa su fila, sin pestaña detrás.
    var loading = false
}

/// Un símbolo del color del texto. Como plantilla, la barra lateral le pondría el de acento o lo atenuaría.
func textColored(_ name: String, _ description: String) -> NSImage {
    let symbol = NSImage(systemSymbolName: name, accessibilityDescription: description)!
    let image = NSImage(size: symbol.size, flipped: false) { area in
        symbol.draw(in: area)
        NSColor.labelColor.set()
        area.fill(using: .sourceIn)
        return true
    }
    image.accessibilityDescription = description
    return image
}

/// Los símbolos anchos miden 19 puntos: en un hueco menor se encogen y se ven borrosos.
private let iconWidth: CGFloat = 20

private func fixIconSize(_ image: NSImageView) {
    image.imageScaling = .scaleNone
    image.widthAnchor.constraint(equalToConstant: iconWidth).isActive = true
}

/// Lo que el menú de una fila remota puede cambiar. Aquí, porque las pruebas de texto compilan la barra suelta.
enum RemoteAction: Int { case newFile, newFolder, rename, duplicate, delete, copyPath }

/// NSOutlineView identifica sus filas por referencia: hay un objeto por fila.
private final class Item {
    enum Kind {
        case section(String)
        case document(OpenDocument)
        case node(ProjectRow)
        /// Lo remoto: el perfil, una fila del árbol y la espera de todo el árbol.
        case server(String)
        case remote(RemoteTree.Row)
        case connecting
        /// Bajo una carpeta sin nada, local o remota.
        case empty
    }
    var kind: Kind
    var children: [Item] = []

    init(_ kind: Kind) {
        self.kind = kind
    }

    var node: ProjectRow? {
        if case .node(let row) = kind { return row }
        return nil
    }
    var remote: RemoteTree.Row? {
        if case .remote(let row) = kind { return row }
        return nil
    }
    /// Las que empiezan donde el galón: no son parte del árbol.
    var isFlush: Bool {
        switch kind {
        case .server, .connecting: return true
        default: return false
        }
    }
    var isSelectable: Bool {
        switch kind {
        case .document(let document): return !document.loading
        case .node: return true
        case .remote(let row): return row.kind != Int(CE_ROW_LOADING) && row.kind != Int(CE_ROW_EMPTY)
        default: return false
        }
    }
    var isSection: Bool {
        if case .section = kind { return true }
        return false
    }
}

private final class SidebarOutline: NSOutlineView {
    /// La fila sobre la que se abrió el menú. Sin llamar a «super», AppKit no le dibuja su borde alrededor.
    private(set) var menuRow = -1
    private(set) var isDropping = false

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        isDropping = true
        return super.draggingEntered(sender)
    }

    override func draggingExited(_ sender: NSDraggingInfo?) {
        isDropping = false
        super.draggingExited(sender)
    }

    // NSOutlineView no implementa este aviso: llamar a «super» lanza una excepción.
    override func draggingEnded(_ sender: NSDraggingInfo) {
        isDropping = false
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        menuRow = row(at: convert(event.locationInWindow, from: nil))
        return menu
    }

    private var menuMark: NSView?

    /// Mientras el menú está abierto, la fila sobre la que actúa. La selección, que dice qué archivo está abierto,
    /// no se mueve.
    func markMenuRow(_ marked: Bool) {
        menuMark?.removeFromSuperview()
        menuMark = nil
        guard marked, menuRow >= 0, !isRowSelected(menuRow),
              let row = rowView(atRow: menuRow, makeIfNecessary: false) else { return }
        let mark = MenuRowMark(frame: row.bounds)
        mark.autoresizingMask = [.width, .height]
        row.addSubview(mark, positioned: .below, relativeTo: nil)
        menuMark = mark
    }

    override func frameOfCell(atColumn column: Int, row: Int) -> NSRect {
        var frame = super.frameOfCell(atColumn: column, row: row)
        if (item(atRow: row) as? Item)?.isFlush == true {
            // Sin nada desplegable, AppKit ya trae las filas más a la izquierda: el tope es donde caen con carpetas.
            let x = max(frame.origin.x - 14, 13)
            frame.size.width += frame.origin.x - x
            frame.origin.x = x
        }
        return frame
    }
}

/// Archivos abiertos, carpetas y árbol remoto de la ventana. Cada pestaña tiene su vista del mismo proyecto.
private final class MenuRowMark: NSView {
    override func draw(_ dirtyRect: NSRect) {
        NSColor.labelColor.withAlphaComponent(0.07).setFill()
        NSBezierPath(roundedRect: bounds.insetBy(dx: 10, dy: 0), xRadius: 5, yRadius: 5).fill()
    }
}

final class ProjectSidebar: NSView, NSOutlineViewDataSource, NSOutlineViewDelegate, NSMenuDelegate {
    var openFile: ((URL) -> Void)?
    /// El divisor que la contiene la pliega o la despliega.
    var onVisibility: ((Bool) -> Void)?
    var selectDocument: ((UInt64) -> Void)?
    var closeDocument: ((UInt64) -> Void)?
    var searchFolder: ((String) -> Void)?
    var documents: [OpenDocument] = [] {
        // Se asigna en cada tecla: solo se recarga si algo cambió.
        didSet {
            if documents.first(where: \.active)?.id != oldValue.first(where: \.active)?.id {
                markedNode = nil
                markedPath = nil
            }
            if documents != oldValue { refreshRows() }
        }
    }
    /// Lo pulsado en un árbol; sin ello, el árbol local marca el archivo activo.
    private var markedNode: UInt64?
    private var markedPath: String?
    var disconnect: (() -> Void)?
    /// El lote en marcha, al pie y fuera de lo que se desplaza.
    var transfer: TransferProgress? {
        didSet {
            guard transfer != oldValue else { return }
            footer.show(transfer)
            if (transfer == nil) != (oldValue == nil) { needsLayout = true }
        }
    }
    let footer = TransferView(.sidebar)
    /// Sin ruta, la carpeta conectada.
    var uploadTo: ((String?) -> Void)?
    var uploadFolderTo: ((String?) -> Void)?
    var downloadFile: ((String) -> Void)?
    /// Con la carpeta en «nuevo», y la fila en lo demás.
    var operate: ((RemoteAction, String) -> Void)?
    /// Archivos soltados sobre una carpeta remota.
    var uploadDropped: (([URL], String) -> Void)?
    /// Una fila remota soltada fuera: descargarla en esa dirección y avisar al terminar.
    var deliver: ((String, URL, @escaping (Bool) -> Void) -> Void)?
    var openRemote: ((String) -> Void)?
    var remote: RemoteTree? {
        didSet {
            if remote !== oldValue {
                markedPath = nil
                remoteItems = [:]
                refreshRows()
            }
        }
    }
    var project: ProjectWorkspace? {
        didSet { refreshRows() }
    }
    let outline: NSOutlineView = SidebarOutline()
    private var menuItem: Item? {
        (outline as? SidebarOutline).flatMap { outline.item(atRow: $0.menuRow) as? Item }
    }
    private let scroll = NSScrollView()
    private var items: [UInt64: Item] = [:]
    private var documentItems: [UInt64: Item] = [:]
    private let openSection = Item(.section(localized("Open Files")))
    private let folderSection = Item(.section(localized("Folders")))
    private let remoteSection = Item(.section(localized("Remote")))
    /// Por ruta, para que las filas conserven su identidad entre lecturas.
    private var remoteItems: [String: Item] = [:]
    private var emptyItems: [UInt64: Item] = [:]
    private var sections: [Item] = []
    private var restoring = false

    override init(frame: NSRect) {
        super.init(frame: frame)
        setAccessibilityIdentifier("editor:sidebar")
        // Las carpetas se pueden soltar también sobre la barra.
        registerForDraggedTypes([.fileURL])

        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("name"))
        column.resizingMask = .autoresizingMask
        outline.addTableColumn(column)
        outline.outlineTableColumn = column
        outline.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        outline.headerView = nil
        // Por defecto AppKit deja el título de sección fijo arriba, encima de las filas.
        outline.floatsGroupRows = false
        outline.style = .sourceList
        outline.indentationPerLevel = 12
        // El foco se queda en el texto al usar el árbol.
        outline.refusesFirstResponder = true
        // Dos marcas: la de «Archivos abiertos» y la del árbol.
        outline.allowsMultipleSelection = true
        outline.dataSource = self
        outline.delegate = self
        outline.target = self
        outline.action = #selector(clickAction)
        outline.doubleAction = #selector(doubleClickAction)
        let menu = NSMenu()
        menu.delegate = self
        outline.menu = menu
        outline.registerForDraggedTypes([.fileURL])
        outline.setDraggingSourceOperationMask(.copy, forLocal: false)

        scroll.documentView = outline
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled),
                                               name: NSView.boundsDidChangeNotification, object: scroll.contentView)
        addSubview(scroll)
        addSubview(footer)
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    deinit {
        NotificationCenter.default.removeObserver(self)
    }

    override func layout() {
        super.layout()
        // La barra llega hasta arriba: el árbol empieza bajo los botones de la ventana.
        let below = transfer == nil ? 0 : TransferView.sidebarHeight
        footer.frame = NSRect(x: 0, y: 0, width: bounds.width, height: below)
        footer.needsLayout = true
        scroll.frame = NSRect(x: 0, y: below, width: bounds.width,
                              height: max(0, bounds.height - safeAreaInsets.top - below))
        outline.sizeLastColumnToFit()
    }

    func addFolder() {
        // El panel no bloquea: la carpeta va al proyecto de la ventana que la pidió.
        guard let project = project else { return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = true
        panel.begin { [weak self] response in
            if response == .OK { self?.add(panel.urls, to: project) }
        }
    }

    func add(_ folders: [URL], to project: ProjectWorkspace) {
        project.isSidebarVisible = true
        for url in folders {
            do {
                try project.addRoot(url)
            } catch {
                NSAlert(error: error).runModal()
            }
        }
    }

    private func dropped(_ info: NSDraggingInfo) -> [URL] {
        let options: [NSPasteboard.ReadingOptionKey: Any] = [.urlReadingFileURLsOnly: true]
        return info.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: options) as? [URL] ?? []
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        dropped(sender).isEmpty ? [] : .copy
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        let urls = dropped(sender)
        urls.forEach { openFile?($0) }
        return !urls.isEmpty
    }

    /// La carpeta remota que recibiría lo soltado en `point`; nil fuera de «Remoto».
    private func uploadFolder(at point: NSPoint) -> String? {
        guard let remote = remote, !remote.isRefreshing else { return nil }
        let title = outline.row(forItem: remoteSection)
        guard title >= 0 else { return nil }
        let row = outline.row(at: point)
        // «Remoto» es la última sección: lo que queda debajo de las filas también es suyo.
        if row < 0 { return point.y > outline.rect(ofRow: outline.numberOfRows - 1).maxY ? remote.root : nil }
        guard row >= title else { return nil }
        guard let node = (outline.item(atRow: row) as? Item)?.remote else { return remote.root }
        return node.kind == Int(CE_ROW_FILE) ? (node.path as NSString).deletingLastPathComponent : node.path
    }

    /// Las filas remotas salen como promesa de archivo: se descargan al soltarlas.
    func outlineView(_ outlineView: NSOutlineView, pasteboardWriterForItem item: Any) -> NSPasteboardWriting? {
        guard case .remote(let row) = (item as? Item)?.kind,
              row.kind != Int(CE_ROW_LOADING), row.kind != Int(CE_ROW_EMPTY), row.path != "/" else { return nil }
        let type = row.kind == Int(CE_ROW_DIRECTORY) ? "public.folder" : "public.data"
        let promise = NSFilePromiseProvider(fileType: type, delegate: self)
        promise.userInfo = row.path
        return promise
    }

    func outlineView(_ outlineView: NSOutlineView, validateDrop info: NSDraggingInfo, proposedItem item: Any?,
                     proposedChildIndex index: Int) -> NSDragOperation {
        let urls = dropped(info)
        guard !urls.isEmpty else { return [] }
        guard let folder = uploadFolder(at: outline.convert(info.draggingLocation, from: nil)) else {
            // Fuera de «Remoto» se abre, sin resaltar nada.
            outline.draggingDestinationFeedbackStyle = .none
            outline.setDropItem(nil, dropChildIndex: NSOutlineViewDropOnItemIndex)
            return .copy
        }
        outline.draggingDestinationFeedbackStyle = .sourceList
        // Sin fila propia para la raíz, la representa la del servidor.
        outline.setDropItem(remoteItems[folder] ?? remoteItems["server"],
                            dropChildIndex: NSOutlineViewDropOnItemIndex)
        return .copy
    }

    func outlineView(_ outlineView: NSOutlineView, acceptDrop info: NSDraggingInfo, item: Any?,
                     childIndex index: Int) -> Bool {
        let urls = dropped(info)
        if let folder = uploadFolder(at: outline.convert(info.draggingLocation, from: nil)) {
            // La pregunta de reemplazar no puede abrirse con el arrastre sin terminar.
            DispatchQueue.main.async { [weak self] in self?.uploadDropped?(urls, folder) }
        } else {
            urls.forEach { openFile?($0) }
        }
        return !urls.isEmpty
    }

    func activate(_ node: UInt64) {
        if let url = project?.activate(node) { openFile?(url) }
    }

    func refreshRows() {
        onVisibility?(project?.isSidebarVisible == true)
        restoring = true
        rebuild()
        outline.reloadData()
        sections.forEach { outline.expandItem($0) }
        expand(folderSection.children)
        expand(remoteSection.children)
        selectActive()
        if let project = project {
            scroll.contentView.scroll(to: NSPoint(x: 0, y: project.scrollOffset - scroll.contentInsets.top))
            scroll.reflectScrolledClipView(scroll.contentView)
        }
        restoring = false
    }

    /// El modelo da las filas visibles en orden, con su profundidad.
    private func rebuild() {
        var openItems: [UInt64: Item] = [:]
        openSection.children = documents.map { document in
            let item = documentItems[document.id] ?? Item(.document(document))
            item.kind = .document(document)
            openItems[document.id] = item
            return item
        }
        documentItems = openItems

        var kept: [UInt64: Item] = [:]
        var keptEmpty: [UInt64: Item] = [:]
        var parents: [Item] = []
        var roots: [Item] = []
        for row in project?.rows ?? [] {
            let item = items[row.id] ?? Item(.node(row))
            item.kind = .node(row)
            item.children = []
            kept[row.id] = item
            parents.removeLast(max(0, parents.count - row.depth))
            if let parent = parents.last { parent.children.append(item) } else { roots.append(item) }
            parents.append(item)
            if row.empty {
                let empty = emptyItems[row.id] ?? Item(.empty)
                keptEmpty[row.id] = empty
                item.children = [empty]
            }
        }
        items = kept
        emptyItems = keptEmpty
        folderSection.children = roots
        rebuildRemote()
        sections = [openSection, folderSection, remoteSection].filter { !$0.children.isEmpty }
    }

    private func rebuildRemote() {
        guard let remote = remote else {
            remoteSection.children = []
            return
        }
        var kept: [String: Item] = [:]
        func item(_ key: String, _ kind: Item.Kind) -> Item {
            let item = remoteItems[key] ?? Item(kind)
            item.kind = kind
            item.children = []
            kept[key] = item
            return item
        }
        var roots = [item("server", .server(remote.name))]
        if remote.isRefreshing {
            roots.append(item("connecting", .connecting))
        } else {
            var parents: [Item] = []
            // La fila del servidor ya representa «/»; una carpeta conectada sí se muestra.
            let rows = remote.rows
            let hidden = rows.first?.path == "/" ? 1 : 0
            for row in rows.dropFirst(hidden) {
                let waiting = row.kind == Int(CE_ROW_LOADING) || row.kind == Int(CE_ROW_EMPTY)
                let node = item((waiting ? "…" : "") + row.path, .remote(row))
                parents.removeLast(max(0, parents.count - (row.depth - hidden)))
                if let parent = parents.last { parent.children.append(node) } else { roots.append(node) }
                parents.append(node)
            }
        }
        remoteItems = kept
        remoteSection.children = roots
    }

    /// Marca la pestaña activa en «Archivos abiertos» y, en el árbol, la carpeta pulsada o ese mismo archivo.
    /// No despliega nada: una fila oculta se marca cuando se abre su carpeta.
    private func selectActive() {
        let active = documents.first(where: \.active)
        let marked = markedPath.flatMap { remoteItems[$0] } ?? markedNode.flatMap { items[$0] }
            ?? active?.path.flatMap(fileItem)
        let rows = [active.flatMap { documentItems[$0.id] }, marked]
            .compactMap { $0.map(outline.row(forItem:)) }
            .filter { $0 >= 0 }
        outline.selectRowIndexes(IndexSet(rows), byExtendingSelection: false)
    }

    /// Al volver a la pestaña, el árbol marca otra vez su archivo.
    func clearFolderMark() {
        guard markedNode != nil || markedPath != nil else { return }
        markedNode = nil
        markedPath = nil
        selectActive()
    }

    private func fileItem(_ path: String) -> Item? {
        // El documento trae la ruta sin enlaces y el árbol la de la raíz tal como se abrió.
        let url = URL(fileURLWithPath: path).resolvingSymlinksInPath()
        let name = url.lastPathComponent.precomposedStringWithCanonicalMapping
        return items.values.first {
            guard let row = $0.node, !row.directory,
                  row.name.precomposedStringWithCanonicalMapping == name else { return false }
            return row.url.resolvingSymlinksInPath().path.precomposedStringWithCanonicalMapping
                == url.path.precomposedStringWithCanonicalMapping
        }
    }

    private func expand(_ list: [Item]) {
        for item in list {
            let expanded: Bool
            if let row = item.node, row.directory {
                expanded = row.expanded
            } else if let row = item.remote, row.kind == Int(CE_ROW_DIRECTORY) {
                expanded = row.expanded
            } else {
                continue
            }
            if expanded {
                outline.expandItem(item)
                expand(item.children)
            } else {
                outline.collapseItem(item)
            }
        }
    }

    @objc private func scrolled() {
        if !restoring {
            project?.scrollOffset = scroll.contentView.bounds.origin.y + scroll.contentInsets.top
        }
    }

    private var clickedItem: Item? {
        outline.item(atRow: outline.clickedRow) as? Item
    }

    @objc private func clickAction() {
        switch clickedItem?.kind {
        case .document(let document) where !document.loading:
            markedNode = nil
            markedPath = nil
            selectDocument?(document.id)
            selectActive()
        case .node(let row):
            project?.sidebarFolder = (row.directory ? row.url : row.url.deletingLastPathComponent()).path
            // Un clic solo selecciona; el doble clic abre.
            markedNode = row.id
            markedPath = nil
            selectActive()
        case .remote(let row):
            markedPath = row.path
            markedNode = nil
            selectActive()
        default:
            selectActive()
        }
    }

    @objc private func doubleClickAction() {
        switch clickedItem?.kind {
        case .node(let row): activate(row.id)
        case .remote(let row) where row.kind == Int(CE_ROW_DIRECTORY): remote?.toggle(row.path)
        case .remote(let row) where row.kind == Int(CE_ROW_FILE): openRemote?(row.path)
        default: break
        }
    }

    func outlineView(_ outlineView: NSOutlineView, numberOfChildrenOfItem item: Any?) -> Int {
        (item as? Item)?.children.count ?? sections.count
    }

    func outlineView(_ outlineView: NSOutlineView, child index: Int, ofItem item: Any?) -> Any {
        (item as? Item)?.children[index] ?? sections[index]
    }

    func outlineView(_ outlineView: NSOutlineView, isItemExpandable item: Any) -> Bool {
        guard let item = item as? Item else { return false }
        return item.isSection || item.node?.directory == true || item.remote?.kind == Int(CE_ROW_DIRECTORY)
    }

    func outlineView(_ outlineView: NSOutlineView, isGroupItem item: Any) -> Bool {
        (item as? Item)?.isSection == true
    }

    func outlineView(_ outlineView: NSOutlineView, shouldSelectItem item: Any) -> Bool {
        (item as? Item)?.isSelectable == true
    }

    // El título queda arriba de su fila: el resto del alto es el margen inferior.
    func outlineView(_ outlineView: NSOutlineView, heightOfRowByItem item: Any) -> CGFloat {
        guard let item = item as? Item else { return 24 }
        return item.isSection ? 28 : 24
    }

    // El triángulo pide el cambio al modelo, que es quien expande después de leer.
    func outlineView(_ outlineView: NSOutlineView, shouldExpandItem item: Any) -> Bool {
        forward(item)
    }

    func outlineView(_ outlineView: NSOutlineView, shouldCollapseItem item: Any) -> Bool {
        // Las secciones quedan siempre abiertas.
        (item as? Item)?.isSection == true ? false : forward(item)
    }

    private func forward(_ item: Any) -> Bool {
        if restoring { return true }
        // AppKit despliega la carpeta bajo un arrastre; recargar el árbol en ese momento pierde lo soltado.
        if (outline as? SidebarOutline)?.isDropping == true { return false }
        // Más tarde: recargar el árbol desde su propio delegado no es seguro.
        if let id = (item as? Item)?.node?.id {
            DispatchQueue.main.async { [weak self] in self?.activate(id) }
        } else if let path = (item as? Item)?.remote?.path {
            DispatchQueue.main.async { [weak self] in self?.remote?.toggle(path) }
        }
        return false
    }

    func outlineView(_ outlineView: NSOutlineView, viewFor column: NSTableColumn?, item: Any) -> NSView? {
        guard let item = item as? Item else { return nil }
        switch item.kind {
        case .section(let title):
            let identifier = NSUserInterfaceItemIdentifier("section")
            let cell = outline.makeView(withIdentifier: identifier, owner: self) as? NSTableCellView
                ?? makeSection(identifier)
            cell.textField?.stringValue = title
            return cell
        case .document(let document):
            let identifier = NSUserInterfaceItemIdentifier("document")
            let cell = outline.makeView(withIdentifier: identifier, owner: self) as? DocumentCell
                ?? DocumentCell(identifier)
            cell.show(document)
            // Más tarde: cerrar destruye la ventana que contiene este botón.
            cell.onClose = { [weak self] in
                DispatchQueue.main.async { self?.closeDocument?(document.id) }
            }
            return cell
        case .node(let row):
            let identifier = NSUserInterfaceItemIdentifier("row")
            let cell = outline.makeView(withIdentifier: identifier, owner: self) as? NSTableCellView
                ?? makeCell(identifier)
            cell.textField?.stringValue = row.name + (row.error.isEmpty ? "" : "  ⚠︎")
            cell.imageView?.image = textColored(row.directory ? "folder" : "doc.text",
                                                row.directory ? localized("Folder") : localized("File"))
            cell.toolTip = row.error.isEmpty ? row.url.path : row.error
            return cell
        case .server(let name):
            let cell = ServerNameCell(name)
            cell.onEject = { [weak self] in DispatchQueue.main.async { self?.disconnect?() } }
            return cell
        case .connecting:
            return WaitingCell(localized("Connecting…"), centered: true)
        case .empty:
            return emptyCell()
        case .remote(let row):
            if row.kind == Int(CE_ROW_LOADING) { return WaitingCell(localized("Loading…"), centered: false) }
            if row.kind == Int(CE_ROW_EMPTY) { return emptyCell() }
            let identifier = NSUserInterfaceItemIdentifier("row")
            let cell = outline.makeView(withIdentifier: identifier, owner: self) as? NSTableCellView
                ?? makeCell(identifier)
            let directory = row.kind == Int(CE_ROW_DIRECTORY)
            cell.textField?.stringValue = row.name
            cell.imageView?.image = textColored(directory ? "folder" : "doc.text",
                                                directory ? localized("Folder") : localized("File"))
            cell.toolTip = row.path
            return cell
        }
    }

    private func makeSection(_ identifier: NSUserInterfaceItemIdentifier) -> NSTableCellView {
        let cell = NSTableCellView()
        cell.identifier = identifier
        let text = NSTextField(labelWithString: "")
        text.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(text)
        cell.textField = text
        NSLayoutConstraint.activate([
            text.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 2),
            text.trailingAnchor.constraint(equalTo: cell.trailingAnchor),
            text.centerYAnchor.constraint(equalTo: cell.centerYAnchor, constant: -4)
        ])
        return cell
    }

    private func makeCell(_ identifier: NSUserInterfaceItemIdentifier) -> NSTableCellView {
        let cell = NSTableCellView()
        cell.identifier = identifier
        let image = NSImageView()
        let text = NSTextField(labelWithString: "")
        text.lineBreakMode = .byTruncatingMiddle
        for view in [image, text] {
            view.translatesAutoresizingMaskIntoConstraints = false
            cell.addSubview(view)
        }
        cell.imageView = image
        cell.textField = text
        fixIconSize(image)
        NSLayoutConstraint.activate([
            image.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 2),
            image.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
            text.leadingAnchor.constraint(equalTo: image.trailingAnchor, constant: 5),
            text.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -2),
            text.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
        ])
        return cell
    }

    private func emptyCell() -> NSView {
        let text = NSTextField(labelWithString: localized("Empty"))
        text.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        text.textColor = .secondaryLabelColor
        let cell = NSTableCellView()
        text.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(text)
        NSLayoutConstraint.activate([
            // Donde empieza el icono de un archivo de la carpeta.
            text.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 6),
            text.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
        ])
        return cell
    }

    func menuWillOpen(_ menu: NSMenu) {
        (outline as? SidebarOutline)?.markMenuRow(menu.numberOfItems > 0)
    }

    func menuDidClose(_ menu: NSMenu) {
        (outline as? SidebarOutline)?.markMenuRow(false)
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        switch menuItem?.kind {
        case .remote(let row) where row.kind != Int(CE_ROW_EMPTY) && row.kind != Int(CE_ROW_LOADING):
            let directory = row.kind == Int(CE_ROW_DIRECTORY)
            let folder = directory ? row.path : (row.path as NSString).deletingLastPathComponent
            addCreation(menu, folder)
            addTransfer(menu, localized("Upload Files…"), #selector(uploadAction(_:)), folder)
            addTransfer(menu, localized("Upload Folder…"), #selector(uploadFolderAction(_:)), folder)
            addTransfer(menu, localized("Download To…"), #selector(downloadAction(_:)), row.path)
            menu.addItem(.separator())
            addOperation(menu, localized("Rename…"), .rename, row.path)
            if !directory {
                addOperation(menu, localized("Duplicate…"), .duplicate, row.path)
                addOperation(menu, localized("Delete…"), .delete, row.path)
            }
            addOperation(menu, localized("Copy Path"), .copyPath, row.path)
            menu.addItem(.separator())
            // Sobre un archivo se actualiza todo.
            addTransfer(menu, localized("Refresh"), #selector(refreshRemote(_:)),
                        directory && row.expanded ? row.path : nil)
        // La carpeta que se ve vacía también recibe archivos.
        case .remote(let row) where row.kind == Int(CE_ROW_EMPTY):
            addCreation(menu, row.path)
            addTransfer(menu, localized("Upload Files…"), #selector(uploadAction(_:)), row.path)
            addTransfer(menu, localized("Upload Folder…"), #selector(uploadFolderAction(_:)), row.path)
        case .server:
            guard let root = remote?.root else { break }
            addCreation(menu, root)
            addTransfer(menu, localized("Upload Files…"), #selector(uploadAction(_:)), nil)
            addTransfer(menu, localized("Upload Folder…"), #selector(uploadFolderAction(_:)), nil)
            menu.addItem(.separator())
            addOperation(menu, localized("Copy Path"), .copyPath, root)
            addTransfer(menu, localized("Refresh"), #selector(refreshRemote(_:)), nil)
        default: break
        }
        guard let row = menuItem?.node, row.directory else { return }
        func add(_ title: String, _ action: Selector) {
            let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
            item.target = self
            item.representedObject = row.id
        }
        add(localized("Find in This Folder…"), #selector(searchAction(_:)))
        add(localized("Refresh"), #selector(refreshAction(_:)))
        if row.depth == 0 { add(localized("Remove Folder"), #selector(removeAction(_:))) }
    }

    private func addTransfer(_ menu: NSMenu, _ title: String, _ action: Selector, _ path: String?) {
        let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
        item.target = self
        item.representedObject = path
    }

    private func addCreation(_ menu: NSMenu, _ folder: String) {
        addOperation(menu, localized("New File…"), .newFile, folder)
        addOperation(menu, localized("New Folder…"), .newFolder, folder)
        menu.addItem(.separator())
    }

    private func addOperation(_ menu: NSMenu, _ title: String, _ action: RemoteAction, _ path: String) {
        addTransfer(menu, title, #selector(operationAction(_:)), path)
        menu.items.last?.tag = action.rawValue
    }

    @objc private func operationAction(_ sender: NSMenuItem) {
        guard let action = RemoteAction(rawValue: sender.tag), let path = sender.representedObject as? String
        else { return }
        operate?(action, path)
    }

    /// Queda marcada en cuanto el árbol la enseñe.
    func selectRemote(_ path: String) {
        markedNode = nil
        markedPath = path
        refreshRows()
    }

    /// Sin ruta, a la carpeta conectada.
    @objc private func uploadAction(_ sender: NSMenuItem) {
        uploadTo?(sender.representedObject as? String)
    }

    @objc private func uploadFolderAction(_ sender: NSMenuItem) {
        uploadFolderTo?(sender.representedObject as? String)
    }

    @objc private func downloadAction(_ sender: NSMenuItem) {
        if let path = sender.representedObject as? String { downloadFile?(path) }
    }

    @objc private func refreshRemote(_ sender: NSMenuItem) {
        remote?.refresh(sender.representedObject as? String)
    }

    @objc private func searchAction(_ sender: NSMenuItem) {
        guard let node = sender.representedObject as? UInt64,
              let row = project?.rows.first(where: { $0.id == node }) else { return }
        searchFolder?(String(decoding: row.path, as: UTF8.self))
    }

    @objc private func refreshAction(_ sender: NSMenuItem) {
        if let node = sender.representedObject as? UInt64 { project?.refresh(node) }
    }

    @objc private func removeAction(_ sender: NSMenuItem) {
        if let node = sender.representedObject as? UInt64 { project?.removeRoot(node) }
    }
}

/// Un archivo abierto: a la izquierda, la «×» o, si tiene cambios, un punto hasta que pasa el ratón.
private final class DocumentCell: NSTableCellView {
    var onClose: (() -> Void)?
    private let close = NSButton()
    private var modified = false
    private var upload: UploadState?
    private var loading = false
    private var spinner: NSProgressIndicator?
    private var hovered = false

    init(_ identifier: NSUserInterfaceItemIdentifier) {
        super.init(frame: .zero)
        self.identifier = identifier
        close.isBordered = false
        close.imagePosition = .imageOnly
        close.contentTintColor = .secondaryLabelColor
        close.target = self
        close.action = #selector(closeAction)
        close.refusesFirstResponder = true
        close.setAccessibilityLabel(localized("Close file"))
        let image = NSImageView(image: textColored("doc.text", localized("File")))
        let text = NSTextField(labelWithString: "")
        text.lineBreakMode = .byTruncatingMiddle
        for view in [close, image, text] {
            view.translatesAutoresizingMaskIntoConstraints = false
            addSubview(view)
        }
        imageView = image
        textField = text
        fixIconSize(image)
        NSLayoutConstraint.activate([
            close.leadingAnchor.constraint(equalTo: leadingAnchor),
            close.centerYAnchor.constraint(equalTo: centerYAnchor),
            close.widthAnchor.constraint(equalToConstant: 14),
            image.leadingAnchor.constraint(equalTo: close.trailingAnchor, constant: 2),
            image.centerYAnchor.constraint(equalTo: centerYAnchor),
            text.leadingAnchor.constraint(equalTo: image.trailingAnchor, constant: 5),
            text.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -2),
            text.centerYAnchor.constraint(equalTo: centerYAnchor)
        ])
    }

    required init?(coder: NSCoder) { fatalError("La fila se crea solo desde código") }

    func show(_ document: OpenDocument) {
        textField?.stringValue = document.title
        modified = document.modified
        upload = document.upload
        loading = document.loading
        hovered = false
        update()
    }

    private func update() {
        // En un remoto, la nube ocupa el sitio del punto; al pasar el ratón vuelve la «×».
        let waiting = loading || (upload == .uploading && !hovered)
        if waiting, spinner == nil {
            let view = NSProgressIndicator()
            view.style = .spinning
            view.controlSize = .small
            view.translatesAutoresizingMaskIntoConstraints = false
            addSubview(view)
            NSLayoutConstraint.activate([
                view.centerXAnchor.constraint(equalTo: close.centerXAnchor),
                view.centerYAnchor.constraint(equalTo: close.centerYAnchor),
                view.widthAnchor.constraint(equalToConstant: 14),
                view.heightAnchor.constraint(equalToConstant: 14)
            ])
            view.startAnimation(nil)
            spinner = view
        } else if !waiting {
            spinner?.removeFromSuperview()
            spinner = nil
        }
        close.isHidden = waiting
        if upload == .pending && !hovered {
            close.image = NSImage(systemSymbolName: "icloud.and.arrow.up",
                                  accessibilityDescription: localized("Not uploaded"))?
                .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 10, weight: .semibold))
            close.isEnabled = false
            return
        }
        let dot = modified && !hovered
        let size = NSImage.SymbolConfiguration(pointSize: dot ? 6 : 9, weight: .semibold)
        close.image = NSImage(systemSymbolName: dot ? "circle.fill" : "xmark",
                              accessibilityDescription: dot ? localized("Modified") : localized("Close"))?
            .withSymbolConfiguration(size)
        close.isEnabled = !dot
    }

    @objc private func closeAction() { onClose?() }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeInActiveApp,
                                                               .inVisibleRect], owner: self))
    }

    override func mouseEntered(with event: NSEvent) {
        hovered = true
        update()
    }

    override func mouseExited(with event: NSEvent) {
        hovered = false
        update()
    }
}

/// El perfil conectado, con el botón para desconectar junto a su nombre.
private final class ServerNameCell: NSTableCellView {
    var onEject: (() -> Void)?

    init(_ name: String) {
        super.init(frame: .zero)
        let image = NSImageView(image: textColored("server.rack", localized("Server")))
        let text = NSTextField(labelWithString: name)
        text.lineBreakMode = .byTruncatingTail
        let eject = NSButton()
        eject.isBordered = false
        eject.imagePosition = .imageOnly
        eject.image = NSImage(systemSymbolName: "eject.fill", accessibilityDescription: localized("Disconnect"))?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 10, weight: .regular))
        eject.contentTintColor = .labelColor
        eject.toolTip = localized("Disconnect")
        eject.refusesFirstResponder = true
        eject.target = self
        eject.action = #selector(ejectAction)
        for view in [image, text, eject] {
            view.translatesAutoresizingMaskIntoConstraints = false
            addSubview(view)
        }
        textField = text
        text.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        fixIconSize(image)
        NSLayoutConstraint.activate([
            image.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 2),
            image.centerYAnchor.constraint(equalTo: centerYAnchor),
            text.leadingAnchor.constraint(equalTo: image.trailingAnchor, constant: 5),
            text.centerYAnchor.constraint(equalTo: centerYAnchor),
            eject.leadingAnchor.constraint(equalTo: text.trailingAnchor, constant: 8),
            eject.trailingAnchor.constraint(lessThanOrEqualTo: trailingAnchor, constant: -2),
            eject.centerYAnchor.constraint(equalTo: centerYAnchor),
            eject.widthAnchor.constraint(equalToConstant: 16)
        ])
    }

    required init?(coder: NSCoder) { fatalError("La fila se crea solo desde código") }

    @objc private func ejectAction() { onEject?() }
}

/// El indicador y qué se espera: centrado para todo el árbol, o en el sitio de un archivo bajo su carpeta.
private final class WaitingCell: NSTableCellView {
    init(_ title: String, centered: Bool) {
        super.init(frame: .zero)
        let spinner = NSProgressIndicator()
        spinner.style = .spinning
        spinner.controlSize = .small
        spinner.startAnimation(nil)
        let text = NSTextField(labelWithString: title)
        text.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        text.textColor = .secondaryLabelColor
        let row = NSStackView(views: [spinner, text])
        row.spacing = centered ? 6 : 7
        row.translatesAutoresizingMaskIntoConstraints = false
        addSubview(row)
        NSLayoutConstraint.activate([
            spinner.widthAnchor.constraint(equalToConstant: 16),
            spinner.heightAnchor.constraint(equalToConstant: 16),
            centered ? row.centerXAnchor.constraint(equalTo: centerXAnchor)
                     : row.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 4),
            row.centerYAnchor.constraint(equalTo: centerYAnchor)
        ])
    }

    required init?(coder: NSCoder) { fatalError("La fila se crea solo desde código") }
}

extension ProjectSidebar: NSFilePromiseProviderDelegate {
    func filePromiseProvider(_ provider: NSFilePromiseProvider, fileNameForType fileType: String) -> String {
        ((provider.userInfo as? String ?? "") as NSString).lastPathComponent
    }

    func operationQueue(for provider: NSFilePromiseProvider) -> OperationQueue { .main }

    func filePromiseProvider(_ provider: NSFilePromiseProvider, writePromiseTo url: URL,
                             completionHandler: @escaping (Error?) -> Void) {
        guard let path = provider.userInfo as? String, let deliver = deliver else {
            return completionHandler(CocoaError(.userCancelled))
        }
        // Con un fallo no se entrega nada a medias: quien recibe lo da por cancelado.
        deliver(path, url) { completionHandler($0 ? nil : CocoaError(.userCancelled)) }
    }
}
