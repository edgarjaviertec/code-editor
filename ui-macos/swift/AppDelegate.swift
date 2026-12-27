import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuItemValidation {
    private var mainWindow: MainWindow?
    private var startupURLs: [URL] = []
    private var finishedLaunching = false
    private var servers: ServersWindow?

    // El motor debe existir antes de que Finder pida abrir archivos.
    func applicationWillFinishLaunching(_ notification: Notification) {
        let name = Bundle.main.object(forInfoDictionaryKey: "CFBundleName") as? String ?? ""
        // Los argumentos se leen aquí abajo; si no, AppKit los abriría otra vez.
        UserDefaults.standard.register(defaults: ["NSTreatUnknownArgumentsAsOpen": "NO"])
        do {
            mainWindow = MainWindow(engine: try Engine(), appName: name)
            mainWindow?.manageServers = { [weak self] in self?.manageServers(nil) }
        } catch {
            NSAlert(error: error).runModal()
            NSApp.terminate(nil)
        }
        installMenu(appName: name)
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        guard let main = mainWindow else { return }
        if main.documents.isEmpty { main.newDocument(inNewWindow: true) }
        let arguments = CommandLine.arguments.dropFirst().filter { !$0.hasPrefix("-") }
        finishedLaunching = true
        main.files.open(startupURLs + arguments.map { URL(fileURLWithPath: $0) })
        startupURLs.removeAll()
        NSApp.activate(ignoringOtherApps: true)
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        let files = urls.filter(\.isFileURL)
        // Finder puede pedir la apertura antes de que exista la pestaña que se va a sustituir.
        if finishedLaunching {
            mainWindow?.files.open(files)
        } else {
            startupURLs.append(contentsOf: files)
        }
    }

    /// El icono sale del paquete; la versión, del motor, que es quien la calcula al compilar.
    @objc func showAbout(_ sender: Any?) {
        // Un párrafo por frase, centrado y con un hueco fino entre ellos (más estrecho que una línea en blanco).
        let paragraphs = NSMutableParagraphStyle()
        paragraphs.alignment = .center
        paragraphs.paragraphSpacing = 6
        let credits = NSAttributedString(
            string: localized("A code editor with a shared C++ engine for macOS and Cutefish.") + "\n"
                + localized("Copyright © 2026 Edgar Tec. BSD 3-Clause License (LICENSE).") + "\n"
                + localized("Third-party notices are in THIRD_PARTY_NOTICES.md, inside the package."),
            attributes: [.font: NSFont.systemFont(ofSize: 11), .foregroundColor: NSColor.labelColor,
                         .paragraphStyle: paragraphs])
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationVersion: Engine.version,
            // Vacío: la versión ya figura completa arriba y no hay otro número que mostrar.
            .version: "",
            .credits: credits,
        ])
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationWillTerminate(_ notification: Notification) {
        mainWindow?.edits.removeCopies()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let main = mainWindow else { return .terminateNow }
        let open = main.documents
        if main.files.isSaving {
            main.files.whenIdle = { [weak self, weak main] in
                main?.files.whenIdle = nil
                self?.terminateLater()
            }
            return .terminateCancel
        }
        if let uploading = main.edits.uploadingDocument {
            main.selectDocument(uploading)
            main.files.askWhileUploading(uploading) { [weak self, weak main] wait in
                guard wait else { return }
                main?.edits.whenUploaded(uploading) { published in
                    if published { self?.terminateLater() }
                }
            }
            return .terminateCancel
        }
        if let busy = main.transfers.busyWindow {
            main.askDuringTransfer(busy, proceed: localized("Quit When Done"), stay: localized("Don’t Quit")) {
                [weak self] succeeded in
                if succeeded { self?.terminateLater() }
            }
            return .terminateCancel
        }
        let dirty = open.filter { main.window(of: $0)?.isDocumentEdited == true }.sorted()
        if dirty.isEmpty { return .terminateNow }
        confirm(dirty[...])
        return .terminateLater
    }

    /// Desde el bucle de eventos: salir dentro de un bloque de la cola principal la deja ocupada mientras se pregunta.
    private func terminateLater() {
        NSApp.perform(#selector(NSApplication.terminate(_:)), with: nil, afterDelay: 0)
    }

    /// Pregunta uno por uno; cancelar cualquiera cancela la salida.
    private func confirm(_ pending: ArraySlice<UInt64>) {
        guard let main = mainWindow, let id = pending.first else {
            return NSApp.reply(toApplicationShouldTerminate: true)
        }
        main.files.confirmClose(id) { [weak self] proceed in
            if proceed {
                self?.confirm(pending.dropFirst())
            } else {
                NSApp.reply(toApplicationShouldTerminate: false)
            }
        }
    }

    @objc func newTab(_ sender: Any?) {
        mainWindow?.newDocument(inNewWindow: false)
    }

    /// El botón «+» de la barra de pestañas.
    @objc func newWindowForTab(_ sender: Any?) {
        newTab(sender)
    }

    @objc func newWindow(_ sender: Any?) {
        mainWindow?.newDocument(inNewWindow: true)
    }

    @objc func openFind(_ sender: Any?) {
        mainWindow?.openFind()
    }

    @objc func findNext(_ sender: Any?) { mainWindow?.findStep(backwards: false) }
    @objc func findPrevious(_ sender: Any?) { mainWindow?.findStep(backwards: true) }
    @objc func selectAllOccurrences(_ sender: Any?) { mainWindow?.selectAllOccurrences() }

    @objc func openReplace(_ sender: Any?) {
        mainWindow?.openFind(replace: true)
    }

    @objc func openPalette(_ sender: Any?) {
        mainWindow?.openPalette()
    }

    @objc func openContentSearch(_ sender: Any?) {
        mainWindow?.openContentSearch()
    }

    @objc func replaceInFiles(_ sender: Any?) {
        mainWindow?.openContentSearch(replace: true)
    }

    @objc func openLinePalette(_ sender: Any?) {
        mainWindow?.openLinePalette()
    }

    @objc func addFolder(_ sender: Any?) {
        mainWindow?.addFolder()
    }

    @objc func toggleProjectSidebar(_ sender: Any?) {
        mainWindow?.toggleSidebar()
    }

    @objc func browseServer(_ sender: Any?) {
        mainWindow?.browseServers()
    }

    @objc func disconnectServer(_ sender: Any?) {
        mainWindow?.disconnect()
    }

    /// «Cerrar pestaña», que con conexión no cierra la ventana; el botón rojo sigue haciéndolo.
    @objc func closeTab(_ sender: Any?) {
        guard let key = NSApp.keyWindow else { return }
        if let id = mainWindow?.document(of: key) {
            mainWindow?.requestClose(id)
        } else {
            key.performClose(sender)
        }
    }

    @objc func manageServers(_ sender: Any?) {
        guard servers == nil, let window = NSApp.mainWindow, window.attachedSheet == nil,
              let remote = mainWindow?.remote, let store = remote.store else { return }
        let next = ServersWindow(store: store)
        next.isInUse = { remote.windowConnected(to: $0) != nil }
        next.showWindowUsing = { [weak self] profile in
            if let window = remote.windowConnected(to: profile) { self?.mainWindow?.showWindow(window) }
        }
        next.onClose = { [weak self] in self?.servers = nil }
        servers = next
        next.present(on: window)
    }

    @objc func openDocument(_ sender: Any?) {
        mainWindow?.files.choose()
    }

    @objc func saveDocument(_ sender: Any?) {
        guard let main = mainWindow,
              let id = documentToSave(focused: NSApp.keyWindow?.firstResponder, tab: main.currentDocument) else { return }
        // En la vista previa sin cambios no hay nada que escribir.
        if main.window(of: id) == nil { return }
        main.files.save(id)
    }

    /// Uno tras otro: cada guardado puede preguntar. Cancelar uno detiene los demás.
    @objc func saveAllDocuments(_ sender: Any?) {
        guard let main = mainWindow else { return }
        var pending = main.modifiedDocuments[...]
        func next() {
            guard let id = pending.popFirst() else { return }
            main.files.save(id) { saved in
                if saved { next() }
            }
        }
        next()
    }

    @objc func saveDocumentAs(_ sender: Any?) {
        guard let main = mainWindow,
              let id = documentToSave(focused: NSApp.keyWindow?.firstResponder, tab: main.currentDocument) else { return }
        main.files.saveAs(id)
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        item.action != #selector(disconnectServer(_:)) || mainWindow?.isCurrentConnected == true
    }

    private func installMenu(appName: String) {
        let menu = NSMenu()
        func submenu(_ title: String) -> NSMenu {
            let item = NSMenuItem()
            let submenu = NSMenu(title: title)
            item.submenu = submenu
            menu.addItem(item)
            return submenu
        }
        func add(_ target: NSMenu, _ title: String, _ action: Selector, _ key: String,
                 _ modifiers: NSEvent.ModifierFlags = .command) {
            target.addItem(withTitle: title, action: action, keyEquivalent: key)
                .keyEquivalentModifierMask = modifiers
        }

        let application = submenu(appName)
        add(application, localized("About %@", appName), #selector(showAbout(_:)), "")
        application.addItem(.separator())
        add(application, localized("Quit %@", appName), #selector(NSApplication.terminate(_:)), "q")
        let file = submenu(localized("File"))
        add(file, localized("New Tab"), #selector(newTab(_:)), "t")
        add(file, localized("New Window"), #selector(newWindow(_:)), "n")
        add(file, localized("Open…"), #selector(openDocument(_:)), "o")
        add(file, localized("Open Folder…"), #selector(addFolder(_:)), "")
        let remoteItem = NSMenuItem(title: "FTP/SFTP", action: nil, keyEquivalent: "")
        remoteItem.submenu = NSMenu(title: "FTP/SFTP")
        add(remoteItem.submenu!, localized("Connect to Server…"), #selector(browseServer(_:)), "k")
        add(remoteItem.submenu!, localized("Manage Servers…"), #selector(manageServers(_:)), "")
        add(remoteItem.submenu!, localized("Disconnect"), #selector(disconnectServer(_:)), "")
        file.addItem(remoteItem)
        file.addItem(.separator())
        add(file, localized("Save"), #selector(saveDocument(_:)), "s")
        add(file, localized("Save As…"), #selector(saveDocumentAs(_:)), "s", [.command, .shift])
        add(file, localized("Save All"), #selector(saveAllDocuments(_:)), "s", [.command, .option])
        file.addItem(.separator())
        add(file, localized("Close Tab"), #selector(closeTab(_:)), "w")
        // Las acciones las atiende la vista con el foco, o el campo de un panel.
        let editing = submenu(localized("Edit"))
        add(editing, localized("Undo"), Selector(("undo:")), "z")
        add(editing, localized("Redo"), Selector(("redo:")), "z", [.command, .shift])
        editing.addItem(.separator())
        add(editing, localized("Cut"), #selector(NSText.cut(_:)), "x")
        add(editing, localized("Copy"), #selector(NSText.copy(_:)), "c")
        add(editing, localized("Paste"), #selector(NSText.paste(_:)), "v")
        add(editing, localized("Select All"), #selector(NSText.selectAll(_:)), "a")
        add(editing, localized("Find…"), #selector(openFind(_:)), "f")
        add(editing, localized("Replace…"), #selector(openReplace(_:)), "r")
        add(editing, localized("Find Next"), #selector(findNext(_:)), "g")
        add(editing, localized("Find Previous"), #selector(findPrevious(_:)), "g", [.command, .shift])
        add(editing, localized("Find in Files…"), #selector(openContentSearch(_:)), "f", [.command, .shift])
        add(editing, localized("Replace in Files…"), #selector(replaceInFiles(_:)), "r", [.command, .shift])
        add(editing, localized("Go to File…"), #selector(openPalette(_:)), "p")
        add(editing, localized("Go to Line…"), #selector(openLinePalette(_:)), "g", .control)
        add(editing, localized("Surround With…"), #selector(CodeCanvasView.surround(_:)), "j", [.command, .option])
        add(editing, localized("Jump to Matching Bracket"), #selector(CodeCanvasView.jumpToMatchingPair(_:)), "m", .control)
        add(editing, localized("Select Next Occurrence"), #selector(CodeCanvasView.selectNextOccurrence(_:)), "d")
        add(editing, localized("Select All Occurrences"), #selector(selectAllOccurrences(_:)), "g", [.control, .command])
        add(editing, localized("Expand Abbreviation"), #selector(CodeCanvasView.expandAbbreviation(_:)), "e", [.control, .option])
        let view = submenu(localized("View"))
        add(view, localized("Show or Hide Sidebar"), #selector(toggleProjectSidebar(_:)), "b")
        add(view, localized("Show Line Numbers"), #selector(CodeCanvasView.toggleLineNumbers(_:)), "")
        add(view, localized("Word Wrap"), #selector(CodeCanvasView.toggleWordWrap(_:)), "")
        add(view, localized("Fold"), #selector(CodeCanvasView.foldBlock(_:)), "[", [.command, .option])
        add(view, localized("Unfold"), #selector(CodeCanvasView.unfoldBlock(_:)), "]", [.command, .option])
        view.addItem(.separator())
        add(view, localized("Increase Text Size"), #selector(CodeCanvasView.zoomIn(_:)), "+")
        add(view, localized("Decrease Text Size"), #selector(CodeCanvasView.zoomOut(_:)), "-")
        add(view, localized("Reset Text Size"), #selector(CodeCanvasView.resetZoom(_:)), "0")
        view.addItem(.separator())
        let indentationItem = NSMenuItem(title: localized("Indentation"), action: nil, keyEquivalent: "")
        indentationItem.submenu = makeIndentationMenu()
        view.addItem(indentationItem)
        let windows = submenu(localized("Window"))
        add(windows, localized("Move Tab to New Window"), #selector(NSWindow.moveTabToNewWindow(_:)), "")
        add(windows, localized("Merge All Windows"), #selector(NSWindow.mergeAllWindows(_:)), "")
        NSApp.windowsMenu = windows
        NSApp.mainMenu = menu
    }
}
