import AppKit

/// Una NSWindow por documento, agrupadas con las pestañas nativas. Cada grupo de
/// pestañas es una ventana lógica para el motor.
final class MainWindow: NSObject, NSWindowDelegate, PreviewHost {
    let engine: Engine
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
    lazy var remote = RemoteSessions(host: self)
    lazy var edits = RemoteEdits(host: self)
    lazy var transfers = RemoteTransfers(host: self)
    lazy var operations = RemoteOperations(host: self)

    /// Hay algo que se perdería al cerrar: cambios sin guardar o sin publicar.
    func isDirty(_ id: UInt64) -> Bool {
        (try? engine.isModified(id)) == true || edits.isUnsent(id)
    }
    /// Abre «Administrar servidores»; la ventana la lleva quien tiene el menú.
    var manageServers: () -> Void = {}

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
        // La paleta es otra ventana, hija de la del documento.
        let owner = front.map { $0.sheetParent ?? $0 }
        if let id = owner.flatMap({ document(of: $0.parent ?? $0) }) { return id }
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
    func show(_ id: UInt64, inNewWindow: Bool = false, beside: UInt64? = nil) {
        if windows[id] != nil {
            selectDocument(id)
            return
        }
        let host = inNewWindow ? nil : (beside ?? currentDocument).flatMap { windows[$0] } ?? windows.values.first
        let window = makeWindow(for: id)
        windows[id] = window
        refresh(id)
        if let host = host {
            window.tabbingIdentifier = host.tabbingIdentifier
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

    /// Cerrar pestaña. Con conexión, la última se sustituye por una vacía: la ventana y la conexión siguen.
    func requestClose(_ id: UInt64) {
        guard let logical = engine.tabOwner(id), remote.isConnected(logical), let window = windows[id],
              (window.tabbedWindows ?? [window]).count == 1
        else {
            windows[id]?.performClose(nil)
            return
        }
        if isBlank(id) { return }
        let replace = { [weak self] in
            guard let self = self else { return }
            self.selectDocument(id)
            self.newDocument(inNewWindow: false)
            self.discard(id)
        }
        if !isDirty(id) { return replace() }
        files.confirmClose(id) { proceed in
            if proceed { replace() }
        }
    }

    /// Con AppKit solo se juntan pestañas del mismo identificador: así una ventana conectada no recibe las de
    /// otra ni se funde con ella.
    func applyTabbing() {
        for (id, window) in windows {
            guard let logical = engine.tabOwner(id) else { continue }
            let wanted = remote.isConnected(logical) ? "\(appName).session.\(logical)" : appName
            if window.tabbingIdentifier != wanted { window.tabbingIdentifier = wanted }
        }
    }

    private var currentLogicalWindow: UInt64? {
        currentDocument.flatMap { engine.tabOwner($0) }
    }

    var isCurrentConnected: Bool { currentLogicalWindow.map { remote.isConnected($0) } ?? false }

    func browseServers() {
        guard let id = currentDocument, let logical = engine.tabOwner(id), let split = split(of: id) else { return }
        split.page.find.close(restoreFocus: false)
        split.page.palette.close(restoreFocus: false)
        remote.browse(from: logical)
    }

    func disconnect() {
        if let logical = currentLogicalWindow { disconnect(logical) }
    }

    /// Pregunta por cada archivo sin publicar y solo con todo resuelto cierra las pestañas remotas y la conexión.
    /// Cancelar en cualquiera deja todo como está; lo ya guardado queda publicado.
    func disconnect(_ logical: UInt64, then: @escaping () -> Void = {}) {
        guard let profile = remote.profile(of: logical) else { return then() }
        guard !transfers.isBusy(logical) else {
            return askDuringTransfer(logical, proceed: localized("Disconnect When Done"),
                                     stay: localized("Stay Connected")) { [weak self] succeeded in
                if succeeded { self?.disconnect(logical, then: then) }
            }
        }
        resolve(edits.documents(of: profile).sorted()) { [weak self] in
            guard let self = self else { return }
            let remotes = self.edits.documents(of: profile)
            // La ventana no se cierra con su última pestaña remota: queda una vacía.
            let owned = self.windows.keys.filter { self.engine.tabOwner($0) == logical }
            if !owned.isEmpty, owned.allSatisfy(remotes.contains), let id = owned.first {
                self.selectDocument(id)
                self.newDocument(inNewWindow: false)
            }
            remotes.forEach {
                self.discard($0)
                self.edits.forget($0)
            }
            self.remote.disconnect(logical)
            then()
        }
    }

    private func resolve(_ pending: [UInt64], then: @escaping () -> Void) {
        guard let id = pending.first else { return then() }
        let rest = Array(pending.dropFirst())
        guard isDirty(id) else { return resolve(rest, then: then) }
        files.confirmClose(id) { [weak self] proceed in
            // La hoja debe cerrarse antes de la siguiente pregunta.
            if proceed { DispatchQueue.main.async { self?.resolve(rest, then: then) } }
        }
    }

    /// Con un lote en marcha: esperar a que termine y seguir, o dejarlo todo como está. Como hoja: un diálogo
    /// bloqueante no dejaría llegar los avisos del lote.
    func askDuringTransfer(_ logical: UInt64, proceed: String, stay: String, then: @escaping (Bool) -> Void) {
        let alert = NSAlert()
        alert.messageText = localized("A transfer is in progress")
        alert.informativeText = localized("You can continue when it finishes.")
        alert.addButton(withTitle: proceed)
        alert.addButton(withTitle: stay)
        let answered: (NSApplication.ModalResponse) -> Void = { [weak self] response in
            guard response == .alertFirstButtonReturn else { return }
            // La hoja debe cerrarse antes de lo siguiente.
            DispatchQueue.main.async { self?.transfers.whenFinished(logical, done: then) }
        }
        if let id = visibleDocument(of: logical), let parent = window(of: id), parent.attachedSheet == nil {
            selectDocument(id)
            alert.beginSheetModal(for: parent, completionHandler: answered)
        } else {
            answered(alert.runModal())
        }
    }

    /// La primera carpeta abierta en esa ventana, donde empieza «Descargar en…».
    func projectFolder(of logical: UInt64) -> URL? {
        projects[logical]?.rows.first { $0.directory && $0.depth == 0 }?.url
    }

    /// Tras escribir en disco: relee esa carpeta donde esté a la vista.
    func refreshFolder(_ path: String) {
        let wanted = URL(fileURLWithPath: path).resolvingSymlinksInPath().path
        for project in projects.values {
            let found = project.rows.first {
                $0.directory && $0.url.resolvingSymlinksInPath().path == wanted
            }
            if let row = found { project.refresh(row.id) }
        }
    }

    /// La pestaña que se ve en esa ventana lógica.
    func visibleDocument(of logical: UInt64) -> UInt64? {
        let ids = windows.keys.sorted().filter { engine.tabOwner($0) == logical }
        return ids.first { id in
            windows[id].map { $0.tabGroup?.selectedWindow ?? $0 } === windows[id]
        } ?? ids.first
    }

    func pageView(of logical: UInt64) -> NSView? {
        visibleDocument(of: logical).flatMap { split(of: $0)?.page }
    }

    func showWindow(_ logical: UInt64) {
        if let id = visibleDocument(of: logical) { selectDocument(id) }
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
        // La copia de un archivo remoto es temporal: no se ofrece como el archivo de la ventana.
        window.representedURL = edits.isRemote(id) ? nil : url
        updatePath(id)
        window.title = url?.lastPathComponent ?? localized("Untitled")
        window.isDocumentEdited = isDirty(id)
        showUploadState(of: window, id)
        (window.initialFirstResponder as? CodeCanvasView)?.needsDisplay = true
        // Guardar con otro nombre puede cambiar el lenguaje.
        (window.initialFirstResponder as? CodeCanvasView)?.onStateChanged()
        updateDocumentLists()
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
            // Una ventana conectada se queda con su identificador como si tuviera carpetas.
            hasRoots: { projects[$0]?.hasRoots == true || remote.isConnected($0) })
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
        transfers.keep(used)
        remote.keep(used)
        applyTabbing()
        for id in windows.keys { bindSidebar(id) }
        updateDocumentLists()
    }

    /// Cada barra lista las pestañas de su grupo, en el orden en que se ven.
    func updateDocumentLists() {
        for (id, window) in windows {
            split(of: id)?.sidebar.documents = (window.tabbedWindows ?? [window]).compactMap { tab in
                document(of: tab).map {
                    OpenDocument(id: $0, title: tab.title, modified: tab.isDocumentEdited, active: $0 == id,
                                 path: tab.representedURL?.path,
                                 upload: edits.state($0, modified: (try? engine.isModified($0)) == true))
                }
            } + (engine.tabOwner(id).map(edits.loading(in:)) ?? [])
        }
    }

    /// En la pestaña, la nube mientras falte subir y el indicador mientras sube.
    private func showUploadState(of window: NSWindow, _ id: UInt64) {
        switch edits.state(id, modified: (try? engine.isModified(id)) == true) {
        case .pending:
            if window.tab.accessoryView is NSImageView { return }
            window.tab.accessoryView = NSImageView(image: textColored("icloud.and.arrow.up",
                                                                      localized("Not uploaded")))
        case .uploading:
            if window.tab.accessoryView is NSProgressIndicator { return }
            let spinner = NSProgressIndicator(frame: NSRect(x: 0, y: 0, width: 16, height: 16))
            spinner.style = .spinning
            spinner.controlSize = .small
            spinner.startAnimation(nil)
            window.tab.accessoryView = spinner
        default:
            window.tab.accessoryView = nil
        }
    }

    private func split(of id: UInt64) -> EditorSplit? {
        windows[id]?.contentViewController as? EditorSplit
    }

    private func bindSidebar(_ id: UInt64) {
        guard let logical = engine.tabOwner(id), let split = split(of: id) else { return }
        let project: ProjectWorkspace
        if let existing = projects[logical] {
            project = existing
        } else {
            project = ProjectWorkspace()
            project.attach(engine)
            project.onChange = { [weak self, weak project] in
                guard let self = self else { return }
                for id in self.windows.keys {
                    if let sidebar = self.split(of: id)?.sidebar, sidebar.project === project {
                        sidebar.refreshRows()
                    }
                }
            }
            projects[logical] = project
        }
        split.sidebar.project = project
        split.sidebar.remote = remote.tree(of: logical)
        split.transfer = transfers.progress(logical)
        updatePath(id)
    }

    private func updatePath(_ id: UInt64) {
        guard let page = split(of: id)?.page else { return }
        if let profile = edits.profile(id), let path = edits.path(id) {
            page.setTrail(.remote(path, profile: profile, server: edits.server(id) ?? "",
                                  root: remote.tree(of: profile)?.root))
        } else {
            let path = (try? engine.path(of: id)) ?? ""
            page.setTrail(path.isEmpty ? nil : .local(path))
        }
    }

    /// Avanzó o terminó el lote de una ventana: lo enseñan todas sus pestañas.
    func transferChanged(_ logical: UInt64) {
        for id in windows.keys where engine.tabOwner(id) == logical {
            split(of: id)?.transfer = transfers.progress(logical)
        }
    }

    private func cancelTransfer(of id: UInt64) {
        if let logical = engine.tabOwner(id) { transfers.cancel(logical) }
    }

    func selectRemote(_ path: String, in logical: UInt64) {
        for id in windows.keys where engine.tabOwner(id) == logical {
            split(of: id)?.sidebar.selectRemote(path)
        }
    }

    /// El árbol remoto de una ventana cambió: se repintan las barras de sus pestañas.
    func remoteChanged(_ logical: UInt64) {
        for id in windows.keys where engine.tabOwner(id) == logical {
            bindSidebar(id)
            split(of: id)?.sidebar.refreshRows()
        }
    }

    /// Al conectar, la barra lateral se abre.
    func showRemote(_ logical: UInt64) {
        projects[logical]?.isSidebarVisible = true
        remoteChanged(logical)
    }

    /// Las carpetas abiertas o soltadas van al proyecto de la ventana actual.
    func addFolders(_ urls: [URL]) {
        guard !urls.isEmpty, let id = currentDocument, let sidebar = split(of: id)?.sidebar,
              let project = sidebar.project else { return }
        sidebar.add(urls, to: project)
    }

    func addFolder() {
        guard let id = currentDocument else { return }
        split(of: id)?.sidebar.addFolder()
    }

    func toggleSidebar() {
        guard let id = currentDocument, let project = split(of: id)?.sidebar.project else { return }
        project.isSidebarVisible.toggle()
        project.onChange?()
    }

    func openFind(replace: Bool = false) {
        guard let id = currentDocument, let page = split(of: id)?.page else { return }
        page.palette.close(restoreFocus: false)
        page.find.open(replace: replace)
    }

    func findStep(backwards: Bool) {
        guard let id = currentDocument, let page = split(of: id)?.page else { return }
        page.palette.close(restoreFocus: false)
        page.find.step(backwards: backwards)
    }

    func selectAllOccurrences() {
        guard let id = currentDocument, let page = split(of: id)?.page else { return }
        page.palette.close(restoreFocus: false)
        page.find.selectAllOccurrences()
    }

    func openPalette() {
        guard let id = currentDocument, let split = split(of: id), let project = split.sidebar.project else { return }
        split.page.find.close(restoreFocus: false)
        split.page.palette.project = project
        split.page.palette.open()
    }

    func openContentSearch(directory: String? = nil, replace: Bool = false) {
        guard let id = currentDocument, let split = split(of: id), let project = split.sidebar.project else { return }
        split.page.find.close(restoreFocus: false)
        split.page.palette.project = project
        // Como en PhpStorm: si lo último fue la barra lateral, se busca en la carpeta que se señaló en ella.
        let pointed = directory ?? project.sidebarFolder
        project.sidebarFolder = nil
        split.page.palette.openContent(directory: pointed, replace: replace)
    }

    private func openDocument(_ url: URL) -> UInt64? {
        let path = url.resolvingSymlinksInPath().path
        return windows.keys.first { (try? engine.path(of: $0)) == path }
    }

    // MARK: - Vista previa de «Buscar en archivos»

    func loadPreview(_ url: URL, while current: @escaping () -> Bool, done: @escaping (UInt64?) -> Void) {
        // El motor devuelve el documento que ya tenga con ese archivo, con sus cambios.
        guard let job = try? engine.prepareOpen(url) else { return done(nil) }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            job.perform()
            DispatchQueue.main.async {
                guard let self = self, current() else { return }
                done(try? self.engine.finish(job))
            }
        }
    }

    func releasePreview(_ id: UInt64) {
        if windows[id] == nil { try? engine.close(id, discard: false) }
    }

    /// El primer cambio le da pestaña sin salir de la búsqueda.
    func previewEdited(_ id: UInt64) {
        if windows[id] != nil {
            (windows[id]?.initialFirstResponder as? CodeCanvasView)?.reload()
            refresh(id)
            return
        }
        guard let host = currentDocument.flatMap({ windows[$0] }) else { return }
        // El teclado vuelve a la paleta sin esperar: lo tecleado entretanto iría al otro documento.
        let typing = NSApp.keyWindow
        let window = makeWindow(for: id)
        window.tabbingIdentifier = host.tabbingIdentifier
        windows[id] = window
        refresh(id)
        host.addTabbedWindow(window, ordered: .above)
        host.makeKeyAndOrderFront(nil)
        window.tabbingMode = .preferred
        syncTabs()
        typing?.makeKey()
    }

    /// Los archivos cambiados quedan en pestañas, sin guardar.
    private func replace(in urls: [URL], query: String, with replacement: String, flags: UInt32,
                         only match: ContentMatch?, done: @escaping (Int, [URL]) -> Void) {
        var pending = urls[...]
        var replaced = 0
        var failed: [URL] = []
        func next() {
            guard let url = pending.popFirst() else {
                if !failed.isEmpty { reportReplaceFailure(failed) }
                return done(replaced, failed)
            }
            loadPreview(url, while: { true }) { [weak self] id in
                guard let self = self else { return }
                defer { next() }
                guard let id = id else { return failed.append(url) }
                var count = 0
                do {
                    if let match = match {
                        // Cambió desde la búsqueda: no se toca.
                        guard match.stillMatches(try self.engine.line(match.line, in: id)) else {
                            self.releasePreview(id)
                            return failed.append(url)
                        }
                        try self.engine.select(TextSelection(
                            anchor: TextPosition(line: match.line, column: match.column),
                            cursor: TextPosition(line: match.endLine, column: match.endColumn)), in: id)
                    }
                    count = try self.engine.replace(query, with: replacement,
                                                    flags: flags | (match == nil ? UInt32(CE_FIND_ALL) : 0),
                                                    scope: nil, in: id)
                } catch {
                    failed.append(url)
                }
                replaced += count
                if count > 0 { self.previewEdited(id) } else { self.releasePreview(id) }
            }
        }
        next()
    }

    private func reportReplaceFailure(_ urls: [URL]) {
        let alert = NSAlert()
        alert.messageText = localized("Could not replace in some files")
        alert.informativeText = urls.prefix(10).map(\.path).joined(separator: "\n")
        alert.runModal()
    }

    /// Las pestañas con cambios sin guardar, en el orden en que se ven.
    var modifiedDocuments: [UInt64] {
        windows.keys.sorted().filter { isDirty($0) }
    }

    /// Abre el archivo de la coincidencia y deja el cursor delante de ella.
    private func reveal(_ match: ContentMatch, query: String, edited: Bool) {
        let go: (UInt64) -> Void = { [weak self] id in
            guard let self = self, let split = self.split(of: id),
                  let canvas = self.windows[id]?.initialFirstResponder as? CodeCanvasView else { return }
            // Lo cambió el usuario en la vista previa: se va ahí aunque la coincidencia ya no esté.
            if edited {
                self.windows[id]?.makeFirstResponder(canvas)
                canvas.jump(to: canvas.clamped(TextPosition(line: match.line, column: match.column)))
                return
            }
            // Cambió entre la búsqueda y la apertura: se busca otra vez para elegir.
            guard let line = try? self.engine.line(match.line, in: id), match.stillMatches(line) else {
                NSSound.beep()
                split.page.palette.project = split.sidebar.project
                split.page.palette.openContent(with: query, notice: localized("The file changed"))
                return
            }
            self.windows[id]?.makeFirstResponder(canvas)
            canvas.jump(to: TextPosition(line: match.line, column: match.column))
        }
        // Ya abierto, aunque se haya borrado del disco: se va a su pestaña.
        if let id = openDocument(match.url) {
            selectDocument(id)
            go(id)
        } else {
            files.open([match.url], then: go)
        }
    }

    func openLinePalette() {
        guard let id = currentDocument, let split = split(of: id) else { return }
        split.page.find.close(restoreFocus: false)
        split.page.palette.project = split.sidebar.project
        split.page.palette.openLine()
    }

    private func makeWindow(for id: UInt64) -> NSWindow {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 640, height: 400),
            // El contenido llega bajo la barra de título para que la lateral ocupe toda la altura.
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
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
        canvas.dismissFind = { [weak find] in
            guard let find = find, find.isOpen else { return false }
            find.close(restoreFocus: false)
            return true
        }
        let palette = FilePalette(canvas: canvas)
        palette.openFile = { [weak self] url in self?.files.open([url]) }
        palette.addFolder = { [weak self] in self?.addFolder() }
        palette.selectedText = { [weak self] in self?.engine.selectedText(of: id) }
        palette.replaceInFiles = { [weak self] urls, query, replacement, flags, match, done in
            self?.replace(in: urls, query: query, with: replacement, flags: flags, only: match, done: done)
        }
        palette.openMatch = { [weak self] match, query, edited in
            self?.reveal(match, query: query, edited: edited)
        }
        palette.previewHost = self
        canvas.onUserInput = { [weak self] in self?.split(of: id)?.sidebar.project?.sidebarFolder = nil }
        canvas.dismissPalette = { [weak palette] in
            guard let palette = palette, !palette.isHidden else { return false }
            palette.close(restoreFocus: false)
            return true
        }
        let status = StatusBar()
        status.onZoomClicked = { [weak canvas] in canvas?.resetZoom(nil) }
        configureStatusMenus(status, id: id, canvas: canvas)
        canvas.onStateChanged = { [weak canvas, weak status, weak find] in
            if let canvas = canvas { status?.apply(canvas.statusState()) }
            find?.documentMayHaveChanged()
        }
        status.apply(canvas.statusState())
        let split = EditorSplit(page: EditorPage(scroll: scroll, find: find, palette: palette, status: status))
        split.sidebar.openFile = { [weak self] url in self?.files.open([url]) }
        split.sidebar.searchFolder = { [weak self] path in self?.openContentSearch(directory: path) }
        split.sidebar.selectDocument = { [weak self] id in self?.selectDocument(id) }
        split.sidebar.closeDocument = { [weak self] id in self?.requestClose(id) }
        split.sidebar.disconnect = { [weak self] in self?.disconnect() }
        split.sidebar.footer.onCancel = { [weak self] in self?.cancelTransfer(of: id) }
        status.transferView.onCancel = { [weak self] in self?.cancelTransfer(of: id) }
        split.sidebar.uploadTo = { [weak self, weak split] folder in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split),
                  let folder = folder ?? self.remote.tree(of: logical)?.root else { return }
            self.transfers.upload(into: folder, from: logical)
        }
        split.sidebar.uploadFolderTo = { [weak self, weak split] folder in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split),
                  let folder = folder ?? self.remote.tree(of: logical)?.root else { return }
            self.transfers.upload(into: folder, from: logical, folders: true)
        }
        split.sidebar.uploadDropped = { [weak self, weak split] urls, folder in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split) else { return }
            self.transfers.upload(urls, into: folder, from: logical)
        }
        split.sidebar.downloadFile = { [weak self, weak split] path in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split) else { return }
            self.transfers.download(path, from: logical)
        }
        split.sidebar.deliver = { [weak self, weak split] path, url, done in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split) else {
                return done(false)
            }
            self.transfers.deliver(path, to: url, from: logical, done: done)
        }
        split.sidebar.operate = { [weak self, weak split] action, path in
            guard let self = self, let split = split, let logical = self.logicalWindow(of: split) else { return }
            self.operations.perform(action, path, in: logical)
        }
        split.sidebar.openRemote = { [weak self, weak split] path in
            guard let self = self, let split = split,
                  let id = self.windows.keys.first(where: { self.split(of: $0) === split }),
                  let logical = self.engine.tabOwner(id), let profile = self.remote.profile(of: logical),
                  let tree = self.remote.tree(of: logical) else { return }
            self.edits.open(path, profile: profile, tree: tree, from: logical)
        }
        split.page.branch = { [weak self, weak split] segment in
            guard let self = self, let split = split, let folder = segment.folder,
                  let trail = split.page.path.trail else { return nil }
            guard let profile = trail.profile else { return LocalBranch(folder) }
            return self.remote.tree(of: profile).flatMap { RemoteBranch($0, folder: folder) }
        }
        split.page.openFromPath = { [weak self, weak split] file in
            guard let self = self, let split = split, let trail = split.page.path.trail else { return }
            guard let profile = trail.profile else { return self.files.open([URL(fileURLWithPath: file)]) }
            guard let logical = self.logicalWindow(of: split), let tree = self.remote.tree(of: profile)
            else { return NSSound.beep() }
            self.edits.open(file, profile: profile, tree: tree, from: logical)
        }
        window.contentViewController = split
        // Asignar el controlador ajusta la ventana a su vista.
        window.setContentSize(NSSize(width: 640, height: 400))
        // Ancho 600: la barra de búsqueda cabe holgada. Alto 260: con ella en dos filas quedan unas cinco líneas
        // visibles, y la paleta (3 filas sin barra de pestañas, 2 con ella) cabe de sobra.
        window.contentMinSize = NSSize(width: 600, height: 260)
        window.initialFirstResponder = canvas
        window.makeFirstResponder(canvas)
        return window
    }

    private func logicalWindow(of split: EditorSplit) -> UInt64? {
        windows.keys.first { self.split(of: $0) === split }.flatMap { engine.tabOwner($0) }
    }

    // MARK: - Menús de la barra de estado

    /// Aplica el cambio, y si lo hubo refresca la pestaña y la barra.
    private func change(_ id: UInt64, _ action: () throws -> Bool) {
        do {
            if try action() { refresh(id) }
        } catch {
            NSSound.beep()
        }
    }

    /// Los cuatro selectores de la barra. Cada menú se llena al abrirse, con el estado de ese momento.
    private func configureStatusMenus(_ status: StatusBar, id: UInt64, canvas: CodeCanvasView) {
        status.popUps.indentation.build = { [weak canvas] popUp in
            guard let canvas = canvas else { return }
            let setting = canvas.currentIndentation
            for width in 1...8 {
                let title = setting.insertSpaces ? localized("Spaces: %ld", width) : localized("Tab Width: %ld", width)
                popUp.addAction(title, current: width == setting.tabSize) { canvas.applyTabSize(width) }
            }
            popUp.addSeparator()
            popUp.addAction(localized("Indent Using Spaces"), checked: setting.insertSpaces) { canvas.toggleIndentWithSpaces(nil) }
            popUp.addSeparator()
            popUp.addAction(localized("Guess Settings From Document")) { canvas.guessIndentation(nil) }
            popUp.addSeparator()
            popUp.addAction(localized("Convert Indentation to Spaces")) { canvas.convertIndentationToSpaces(nil) }
            popUp.addAction(localized("Convert Indentation to Tabs")) { canvas.convertIndentationToTabs(nil) }
        }

        status.popUps.language.build = { [weak self] popUp in
            guard let self = self else { return }
            let current = (try? self.engine.info(of: id).language) ?? ""
            for (language, name) in [("", localized("Plain Text")), ("c", "C"), ("cpp", "C++"), ("html", "HTML"), ("css", "CSS"),
                                      ("js", "JavaScript"), ("json", "JSON"),
                                      ("php", "PHP")] {
                popUp.addAction(name, current: language == current) { [weak self] in
                    guard let self = self else { return }
                    self.change(id) { try self.engine.setLanguage(language, in: id) }
                }
            }
        }

        status.popUps.lineEnding.build = { [weak self] popUp in
            guard let self = self else { return }
            let current = (try? self.engine.info(of: id).lineEnding) ?? .lf
            for lineEnding in Engine.LineEnding.allCases {
                popUp.addAction(lineEnding.label, current: lineEnding == current) { [weak self] in
                    guard let self = self else { return }
                    self.change(id) { try self.engine.setLineEnding(lineEnding, in: id) }
                }
            }
        }

        status.popUps.encoding.build = { [weak self] popUp in
            guard let self = self, let info = try? self.engine.info(of: id) else { return }
            let hasPath = ((try? self.engine.path(of: id)) ?? "") != ""
            // Recargar con otra codificación descartaría lo tecleado: solo con el documento como está en el disco.
            let canReopen = hasPath && ((try? self.engine.isModified(id)) == false)
            popUp.addHeader(localized("Save with Encoding"))
            for encoding in self.engine.encodings {
                popUp.addAction(localized(encoding.label), current: encoding.id == info.encoding) { [weak self] in
                    guard let self = self else { return }
                    self.change(id) { try self.engine.setEncoding(encoding.id, in: id) }
                }
            }
            popUp.addSeparator()
            popUp.addSubmenu(localized("Reopen with Encoding"), enabled: canReopen) { submenu in
                for encoding in self.engine.encodings {
                    submenu.addItem(ClosureMenuItem(localized(encoding.label), checked: encoding.id == info.encoding,
                                                    enabled: canReopen) { [weak self] in
                        self?.reopen(id, as: encoding)
                    })
                }
            }
            popUp.addSeparator()
            let supportsBom = self.engine.encodings.first { $0.id == info.encoding }?.supportsBom ?? false
            popUp.addAction(localized("Byte Order Mark (BOM)"), checked: info.bom, enabled: supportsBom) { [weak self] in
                guard let self = self else { return }
                self.change(id) { try self.engine.setBom(!info.bom, in: id) }
            }
        }
    }

    /// Sustituye el documento por lo que hay en el disco, sin sus cambios. Devuelve false si no pudo leerlo.
    @discardableResult
    func reloadFromDisk(_ id: UInt64) -> Bool {
        do {
            try engine.reloadFromDisk(id)
        } catch {
            NSAlert(error: error).runModal()
            return false
        }
        (windows[id]?.initialFirstResponder as? CodeCanvasView)?.documentReplaced()
        refresh(id)
        return true
    }

    private func reopen(_ id: UInt64, as encoding: Engine.Encoding) {
        do {
            try engine.reopen(id, encoding: encoding.id)
        } catch {
            NSAlert(error: error).runModal()
            return
        }
        (windows[id]?.initialFirstResponder as? CodeCanvasView)?.documentReplaced()
        refresh(id)
    }

    func windowDidBecomeKey(_ notification: Notification) {
        if let window = notification.object as? NSWindow, let id = document(of: window) {
            // La hoja o la paleta devuelven el teclado a la misma pestaña: ahí la marca se queda.
            if lastActive != id { split(of: id)?.sidebar.clearFolderMark() }
            lastActive = id
        }
        // Al cambiar de pestaña, la vista previa de «Ir a línea» se cancela en la de origen.
        for (id, other) in windows where other !== notification.object as? NSWindow {
            guard let palette = split(of: id)?.page.palette, palette.isLineMode else { continue }
            palette.close(restoreFocus: true)
        }
        syncTabs()
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard let id = document(of: sender) else { return true }
        // Con la última pestaña de la ventana se va la conexión, y el lote con ella.
        if !closing.contains(id), let logical = engine.tabOwner(id), transfers.isBusy(logical),
           (sender.tabbedWindows ?? [sender]).count == 1 {
            askDuringTransfer(logical, proceed: localized("Close When Done"), stay: localized("Don’t Close")) {
                [weak sender] succeeded in
                if succeeded { sender?.performClose(nil) }
            }
            return false
        }
        if closing.contains(id) || !isDirty(id) {
            return true
        }
        files.confirmClose(id) { [weak self] proceed in
            if proceed { self?.discard(id) }
        }
        return false
    }

    func windowWillClose(_ notification: Notification) {
        guard let window = notification.object as? NSWindow, let id = document(of: window) else { return }
        // La vista previa devuelve su documento antes de que la ventana desaparezca.
        split(of: id)?.page.palette.close(restoreFocus: false)
        windows[id] = nil
        closing.remove(id)
        try? engine.close(id, discard: true)
        edits.forget(id)
    }
}

/// La barra lateral del sistema junto al editor: material, divisor y plegado son de AppKit.
private final class EditorSplit: NSSplitViewController {
    let page: EditorPage
    let sidebar = ProjectSidebar(frame: NSRect(x: 0, y: 0, width: 220, height: 400))
    private var side: NSSplitViewItem!
    private var applying = false
    /// Con la barra lateral a la vista va en ella; oculta, en la de estado.
    var transfer: TransferProgress? {
        didSet { placeTransfer() }
    }

    private func placeTransfer() {
        sidebar.transfer = side.isCollapsed ? nil : transfer
        page.status.transfer = side.isCollapsed ? transfer : nil
    }

    init(page: EditorPage) {
        self.page = page
        super.init(nibName: nil, bundle: nil)
        let sidebarController = NSViewController()
        sidebarController.view = sidebar
        let pageController = NSViewController()
        pageController.view = page
        side = NSSplitViewItem(sidebarWithViewController: sidebarController)
        side.minimumThickness = 150
        side.maximumThickness = 400
        side.canCollapse = true
        side.isCollapsed = true
        let content = NSSplitViewItem(viewController: pageController)
        // Lo mínimo para que la búsqueda quepa en dos filas.
        content.minimumThickness = 330
        addSplitViewItem(side)
        addSplitViewItem(content)
        sidebar.onVisibility = { [weak self] visible in self?.show(visible) }
    }

    required init?(coder: NSCoder) { fatalError("El divisor se crea solo desde código") }

    private func show(_ visible: Bool) {
        applying = true
        side.isCollapsed = !visible
        // El ancho es del proyecto: igual en todas las pestañas de la ventana.
        if visible, let width = sidebar.project?.sidebarWidth, splitView.bounds.width > 0 {
            splitView.setPosition(width, ofDividerAt: 0)
        }
        applying = false
        placeTransfer()
    }

    // Arrastrar el divisor también cambia el ancho y puede plegar la barra.
    override func splitViewDidResizeSubviews(_ notification: Notification) {
        super.splitViewDidResizeSubviews(notification)
        placeTransfer()
        guard !applying, let project = sidebar.project, view.window?.isKeyWindow == true else { return }
        project.isSidebarVisible = !side.isCollapsed
        if !side.isCollapsed { project.sidebarWidth = sidebar.frame.width }
    }
}

private final class EditorPage: NSView {
    let find: FindBar
    let palette: FilePalette
    let status: StatusBar
    let path = PathBar()
    private var pathHeight: NSLayoutConstraint?
    private var popover: PathPopover?
    private var openSegment = 0
    private var monitor: Any?
    private var resignObserver: NSObjectProtocol?
    /// La carpeta del nivel pulsado, ya lista para recorrerse.
    var branch: ((PathSegment) -> PathBranch?)?
    var openFromPath: ((String) -> Void)?
    private var paletteWindow: PaletteWindow?

    init(scroll: NSScrollView, find: FindBar, palette: FilePalette, status: StatusBar) {
        self.find = find
        self.palette = palette
        self.status = status
        super.init(frame: scroll.frame)
        let body = EditorBody(scroll: scroll, find: find)
        body.translatesAutoresizingMaskIntoConstraints = false
        addSubview(body)
        status.translatesAutoresizingMaskIntoConstraints = false
        addSubview(status)
        path.translatesAutoresizingMaskIntoConstraints = false
        path.isHidden = true
        addSubview(path)
        path.onPick = { [weak self] index, center in self?.showFolder(index, center: center) }
        let pathHeight = path.heightAnchor.constraint(equalToConstant: 0)
        self.pathHeight = pathHeight
        // Con restricciones, AppKit reacomoda el texto cuando aparece o se va la barra de pestañas.
        NSLayoutConstraint.activate([
            path.topAnchor.constraint(equalTo: safeAreaLayoutGuide.topAnchor),
            path.leadingAnchor.constraint(equalTo: leadingAnchor),
            path.trailingAnchor.constraint(equalTo: trailingAnchor),
            pathHeight,
            body.topAnchor.constraint(equalTo: path.bottomAnchor),
            body.bottomAnchor.constraint(equalTo: status.topAnchor),
            status.bottomAnchor.constraint(equalTo: bottomAnchor),
            status.leadingAnchor.constraint(equalTo: leadingAnchor),
            status.trailingAnchor.constraint(equalTo: trailingAnchor),
            status.heightAnchor.constraint(equalToConstant: StatusBar.height),
            body.leadingAnchor.constraint(equalTo: leadingAnchor),
            body.trailingAnchor.constraint(equalTo: trailingAnchor)
        ])
        paletteWindow = PaletteWindow(palette: palette, anchor: self)
    }

    required init?(coder: NSCoder) { fatalError("La página se crea solo desde código") }

    /// Sin archivo guardado no hay ruta que mostrar.
    func setTrail(_ trail: PathTrail?) {
        if trail != path.trail { closeFolder() }
        path.trail = trail
        path.isHidden = trail == nil
        pathHeight?.constant = trail == nil ? 0 : PathBar.height
    }

    private func showFolder(_ index: Int, center: CGFloat) {
        closeFolder()
        guard let trail = path.trail, let host = window else { return }
        let found: PathBranch?
        if index == PathBar.more {
            found = LevelsBranch(trail, levels: path.hiddenLevels)
        } else {
            found = trail.segments.indices.contains(index) ? branch?(trail.segments[index]) : nil
        }
        guard let branch = found else { return NSSound.beep() }
        let popover = PathPopover(branch: branch, current: trail.file)
        popover.onLevel = { [weak self, weak popover] level in
            guard let next = self?.branch?(trail.segments[level]) else { return NSSound.beep() }
            popover?.replace(next)
        }
        popover.onOpen = { [weak self] file in
            self?.closeFolder()
            self?.openFromPath?(file)
        }
        self.popover = popover
        openSegment = index
        path.openIndex = index
        popover.show(at: path.convert(NSPoint(x: center, y: 0), to: nil), over: host)
        // El panel no sigue al pasar a otra ventana o aplicación.
        resignObserver = NotificationCenter.default.addObserver(
            forName: NSWindow.didResignKeyNotification, object: host, queue: .main) { [weak self] _ in
            self?.closeFolder()
        }
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown, .keyDown]) {
            [weak self] event in
            // `?? event` devolvería también lo que `filter` retiene con nil.
            guard let self = self else { return event }
            return self.filter(event)
        }
    }

    /// Un clic fuera o una tecla lo cierran. Escape y el clic en el mismo nivel no pasan de aquí.
    private func filter(_ event: NSEvent) -> NSEvent? {
        guard let popover = popover else { return event }
        if event.type == .keyDown {
            closeFolder()
            return event.keyCode == 53 ? nil : event
        }
        if event.window === popover.window { return event }
        if event.window === window {
            let same = path.contains(segment: openSegment, windowPoint: event.locationInWindow)
            closeFolder()
            return same ? nil : event
        }
        closeFolder()
        return event
    }

    func closeFolder() {
        if let monitor = monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        if let observer = resignObserver { NotificationCenter.default.removeObserver(observer) }
        resignObserver = nil
        popover?.dismiss()
        popover = nil
        path.openIndex = nil
    }

    // Con otro tamaño, el panel ya no quedaría bajo su nivel.
    override func setFrameSize(_ newSize: NSSize) {
        if newSize != frame.size { closeFolder() }
        super.setFrameSize(newSize)
    }
}

private final class EditorBody: NSView {
    private let scroll: NSScrollView
    private let find: FindBar

    init(scroll: NSScrollView, find: FindBar) {
        self.scroll = scroll
        self.find = find
        super.init(frame: scroll.frame)
        addSubview(scroll)
        addSubview(find)
    }

    required init?(coder: NSCoder) { fatalError("La página se crea solo desde código") }

    override func layout() {
        super.layout()
        let height = find.isHidden ? 0 : find.preferredHeight
        find.frame = NSRect(x: 0, y: bounds.height - height, width: bounds.width, height: height)
        scroll.frame = NSRect(x: 0, y: 0, width: bounds.width, height: max(0, bounds.height - height))
    }
}
