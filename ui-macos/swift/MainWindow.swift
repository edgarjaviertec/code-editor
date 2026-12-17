import AppKit

/// Una NSWindow por documento, agrupadas con las pestañas nativas. Cada grupo de
/// pestañas es una ventana lógica para el motor.
final class MainWindow: NSObject, NSWindowDelegate {
    private let engine: Engine
    private let appName: String
    private var windows: [UInt64: NSWindow] = [:]
    private var nextLogicalWindow: UInt64 = 1
    private var closing: Set<UInt64> = []
    /// La última pestaña activa: al arrancar o en segundo plano no hay ventana clave.
    private var lastActive: UInt64?
    /// Una por ventana lógica.
    private var projects: [UInt64: ProjectWorkspace] = [:]
    private var syncedGroups: [[UInt64]] = []
    lazy var files = FileActions(engine: engine, window: self)

    init(engine: Engine, appName: String) {
        self.engine = engine
        self.appName = appName
        super.init()
        // Separar la pestaña activa no cambia la ventana clave ni avisa al delegado.
        NotificationCenter.default.addObserver(self, selector: #selector(syncIfRegrouped),
                                               name: NSApplication.didUpdateNotification, object: nil)
    }

    deinit {
        NotificationCenter.default.removeObserver(self)
    }

    /// Los documentos de cada grupo de pestañas, en el orden de la barra.
    private func tabGroups() -> [[UInt64]] {
        var visited: Set<ObjectIdentifier> = []
        var groups: [[UInt64]] = []
        for (_, window) in windows.sorted(by: { $0.key < $1.key })
        where !visited.contains(ObjectIdentifier(window)) {
            let group = window.tabbedWindows ?? [window]
            group.forEach { visited.insert(ObjectIdentifier($0)) }
            groups.append(group.compactMap { document(of: $0) })
        }
        return groups
    }

    @objc private func syncIfRegrouped() {
        if tabGroups() != syncedGroups { syncTabs() }
    }

    var documents: [UInt64] { Array(windows.keys) }

    var currentDocument: UInt64? {
        // Con una hoja abierta, la ventana clave es la hoja.
        let front = NSApp.keyWindow ?? NSApp.mainWindow
        if let id = front.flatMap({ document(of: $0.sheetParent ?? $0) }) { return id }
        return lastActive.flatMap { windows[$0] == nil ? nil : $0 }
    }

    func document(of window: NSWindow) -> UInt64? {
        windows.first { $0.value === window }?.key
    }

    func window(of document: UInt64) -> NSWindow? {
        windows[document]
    }

    /// Crea un documento vacío en otra pestaña o en otra ventana.
    func newDocument(inNewWindow: Bool) {
        do {
            let id = try engine.newDocument("")
            show(id, inNewWindow: inNewWindow)
        } catch {
            NSAlert(error: error).runModal()
        }
    }

    /// Una pestaña sin título y sin tocar, que un archivo puede ocupar.
    func blankDocument() -> UInt64? {
        currentDocument.flatMap { isBlank($0) ? $0 : nil }
    }

    func isBlank(_ id: UInt64) -> Bool {
        (try? engine.path(of: id)) == ""
            && (try? engine.isModified(id)) == false
            && (try? engine.revision(of: id)) == 0
    }

    /// Muestra el documento: en su pestaña si ya la tiene; si no, en una nueva.
    func show(_ id: UInt64, inNewWindow: Bool = false) {
        if windows[id] != nil {
            selectDocument(id)
            return
        }
        let host = inNewWindow ? nil : currentDocument.flatMap { windows[$0] } ?? windows.values.first
        let window = makeWindow(for: id)
        windows[id] = window
        refresh(id)
        if let host = host {
            host.addTabbedWindow(window, ordered: .above)
        } else {
            // Sin esto AppKit la metería como pestaña en la ventana existente.
            window.tabbingMode = .disallowed
            window.center()
        }
        window.makeKeyAndOrderFront(nil)
        window.tabbingMode = .preferred
        lastActive = id
        syncTabs()
    }

    func selectDocument(_ id: UInt64) {
        windows[id]?.makeKeyAndOrderFront(nil)
    }

    func requestClose(_ id: UInt64) {
        windows[id]?.performClose(nil)
    }

    func moveDocument(_ id: UInt64, to window: UInt64, at index: Int) {
        engine.placeTab(id, window: window, at: index)
    }

    /// Cierra sin preguntar: la confirmación ya está hecha o no hace falta.
    func discard(_ id: UInt64) {
        closing.insert(id)
        windows[id]?.close()
    }

    func refresh(_ id: UInt64) {
        guard let window = windows[id] else { return }
        let path = (try? engine.path(of: id)) ?? ""
        let url = path.isEmpty ? nil : URL(fileURLWithPath: path)
        window.representedURL = url
        window.title = url?.lastPathComponent ?? "Sin título"
        window.isDocumentEdited = (try? engine.isModified(id)) ?? false
        (window.initialFirstResponder as? CodeCanvasView)?.needsDisplay = true
    }

    /// Las pestañas nativas se reordenan y separan sin avisar: se vuelcan al motor.
    func syncTabs() {
        let groups = tabGroups()
        syncedGroups = groups
        let assigned = ProjectWorkspace.assignWindows(
            groups.map { ids in
                (owners: ids.compactMap { engine.tabOwner($0) },
                 isKey: ids.contains { windows[$0]?.isKeyWindow == true })
            },
            hasRoots: { projects[$0]?.hasRoots == true })
        var used: Set<UInt64> = []
        for (ids, owner) in zip(groups, assigned) {
            let target: UInt64
            if let owner = owner {
                target = owner
            } else {
                target = nextLogicalWindow
                nextLogicalWindow += 1
            }
            used.insert(target)
            nextLogicalWindow = max(nextLogicalWindow, target + 1)
            for (index, id) in ids.enumerated() {
                moveDocument(id, to: target, at: index)
            }
        }
        // Las raíces se van con la ventana lógica que desaparece.
        projects = projects.filter { used.contains($0.key) }
        for id in windows.keys { bindSidebar(id) }
    }

    private func page(of id: UInt64) -> EditorPage? {
        windows[id]?.contentView as? EditorPage
    }

    private func bindSidebar(_ id: UInt64) {
        guard let logical = engine.tabOwner(id), let page = page(of: id) else { return }
        let project: ProjectWorkspace
        if let existing = projects[logical] {
            project = existing
        } else {
            project = ProjectWorkspace()
            project.onChange = { [weak self, weak project] in
                guard let self = self else { return }
                for id in self.windows.keys {
                    if let sidebar = self.page(of: id)?.sidebar, sidebar.project === project {
                        sidebar.refreshRows()
                    }
                }
            }
            projects[logical] = project
        }
        page.sidebar.project = project
    }

    func addFolder() {
        guard let id = currentDocument else { return }
        page(of: id)?.sidebar.addFolder()
    }

    func toggleSidebar() {
        guard let id = currentDocument, let project = page(of: id)?.sidebar.project else { return }
        project.isSidebarVisible.toggle()
        project.onChange?()
    }

    func openFind() {
        guard let id = currentDocument, let page = page(of: id) else { return }
        page.find.open()
    }

    private func makeWindow(for id: UInt64) -> NSWindow {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 640, height: 400),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false)
        // La propiedad es de esta clase, no de AppKit al cerrar.
        window.isReleasedWhenClosed = false
        window.tabbingIdentifier = appName
        window.delegate = self
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 640, height: 400))
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        scroll.autohidesScrollers = true
        let canvas = CodeCanvasView(engine: engine, document: id)
        canvas.onChange = { [weak self] in self?.refresh(id) }
        canvas.openDropped = { [weak self] urls in self?.files.open(urls) }
        scroll.documentView = canvas
        let find = FindBar(engine: engine, document: id, canvas: canvas)
        let sidebar = ProjectSidebar(frame: .zero)
        sidebar.isHidden = true
        sidebar.openFile = { [weak self] url in self?.files.open([url]) }
        window.contentView = EditorPage(scroll: scroll, find: find, sidebar: sidebar)
        window.contentMinSize = NSSize(width: 430, height: 200)
        window.initialFirstResponder = canvas
        window.makeFirstResponder(canvas)
        return window
    }

    func windowDidBecomeKey(_ notification: Notification) {
        if let window = notification.object as? NSWindow, let id = document(of: window) {
            lastActive = id
        }
        syncTabs()
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard let id = document(of: sender) else { return true }
        if closing.contains(id) || (try? engine.isModified(id)) != true {
            return true
        }
        files.confirmClose(id) { [weak self] proceed in
            if proceed { self?.discard(id) }
        }
        return false
    }

    func windowWillClose(_ notification: Notification) {
        guard let window = notification.object as? NSWindow, let id = document(of: window) else { return }
        windows[id] = nil
        closing.remove(id)
        try? engine.close(id, discard: true)
    }
}

private final class EditorPage: NSView {
    let find: FindBar
    let sidebar: ProjectSidebar
    private let scroll: NSScrollView

    init(scroll: NSScrollView, find: FindBar, sidebar: ProjectSidebar) {
        self.scroll = scroll
        self.find = find
        self.sidebar = sidebar
        super.init(frame: scroll.frame)
        addSubview(scroll)
        addSubview(find)
        addSubview(sidebar)
    }

    required init?(coder: NSCoder) { fatalError("La página se crea solo desde código") }

    override func layout() {
        super.layout()
        // En ventanas estrechas la barra cede sitio al texto.
        let side = sidebar.isHidden ? 0 : min(220, (bounds.width * 0.4).rounded(.down))
        let width = max(0, bounds.width - side)
        let height = find.isHidden ? 0 : find.fittingSize.height
        sidebar.frame = NSRect(x: 0, y: 0, width: side, height: bounds.height)
        sidebar.needsLayout = true
        find.frame = NSRect(x: side, y: 0, width: width, height: height)
        scroll.frame = NSRect(x: side, y: height, width: width, height: max(0, bounds.height - height))
    }
}
