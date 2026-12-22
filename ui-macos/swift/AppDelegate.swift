import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate {
    private var mainWindow: MainWindow?
    private var startupURLs: [URL] = []
    private var finishedLaunching = false

    // El motor debe existir antes de que Finder pida abrir archivos.
    func applicationWillFinishLaunching(_ notification: Notification) {
        let name = Bundle.main.object(forInfoDictionaryKey: "CFBundleName") as? String ?? ""
        // Los argumentos se leen aquí abajo; si no, AppKit los abriría otra vez.
        UserDefaults.standard.register(defaults: ["NSTreatUnknownArgumentsAsOpen": "NO"])
        do {
            mainWindow = MainWindow(engine: try Engine(), appName: name)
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
            string: "Editor de código con un motor común en C++ para macOS y Cutefish.\n"
                + "Copyright © 2026 Edgar Tec. Licencia BSD de 3 cláusulas (LICENSE).\n"
                + "Los avisos de terceros están en THIRD_PARTY_NOTICES.md, dentro del paquete.",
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

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let main = mainWindow else { return .terminateNow }
        let open = main.documents
        if main.files.isSaving {
            main.files.whenIdle = { [weak main] in
                main?.files.whenIdle = nil
                NSApp.terminate(nil)
            }
            return .terminateCancel
        }
        let dirty = open.filter { main.window(of: $0)?.isDocumentEdited == true }.sorted()
        if dirty.isEmpty { return .terminateNow }
        confirm(dirty[...])
        return .terminateLater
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

    @objc func openReplace(_ sender: Any?) {
        mainWindow?.openFind(replace: true)
    }

    @objc func openPalette(_ sender: Any?) {
        mainWindow?.openPalette()
    }

    @objc func addFolder(_ sender: Any?) {
        mainWindow?.addFolder()
    }

    @objc func toggleProjectSidebar(_ sender: Any?) {
        mainWindow?.toggleSidebar()
    }

    @objc func openDocument(_ sender: Any?) {
        mainWindow?.files.choose()
    }

    @objc func saveDocument(_ sender: Any?) {
        guard let main = mainWindow, let id = main.currentDocument else { return }
        main.files.save(id)
    }

    @objc func saveDocumentAs(_ sender: Any?) {
        guard let main = mainWindow, let id = main.currentDocument else { return }
        main.files.saveAs(id)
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
        add(application, "Acerca de \(appName)", #selector(showAbout(_:)), "")
        application.addItem(.separator())
        add(application, "Salir de \(appName)", #selector(NSApplication.terminate(_:)), "q")
        let file = submenu(NSLocalizedString("File", comment: ""))
        add(file, NSLocalizedString("New Tab", comment: ""), #selector(newTab(_:)), "t")
        add(file, NSLocalizedString("New Window", comment: ""), #selector(newWindow(_:)), "n")
        add(file, NSLocalizedString("Open…", comment: ""), #selector(openDocument(_:)), "o")
        add(file, NSLocalizedString("Open Folder…", comment: ""), #selector(addFolder(_:)), "")
        file.addItem(.separator())
        add(file, NSLocalizedString("Save", comment: ""), #selector(saveDocument(_:)), "s")
        add(file, NSLocalizedString("Save As…", comment: ""), #selector(saveDocumentAs(_:)), "s", [.command, .shift])
        file.addItem(.separator())
        add(file, NSLocalizedString("Close Tab", comment: ""), #selector(NSWindow.performClose(_:)), "w")
        // Las acciones las atiende la vista con el foco, o el campo de un panel.
        let editing = submenu("Edición")
        add(editing, "Deshacer", Selector(("undo:")), "z")
        add(editing, "Rehacer", Selector(("redo:")), "z", [.command, .shift])
        editing.addItem(.separator())
        add(editing, "Cortar", #selector(NSText.cut(_:)), "x")
        add(editing, "Copiar", #selector(NSText.copy(_:)), "c")
        add(editing, "Pegar", #selector(NSText.paste(_:)), "v")
        add(editing, "Seleccionar todo", #selector(NSText.selectAll(_:)), "a")
        add(editing, "Buscar…", #selector(openFind(_:)), "f")
        add(editing, "Reemplazar…", #selector(openReplace(_:)), "r")
        add(editing, "Ir a archivo…", #selector(openPalette(_:)), "p")
        add(editing, "Seleccionar siguiente coincidencia", #selector(CodeCanvasView.selectNextOccurrence(_:)), "d")
        add(editing, "Expandir abreviatura", #selector(CodeCanvasView.expandAbbreviation(_:)), "e", [.control, .option])
        let view = submenu("Visualización")
        add(view, "Mostrar u ocultar barra lateral", #selector(toggleProjectSidebar(_:)), "b")
        add(view, "Mostrar números de línea", #selector(CodeCanvasView.toggleLineNumbers(_:)), "")
        view.addItem(.separator())
        add(view, "Aumentar tamaño del texto", #selector(CodeCanvasView.zoomIn(_:)), "+")
        add(view, "Reducir tamaño del texto", #selector(CodeCanvasView.zoomOut(_:)), "-")
        add(view, "Restablecer tamaño del texto", #selector(CodeCanvasView.resetZoom(_:)), "0")
        view.addItem(.separator())
        let indentationItem = NSMenuItem(title: "Sangría", action: nil, keyEquivalent: "")
        indentationItem.submenu = makeIndentationMenu()
        view.addItem(indentationItem)
        let windows = submenu("Ventana")
        add(windows, "Mover pestaña a una ventana nueva", #selector(NSWindow.moveTabToNewWindow(_:)), "")
        add(windows, "Fusionar todas las ventanas", #selector(NSWindow.mergeAllWindows(_:)), "")
        NSApp.windowsMenu = windows
        NSApp.mainMenu = menu
    }
}
