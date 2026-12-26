import AppKit

/// Subidas y descargas de archivos y carpetas: un lote a la vez por ventana lógica, archivo por archivo. Todo se
/// llama desde el hilo principal.
final class RemoteTransfers {
    private final class Batch {
        let transfer: RemoteTransfer
        let window: UInt64
        let profile: String
        /// La carpeta de destino, que se actualiza al terminar.
        let folder: String
        /// Reciben true si el lote llegó al final sin cancelar ni fallar.
        var waiting: [(Bool) -> Void] = []
        var failed = false
        let started = Date()

        init(_ transfer: RemoteTransfer, window: UInt64, profile: String, folder: String) {
            self.transfer = transfer
            self.window = window
            self.profile = profile
            self.folder = folder
        }
    }

    private var batches: [UInt64: Batch] = [:]
    private var cancelled: Set<UInt64> = []
    private var ticker: Timer?
    /// Los lotes cortos no llegan a enseñar nada.
    private static let delay: TimeInterval = 0.3
    private unowned let host: MainWindow
    private let queue = DispatchQueue(label: "editor.remote-transfers", qos: .userInitiated, attributes: .concurrent)

    init(host: MainWindow) { self.host = host }

    var busyWindow: UInt64? { batches.keys.first }
    func isBusy(_ window: UInt64) -> Bool { batches[window] != nil }

    /// «done» recibe true si terminó bien. Sin nada en marcha, se llama enseguida.
    func whenFinished(_ window: UInt64, done: @escaping (Bool) -> Void) {
        guard let batch = batches[window] else { return done(true) }
        batch.waiting.append(done)
    }

    func cancel(_ window: UInt64) {
        guard let batch = batches[window] else { return }
        cancelled.insert(window)
        batch.transfer.cancel()
        host.transferChanged(window)
    }

    /// Lo que hay que enseñar del lote de esa ventana; nil si no hay o aún es pronto.
    func progress(_ window: UInt64) -> TransferProgress? {
        guard let batch = batches[window] else { return nil }
        let transfer = batch.transfer
        let cancelling = cancelled.contains(window)
        guard cancelling || Date().timeIntervalSince(batch.started) >= RemoteTransfers.delay,
              transfer.index < transfer.count else { return nil }
        let path = transfer.upload ? transfer.local : transfer.remote
        let bytes = transfer.progress
        return TransferProgress(upload: transfer.upload, name: (path as NSString).lastPathComponent,
                                file: transfer.shownIndex + 1, count: transfer.shownCount,
                                done: bytes.done, total: bytes.total, cancelling: cancelling)
    }

    private func watch() {
        guard ticker == nil else { return }
        let timer = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in
            guard let self = self else { return }
            self.batches.keys.forEach(self.host.transferChanged)
        }
        // También mientras hay un menú abierto o se redimensiona.
        RunLoop.main.add(timer, forMode: .common)
        ticker = timer
    }

    /// Las ventanas lógicas que desaparecen detienen su lote.
    func keep(_ windows: Set<UInt64>) {
        batches.keys.filter { !windows.contains($0) }.forEach(cancel)
    }

    func upload(into folder: String, from window: UInt64, folders: Bool = false) {
        guard let profile = host.remote.profile(of: window), !refuseIfBusy(window) else { return }
        let panel = NSOpenPanel()
        panel.canChooseFiles = !folders
        panel.canChooseDirectories = folders
        panel.allowsMultipleSelection = true
        panel.showsHiddenFiles = true
        panel.prompt = localized("Upload")
        panel.message = localized("Upload to %@", folder)
        choose(panel, over: window) { [weak self] in
            self?.send(panel.urls, into: folder, window: window, profile: profile)
        }
    }

    /// Lo soltado en el árbol remoto.
    func upload(_ urls: [URL], into folder: String, from window: UInt64) {
        guard let profile = host.remote.profile(of: window), !refuseIfBusy(window) else { return }
        send(urls, into: folder, window: window, profile: profile)
    }

    private func send(_ urls: [URL], into folder: String, window: UInt64, profile: String) {
        let files = urls.map { ($0.path, (folder as NSString).appendingPathComponent($0.lastPathComponent)) }
        start(upload: true, files: files, window: window, profile: profile, folder: folder)
    }

    func download(_ path: String, from window: UInt64) {
        guard let profile = host.remote.profile(of: window), !refuseIfBusy(window) else { return }
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        panel.prompt = localized("Download")
        let name = (path as NSString).lastPathComponent
        panel.message = localized("Download “%@” to", name)
        panel.directoryURL = host.projectFolder(of: window)
        choose(panel, over: window) { [weak self] in
            guard let self = self, let folder = panel.url else { return }
            self.start(upload: false, files: [(folder.appendingPathComponent(name).path, path)],
                       window: window, profile: profile, folder: folder.path)
        }
    }

    /// Lo arrastrado fuera, a la dirección que eligió quien lo recibe. Varias filas llegan a la vez: cada una
    /// espera su turno, y si una se cancela o falla, las que esperan no empiezan.
    func deliver(_ path: String, to url: URL, from window: UInt64, done: @escaping (Bool) -> Void) {
        if isBusy(window) {
            return whenFinished(window) { [weak self] succeeded in
                guard succeeded, let self = self else { return done(false) }
                self.deliver(path, to: url, from: window, done: done)
            }
        }
        guard let profile = host.remote.profile(of: window) else { return done(false) }
        start(upload: false, files: [(url.path, path)], window: window, profile: profile,
              folder: url.deletingLastPathComponent().path)
        guard isBusy(window) else { return done(false) }
        whenFinished(window, done: done)
    }

    private func refuseIfBusy(_ window: UInt64) -> Bool {
        guard isBusy(window) else { return false }
        let alert = NSAlert()
        alert.messageText = localized("A transfer is already in progress")
        alert.informativeText = localized("Wait for it to finish or cancel it.")
        present(alert, over: window) { _ in }
        return true
    }

    private func choose(_ panel: NSOpenPanel, over window: UInt64, then: @escaping () -> Void) {
        let answered: (NSApplication.ModalResponse) -> Void = { response in
            // La hoja debe cerrarse antes de abrir otra.
            if response == .OK { DispatchQueue.main.async(execute: then) }
        }
        if let parent = sheetParent(window) {
            panel.beginSheetModal(for: parent, completionHandler: answered)
        } else {
            answered(panel.runModal())
        }
    }

    private func start(upload: Bool, files: [(local: String, remote: String)], window: UInt64, profile: String,
                       folder: String) {
        guard !files.isEmpty, batches[window] == nil, let tree = host.remote.tree(of: window),
              host.remote.profile(of: window) == profile, let transfer = tree.transfer(upload: upload)
        else { return }
        files.forEach { transfer.add(local: $0.local, remote: $0.remote) }
        cancelled.remove(window)
        let batch = Batch(transfer, window: window, profile: profile, folder: folder)
        batches[window] = batch
        watch()
        scan(batch)
    }

    private func scan(_ batch: Batch) {
        let transfer = batch.transfer
        queue.async {
            let error = transfer.scan()
            DispatchQueue.main.async { [weak self] in
                guard let self = self else { return }
                if self.cancelled.contains(batch.window) { return self.finish(batch) }
                guard error == Int(CE_REMOTE_OK) else {
                    batch.failed = true
                    let alert = NSAlert()
                    alert.messageText = localized("The folder could not be read")
                    alert.informativeText = self.cause(error, detail: transfer.detail)
                    return self.present(alert, over: batch.window) { _ in
                        DispatchQueue.main.async { self.stop(batch) }
                    }
                }
                transfer.apply()
                self.step(batch)
            }
        }
    }

    private func step(_ batch: Batch) {
        let transfer = batch.transfer
        if cancelled.contains(batch.window) || transfer.index >= transfer.count { return finish(batch) }
        queue.async {
            let found = transfer.check()
            DispatchQueue.main.async { [weak self] in self?.checked(batch, found) }
        }
    }

    private func checked(_ batch: Batch, _ found: (error: Int, source: CEFileInfo, destination: CEFileInfo)) {
        if cancelled.contains(batch.window) { return finish(batch) }
        if found.error != Int(CE_REMOTE_OK) {
            return failed(batch, cause(found.error, detail: batch.transfer.detail))
        }
        // De una carpeta, el núcleo no informa del destino que ya es carpeta.
        if found.destination.folder != 0 {
            return failed(batch, localized("A folder with that name already exists"))
        }
        if hasUnsavedTab(batch) {
            return failed(batch, localized("It is open with unsaved changes. Save or close it first."))
        }
        guard found.destination.exists != 0 else { return copy(batch) }
        switch batch.transfer.remembered {
        case .replace: copy(batch)
        case .skip: advance(batch)
        case nil: conflict(batch, source: found.source, destination: found.destination)
        }
    }

    /// Reemplazar un archivo que se está editando perdería lo escrito, se haya elegido lo que se haya elegido.
    private func hasUnsavedTab(_ batch: Batch) -> Bool {
        let transfer = batch.transfer
        if transfer.upload {
            return host.edits.documents(of: batch.profile).contains {
                host.edits.path($0) == transfer.remote && host.isDirty($0)
            }
        }
        let target = URL(fileURLWithPath: transfer.local).resolvingSymlinksInPath().path
        return host.documents.contains {
            guard host.isDirty($0), let path = try? host.engine.path(of: $0), !path.isEmpty else { return false }
            return URL(fileURLWithPath: path).resolvingSymlinksInPath().path == target
        }
    }

    private func conflict(_ batch: Batch, source: CEFileInfo, destination: CEFileInfo) {
        let transfer = batch.transfer
        let several = transfer.count > 1
        let path = transfer.upload ? transfer.remote : transfer.local
        let local = transfer.upload ? source : destination
        let remote = transfer.upload ? destination : source
        var text = path + "\n\n" + localized("Local file: %@", describe(local)) + "\n"
            + localized("Server file: %@", describe(remote))
        var from = source, to = destination
        let newer = Int(ce_file_newer_side(&from, &to))
        if newer != 0 {
            let localIsNewer = (newer > 0) == transfer.upload
            text += "\n\n" + (localIsNewer ? localized("The local file is newer.")
                                             : localized("The server file is newer."))
        }
        let alert = NSAlert()
        alert.messageText = localized("“%@” already exists", (path as NSString).lastPathComponent)
        alert.informativeText = text
        // Retorno no reemplaza nunca.
        alert.addButton(withTitle: localized("Replace")).keyEquivalent = ""
        if several {
            alert.addButton(withTitle: localized("Skip")).keyEquivalent = "\r"
            alert.showsSuppressionButton = true
            alert.suppressionButton?.title = localized("Apply to all conflicts in this transfer")
        }
        alert.addButton(withTitle: localized("Cancel")).keyEquivalent = "\u{1b}"
        present(alert, over: batch.window) { [weak self] response in
            guard let self = self else { return }
            let every = several && alert.suppressionButton?.state == .on
            DispatchQueue.main.async {
                switch response {
                case .alertFirstButtonReturn:
                    if every { transfer.remembered = .replace }
                    self.copy(batch)
                case .alertSecondButtonReturn where several:
                    if every { transfer.remembered = .skip }
                    self.advance(batch)
                default:
                    self.stop(batch)
                }
            }
        }
    }

    private func describe(_ info: CEFileInfo) -> String {
        let size = ByteCountFormatter.string(fromByteCount: Int64(info.size), countStyle: .file)
        guard info.dated != 0 else { return size }
        let date = Date(timeIntervalSince1970: TimeInterval(info.modified))
        return size + ", " + DateFormatter.localizedString(from: date, dateStyle: .medium, timeStyle: .short)
    }

    private func copy(_ batch: Batch) {
        if cancelled.contains(batch.window) { return finish(batch) }
        let transfer = batch.transfer
        queue.async {
            let error = transfer.copy()
            DispatchQueue.main.async { [weak self] in
                guard let self = self else { return }
                if self.cancelled.contains(batch.window) { return self.finish(batch) }
                if error == Int(CE_REMOTE_OK) { return self.advance(batch) }
                self.failed(batch, self.cause(error, detail: transfer.detail))
            }
        }
    }

    private func advance(_ batch: Batch, failed: Bool = false) {
        batch.transfer.next(failed: failed)
        step(batch)
    }

    private func failed(_ batch: Batch, _ reason: String) {
        batch.failed = true
        let transfer = batch.transfer
        let more = transfer.hasMore
        let path = transfer.upload ? transfer.local : transfer.remote
        let name = (path as NSString).lastPathComponent
        let alert = NSAlert()
        alert.messageText = transfer.upload ? localized("Could not upload “%@”", name)
            : localized("Could not download “%@”", name)
        alert.informativeText = path + "\n\n" + reason
        if more {
            alert.addButton(withTitle: localized("Continue"))
            alert.addButton(withTitle: localized("Stop"))
        }
        present(alert, over: batch.window) { [weak self] response in
            DispatchQueue.main.async {
                if more, response == .alertFirstButtonReturn {
                    self?.advance(batch, failed: true)
                } else {
                    self?.stop(batch)
                }
            }
        }
    }

    private func stop(_ batch: Batch) {
        cancelled.insert(batch.window)
        finish(batch)
    }

    private func finish(_ batch: Batch) {
        guard batches[batch.window] === batch else { return }
        batches[batch.window] = nil
        if batches.isEmpty {
            ticker?.invalidate()
            ticker = nil
        }
        host.transferChanged(batch.window)
        let stopped = cancelled.remove(batch.window) != nil
        // Aunque se cancele, lo ya copiado está ahí.
        if batch.transfer.upload {
            if host.remote.profile(of: batch.window) == batch.profile {
                host.remote.tree(of: batch.window)?.refresh(batch.folder)
            }
        } else {
            host.refreshFolder(batch.folder)
        }
        report(batch, stopped: stopped || batch.failed) {
            batch.waiting.forEach { $0(!stopped && !batch.failed) }
        }
    }

    /// Lo omitido y, si el lote no terminó, lo que faltó por copiar de sus carpetas.
    private func report(_ batch: Batch, stopped: Bool, then: @escaping () -> Void) {
        let skipped = batch.transfer.skipped
        let missing = stopped && batch.transfer.hasFolders ? batch.transfer.missing : []
        guard !skipped.isEmpty || !missing.isEmpty, host.remote.profile(of: batch.window) == batch.profile
        else { return then() }
        func list(_ title: String, _ paths: [String]) -> String {
            let names = paths.prefix(5).joined(separator: "\n")
            return localized(title, String(paths.count)) + "\n" + names + (paths.count > 5 ? "\n…" : "")
        }
        var text: [String] = []
        if !missing.isEmpty { text.append(list("Not copied: %@", missing)) }
        if !skipped.isEmpty { text.append(list("Skipped links and invalid names: %@", skipped)) }
        let alert = NSAlert()
        alert.messageText = localized("Some items were not copied")
        alert.informativeText = text.joined(separator: "\n\n")
        present(alert, over: batch.window) { _ in DispatchQueue.main.async(execute: then) }
    }

    private func cause(_ error: Int, detail: String) -> String {
        switch error {
        case Int(CE_REMOTE_NOT_FOUND): return localized("The file does not exist")
        case Int(CE_REMOTE_DENIED): return localized("No permission")
        case Int(CE_REMOTE_EXISTS): return localized("A file with that name already exists")
        default:
            if detail == "local" { return localized("The local file could not be read or written") }
            return host.remote.cause(error, detail: detail, connected: true)
        }
    }

    private func sheetParent(_ window: UInt64) -> NSWindow? {
        guard let id = host.visibleDocument(of: window), let parent = host.window(of: id),
              parent.attachedSheet == nil else { return nil }
        return parent
    }

    private func present(_ alert: NSAlert, over window: UInt64,
                         then: @escaping (NSApplication.ModalResponse) -> Void) {
        if let parent = sheetParent(window) {
            alert.beginSheetModal(for: parent, completionHandler: then)
        } else {
            then(alert.runModal())
        }
    }
}
