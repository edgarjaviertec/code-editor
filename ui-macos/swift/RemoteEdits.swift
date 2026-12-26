import AppKit

/// Los archivos remotos abiertos: se traen a una copia privada, el motor trabaja con ella y cada guardado sube
/// una instantánea. Todo se llama desde el hilo principal.
final class RemoteEdits {
    private struct Edit {
        let profile: String
        let server: String
        let file: RemoteFile
        /// Guardado en la copia y todavía no publicado.
        var unsent = false
        var uploading = false
        /// Se guardó de nuevo durante la subida.
        var outdated = false
        var waiting: [(Bool) -> Void] = []
    }

    private var edits: [UInt64: Edit] = [:]
    /// Lo que se está trayendo, con la ventana que lo pidió.
    private var fetching: [String: (window: UInt64, name: String, number: Int)] = [:]
    private var copies = 0
    /// Perfiles cuyo aviso de conexión perdida ya salió: un solo aviso aunque fallen varias subidas.
    private var lost: Set<String> = []
    private unowned let host: MainWindow
    private let queue = DispatchQueue(label: "editor.remote-files", qos: .userInitiated, attributes: .concurrent)
    private lazy var folder = URL(fileURLWithPath: NSTemporaryDirectory(), isDirectory: true)
        .appendingPathComponent("code-editor-remote-\(ProcessInfo.processInfo.processIdentifier)", isDirectory: true)

    init(host: MainWindow) { self.host = host }

    func isUploading(_ id: UInt64) -> Bool { edits[id]?.uploading ?? false }
    var uploadingDocument: UInt64? { edits.first { $0.value.uploading }?.key }

    /// «done» recibe true si quedó publicado. Si ya no está subiendo, se llama enseguida.
    func whenUploaded(_ id: UInt64, done: @escaping (Bool) -> Void) {
        guard isUploading(id) else { return done(!isUnsent(id)) }
        edits[id]?.waiting.append(done)
    }
    func isRemote(_ id: UInt64) -> Bool { edits[id] != nil }
    func server(_ id: UInt64) -> String? { edits[id]?.server }
    func profile(_ id: UInt64) -> String? { edits[id]?.profile }
    func local(_ id: UInt64) -> String? { edits[id]?.file.local }
    /// La ruta en el servidor.
    func path(_ id: UInt64) -> String? { edits[id]?.file.path }
    /// Falta subir algo, aunque el texto ya esté guardado en la copia.
    func isUnsent(_ id: UInt64) -> Bool { edits[id].map { $0.unsent || $0.uploading } ?? false }
    func documents(of profile: String) -> [UInt64] { edits.filter { $0.value.profile == profile }.map(\.key) }

    /// Hay un documento abierto, o llegando, en esa ruta o dentro de ella.
    func uses(_ path: String, profile: String) -> Bool {
        let folder = path + "/"
        let open = documents(of: profile).compactMap { self.path($0) }
        let arriving = fetching.keys.filter { $0.hasPrefix(profile + "\n") }.map { String($0.dropFirst(profile.count + 1)) }
        return (open + arriving).contains { $0 == path || $0.hasPrefix(folder) }
    }

    func state(_ id: UInt64, modified: Bool) -> UploadState? {
        guard let edit = edits[id] else { return nil }
        return edit.uploading ? .uploading : edit.unsent || modified ? .pending : .clean
    }

    /// Un documento guardado con otro nombre deja de ser el remoto.
    func forget(_ id: UInt64) {
        guard let edit = edits.removeValue(forKey: id) else { return }
        let local = URL(fileURLWithPath: edit.file.local)
        // Con una subida en marcha, la instantánea aún se está leyendo.
        if !edit.uploading { try? FileManager.default.removeItem(at: local.deletingLastPathComponent()) }
        edit.waiting.forEach { $0(false) }
    }

    /// Las filas que «Archivos abiertos» enseña mientras llegan, en el orden en que se pidieron.
    func loading(in window: UInt64) -> [OpenDocument] {
        fetching.values.filter { $0.window == window }.sorted { $0.number < $1.number }.map {
            // No son documentos: su número se cuenta desde arriba para no coincidir con ninguno.
            OpenDocument(id: UInt64.max - UInt64($0.number), title: $0.name, modified: false, active: false,
                         loading: true)
        }
    }

    func removeCopies() { try? FileManager.default.removeItem(at: folder) }

    func open(_ path: String, profile: String, tree: RemoteTree, from window: UInt64) {
        if let id = edits.first(where: { $0.value.profile == profile && $0.value.file.path == path })?.key {
            return host.selectDocument(id)
        }
        let key = profile + "\n" + path
        guard fetching[key] == nil else { return }
        copies += 1
        let parent = folder.appendingPathComponent(String(copies), isDirectory: true)
        let local = parent.appendingPathComponent((path as NSString).lastPathComponent)
        do {
            try FileManager.default.createDirectory(at: parent, withIntermediateDirectories: true,
                                                    attributes: [.posixPermissions: 0o700])
        } catch {
            return report(localized("Could not open “%@”", local.lastPathComponent), error.localizedDescription)
        }
        guard let file = tree.file(path, local: local.path) else { return }
        fetching[key] = (window, local.lastPathComponent, copies)
        host.updateDocumentLists()
        let server = tree.name
        queue.async {
            let error = file.fetch()
            DispatchQueue.main.async { [weak self] in
                guard let self = self else { return }
                self.fetching[key] = nil
                self.host.updateDocumentLists()
                guard error == Int(CE_REMOTE_OK) else {
                    return self.report(localized("Could not open “%@”", local.lastPathComponent),
                                       path + "\n\n" + self.cause(error, detail: file.detail))
                }
                // La descarga pudo durar: va a la ventana que lo pidió, y a ninguna si ya se cerró.
                guard let anchor = self.host.visibleDocument(of: window) else { return }
                self.host.files.open([local], beside: anchor) { id in
                    self.edits[id] = Edit(profile: profile, server: server, file: file)
                    self.host.refresh(id)
                }
            }
        }
    }

    /// Con la copia ya guardada. «done» recibe true solo si quedó publicada.
    func upload(_ id: UInt64, done: @escaping (Bool) -> Void) {
        guard let edit = edits[id] else { return done(false) }
        // Un guardado nuevo vuelve a intentarlo, y si sigue sin red vuelve a avisar.
        if !edits.values.contains(where: { $0.profile == edit.profile && $0.uploading }) { lost.remove(edit.profile) }
        edits[id]?.unsent = true
        edits[id]?.waiting.append(done)
        // La subida en marcha, al terminar, vuelve a empezar con lo último.
        if edits[id]?.uploading == false { start(id, overwrite: false) } else { edits[id]?.outdated = true }
        host.refresh(id)
    }

    private func start(_ id: UInt64, overwrite: Bool) {
        guard let edit = edits[id] else { return }
        guard let tree = host.remote.tree(of: edit.profile) else {
            return failed(id, localized("Not connected to %@", edit.server))
        }
        tree.attach(edit.file)
        let file = edit.file
        guard file.snapshot() == Int(CE_REMOTE_OK) else { return failed(id, file.detail) }
        edits[id]?.uploading = true
        edits[id]?.outdated = false
        host.refresh(id)
        queue.async {
            let result = file.publish(overwrite: overwrite)
            DispatchQueue.main.async { [weak self] in self?.finished(id, result: result, file: file) }
        }
    }

    private func finished(_ id: UInt64, result: (error: Int, state: Int), file: RemoteFile) {
        // Cerrado o renombrado mientras subía.
        guard let edit = edits[id], edit.file === file else { return }
        edits[id]?.uploading = false
        host.refresh(id)
        if result.error != Int(CE_REMOTE_OK) {
            return failed(id, cause(result.error, detail: file.detail),
                          lost: result.error == Int(CE_REMOTE_NETWORK))
        }
        lost.remove(edit.profile)
        if result.state != Int(CE_FILE_UNCHANGED) {
            return conflict(id, state: result.state)
        }
        if edit.outdated { return start(id, overwrite: false) }
        edits[id]?.unsent = false
        resolve(id, true)
        host.refresh(id)
    }

    private func resolve(_ id: UInt64, _ published: Bool) {
        let waiting = edits[id]?.waiting ?? []
        edits[id]?.waiting = []
        waiting.forEach { $0(published) }
    }

    private func failed(_ id: UInt64, _ reason: String, lost network: Bool = false) {
        guard let edit = edits[id] else { return }
        // Sigue pendiente, con su nube.
        if network && !lost.insert(edit.profile).inserted { return resolve(id, false) }
        let alert = NSAlert()
        alert.messageText = network ? localized("Connection to %@ lost", edit.server)
            : localized("Could not upload “%@”", (edit.file.path as NSString).lastPathComponent)
        alert.informativeText = edit.file.path + "\n\n" + reason
        alert.addButton(withTitle: network ? localized("Reconnect") : localized("Retry"))
        alert.addButton(withTitle: localized("Save a Local Copy…"))
        alert.addButton(withTitle: localized("Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn: start(id, overwrite: false)
        case .alertSecondButtonReturn: saveCopy(id)
        default: resolve(id, false)
        }
    }

    private func conflict(_ id: UInt64, state: Int) {
        guard let edit = edits[id] else { return }
        let name = (edit.file.path as NSString).lastPathComponent
        let alert = NSAlert()
        let reason: String
        switch state {
        case Int(CE_FILE_MISSING):
            alert.messageText = localized("“%@” is no longer on the server", name)
            reason = localized("It was deleted or moved after you opened it.")
        case Int(CE_FILE_LINK):
            alert.messageText = localized("“%@” is a symbolic link", name)
            reason = localized("Uploading would replace the link with a file.")
        case Int(CE_FILE_UNVERIFIABLE):
            alert.messageText = localized("Cannot check “%@”", name)
            reason = localized("The server does not report dates, so a change made by someone else may go unnoticed.")
        default:
            alert.messageText = localized("“%@” changed on the server", name)
            reason = localized("Someone else modified it after you opened it.")
        }
        alert.informativeText = edit.file.path + "\n\n" + reason
        alert.addButton(withTitle: localized("Save a Local Copy…"))
        // Un enlace no se sustituye nunca.
        if state != Int(CE_FILE_LINK) { alert.addButton(withTitle: localized("Overwrite")) }
        alert.addButton(withTitle: localized("Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn: saveCopy(id)
        case .alertSecondButtonReturn where state != Int(CE_FILE_LINK): start(id, overwrite: true)
        default: resolve(id, false)
        }
    }

    /// La copia no publica nada: el archivo sigue pendiente.
    private func saveCopy(_ id: UInt64) {
        guard let edit = edits[id] else { return }
        let panel = NSSavePanel()
        panel.nameFieldStringValue = (edit.file.path as NSString).lastPathComponent
        if panel.runModal() == .OK, let url = panel.url {
            do {
                try Data(contentsOf: URL(fileURLWithPath: edit.file.local)).write(to: url, options: .atomic)
            } catch {
                report(localized("Could not save “%@”", url.lastPathComponent), error.localizedDescription)
            }
        }
        resolve(id, false)
    }

    private func cause(_ error: Int, detail: String) -> String {
        switch error {
        case Int(CE_REMOTE_NOT_FOUND): return localized("The file does not exist")
        case Int(CE_REMOTE_DENIED): return localized("No permission")
        default: return host.remote.cause(error, detail: detail, connected: true)
        }
    }

    private func report(_ title: String, _ text: String) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
    }
}
