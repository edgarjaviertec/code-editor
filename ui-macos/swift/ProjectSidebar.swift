import AppKit

/// Árbol de carpetas de la ventana. Cada pestaña tiene su vista del mismo proyecto.
final class ProjectSidebar: NSView, NSTableViewDataSource, NSTableViewDelegate, NSMenuDelegate {
    var openFile: ((URL) -> Void)?
    var project: ProjectWorkspace? {
        didSet { refreshRows() }
    }
    let table = NSTableView()
    private let scroll = NSScrollView()
    private let add = NSButton(title: "Agregar carpeta…", target: nil, action: nil)
    private var restoring = false

    override init(frame: NSRect) {
        super.init(frame: frame)
        setAccessibilityIdentifier("editor:sidebar")
        add.target = self
        add.action = #selector(addAction)
        add.bezelStyle = .rounded
        add.refusesFirstResponder = true

        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("name"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.headerView = nil
        table.rowHeight = 22
        // El foco se queda en el texto al usar el árbol.
        table.refusesFirstResponder = true
        table.backgroundColor = .clear
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.action = #selector(clickAction)
        let menu = NSMenu()
        menu.delegate = self
        table.menu = menu

        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.autohidesScrollers = true
        scroll.contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled),
                                               name: NSView.boundsDidChangeNotification, object: scroll.contentView)
        addSubview(scroll)
        addSubview(add)
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    deinit {
        NotificationCenter.default.removeObserver(self)
    }

    // Fondo y borde propios para que no se confunda con el editor.
    override func draw(_ dirtyRect: NSRect) {
        NSColor.windowBackgroundColor.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: bounds.width - 1, y: 0, width: 1, height: bounds.height).fill(using: .sourceOver)
    }

    override func layout() {
        super.layout()
        let button = add.fittingSize.height
        add.frame = NSRect(x: 6, y: bounds.height - button - 6, width: max(0, bounds.width - 12), height: button)
        scroll.frame = NSRect(x: 0, y: 0, width: max(0, bounds.width - 1), height: max(0, bounds.height - button - 12))
        table.sizeLastColumnToFit()
    }

    @objc private func addAction() {
        addFolder()
    }

    func addFolder() {
        // El panel no bloquea: la carpeta va al proyecto de la ventana que la pidió.
        guard let project = project else { return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = true
        panel.begin { response in
            guard response == .OK else { return }
            project.isSidebarVisible = true
            for url in panel.urls {
                do {
                    try project.addRoot(url)
                } catch {
                    NSAlert(error: error).runModal()
                }
            }
        }
    }

    func activate(_ node: UInt64) {
        if let url = project?.activate(node) { openFile?(url) }
    }

    func refreshRows() {
        let visible = project?.isSidebarVisible == true
        if isHidden == visible {
            isHidden = !visible
            superview?.needsLayout = true
        }
        restoring = true
        table.reloadData()
        if let project = project {
            scroll.contentView.scroll(to: NSPoint(x: 0, y: project.scrollOffset))
            scroll.reflectScrolledClipView(scroll.contentView)
        }
        restoring = false
    }

    @objc private func scrolled() {
        if !restoring { project?.scrollOffset = scroll.contentView.bounds.origin.y }
    }

    private func row(_ index: Int) -> ProjectRow? {
        guard let rows = project?.rows, rows.indices.contains(index) else { return nil }
        return rows[index]
    }

    @objc private func clickAction() {
        if let row = row(table.clickedRow) { activate(row.id) }
    }

    func numberOfRows(in tableView: NSTableView) -> Int {
        project?.rows.count ?? 0
    }

    func tableView(_ tableView: NSTableView, viewFor column: NSTableColumn?, row index: Int) -> NSView? {
        guard let row = row(index) else { return nil }
        let identifier = NSUserInterfaceItemIdentifier("row")
        let cell = tableView.makeView(withIdentifier: identifier, owner: self) as? ProjectCell ?? ProjectCell()
        cell.identifier = identifier
        cell.show(row)
        return cell
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        guard let row = row(table.clickedRow), row.directory else { return }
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

private final class ProjectCell: NSView {
    private let label = NSTextField(labelWithString: "")
    private var indent: CGFloat = 0

    override init(frame: NSRect) {
        super.init(frame: frame)
        label.lineBreakMode = .byTruncatingMiddle
        addSubview(label)
    }

    required init?(coder: NSCoder) { fatalError("La fila se crea solo desde código") }

    func show(_ row: ProjectRow) {
        indent = CGFloat(row.depth) * 14
        let marker = !row.directory ? "   " : row.expanded ? "▾ " : "▸ "
        label.stringValue = marker + row.name + (row.error.isEmpty ? "" : "  ⚠︎")
        toolTip = row.error.isEmpty ? row.url.path : row.error
        needsLayout = true
    }

    override func layout() {
        super.layout()
        let height = label.fittingSize.height
        label.frame = NSRect(x: 4 + indent, y: (bounds.height - height) / 2,
                             width: max(0, bounds.width - 8 - indent), height: height)
    }
}
