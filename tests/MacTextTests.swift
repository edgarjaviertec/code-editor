import AppKit

/// Pruebas de la vista de texto sin ventana visible. Sin XCTest, que no viene con
/// las herramientas de línea de órdenes.
@main
struct MacTextTests {
    static var failures = 0

    static func check(_ condition: Bool, _ what: String, line: Int = #line) {
        if !condition {
            failures += 1
            print("MacTextTests.swift:\(line): \(what)")
        }
    }

    /// Atiende la cola principal, donde vuelven las lecturas, hasta que se cumpla.
    static func wait(_ condition: () -> Bool) -> Bool {
        let limit = Date(timeIntervalSinceNow: 5)
        while !condition() && Date() < limit {
            RunLoop.current.run(until: Date(timeIntervalSinceNow: 0.01))
        }
        return condition()
    }

    static func projectSidebar() throws {
        let files = FileManager.default
        let folder = files.temporaryDirectory.appendingPathComponent("mac-tree-\(UUID().uuidString)")
        defer { try? files.removeItem(at: folder) }
        try files.createDirectory(at: folder.appendingPathComponent("A/sub"), withIntermediateDirectories: true)
        try files.createDirectory(at: folder.appendingPathComponent("B"), withIntermediateDirectories: true)
        try Data().write(to: folder.appendingPathComponent("A/ñ.txt"))

        let project = ProjectWorkspace()
        let sidebar = ProjectSidebar(frame: NSRect(x: 0, y: 0, width: 200, height: 200))
        var opened: [String] = []
        var visible = false
        sidebar.onVisibility = { visible = $0 }
        sidebar.openFile = { opened.append($0.lastPathComponent.precomposedStringWithCanonicalMapping) }
        project.onChange = { sidebar.refreshRows() }
        sidebar.project = project
        check(!visible, "la barra empieza oculta")
        project.isSidebarVisible = true
        try project.addRoot(folder.appendingPathComponent("A"))
        try project.addRoot(folder.appendingPathComponent("B"))
        check(visible && sidebar.outline.numberOfRows == 3, "título y dos raíces contraídas")
        let a = project.rows[0].id, b = project.rows[1].id
        sidebar.activate(a)
        sidebar.activate(b)
        project.removeRoot(b)
        try project.addRoot(folder.appendingPathComponent("B"))
        check(wait { project.rows.count == 4 }, "llega A")
        check(sidebar.outline.numberOfRows == 5, "el árbol nativo muestra las mismas filas")
        check(project.rows.map { $0.name.precomposedStringWithCanonicalMapping } == ["A", "sub", "ñ.txt", "B"],
              "la lectura retirada no alcanza a la B nueva")
        check(!project.rows[3].expanded, "B vuelve contraída")
        sidebar.activate(project.rows[2].id)
        check(opened == ["ñ.txt"], "el archivo se abre por su identificador")
        // El triángulo del sistema pasa por el modelo.
        sidebar.outline.collapseItem(sidebar.outline.item(atRow: 1))
        check(wait { project.rows.count == 2 } && sidebar.outline.numberOfRows == 3, "contraer oculta los hijos")
        sidebar.activate(9999)
        check(opened.count == 1, "un identificador que ya no está no hace nada")

        // Los archivos abiertos van arriba, con la pestaña activa seleccionada.
        sidebar.documents = [OpenDocument(id: 1, title: "uno", modified: true, active: false),
                             OpenDocument(id: 2, title: "dos", modified: false, active: true)]
        check(sidebar.outline.numberOfRows == 6, "dos secciones")
        check(sidebar.outline.selectedRow == 2, "la activa queda marcada")

        // El archivo activo se marca también en el árbol, sin desplegar su carpeta.
        let saved = folder.appendingPathComponent("A/ñ.txt").path
        sidebar.documents = [OpenDocument(id: 3, title: "ñ.txt", modified: false, active: true, path: saved)]
        check(sidebar.outline.selectedRowIndexes.count == 1, "plegada: solo en archivos abiertos")
        sidebar.activate(project.rows[0].id)
        check(wait { project.rows.count == 4 } && sidebar.outline.selectedRowIndexes.count == 2,
              "al desplegar aparece marcado: \(sidebar.outline.selectedRowIndexes)")

        // Separar una pestaña: el proyecto se queda donde había más, o donde no es clave.
        let split = ProjectWorkspace.assignWindows([(owners: [1], isKey: true), (owners: [1], isKey: false)],
                                                   hasRoots: { _ in true })
        check(split == [nil, 1], "la pestaña separada estrena ventana")
        let merged = ProjectWorkspace.assignWindows([(owners: [1, 1, 2], isKey: true)], hasRoots: { $0 == 2 })
        check(merged == [2], "al fusionar se conserva el proyecto con carpetas")
    }

    static func filePalette() throws {
        let files = FileManager.default
        let folder = files.temporaryDirectory.appendingPathComponent("mac-palette-\(UUID().uuidString)")
        defer { try? files.removeItem(at: folder) }
        let deep = folder.appendingPathComponent("a/b/c/d/e/f")
        try files.createDirectory(at: deep, withIntermediateDirectories: true)
        try files.createDirectory(at: folder.appendingPathComponent("one"), withIntermediateDirectories: true)
        try files.createDirectory(at: folder.appendingPathComponent("two"), withIntermediateDirectories: true)
        try Data().write(to: deep.appendingPathComponent("profundo.txt"))
        try Data().write(to: folder.appendingPathComponent("one/main.cpp"))
        try Data().write(to: folder.appendingPathComponent("two/main.cpp"))
        try Data().write(to: folder.appendingPathComponent("two/ñandú.txt"))
        try Data().write(to: folder.appendingPathComponent("zz1.txt"))
        try Data().write(to: folder.appendingPathComponent("zz2.txt"))

        let engine = try Engine()
        let canvas = CodeCanvasView(engine: engine, document: try engine.newDocument(""))
        let palette = FilePalette(canvas: canvas)
        let project = ProjectWorkspace()
        var opened: [URL] = []
        var askedForFolder = 0
        palette.openFile = { opened.append($0) }
        palette.addFolder = { askedForFolder += 1 }
        palette.project = project

        palette.open()
        check(palette.isOpen && palette.matches.isEmpty, "sin carpetas no hay resultados")
        palette.accept()
        check(askedForFolder == 1 && !palette.isOpen, "sin carpetas ofrece agregar una")

        try project.addRoot(folder)
        check(project.rows.count == 1, "la raíz sigue contraída")
        palette.open()
        palette.updateQuery("profundo")
        check(wait { palette.matches.map(\.relative) == ["a/b/c/d/e/f/profundo.txt"] },
              "encuentra un archivo a seis niveles de una raíz nunca expandida")
        check(project.rows.count == 1, "indexar no toca el árbol")
        // Con muchos resultados el alto se adapta: entre 2 y 5 filas.
        palette.updateQuery("")
        check(wait { palette.matches.count == 6 }, "todos los archivos con la consulta vacía")
        let h5 = palette.preferredHeight(available: 1000)
        let h4 = palette.preferredHeight(available: h5 - 1)
        let h3 = palette.preferredHeight(available: h4 - 1)
        let h2 = palette.preferredHeight(available: h3 - 1)
        check(h5 > h4 && h4 > h3 && h3 > h2, "5, 4, 3 y 2 filas")
        check(h5 - h4 == h4 - h3 && h4 - h3 == h3 - h2, "una fila de diferencia cada vez")
        check(palette.preferredHeight(available: 0) == h2, "nunca menos de 2 filas")
        check(palette.preferredHeight(available: h5) == h5, "con sitio justo caben las 5")
        palette.updateQuery("main.cpp")
        check(wait { palette.matches.map(\.relative) == ["one/main.cpp", "two/main.cpp"] }, "distingue dos main.cpp")
        // Con dos resultados la paleta pide solo dos filas, aunque sobre sitio.
        let two = palette.preferredHeight(available: 1000)
        check(palette.preferredHeight(available: 0) == two, "con pocos resultados no se rellenan filas")
        palette.moveSelection(1)
        check(palette.selectedRow == 1 && opened.isEmpty, "navegar por los resultados no abre nada")
        palette.moveSelection(5)
        check(palette.selectedRow == 1, "la selección no se sale de la lista")
        palette.accept()
        check(opened.map { $0.path } == [folder.appendingPathComponent("two/main.cpp").path]
              || opened.map { $0.resolvingSymlinksInPath().path }
                  == [folder.appendingPathComponent("two/main.cpp").resolvingSymlinksInPath().path],
              "Enter abre la fila seleccionada")
        check(!palette.isOpen, "aceptar cierra la paleta")

        // Un archivo borrado después de indexarlo no se abre.
        palette.open()
        palette.updateQuery("and")
        check(wait { palette.matches.first?.name.contains("and") == true }, "nombre con eñe y acento primero")
        try files.removeItem(at: folder.appendingPathComponent("two/ñandú.txt"))
        palette.accept()
        check(opened.count == 1 && palette.isOpen, "un archivo desaparecido no se abre")
        palette.close(restoreFocus: false)

        // Al reabrir se reutiliza el índice mientras las raíces no cambien.
        let first = project.fileIndexer()
        check(first === project.fileIndexer(), "el índice se reutiliza")
        try project.addRoot(folder.appendingPathComponent("one"))
        check(first !== project.fileIndexer(), "otra raíz invalida el índice")
    }

    /// Hace de ventana principal: carga sin pestaña y anota lo que se le pide.
    final class Host: PreviewHost {
        let engine: Engine
        private(set) var edited: [UInt64] = []
        private(set) var released: [UInt64] = []

        init(_ engine: Engine) { self.engine = engine }

        func loadPreview(_ url: URL, while current: @escaping () -> Bool, done: @escaping (UInt64?) -> Void) {
            DispatchQueue.main.async { if current() { done(try? self.engine.open(url)) } }
        }
        func releasePreview(_ document: UInt64) {
            released.append(document)
            if !edited.contains(document) { try? engine.close(document, discard: false) }
        }
        func previewEdited(_ document: UInt64) { edited.append(document) }
    }

    static func contentSearch() throws {
        let files = FileManager.default
        let folder = files.temporaryDirectory.appendingPathComponent("mac-content-\(UUID().uuidString)")
        defer { try? files.removeItem(at: folder) }
        try files.createDirectory(at: folder, withIntermediateDirectories: true)
        try Data("uno\n\t$user = getUser($userId);\n".utf8).write(to: folder.appendingPathComponent("a.php"))
        try Data("User:hover\n".utf8).write(to: folder.appendingPathComponent("b.css"))

        let engine = try Engine()
        let canvas = CodeCanvasView(engine: engine, document: try engine.newDocument(""))
        let palette = FilePalette(canvas: canvas)
        let project = ProjectWorkspace()
        // Con más archivos de los que caben, quedan filas sin crear que la tabla pide al cambiar de margen.
        for number in 1...30 {
            try Data().write(to: folder.appendingPathComponent("relleno\(number).txt"))
        }
        project.attach(engine)
        try project.addRoot(folder)
        var opened: [(ContentMatch, String)] = []
        var selected: String? = "user"
        let host = Host(engine)
        palette.previewHost = host
        palette.openMatch = { match, query, _ in opened.append((match, query)) }
        palette.selectedText = { selected }
        palette.project = project

        palette.openContent()
        check(palette.query == "user", "la selección inicia la consulta")
        check(wait { palette.contentMatches.count == 2 }, "una fila por línea")
        let php = palette.contentMatches.firstIndex { $0.relative == "a.php" }!
        let match = palette.contentMatches[php]
        check(match.line == 1 && match.column == 2 && match.ranges.count == 3, "tres marcas; la primera tras el $")
        check(match.stillMatches("\t$user = 1;") && !match.stillMatches("\t$otro = 1;"), "detecta que la línea cambió")
        palette.moveSelection(php - palette.selectedRow)
        palette.accept()
        check(opened.count == 1 && opened[0].0.line == 1 && !palette.isOpen, "Enter entrega la fila y cierra")

        // Al reabrir sin selección vuelve la consulta y la fila en que se dejó.
        selected = nil
        palette.openContent()
        check(palette.query == "user", "recuerda la consulta")
        check(wait { palette.contentMatches.count == 2 && palette.selectedRow == php }, "recupera la fila")

        // Mientras cambia la consulta, Enter no abre una fila anterior.
        palette.updateQuery(":hover")
        palette.accept()
        check(opened.count == 1, "no se abre una fila vieja")
        palette.updateQuery("")
        check(wait { palette.contentMatches.isEmpty }, "una consulta vacía limpia la lista")

        // Escribir y borrar deprisa: solo queda lo último.
        for query in ["u", "us", "user", ""] { palette.updateQuery(query) }
        _ = wait { false }
        check(palette.contentMatches.isEmpty, "no llegan filas de consultas anteriores")

        // Varias líneas: una fila por coincidencia, en su primera línea.
        try Data("uno\nalfa\n  beta fin\n".utf8).write(to: folder.appendingPathComponent("multi.txt"))
        palette.updateQuery("alfa\n  beta")
        check(wait { palette.contentMatches.count == 1 }, "varias líneas en archivos")
        if let found = palette.contentMatches.first {
            check(found.line == 1 && found.endLine == 2 && found.endColumn == 6,
                  "dónde empieza y termina: \(found.line) \(found.endLine) \(found.endColumn)")
        }
        try FileManager.default.removeItem(at: folder.appendingPathComponent("multi.txt"))

        // Reemplazar en archivos: los botones esperan a la búsqueda y entregan los archivos.
        var requested: [(files: [String], replacement: String, one: Bool)] = []
        palette.replaceInFiles = { urls, _, replacement, _, match, done in
            requested.append((urls.map(\.lastPathComponent).sorted(), replacement, match != nil))
            done(1, [])
        }
        palette.openContent(with: "user", replace: true)
        check(palette.isReplaceMode && !palette.replaceButton.isEnabled, "sin resultados aún no se reemplaza")
        check(wait { palette.replaceButton.isEnabled && palette.replaceAllButton.isEnabled }, "con resultados sí")
        palette.replaceField.stringValue = "admin"
        palette.replaceButton.performClick(nil)
        check(requested.count == 1 && requested.first?.one == true && requested.first?.replacement == "admin"
              && palette.isOpen, "Replace cambia una y sigue abierto")
        palette.openContent()
        check(!palette.isReplaceMode && palette.replaceButton.isHidden, "Buscar en archivos vuelve sin botones")

        // Con las 200 filas llenas se para: se muestran 200 y el recuento lleva «+».
        for name in ["c.txt", "d.txt"] {
            try Data(String(repeating: "zeta zeta\n", count: 250).utf8).write(to: folder.appendingPathComponent(name))
        }
        palette.updateQuery("zeta")
        check(wait { palette.contentMatches.count == 200 && palette.statusText.contains("500+") },
              "parada con 200 filas: \(palette.statusText)")

        // «Replace All» sigue desde ahí y solo entonces deja confirmar, con la cifra exacta.
        let counter = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 500), styleMask: [.titled],
                               backing: .buffered, defer: false)
        counter.isReleasedWhenClosed = false
        counter.contentView?.addSubview(palette)
        counter.orderFront(nil)
        palette.openContent(with: "zeta", replace: true)
        check(wait { palette.replaceAllButton.isEnabled }, "se puede pedir con la búsqueda parada")
        requested = []
        palette.replaceAllButton.performClick(nil)
        check(palette.countingAlert != nil, "sale el aviso que cuenta")
        check(wait { palette.countingAlert?.buttons[0].isEnabled == true }, "al terminar deja confirmar")
        check(palette.countingAlert?.messageText.contains("000") == true && palette.contentMatches.count == 200,
              "cifra exacta sin filas nuevas: \(palette.countingAlert?.messageText ?? "")")
        palette.countingAlert?.buttons[0].performClick(nil)
        check(wait { !requested.isEmpty }, "confirmar reemplaza")
        check(requested.first?.files == ["c.txt", "d.txt"], "en todos, tengan fila o no: \(requested)")
        palette.close(restoreFocus: false)
        palette.removeFromSuperview()
        counter.orderOut(nil)
        try FileManager.default.removeItem(at: folder.appendingPathComponent("d.txt"))
        palette.openContent(with: "zeta")

        // Sin nada escrito se dice qué hacer; sin resultados, no queda recuento.
        palette.updateQuery("")
        check(palette.emptyState?.title == localized("Type search query to find in files")
              && palette.emptyState?.link == nil, "mensaje con el campo vacío")
        palette.updateQuery("no-está-en-ninguno")
        check(wait { palette.emptyState?.title == localized("Nothing found.") }, "sin resultados")

        // Sin carpetas abiertas se ofrece abrir una; sin carpeta escrita, elegirla.
        let bare = FilePalette(canvas: canvas)
        bare.project = ProjectWorkspace()
        var folderAsked = 0
        bare.addFolder = { folderAsked += 1 }
        ContentControls.chosenInDirectory = false
        bare.openContent(with: "")
        check(bare.emptyState?.link == .openFolder
              && bare.emptyState?.title == localized("Type search query to find in files"), "sin carpetas, vacío")
        bare.updateQuery("jorge")
        check(wait { bare.emptyState?.title == localized("No folders open") } && bare.statusText.isEmpty,
              "sin carpetas, con texto")
        // De «Una carpeta» a «Todas» no queda nada buscando.
        bare.controls.search(directory: folder.path)
        bare.controls.projectButton.performClick(nil)
        check(wait { bare.emptyState?.title == localized("No folders open") } && bare.statusText.isEmpty,
              "al volver a «Todas»: \(bare.statusText)")
        bare.folderLink.performClick(nil)
        check(folderAsked == 1 && !bare.isOpen, "el enlace abre carpeta")
        ContentControls.chosenInDirectory = nil

        // Los filtros: cada uno recorta, y limpiarlos devuelve el total.
        func options(_ change: (inout ContentOptions) -> Void) {
            var next = ContentOptions()
            change(&next)
            palette.controls.apply(next)
        }
        palette.updateQuery("user")
        check(wait { palette.contentMatches.count == 2 }, "sin filtros")
        options { $0.maskEnabled = true; $0.mask = "*.php" }
        check(wait { palette.contentMatches.map(\.relative) == ["a.php"] }, "máscara")
        options { $0.maskEnabled = true; $0.mask = "*.md" }
        check(wait { palette.contentMatches.isEmpty && !palette.controls.clearButton.isHidden },
              "sin resultados se ofrece limpiar")
        palette.controls.clearButton.performClick(nil)
        check(wait { palette.contentMatches.count == 2 }, "limpiar recupera el total")
        options { $0.caseSensitive = true }
        check(wait { palette.contentMatches.count == 1 }, "Cc")
        options { $0.regex = true }
        palette.updateQuery("(user")
        check(wait { !palette.statusText.isEmpty && palette.contentMatches.isEmpty }, "regex no válida")
        palette.accept()
        check(opened.count == 1 && palette.isOpen, "con regex no válida Enter no abre")
        palette.updateQuery("(user)")
        check(wait { palette.contentMatches.count == 2 }, "se corrige sin cerrar")
        options { $0.inDirectory = true; $0.directory = folder.appendingPathComponent("no-existe").path }
        check(wait { palette.contentMatches.isEmpty }, "carpeta inválida")
        options { $0.inDirectory = true; $0.directory = folder.path }
        palette.updateQuery("user")
        check(wait { palette.contentMatches.count == 2 }, "en una carpeta")
        check(wait { palette.preview.shownTitle == palette.contentMatches[palette.selectedRow].relative },
              "la vista previa acompaña a la fila")
        palette.moveSelection(1)
        check(wait { palette.preview.shownTitle == palette.contentMatches[1].relative }, "y cambia con ella")
        // La vista previa es el editor: mirar no toca nada y escribir es cambiar ese archivo.
        check(palette.preview.canvas?.isPreview == true && host.edited.isEmpty, "mirar no abre el archivo")
        let previewed = palette.preview.canvas!.document
        check(documentToSave(focused: palette.preview.canvas, tab: 1) == previewed
                && documentToSave(focused: canvas, tab: 1) == 1, "Guardar es del archivo con el cursor")
        let target = palette.preview.url!
        palette.preview.canvas!.insertText("zz", replacementRange: NSRange(location: NSNotFound, length: 0))
        check(host.edited.first == previewed && palette.preview.editedURLs == [target], "escribir lo avisa")
        check(try engine.isModified(previewed), "queda modificado")
        try engine.save(previewed)
        check(try String(contentsOf: target, encoding: .utf8).contains("zz"), "Guardar escribe ese archivo")
        _ = try engine.undo(in: previewed)
        try engine.save(previewed)
        // La paleta flota: mide lo mismo por poco alto que tenga la ventana.
        check(palette.preferredHeight(available: 1000) == palette.preferredHeight(available: 244), "alto fijo")

        // Los errores se señalan en su campo y se quitan al corregirlos.
        options { $0.maskEnabled = true; $0.mask = "*.php;*.md" }
        check(wait { palette.contentMatches.isEmpty
                     && FieldError.message(on: palette.controls.maskField) != nil }, "máscara con «;»")
        options { $0.maskEnabled = true; $0.mask = "*.PHP" }
        check(wait { !palette.contentMatches.isEmpty
                     && FieldError.message(on: palette.controls.maskField) == nil }, "máscara en mayúsculas")
        options { $0.inDirectory = true; $0.directory = folder.appendingPathComponent("no-existe").path }
        check(wait { FieldError.message(on: palette.controls.directoryField) != nil }, "carpeta señalada")
        options { _ in }
        check(wait { FieldError.message(on: palette.controls.directoryField) == nil }, "carpeta corregida")
        check(wait { palette.controls.maskItems.contains("*.php") }, "extensiones de las carpetas")

        // El ámbito elegido se recuerda, también en otra pestaña.
        ContentControls.chosenInDirectory = nil
        palette.controls.directoryButton.performClick(nil)
        check(ContentControls.chosenInDirectory == true, "recuerda «Carpeta»")
        palette.controls.projectButton.performClick(nil)
        check(ContentControls.chosenInDirectory == false, "y «Carpetas abiertas»")
        ContentControls.chosenInDirectory = nil
        options { _ in }

        // Cambiar de modo detiene la búsqueda y quita sus filas.
        palette.open()
        check(!palette.isContentMode && palette.contentMatches.isEmpty, "el modo de archivos queda limpio")
        palette.close(restoreFocus: false)

        // Con filas de archivos en la tabla, pasar a contenido no debe pedirlas como coincidencias.
        // La tabla solo pide filas si tiene ventana y tamaño.
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 500), styleMask: [.titled],
                              backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView?.addSubview(palette)
        palette.frame = NSRect(x: 0, y: 0, width: 600, height: 400)
        window.orderFront(nil)
        palette.open()
        check(wait { palette.matches.count > 20 }, "hay archivos en la lista")
        palette.layoutSubtreeIfNeeded()
        window.displayIfNeeded()
        palette.close(restoreFocus: false)
        palette.openContent()
        check(palette.isContentMode, "se puede buscar después de ir a un archivo")
        // El editor del campo pone el puntero de texto allí donde llega: no debe quedar bajo Cc, W y .*.
        check(wait { !palette.query.isEmpty }, "hay consulta")
        palette.layoutSubtreeIfNeeded()
        window.displayIfNeeded()
        let editor = window.firstResponder as! NSTextView
        // El recorte que lo contiene es lo que se ve del editor.
        let typing = palette.convert(editor.visibleRect, from: editor)
        for button in palette.controls.toggles {
            check(!typing.intersects(button.frame), "el texto llega bajo \(button.title): \(typing) \(button.frame)")
        }
        palette.close(restoreFocus: false)
    }

    static func translations() {
        let resources = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../ui-macos/resources").standardizedFileURL
        func keys(_ language: String) -> Set<String> {
            let file = resources.appendingPathComponent("\(language).lproj/Localizable.strings")
            return Set((NSDictionary(contentsOf: file) as? [String: String] ?? [:]).keys)
        }
        let english = keys("en"), spanish = keys("es")
        check(!english.isEmpty && english == spanish, "sin traducir: \(english.symmetricDifference(spanish))")
    }

    static func main() throws {
        _ = NSApplication.shared
        translations()
        try projectSidebar()
        try filePalette()
        try contentSearch()
        let engine = try Engine()
        let id = try engine.newDocument("")
        let view = CodeCanvasView(engine: engine, document: id)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 400, height: 200),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 400, height: 200))
        scroll.hasVerticalScroller = true
        scroll.documentView = view
        window.contentView = scroll
        window.makeFirstResponder(view)
        view.pasteboard = NSPasteboard.withUniqueName()
        defer { view.pasteboard.releaseGlobally() }

        let none = NSRange(location: NSNotFound, length: 0)
        func text() throws -> String {
            try engine.lines(0, count: engine.lineCount(of: id), in: id).joined(separator: "\n")
        }
        func command(_ name: String) { view.doCommand(by: NSSelectorFromString(name)) }
        func type(_ string: String) { view.insertText(string, replacementRange: none) }
        func clear() {
            view.selectAll(nil)
            command("deleteBackward:")
        }

        // Ir a línea: la vista previa no toca las selecciones y Escape la devuelve.
        let linePalette = FilePalette(canvas: view)
        type((1...200).map { "línea \($0)\n" }.joined() + "e\u{301}z")
        command("moveToBeginningOfDocument:")
        let untouched = try engine.selections(of: id).items
        let origin = scroll.contentView.bounds.origin
        linePalette.openLine()
        check(linePalette.isOpen && linePalette.isLineMode && linePalette.matches.isEmpty, "sin lista")
        check(linePalette.query == "1:1" && view.previewPosition == nil, "abre con la posición del cursor")
        linePalette.accept()
        check(!linePalette.isOpen && scroll.contentView.bounds.origin == origin, "Enter sin cambios solo cierra")
        linePalette.openLine()
        linePalette.updateQuery(":150:3")
        check(view.previewPosition == TextPosition(line: 149, column: 3), "vista previa")
        check(scroll.contentView.bounds.origin.y > origin.y, "la vista previa desplaza")
        check(try engine.selections(of: id).items == untouched, "la vista previa no mueve el cursor")
        linePalette.close(restoreFocus: true)
        check(view.previewPosition == nil && scroll.contentView.bounds.origin == origin, "Escape restaura")
        linePalette.openLine()
        linePalette.updateQuery(":999")
        linePalette.accept()
        check(linePalette.isOpen && !linePalette.lineError.isEmpty, "una línea que no existe no se acepta")
        // La columna 2 cae dentro del grafema «é».
        linePalette.updateQuery(":201:2")
        linePalette.accept()
        check(!linePalette.isOpen, "Enter cierra")
        check(try engine.selections(of: id).items == [TextSelection(TextPosition(line: 200, column: 0))],
              "salta al inicio del grafema")
        clear()

        type("{\n}")
        command("moveToBeginningOfDocument:")
        view.jumpToMatchingPair(nil)
        check(try engine.selections(of: id).items == [TextSelection(TextPosition(line: 1, column: 0))], "salta al cierre")
        view.jumpToMatchingPair(nil)
        check(try engine.selections(of: id).items == [TextSelection(TextPosition(line: 0, column: 0))], "y vuelve")
        clear()

        try check(engine.setLanguage("html", in: id), "pasa a HTML")
        type("<p")
        type(">")
        check(try engine.line(0, in: id) == "<p></p>", "el «>» tecleado cierra la etiqueta")
        clear()
        _ = try engine.setLanguage("", in: id)

        try check(engine.setLanguage("html", in: id), "vuelve a HTML")
        type("texto")
        view.selectAll(nil)
        view.surroundWithTag(nil)
        type("em")
        check(try engine.line(0, in: id) == "<em>texto</em>", "la etiqueta se ve al escribirla")
        command("insertNewline:")
        clear()
        type("texto")
        view.selectAll(nil)
        view.surroundWithTag(nil)
        type("b")
        command("cancelOperation:")
        check(try engine.line(0, in: id) == "texto", "Escape deja el texto como estaba")
        clear()
        _ = try engine.setLanguage("", in: id)

        type(String(repeating: "palabra ", count: 60) + "\nfin")
        command("moveToBeginningOfDocument:")
        let flat = view.frame.height
        view.wraps = true
        command("moveDown:")
        var at = try engine.selections(of: id).items[0].cursor
        check(at.line == 0 && at.column > 0 && at.column % 8 == 0, "abajo baja una fila, no una línea")
        command("moveUp:")
        at = try engine.selections(of: id).items[0].cursor
        check(at == TextPosition(line: 0, column: 0), "y vuelve")
        command("moveToEndOfDocument:")
        command("moveUp:")
        at = try engine.selections(of: id).items[0].cursor
        check(at.line == 0 && at.column > 400, "desde la línea siguiente sube a su última fila")
        check(view.frame.height >= flat, "las filas cuentan en el alto")
        command("moveToBeginningOfDocument:")
        command("moveDown:")
        let normal = try engine.selections(of: id).items[0].cursor.column
        for _ in 0..<4 { view.zoomIn(nil) }
        command("moveToBeginningOfDocument:")
        command("moveDown:")
        check(try engine.selections(of: id).items[0].cursor.column < normal, "con más zoom caben menos por fila")
        for _ in 0..<4 { view.zoomOut(nil) }
        view.wraps = false
        command("moveToBeginningOfDocument:")
        command("moveDown:")
        at = try engine.selections(of: id).items[0].cursor
        check(at.line == 1, "sin ajuste, abajo es la línea siguiente")
        clear()

        type("uno {\n    dos\n}\nfin")
        command("moveToBeginningOfDocument:")
        view.foldBlock(nil)
        command("moveDown:")
        var caretNow = try engine.selections(of: id).items[0].cursor
        check(caretNow.line == 3, "con el bloque plegado, abajo salta lo escondido")
        command("moveToBeginningOfDocument:")
        command("moveToEndOfLine:")
        caretNow = try engine.selections(of: id).items[0].cursor
        check(caretNow == TextPosition(line: 2, column: 1), "Fin va tras el cierre")
        command("moveLeft:")
        caretNow = try engine.selections(of: id).items[0].cursor
        check(caretNow == TextPosition(line: 0, column: 4), "la flecha salta el marcador")
        command("moveRight:")
        command("deleteBackward:")
        check(!engine.hasFolds(in: id), "borrar tras el marcador abre el bloque")
        check(try engine.lineCount(of: id) == 4 && engine.lines(2, count: 1, in: id) == ["}"], "sin borrar nada")
        clear()

        // Un «>» pegado no cierra la etiqueta; el tecleado, sí.
        _ = try engine.setLanguage("html", in: id)
        type("<p")
        view.pasteboard.clearContents()
        view.pasteboard.setString(">", forType: .string)
        view.paste(nil)
        check(try text() == "<p>", "el «>» pegado queda como llega")
        clear()
        type("<p")
        type(">")
        check(try text() == "<p></p>", "el «>» tecleado cierra la etiqueta")
        clear()

        // Clic en la flecha del margen y en el marcador.
        type("<div>\ndos\n</div>\nfin")
        command("moveToEndOfDocument:")
        func click(_ point: NSPoint) {
            view.mouseDown(with: NSEvent.mouseEvent(with: .leftMouseDown, location: view.convert(point, to: nil),
                                                    modifierFlags: [], timestamp: 0, windowNumber: window.windowNumber,
                                                    context: nil, eventNumber: 0, clickCount: 1, pressure: 1)!)
        }
        func inView(_ location: Int) -> NSRect {
            let screen = view.firstRect(forCharacterRange: NSRange(location: location, length: 1), actualRange: nil)
            return view.convert(window.convertFromScreen(screen), from: nil)
        }
        let opening = inView(0)
        click(NSPoint(x: opening.minX - 6, y: opening.midY))
        check(engine.hasFolds(in: id), "clic en la flecha pliega")
        check(try engine.selections(of: id).items[0].cursor.line == 3, "sin mover el cursor")
        let marker = inView(5)
        let last = inView(17)
        func shape(_ x: CGFloat, _ y: CGFloat) -> NSCursor { view.pointerShape(at: NSPoint(x: x, y: y)) }
        check(shape(opening.minX - 6, opening.midY) == .pointingHand, "mano en la flecha de plegado")
        check(shape(marker.minX + 6, marker.midY) == .pointingHand, "mano en el marcador")
        check(shape(opening.minX - 30, opening.midY) == .arrow, "flecha sobre los números")
        check(shape(last.minX - 6, last.midY) == .arrow, "flecha donde no hay bloque")
        check(shape(opening.minX + 2, opening.midY) == .iBeam, "cursor de texto en el código")
        click(NSPoint(x: marker.minX + 6, y: marker.midY))
        check(!engine.hasFolds(in: id), "clic en el marcador abre")
        clear()
        _ = try engine.setLanguage("", in: id)

        // AppKit puede redibujar la vista cuando su documento ya se cerró.
        let closed = try engine.newDocument("uno\ndos")
        let stale = CodeCanvasView(engine: engine, document: closed)
        stale.frame = NSRect(x: 0, y: 0, width: 200, height: 100)
        try engine.close(closed, discard: true)
        stale.cacheDisplay(in: stale.bounds, to: stale.bitmapImageRepForCachingDisplay(in: stale.bounds)!)

        // ñ, un emoji de varios puntos de código y un acento combinado.
        let family = "👩‍👩‍👧"
        let accented = "e\u{301}"
        type("ñ" + family + accented)
        check(try text() == "ñ" + family + accented, "escritura")
        command("deleteBackward:")
        check(try text() == "ñ" + family, "el acento combinado se borra entero")
        command("moveLeft:")
        check(view.selectedRange().location == 1, "la flecha salta el emoji entero")
        command("deleteForward:")
        check(try text() == "ñ", "suprimir el emoji entero")

        // Un índice dentro de un par sustituto pasa a una frontera.
        check(TextLayout("a😀").column(utf16: 2) == 1, "par sustituto en la línea")
        check(try engine.position(utf16: 1, in: id).column == 2, "frontera tras la ñ")

        // Composición: se ve, pero no llega al motor hasta confirmarse.
        clear()
        type("ab")
        command("moveLeft:")
        view.setMarkedText("´", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        check(view.hasMarkedText(), "hay composición")
        check(try text() == "ab", "la composición no llega al motor")
        check(view.markedRange() == NSRange(location: 1, length: 1), "rango marcado")
        check(view.selectedRange() == NSRange(location: 2, length: 0), "cursor en la composición")
        let whole = view.attributedSubstring(forProposedRange: NSRange(location: 0, length: 9), actualRange: nil)
        check(whole?.string == "a´b", "subcadena con la composición: \(whole?.string ?? "nil")")
        view.setMarkedText("", selectedRange: NSRange(location: 0, length: 0), replacementRange: none)
        check(!view.hasMarkedText(), "composición cancelada")
        check(try text() == "ab", "cancelar no cambia el texto")
        view.setMarkedText("´", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        view.insertText("á", replacementRange: none)
        check(try text() == "aáb", "composición confirmada")

        // Lo que hace el acento por pulsación larga: sustituir un rango.
        view.insertText("à", replacementRange: NSRange(location: 1, length: 1))
        check(try text() == "aàb", "sustitución de un rango")

        // Solo la «}» tecleada quita sangría.
        clear()
        type("\t\t")
        type("}")
        check(try text() == "\t}", "la llave tecleada quita un nivel")
        clear()
        type("\t\t")
        view.pasteboard.clearContents()
        view.pasteboard.setString("}", forType: .string)
        view.paste(nil)
        check(try text() == "\t\t}", "la llave pegada conserva la sangría")
        clear()
        type("\t\t")
        view.setMarkedText("}", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        view.insertText("}", replacementRange: none)
        check(try text() == "\t\t}", "la llave compuesta conserva la sangría")

        // Edición al final, líneas y deshacer.
        clear()
        type("uno dos")
        command("insertNewline:")
        type("tres")
        check(try text() == "uno dos\ntres", "dos líneas")
        command("moveToBeginningOfDocument:")
        command("moveWordRight:")
        check(view.selectedRange().location == 3, "fin de la primera palabra")
        command("moveWordRightAndModifySelection:")
        check(view.selectedRange() == NSRange(location: 3, length: 4), "selección por palabra")
        command("moveToEndOfDocument:")
        command("deleteWordBackward:")
        check(try text() == "uno dos\n", "borrar palabra")
        view.undo(nil)
        check(try text() == "uno dos\ntres", "deshacer")
        view.redo(nil)
        check(try text() == "uno dos\n", "rehacer")

        // Portapapeles.
        view.selectAll(nil)
        view.copy(nil)
        command("moveToEndOfDocument:")
        view.paste(nil)
        check(try text() == "uno dos\nuno dos\n", "copiar y pegar")
        view.selectAll(nil)
        view.cut(nil)
        check(try text() == "", "cortar")

        // Clic y arrastre, con la misma geometría con la que se dibuja.
        type("hola mundo")
        command("insertNewline:")
        type("adiós")
        let firstRect = view.firstRect(forCharacterRange: NSRange(location: 5, length: 1), actualRange: nil)
        check(firstRect.height == TextLayout.lineHeight && firstRect.width > 1, "rectángulo del carácter")
        let inside = NSPoint(x: firstRect.minX + 1, y: firstRect.midY)
        check(view.characterIndex(for: inside) == 5, "clic sobre la m")
        func mouse(_ type: NSEvent.EventType, at screen: NSPoint, modifiers: NSEvent.ModifierFlags = []) -> NSEvent {
            NSEvent.mouseEvent(with: type, location: window.convertPoint(fromScreen: screen),
                               modifierFlags: modifiers, timestamp: 0, windowNumber: window.windowNumber,
                               context: nil, eventNumber: 0, clickCount: 1, pressure: 1)!
        }
        view.mouseDown(with: mouse(.leftMouseDown, at: inside))
        view.mouseDragged(with: mouse(.leftMouseDragged, at: NSPoint(x: inside.x + 500, y: inside.y)))
        check(view.selectedRange() == NSRange(location: 5, length: 5), "arrastre hasta el final")

        clear()
        type("sol sol sol")
        command("moveToBeginningOfDocument:")
        for _ in 0..<4 { view.selectNextOccurrence(nil) }
        check(try engine.selections(of: id).items.count == 3, "tres coincidencias y una sola vuelta")
        view.copy(nil)
        check(view.pasteboard.string(forType: .string) == "sol\nsol\nsol", "copiar todas las selecciones")
        view.setMarkedText("x", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        type("ñ")
        check(try text() == "ñ ñ ñ", "confirmar la composición en los tres destinos")
        view.undo(nil)
        check(try text() == "sol sol sol", "un deshacer devuelve todo el lote")
        check(try engine.selections(of: id).items.count == 3, "deshacer devuelve las tres selecciones")
        view.cut(nil)
        check(try text() == "  ", "cortar elimina todos los rangos en un lote")
        view.pasteboard.clearContents()
        view.pasteboard.setString("Z", forType: .string)
        view.paste(nil)
        check(try text() == "Z Z Z", "pegar repite el bloque en cada destino")
        view.undo(nil)
        view.undo(nil)
        view.insertText("X", replacementRange: NSRange(location: 7, length: 1))
        check(try text() == "sol solXsol", "reemplazo contextual solo en la principal")
        view.undo(nil)
        command("cancelOperation:")
        check(try engine.selections(of: id).items.count == 1, "Escape conserva la principal")

        command("moveToBeginningOfDocument:")
        let second = view.firstRect(forCharacterRange: NSRange(location: 4, length: 0), actualRange: nil)
        let secondPoint = NSPoint(x: second.midX, y: second.midY)
        view.mouseDown(with: mouse(.leftMouseDown, at: secondPoint, modifiers: .command))
        view.mouseDragged(with: mouse(.leftMouseDragged, at: NSPoint(x: second.midX + 30, y: second.midY),
                                      modifiers: .command))
        check(try engine.selections(of: id).items.count == 2, "el arrastre modificado no cambia los otros puntos")
        view.mouseDown(with: mouse(.leftMouseDown, at: secondPoint, modifiers: .command))
        check(try engine.selections(of: id).items.count == 1, "repetir clic quita el punto")
        view.zoomIn(nil)
        let zoomed = view.firstRect(forCharacterRange: NSRange(location: 4, length: 0), actualRange: nil)
        check(zoomed.height > second.height, "zoom cambia la altura del cursor")
        check(view.characterIndex(for: NSPoint(x: zoomed.midX, y: zoomed.midY)) == 4,
              "el clic coincide con el texto tras el zoom")
        view.resetZoom(nil)

        // Números de línea: el canal desplaza el texto, crece con las cifras y un clic en él no mueve el cursor.
        let font = TextLayout.standard.font
        check(LineGutter.width(lineCount: 1, font: font) == LineGutter.width(lineCount: 99, font: font),
              "de 1 a 99 líneas el canal no cambia")
        check(LineGutter.width(lineCount: 100, font: font) > LineGutter.width(lineCount: 99, font: font),
              "con 100 líneas el canal crece una cifra")
        check(LineGutter.width(lineCount: 100_000, font: font) > LineGutter.width(lineCount: 100, font: font),
              "con 100 000 líneas el canal crece")
        LineGutter.isShown = true
        let withGutter = view.firstRect(forCharacterRange: NSRange(location: 0, length: 0), actualRange: nil)
        LineGutter.isShown = false
        let withoutGutter = view.firstRect(forCharacterRange: NSRange(location: 0, length: 0), actualRange: nil)
        LineGutter.isShown = true
        check(withGutter.minX - withoutGutter.minX > 20, "el canal desplaza el texto a la derecha")
        command("moveToEndOfDocument:")
        let atEnd = try engine.selections(of: id).items[0]
        view.mouseDown(with: mouse(.leftMouseDown, at: NSPoint(x: withGutter.minX - 10, y: withGutter.midY)))
        check(try engine.selections(of: id).items[0] == atEnd, "un clic en el canal no mueve el cursor")
        view.mouseDown(with: mouse(.leftMouseDown, at: NSPoint(x: withGutter.midX, y: withGutter.midY)))
        check(try engine.selections(of: id).items[0] != atEnd, "un clic en el texto sí lo mueve")
        UserDefaults.standard.removeObject(forKey: "ShowLineNumbers")

        // Sangría como Sublime: el ancho mueve el texto tras una tabulación y las órdenes la cambian.
        let indented = try engine.newDocument("\tx\n")
        let indentedView = CodeCanvasView(engine: engine, document: indented)
        scroll.documentView = indentedView
        check(try engine.indentation(of: indented) == Engine.Indentation(insertSpaces: false, tabSize: 4),
              "sangría por defecto: tabulaciones y ancho 4")
        let wideTab = indentedView.firstRect(forCharacterRange: NSRange(location: 1, length: 0), actualRange: nil)
        let two = NSMenuItem()
        two.tag = 2
        indentedView.setTabSize(two)
        let narrowTab = indentedView.firstRect(forCharacterRange: NSRange(location: 1, length: 0), actualRange: nil)
        check(narrowTab.minX < wideTab.minX, "un ancho menor acerca el texto tras la tabulación")
        indentedView.toggleIndentWithSpaces(nil)
        check(try engine.indentation(of: indented) == Engine.Indentation(insertSpaces: true, tabSize: 2),
              "indentar con espacios y ancho 2")
        indentedView.convertIndentationToSpaces(nil)
        check(try engine.lines(0, count: 1, in: indented) == ["  x"], "convertir la sangría a espacios")
        indentedView.convertIndentationToTabs(nil)
        check(try engine.lines(0, count: 1, in: indented) == ["\tx"], "convertir la sangría a tabulaciones")

        // Barra de estado: posición con tabulaciones, selección, zoom y sangría.
        let state = try engine.newDocument("\tañ\nuno dos")
        let stateView = CodeCanvasView(engine: engine, document: state)
        scroll.documentView = stateView
        stateView.select(TextSelection(TextPosition(line: 0, column: 4)))
        var shown = stateView.statusState()
        check(shown.line == 1 && shown.column == 7, "columna visual: tabulación de 4 más «a» y «ñ»")
        check(shown.indentation == "Tab Width: 4" && shown.language == "Plain Text"
              && shown.lineEnding == "LF" && shown.encoding == "UTF-8" && shown.zoomPercent == 100,
              "datos del documento en la barra")
        stateView.select(TextSelection(anchor: TextPosition(line: 1, column: 0), cursor: TextPosition(line: 1, column: 3)))
        shown = stateView.statusState()
        check(shown.line == 2 && shown.column == 4 && shown.selected == 3, "selección de 3 unidades")
        var notified = 0
        stateView.onStateChanged = { notified += 1 }
        stateView.zoomIn(nil)
        check(notified > 0 && stateView.statusState().zoomPercent == 114, "el zoom avisa y se muestra en %")
        stateView.resetZoom(nil)
        let bar = StatusBar(frame: NSRect(x: 0, y: 0, width: 600, height: StatusBar.height))
        bar.apply(shown)
        bar.layoutSubtreeIfNeeded()
        check(bar.items.position.text == "Ln 2, col 4  (3 selected)", "texto de la posición")
        check(bar.items.zoom.isHidden, "al 100 % el zoom no se muestra")
        let popUps = bar.popUps
        check(popUps.encoding.frame.maxX <= 600 && popUps.indentation.frame.maxX <= popUps.language.frame.minX
              && popUps.language.frame.maxX <= popUps.lineEnding.frame.minX
              && popUps.lineEnding.frame.maxX <= popUps.encoding.frame.minX,
              "los selectores de la derecha no se solapan")
        check(popUps.encoding.displayedTitle == "UTF-8" && popUps.indentation.displayedTitle == shown.indentation,
              "los selectores muestran el estado")
        // Los selectores son NSPopUpButton que muestran su texto y llenan el menú al abrirse.
        var picked = ""
        let popUp = popUps.language
        popUp.build = { menu in
            menu.addAction("Plain Text") { picked = "texto" }
            menu.addAction("C++", current: true) { picked = "cpp" }
            menu.addSeparator()
            menu.addHeader("Título")
            menu.addSubmenu("Sub", enabled: false) { $0.addItem(NSMenuItem(title: "uno", action: nil, keyEquivalent: "")) }
        }
        popUp.rebuild()
        check(popUp.numberOfItems == 5 && popUp.indexOfSelectedItem == 1, "el elemento actual queda elegido")
        check(popUp.itemArray[1].state == .on && popUp.itemArray[0].state == .off, "marca en el actual")
        check(!popUp.itemArray[3].isEnabled && popUp.itemArray[4].submenu?.numberOfItems == 1, "título y submenú")
        popUp.menu?.performActionForItem(at: 0)
        check(picked == "texto", "elegir un elemento ejecuta su acción")
        popUp.setDisplayedTitle("Plain Text")
        check(popUp.displayedTitle == "Plain Text" && popUp.intrinsicContentSize.width > 40,
              "el texto mostrado no depende del elemento elegido")
        popUp.menu?.delegate?.menuNeedsUpdate?(popUp.menu!)
        check(popUp.indexOfSelectedItem == 1, "al abrirse se vuelve a llenar y elegir el actual")
        // Los cambios de formato dejan el documento modificado, y el lenguaje cambia el resaltado.
        check(try engine.setLineEnding(.crlf, in: state) && !(try engine.setLineEnding(.crlf, in: state)), "fin de línea CRLF")
        check(try engine.isModified(state), "cambiar el fin de línea modifica el documento")
        check(try engine.setBom(true, in: state), "BOM")
        check(try engine.setLanguage("cpp", in: state) && (try engine.info(of: state).language) == "cpp", "lenguaje C++")
        let formatted = stateView.statusState()
        check(formatted.lineEnding == "CRLF" && formatted.encoding == "UTF-8 BOM" && formatted.language == "C++",
              "la barra refleja el formato elegido")
        // HTML: la barra lo nombra y el tema tiene un color por cada estilo del motor (15 con el texto).
        check(try engine.setLanguage("html", in: state) && stateView.statusState().language == "HTML", "lenguaje HTML")
        check(try engine.setLanguage("css", in: state) && stateView.statusState().language == "CSS", "lenguaje CSS")
        check(try engine.setLanguage("js", in: state) && stateView.statusState().language == "JavaScript", "lenguaje JavaScript")
        check(try engine.setLanguage("json", in: state) && stateView.statusState().language == "JSON", "lenguaje JSON")
        check(try engine.setLanguage("php", in: state) && stateView.statusState().language == "PHP", "lenguaje PHP")
        check(EditorTheme.light.styles.count == 15 && EditorTheme.dark.styles.count == 15, "un color por estilo")
        check(EditorTheme.light.styles[10] != EditorTheme.light.text && EditorTheme.dark.styles[11] != EditorTheme.dark.text,
              "etiqueta y atributo se distinguen del texto")
        check(ClosureMenuItem("x", checked: true) {}.state == .on, "elemento de menú con marca")
        // Codificaciones: la lista del motor, elegir una al guardar y recargar un archivo con otra.
        check(engine.encodings.count == 7 && engine.encodings[0].id == "UTF-8" && engine.encodings[0].supportsBom
              && !engine.encodings[3].supportsBom, "las siete codificaciones del motor")
        check(try engine.setEncoding("WINDOWS-1252", in: state), "guardar con Windows-1252")
        check(stateView.statusState().encoding == "Windows-1252", "la barra muestra el nombre corto")
        check(try engine.setEncoding("UTF-16LE", in: state) && stateView.statusState().encoding == "UTF-16 LE BOM",
              "UTF-16 lleva la marca")
        let legacy = FileManager.default.temporaryDirectory.appendingPathComponent("codificacion-\(getpid()).txt")
        try Data([0x61, 0xF1, 0x6F]).write(to: legacy)
        let reopened = try engine.open(legacy)
        check(try engine.info(of: reopened).encoding == "WINDOWS-1252", "bytes no UTF-8: Windows-1252")
        check(try engine.line(0, in: reopened) == "año", "se lee la ñ")
        try engine.reopen(reopened, encoding: "ISO-8859-1")
        check(try engine.info(of: reopened).encoding == "ISO-8859-1", "reabrir con otra codificación")
        check(try engine.setEncoding("ISO-8859-1", in: reopened) == false, "ya valía")
        let wrongReopen: Bool = { do { try engine.reopen(reopened, encoding: "GB18030"); return false } catch { return true } }()
        check(wrongReopen, "codificación desconocida falla")
        try? FileManager.default.removeItem(at: legacy)
        check(makeIndentationMenu().items.count == 15, "el menú de sangría tiene todas sus órdenes")

        // Emmet: Tab expande una abreviatura válida antes del cursor y, si no, sangra; un solo paso del historial.
        func emmetText(_ document: UInt64) throws -> String {
            try engine.lines(0, count: engine.lineCount(of: document), in: document).joined(separator: "\n")
        }
        let emmetID = try engine.newDocument("ul>li*2")
        let emmetView = CodeCanvasView(engine: engine, document: emmetID)
        scroll.documentView = emmetView
        window.makeFirstResponder(emmetView)
        emmetView.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
        emmetView.doCommand(by: NSSelectorFromString("insertTab:"))
        check(try emmetText(emmetID) == "\tul>li*2", "sin lenguaje, Tab sangra la línea y no expande")
        emmetView.undo(nil)
        check(try engine.setLanguage("html", in: emmetID), "lenguaje HTML para Emmet")
        emmetView.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
        emmetView.doCommand(by: NSSelectorFromString("insertTab:"))
        check(try emmetText(emmetID) == "<ul>\n\t<li></li>\n\t<li></li>\n</ul>", "Tab expande la abreviatura")
        emmetView.insertText("X", replacementRange: none)
        check(try engine.line(1, in: emmetID) == "\t<li>X</li>", "el cursor queda dentro del primer <li>")
        emmetView.undo(nil)
        emmetView.undo(nil)
        check(try emmetText(emmetID) == "ul>li*2", "un solo deshacer revierte la expansión")
        let wordID = try engine.newDocument("hello")
        let wordView = CodeCanvasView(engine: engine, document: wordID)
        scroll.documentView = wordView
        window.makeFirstResponder(wordView)
        check(try engine.setLanguage("html", in: wordID), "lenguaje HTML para una palabra")
        wordView.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
        wordView.doCommand(by: NSSelectorFromString("insertTab:"))
        check(try emmetText(wordID) == "\thello", "una palabra desconocida no se expande: Tab sangra")
        let cssID = try engine.newDocument("a {\n\tm10-20\n}")
        let cssView = CodeCanvasView(engine: engine, document: cssID)
        scroll.documentView = cssView
        window.makeFirstResponder(cssView)
        check(try engine.setLanguage("css", in: cssID), "lenguaje CSS para Emmet")
        try engine.select(TextSelection(anchor: TextPosition(line: 1, column: 7),
                                        cursor: TextPosition(line: 1, column: 7)), in: cssID)
        cssView.expandAbbreviation(nil)
        check(try emmetText(cssID) == "a {\n\tmargin: 10px 20px;\n}", "Expandir abreviatura en CSS")
        scroll.documentView = view

        // Archivo grande: desplazarse no copia todo el documento.
        let big = try engine.newDocument(String(repeating: "línea\n", count: 100_000))
        let tall = CodeCanvasView(engine: engine, document: big)
        scroll.documentView = tall
        let before = engine.linesCopied
        for top in [0, 500_000, 1_000_000] {
            tall.scroll(NSPoint(x: 0, y: top))
            let visible = tall.visibleRect
            guard let bitmap = tall.bitmapImageRepForCachingDisplay(in: visible) else { continue }
            tall.cacheDisplay(in: visible, to: bitmap)
        }
        let copied = engine.linesCopied - before
        check(copied > 0 && copied < 200, "líneas copiadas: \(copied)")
        check(tall.visibleRect.minY > 900_000, "desplazamiento")
        tall.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
        check(tall.visibleRect.maxY >= tall.frame.height - 20, "el cursor final queda a la vista")

        let distant = try engine.newDocument("sol\n" + String(repeating: "relleno\n", count: 80) + "sol")
        let distantView = CodeCanvasView(engine: engine, document: distant)
        scroll.documentView = distantView
        distantView.scroll(.zero)
        let top = distantView.visibleRect
        func snapshot() -> Data? {
            guard let bitmap = distantView.bitmapImageRepForCachingDisplay(in: top) else { return nil }
            distantView.cacheDisplay(in: top, to: bitmap)
            return bitmap.tiffRepresentation
        }
        let withoutSelection = snapshot()
        _ = try engine.selectNext(in: distant)
        _ = try engine.selectNext(in: distant)
        distantView.reload()
        check(try engine.selection(of: distant).cursor.line == 81, "la principal queda fuera del área capturada")
        check(withoutSelection != nil && snapshot() != withoutSelection, "se dibuja la selección secundaria visible")

        // Una línea más ancha que la vista desplaza en horizontal.
        let wide = try engine.newDocument(String(repeating: "x", count: 500))
        let long = CodeCanvasView(engine: engine, document: wide)
        scroll.documentView = long
        long.doCommand(by: NSSelectorFromString("moveToEndOfLine:"))
        check(long.visibleRect.minX > 1000, "desplazamiento horizontal: \(long.visibleRect.minX)")
        long.doCommand(by: NSSelectorFromString("moveToBeginningOfLine:"))
        check(long.visibleRect.minX < 1, "vuelta al principio de la línea")

        let findID = try engine.newDocument("apple banana apple\ncherry apple")
        let findCanvas = CodeCanvasView(engine: engine, document: findID)
        let find = FindBar(engine: engine, document: findID, canvas: findCanvas)
        let findHost = NSView(frame: scroll.frame)
        findHost.addSubview(findCanvas)
        findHost.addSubview(find)
        window.contentView = findHost
        findCanvas.onStateChanged = { [weak find] in find?.documentMayHaveChanged() }
        find.open()
        func field(in parent: NSView) -> SearchArea? {
            if let field = parent as? SearchArea, field.editor.accessibilityIdentifier() == "editor:findQuery" {
                return field
            }
            return parent.subviews.lazy.compactMap { field(in: $0) }.first
        }
        if let query = field(in: find) {
            query.stringValue = "apple"
            find.step(backwards: false)
            check(wait { query.countText == "1 of 3" }, "lugar de la coincidencia: \(query.countText)")
            find.step(backwards: false)
            check(wait { query.countText == "2 of 3" }, "siguiente: \(query.countText)")
            find.step(backwards: true)
            check(wait { query.countText == "1 of 3" }, "anterior: \(query.countText)")
            findCanvas.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
            check(wait { query.countText == "3 matches" }, "fuera de una coincidencia, solo el total")
            query.stringValue = "zzz"
            find.step(backwards: false)
            check(wait { query.countText == "0 matches" && query.textColor == .systemRed }, "sin resultados en rojo")
            query.stringValue = "apple"
            check(find.preferredHeight == 48, "una fila: \(find.preferredHeight)")
            find.open(replace: true)
            check(find.preferredHeight == 84, "dos con reemplazar: \(find.preferredHeight)")
            query.stringValue = "a\nb\nc\nd\ne"
            check(query.preferredHeight == 60, "crece hasta tres líneas: \(query.preferredHeight)")
            query.stringValue = "apple\ncherry"
            find.step(backwards: false)
            check(wait { query.countText == "1 of 1" }, "varias líneas: \(query.countText)")
            find.close(restoreFocus: false)
            find.open(replace: true)
            check(query.stringValue == "apple\ncherry", "se rellena con la selección: \(query.stringValue)")
            query.stringValue = "apple"
            try engine.select(TextSelection(anchor: TextPosition(line: 0, column: 0),
                                            cursor: TextPosition(line: 0, column: 0)), in: findID)
            find.findAll()
            check(find.isHidden, "Find All cierra la barra")
            check(window.firstResponder === findCanvas, "Find All devuelve el foco al editor")
            check(try engine.selections(of: findID).items.count == 3, "Find All crea tres selecciones")
            findCanvas.insertText("X", replacementRange: none)
            check(try engine.line(0, in: findID) == "X banana X", "se editan las coincidencias")
            findCanvas.undo(nil)
            check(try engine.selections(of: findID).items.count == 3, "deshacer restaura los resultados")
        } else {
            check(false, "el campo de búsqueda está en la barra")
        }

        let syntaxFolder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: syntaxFolder, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: syntaxFolder) }
        let sample = "😀 int x;"
        let syntaxID = try engine.newDocument(sample)
        check(try engine.syntaxSpans(on: 0, in: syntaxID).isEmpty, "sin archivo se usa texto plano")
        try engine.save(syntaxID, to: syntaxFolder.appendingPathComponent("prueba.cpp"))
        let spans = try engine.syntaxSpans(on: 0, in: syntaxID)
        check(spans.count == 1 && spans.first?.start == 5 && spans.first?.style == UInt32(CE_SYNTAX_TYPE),
              "el puente entrega el estilo después del emoji en bytes UTF-8")
        let light = TextLayout(sample, spans: spans)
        let dark = TextLayout(sample, spans: spans, darkAppearance: true)
        let attribute = NSAttributedString.Key.foregroundColor
        func color(_ layout: TextLayout, _ unit: Int) -> NSColor? {
            layout.attributed.attribute(attribute, at: unit, effectiveRange: nil) as? NSColor
        }
        check(color(light, 2) == color(light, 6), "los espacios junto al token conservan el color normal")
        check(color(light, 2) != color(light, 3), "el estilo empieza en la unidad UTF-16 3")
        check(color(light, 3) != color(dark, 3), "la apariencia cambia el color del tipo")
        let syntaxView = CodeCanvasView(engine: engine, document: syntaxID)
        scroll.documentView = syntaxView
        window.contentView = scroll
        syntaxView.appearance = NSAppearance(named: .darkAqua)
        syntaxView.displayIfNeeded()
        check(try engine.revision(of: syntaxID) == 0, "tema y resaltado conservan la revisión")
        check(try engine.line(0, in: syntaxID) == sample, "tema y resaltado conservan el texto")
        check(try !engine.undo(in: syntaxID), "tema y resaltado no escriben en el historial")

        // Las causas propias del motor llegan a la interfaz por código; sin catálogo, en inglés.
        let binaryURL = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("ce-binary-\(getpid())")
        try Data([0x61, 0x00, 0x62]).write(to: binaryURL)
        defer { try? FileManager.default.removeItem(at: binaryURL) }
        do {
            _ = try engine.open(binaryURL)
            check(false, "un archivo binario no se abre")
        } catch {
            check(error.localizedDescription == "The file appears to be binary", "causa del archivo binario")
        }

        if failures > 0 { exit(1) }
    }
}
