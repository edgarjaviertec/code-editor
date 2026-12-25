import AppKit

/// Abrir y guardar: el disco en segundo plano, el motor siempre en el hilo principal.
final class FileActions {
    private let engine: Engine
    private unowned let window: MainWindow
    private let queue = DispatchQueue(label: "editor.files", qos: .userInitiated)
    private var saving: Set<UInt64> = []
    /// Se llama cuando no queda ningún guardado en marcha.
    var whenIdle: (() -> Void)?
    var isSaving: Bool { !saving.isEmpty }

    init(engine: Engine, window: MainWindow) {
        self.engine = engine
        self.window = window
    }

    private func run(_ job: FileJob, then done: @escaping () -> Void) {
        queue.async {
            job.perform()
            DispatchQueue.main.async(execute: done)
        }
    }

    func choose() {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = true
        panel.canChooseDirectories = true
        panel.begin { [weak self] response in
            if response == .OK { self?.open(panel.urls) }
        }
    }

    /// Los archivos se abren en pestañas; las carpetas pasan a la barra lateral.
    /// Con «beside», en la ventana de esa pestaña y no en la que esté delante.
    func open(_ urls: [URL], beside: UInt64? = nil, then: ((UInt64) -> Void)? = nil) {
        var folders: [URL] = []
        var documents: [URL] = []
        for url in urls {
            var isDirectory: ObjCBool = false
            if FileManager.default.fileExists(atPath: url.path, isDirectory: &isDirectory), isDirectory.boolValue {
                folders.append(url)
            } else {
                documents.append(url)
            }
        }
        window.addFolders(folders)
        for url in documents {
            let blank = beside.map { window.isBlank($0) ? $0 : nil } ?? window.blankDocument()
            do {
                let job = try engine.prepareOpen(url)
                run(job) { [weak self] in
                    guard let self = self else { return }
                    do {
                        let id = try self.engine.finish(job)
                        self.window.show(id, beside: beside)
                        defer { then?(id) }
                        // Pudo dejar de estar vacía mientras se leía.
                        if let blank = blank, blank != id, self.window.isBlank(blank) {
                            self.window.discard(blank)
                        }
                    } catch {
                        self.report(localized("Could not open “%@”", url.lastPathComponent), error)
                    }
                }
            } catch {
                report(localized("Could not open “%@”", url.lastPathComponent), error)
            }
        }
    }

    /// «done» recibe true solo si el texto quedó en disco.
    func save(_ id: UInt64, done: @escaping (Bool) -> Void = { _ in }) {
        // Sin cambios pero sin publicar: la copia ya está al día.
        if window.edits.isRemote(id), (try? engine.isModified(id)) != true {
            // Sin nada pendiente no se sube: cambiaría la fecha y el dueño del archivo del servidor.
            guard window.edits.isUnsent(id) else { return done(true) }
            return window.edits.upload(id, done: done)
        }
        let path = (try? engine.path(of: id)) ?? ""
        if path.isEmpty {
            saveAs(id, done: done)
        } else {
            write(id, to: URL(fileURLWithPath: path), overwrite: false, done: done)
        }
    }

    func saveAs(_ id: UInt64, done: @escaping (Bool) -> Void = { _ in }) {
        guard let sheetParent = window.window(of: id) else { return done(false) }
        window.selectDocument(id)
        let panel = NSSavePanel()
        let path = (try? engine.path(of: id)) ?? ""
        panel.nameFieldStringValue = path.isEmpty ? localized("Untitled.txt") : (path as NSString).lastPathComponent
        panel.beginSheetModal(for: sheetParent) { [weak self] response in
            guard let self = self, response == .OK, let url = panel.url else { return done(false) }
            // El panel ya preguntó si se reemplaza otro archivo; el propio se sigue comprobando.
            self.write(id, to: url, overwrite: url.path != path, done: done)
        }
    }

    private func write(_ id: UInt64, to url: URL, overwrite: Bool, done: @escaping (Bool) -> Void) {
        // Un segundo guardado a la vez daría un conflicto falso.
        guard !saving.contains(id) else { return done(false) }
        do {
            let job = try engine.prepareSave(id, to: url, overwrite: overwrite)
            saving.insert(id)
            run(job) { [weak self] in
                guard let self = self else { return }
                self.saving.remove(id)
                do {
                    _ = try self.engine.finish(job)
                    // Guardado con otro nombre: ya es un archivo local.
                    if url.path != self.window.edits.local(id) { self.window.edits.forget(id) }
                    self.window.refresh(id)
                    if self.window.edits.isRemote(id) {
                        self.window.edits.upload(id, done: done)
                    } else {
                        done(true)
                    }
                } catch let error as EngineError where error.code == Int32(CE_CONFLICT) {
                    // Lo que no se guardó cancela la salida pendiente.
                    self.whenIdle = nil
                    self.confirmOverwrite(id, url: url, done: done)
                } catch {
                    self.whenIdle = nil
                    self.report(localized("Could not save “%@”", url.lastPathComponent), error)
                    done(false)
                }
                if self.saving.isEmpty { self.whenIdle?() }
            }
        } catch {
            report(localized("Could not save “%@”", url.lastPathComponent), error)
            done(false)
        }
    }

    private func confirmOverwrite(_ id: UInt64, url: URL, done: @escaping (Bool) -> Void) {
        let alert = NSAlert()
        alert.messageText = localized("“%@” changed on disk", url.lastPathComponent)
        alert.informativeText = localized("Overwriting discards what is in the file now; reloading discards your unsaved changes.")
        alert.addButton(withTitle: localized("Cancel"))
        alert.addButton(withTitle: localized("Reload"))
        alert.addButton(withTitle: localized("Overwrite"))
        present(alert, over: id) { [weak self] response in
            switch response {
            case .alertThirdButtonReturn:
                self?.write(id, to: url, overwrite: true, done: done)
            case .alertSecondButtonReturn:
                // Lo que hay en el disco es lo que queda: no hay nada pendiente que guardar.
                done(self?.window.reloadFromDisk(id) ?? false)
            default:
                done(false)
            }
        }
    }

    /// Pregunta por un documento con cambios; «done» recibe true si ya se puede cerrar.
    func confirmClose(_ id: UInt64, done: @escaping (Bool) -> Void) {
        window.selectDocument(id)
        // Lo que ya va en camino no se puede descartar: se espera y luego se pregunta por el resto.
        if window.edits.isUploading(id) {
            return askWhileUploading(id) { [weak self] wait in
                guard let self = self, wait else { return done(false) }
                self.window.edits.whenUploaded(id) { published in
                    guard published else { return done(false) }
                    // La hoja anterior debe cerrarse antes de preguntar otra vez.
                    DispatchQueue.main.async {
                        if self.window.isDirty(id) { self.confirmClose(id, done: done) } else { done(true) }
                    }
                }
            }
        }
        let alert = NSAlert()
        let name = window.window(of: id)?.title ?? localized("Untitled")
        alert.messageText = localized("Save changes to “%@”?", name)
        alert.informativeText = window.edits.server(id).map { localized("It will be uploaded to %@.", $0) }
            ?? localized("If you discard them, they cannot be recovered.")
        alert.addButton(withTitle: localized("Save"))
        alert.addButton(withTitle: localized("Cancel"))
        alert.addButton(withTitle: localized("Discard"))
        present(alert, over: id) { [weak self] response in
            switch response {
            case .alertFirstButtonReturn:
                // La hoja debe cerrarse antes de abrir el panel de guardar.
                DispatchQueue.main.async { self?.save(id, done: done) }
            case .alertThirdButtonReturn:
                done(true)
            default:
                done(false)
            }
        }
    }

    /// Como hoja: un diálogo bloqueante podría impedir que la subida entregue su resultado.
    func askWhileUploading(_ id: UInt64, done: @escaping (Bool) -> Void) {
        present(uploadingAlert(id), over: id) { done($0 == .alertFirstButtonReturn) }
    }

    private func uploadingAlert(_ id: UInt64) -> NSAlert {
        let alert = NSAlert()
        let name = window.window(of: id)?.title ?? localized("Untitled")
        alert.messageText = localized("“%@” is being uploaded.", name)
        alert.informativeText = localized("You can close it when it finishes.")
        alert.addButton(withTitle: localized("Close When Done"))
        alert.addButton(withTitle: localized("Don’t Close"))
        return alert
    }

    private func present(_ alert: NSAlert, over id: UInt64,
                         then: @escaping (NSApplication.ModalResponse) -> Void) {
        if let parent = window.window(of: id), parent.attachedSheet == nil {
            alert.beginSheetModal(for: parent, completionHandler: then)
        } else {
            then(alert.runModal())
        }
    }

    private func report(_ title: String, _ error: Error) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = error.localizedDescription
        alert.runModal()
    }
}
