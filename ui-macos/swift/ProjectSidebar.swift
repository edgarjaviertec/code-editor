import AppKit

/// NSOutlineView identifica sus filas por referencia: hay un objeto por nodo.
private final class Item {
    var row: ProjectRow
    var children: [Item] = []

    init(_ row: ProjectRow) {
        self.row = row
    }
}

/// Árbol de carpetas de la ventana. Cada pestaña tiene su vista del mismo proyecto.
final class ProjectSidebar: NSView, NSOutlineViewDataSource, NSOutlineViewDelegate, NSMenuDelegate {
    var openFile: ((URL) -> Void)?
    /// El divisor que la contiene la pliega o la despliega.
    var onVisibility: ((Bool) -> Void)?
    var project: ProjectWorkspace? {
        didSet { refreshRows() }
    }
    let outline = NSOutlineView()
    private let scroll = NSScrollView()
    private var items: [UInt64: Item] = [:]
    private var roots: [Item] = []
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
        expand(roots)
        if let project = project {
            scroll.contentView.scroll(to: NSPoint(x: 0, y: project.scrollOffset - scroll.contentInsets.top))
            scroll.reflectScrolledClipView(scroll.contentView)
        }
        restoring = false
    }

    /// El modelo da las filas visibles en orden, con su profundidad.
    private func rebuild() {
        var kept: [UInt64: Item] = [:]
        var parents: [Item] = []
        roots = []
        for row in project?.rows ?? [] {
            let item = items[row.id] ?? Item(row)
            item.row = row
            item.children = []
            kept[row.id] = item
            parents.removeLast(max(0, parents.count - row.depth))
            if let parent = parents.last { parent.children.append(item) } else { roots.append(item) }
            parents.append(item)
        }
        items = kept
    }

    private func expand(_ list: [Item]) {
        for item in list where item.row.directory {
            if item.row.expanded {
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

    private var clicked: ProjectRow? {
        (outline.item(atRow: outline.clickedRow) as? Item)?.row
    }

    @objc private func clickAction() {
        if let row = clicked { activate(row.id) }
    }

    func outlineView(_ outlineView: NSOutlineView, numberOfChildrenOfItem item: Any?) -> Int {
        (item as? Item)?.children.count ?? roots.count
    }

    func outlineView(_ outlineView: NSOutlineView, child index: Int, ofItem item: Any?) -> Any {
        (item as? Item)?.children[index] ?? roots[index]
    }

    func outlineView(_ outlineView: NSOutlineView, isItemExpandable item: Any) -> Bool {
        (item as? Item)?.row.directory == true
    }

    // El triángulo pide el cambio al modelo, que es quien expande después de leer.
    func outlineView(_ outlineView: NSOutlineView, shouldExpandItem item: Any) -> Bool {
        forward(item)
    }

    func outlineView(_ outlineView: NSOutlineView, shouldCollapseItem item: Any) -> Bool {
        forward(item)
    }

    private func forward(_ item: Any) -> Bool {
        if restoring { return true }
        // Más tarde: recargar el árbol desde su propio delegado no es seguro.
        if let id = (item as? Item)?.row.id {
            DispatchQueue.main.async { [weak self] in self?.activate(id) }
        }
        return false
    }

    func outlineView(_ outlineView: NSOutlineView, viewFor column: NSTableColumn?, item: Any) -> NSView? {
        guard let row = (item as? Item)?.row else { return nil }
        let identifier = NSUserInterfaceItemIdentifier("row")
        let cell = outline.makeView(withIdentifier: identifier, owner: self) as? NSTableCellView
            ?? makeCell(identifier)
        cell.textField?.stringValue = row.name + (row.error.isEmpty ? "" : "  ⚠︎")
        cell.imageView?.image = NSImage(systemSymbolName: row.directory ? "folder" : "doc.text",
                                        accessibilityDescription: row.directory ? "Carpeta" : "Archivo")
        cell.toolTip = row.error.isEmpty ? row.url.path : row.error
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
        guard let row = clicked, row.directory else { return }
        func add(_ title: String, _ action: Selector) {
            let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
            item.target = self
            item.representedObject = row.id
        }
        add("Actualizar", #selector(refreshAction(_:)))
        if row.depth == 0 { add("Quitar del proyecto", #selector(removeAction(_:))) }
    }

    @objc private func refreshAction(_ sender: NSMenuItem) {
        if let node = sender.representedObject as? UInt64 { project?.refresh(node) }
    }

    @objc private func removeAction(_ sender: NSMenuItem) {
        if let node = sender.representedObject as? UInt64 { project?.removeRoot(node) }
    }
}
