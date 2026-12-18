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

        add(submenu(appName), "Salir de \(appName)", #selector(NSApplication.terminate(_:)), "q")
        let file = submenu("Archivo")
        add(file, "Nueva pestaña", #selector(newTab(_:)), "t")
        add(file, "Nueva ventana", #selector(newWindow(_:)), "n")
        add(file, "Abrir…", #selector(openDocument(_:)), "o")
        add(file, "Agregar carpeta…", #selector(addFolder(_:)), "")
        file.addItem(.separator())
        add(file, "Guardar", #selector(saveDocument(_:)), "s")
        add(file, "Guardar como…", #selector(saveDocumentAs(_:)), "s", [.command, .shift])
        file.addItem(.separator())
        add(file, "Cerrar pestaña", #selector(NSWindow.performClose(_:)), "w")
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
        add(editing, "Ir a archivo…", #selector(openPalette(_:)), "p")
        add(editing, "Seleccionar siguiente coincidencia", #selector(CodeCanvasView.selectNextOccurrence(_:)), "d")
        let view = submenu("Visualización")
        add(view, "Mostrar u ocultar barra lateral", #selector(toggleProjectSidebar(_:)), "b")
        add(view, "Mostrar números de línea", #selector(CodeCanvasView.toggleLineNumbers(_:)), "")
        view.addItem(.separator())
        add(view, "Aumentar tamaño del texto", #selector(CodeCanvasView.zoomIn(_:)), "+")
        add(view, "Reducir tamaño del texto", #selector(CodeCanvasView.zoomOut(_:)), "-")
        add(view, "Restablecer tamaño del texto", #selector(CodeCanvasView.resetZoom(_:)), "0")
        view.addItem(.separator())
        // Como el menú Ver › Indentación de Sublime Text.
        let indentation = NSMenu(title: "Sangría")
        add(indentation, "Indentar con espacios", #selector(CodeCanvasView.toggleIndentWithSpaces(_:)), "")
        indentation.addItem(.separator())
        for width in 1...8 {
            add(indentation, "Ancho de tabulación: \(width)", #selector(CodeCanvasView.setTabSize(_:)), "")
            indentation.items.last?.tag = width
        }
        indentation.addItem(.separator())
        add(indentation, "Adivinar ajustes del documento", #selector(CodeCanvasView.guessIndentation(_:)), "")
        indentation.addItem(.separator())
        add(indentation, "Convertir sangría a espacios", #selector(CodeCanvasView.convertIndentationToSpaces(_:)), "")
        add(indentation, "Convertir sangría a tabulaciones", #selector(CodeCanvasView.convertIndentationToTabs(_:)), "")
        let indentationItem = NSMenuItem(title: "Sangría", action: nil, keyEquivalent: "")
        indentationItem.submenu = indentation
        view.addItem(indentationItem)
        let windows = submenu("Ventana")
        add(windows, "Mover pestaña a una ventana nueva", #selector(NSWindow.moveTabToNewWindow(_:)), "")
        add(windows, "Fusionar todas las ventanas", #selector(NSWindow.mergeAllWindows(_:)), "")
        NSApp.windowsMenu = windows
        NSApp.mainMenu = menu
    }
}
