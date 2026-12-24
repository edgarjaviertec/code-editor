import AppKit

/// Una pestaña de la ventana, tal como la lista la barra.
struct OpenDocument: Equatable {
    let id: UInt64
    let title: String
    let modified: Bool
    /// El de la pestaña que se está viendo.
    let active: Bool
    /// Vacío si aún no se ha guardado.
    var path: String? = nil
}

/// Un símbolo del color del texto. Como plantilla, la barra lateral le pondría el de acento o lo atenuaría.
private func textColored(_ name: String, _ description: String) -> NSImage {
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

/// NSOutlineView identifica sus filas por referencia: hay un objeto por fila.
private final class Item {
    enum Kind {
        case section(String)
        case document(OpenDocument)
        case node(ProjectRow)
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
    var isSection: Bool {
        if case .section = kind { return true }
        return false
    }
}

/// Archivos abiertos y carpetas de la ventana. Cada pestaña tiene su vista del mismo proyecto.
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
            if documents.first(where: \.active)?.id != oldValue.first(where: \.active)?.id { markedFolder = nil }
            if documents != oldValue { refreshRows() }
        }
    }
    /// La carpeta pulsada; sin ella, el árbol marca el archivo activo.
    private var markedFolder: UInt64?
    var project: ProjectWorkspace? {
        didSet { refreshRows() }
    }
    let outline = NSOutlineView()
    private let scroll = NSScrollView()
    private var items: [UInt64: Item] = [:]
    private var documentItems: [UInt64: Item] = [:]
    private let openSection = Item(.section(localized("Open Files")))
    private let folderSection = Item(.section(localized("Folders")))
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
        let menu = NSMenu()
        menu.delegate = self
        outline.menu = menu

        scroll.documentView = outline
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled),
                                               name: NSView.boundsDidChangeNotification, object: scroll.contentView)
        addSubview(scroll)
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    deinit {
        NotificationCenter.default.removeObserver(self)
    }

    override func layout() {
        super.layout()
        // La barra llega hasta arriba: el árbol empieza bajo los botones de la ventana.
        scroll.frame = NSRect(x: 0, y: 0, width: bounds.width,
                              height: max(0, bounds.height - safeAreaInsets.top))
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
        }
        items = kept
        folderSection.children = roots
        sections = [openSection, folderSection].filter { !$0.children.isEmpty }
    }

    /// Marca la pestaña activa en «Archivos abiertos» y, en el árbol, la carpeta pulsada o ese mismo archivo.
    /// No despliega nada: una fila oculta se marca cuando se abre su carpeta.
    private func selectActive() {
        let active = documents.first(where: \.active)
        let marked = markedFolder.flatMap { items[$0] } ?? active?.path.flatMap(fileItem)
        let rows = [active.flatMap { documentItems[$0.id] }, marked]
            .compactMap { $0.map(outline.row(forItem:)) }
            .filter { $0 >= 0 }
        outline.selectRowIndexes(IndexSet(rows), byExtendingSelection: false)
    }

    /// Al volver a la pestaña, el árbol marca otra vez su archivo.
    func clearFolderMark() {
        guard markedFolder != nil else { return }
        markedFolder = nil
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
            guard let row = item.node, row.directory else { continue }
            if row.expanded {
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
        case .document(let document):
            markedFolder = nil
            selectDocument?(document.id)
            selectActive()
        case .node(let row):
            project?.sidebarFolder = (row.directory ? row.url : row.url.deletingLastPathComponent()).path
            // La carpeta solo se selecciona: se despliega con su triángulo.
            markedFolder = row.directory ? row.id : nil
            if !row.directory { activate(row.id) }
            selectActive()
        default:
            selectActive()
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
        return item.isSection || item.node?.directory == true
    }

    func outlineView(_ outlineView: NSOutlineView, isGroupItem item: Any) -> Bool {
        (item as? Item)?.isSection == true
    }

    func outlineView(_ outlineView: NSOutlineView, shouldSelectItem item: Any) -> Bool {
        (item as? Item)?.isSection == false
    }

    // El título queda arriba de su fila: el resto del alto es el margen inferior.
    func outlineView(_ outlineView: NSOutlineView, heightOfRowByItem item: Any) -> CGFloat {
        (item as? Item)?.isSection == true ? 28 : 24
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
        // Más tarde: recargar el árbol desde su propio delegado no es seguro.
        if let id = (item as? Item)?.node?.id {
            DispatchQueue.main.async { [weak self] in self?.activate(id) }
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
        NSLayoutConstraint.activate([
            image.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 2),
            image.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
            image.widthAnchor.constraint(equalToConstant: 18),
            text.leadingAnchor.constraint(equalTo: image.trailingAnchor, constant: 5),
            text.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -2),
            text.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
        ])
        return cell
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        guard let row = clickedItem?.node, row.directory else { return }
        func add(_ title: String, _ action: Selector) {
            let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
            item.target = self
            item.representedObject = row.id
        }
        add(localized("Find in This Folder…"), #selector(searchAction(_:)))
        add(localized("Refresh"), #selector(refreshAction(_:)))
        if row.depth == 0 { add(localized("Remove Folder"), #selector(removeAction(_:))) }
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
        NSLayoutConstraint.activate([
            close.leadingAnchor.constraint(equalTo: leadingAnchor),
            close.centerYAnchor.constraint(equalTo: centerYAnchor),
            close.widthAnchor.constraint(equalToConstant: 14),
            image.leadingAnchor.constraint(equalTo: close.trailingAnchor, constant: 2),
            image.centerYAnchor.constraint(equalTo: centerYAnchor),
            image.widthAnchor.constraint(equalToConstant: 18),
            text.leadingAnchor.constraint(equalTo: image.trailingAnchor, constant: 5),
            text.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -2),
            text.centerYAnchor.constraint(equalTo: centerYAnchor)
        ])
    }

    required init?(coder: NSCoder) { fatalError("La fila se crea solo desde código") }

    func show(_ document: OpenDocument) {
        textField?.stringValue = document.title
        modified = document.modified
        hovered = false
        update()
    }

    private func update() {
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
