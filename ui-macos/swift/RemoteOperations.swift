import AppKit

/// Las órdenes del menú que cambian algo en el servidor. Todo se llama desde el hilo principal.
final class RemoteOperations {
    private unowned let host: MainWindow
    private let prompt = ServerPalette()
    private let queue = DispatchQueue(label: "editor.remote-operations", qos: .userInitiated, attributes: .concurrent)

    init(host: MainWindow) { self.host = host }

    /// Con la carpeta de destino en «nuevo», y la fila elegida en lo demás.
    func perform(_ action: RemoteAction, _ path: String, in window: UInt64) {
        guard let profile = host.remote.profile(of: window) else { return }
        let name = (path as NSString).lastPathComponent
        switch action {
        case .copyPath:
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(path, forType: .string)
        case .newFile, .newFolder:
            ask(action, path, value: "", in: window)
        case .rename, .delete:
            guard !host.edits.uses(path, profile: profile) else {
                return report(localized("Close it first"),
                              localized("“%@” is open. Close its tabs before renaming or deleting it.", name))
            }
            if action == .rename { ask(action, path, value: name, in: window) } else { confirmDelete(path, in: window) }
        case .duplicate:
            let unsent = host.edits.documents(of: profile).contains {
                host.edits.path($0) == path && host.isDirty($0)
            }
            if unsent {
                report(localized("The server copy will be duplicated"),
                       localized("“%@” has unsaved changes, which the copy will not include.", name))
            }
            ask(action, path, value: name, in: window)
        }
    }

    private func ask(_ action: RemoteAction, _ path: String, value: String, in window: UInt64, error: String? = nil) {
        guard let anchor = host.pageView(of: window) else { return }
        let name = (path as NSString).lastPathComponent
        let title: String
        let accept: String
        switch action {
        case .newFile: (title, accept) = (localized("New File"), localized("Create"))
        case .newFolder: (title, accept) = (localized("New Folder"), localized("Create"))
        case .rename: (title, accept) = (localized("Rename “%@”", name), localized("Rename"))
        default: (title, accept) = (localized("Duplicate “%@”", name), localized("Duplicate"))
        }
        // El puente cuenta bytes; la selección, unidades de UTF-16.
        let stem = String(decoding: Array(value.utf8.prefix(Int(ce_remote_stem_length(value)))), as: UTF8.self)
        prompt.showName(title: title, value: value, selected: stem.utf16.count, accept: accept, error: error,
                        over: anchor) { [weak self] typed in
            self?.named(action, path, typed, in: window)
        }
    }

    private func named(_ action: RemoteAction, _ path: String, _ name: String, in window: UInt64) {
        let creating = action == .newFile || action == .newFolder
        let folder = creating ? path : (path as NSString).deletingLastPathComponent
        let target = (folder as NSString).appendingPathComponent(name)
        // Aceptar el nombre sin cambiarlo no hace nada al renombrar.
        if action == .rename && target == path { return }
        let kind: Int
        switch action {
        case .newFile: kind = Int(CE_OPERATION_NEW_FILE)
        case .newFolder: kind = Int(CE_OPERATION_NEW_FOLDER)
        case .rename: kind = Int(CE_OPERATION_RENAME)
        default: kind = Int(CE_OPERATION_DUPLICATE)
        }
        run(kind, creating ? target : path, target, folder: folder, in: window) { [weak self] error in
            if error == Int(CE_REMOTE_EXISTS) {
                self?.ask(action, path, value: name, in: window, error: localized("That name is already in use"))
                return true
            }
            if error == Int(CE_REMOTE_OK) { self?.host.selectRemote(target, in: window) }
            return false
        }
    }

    private func confirmDelete(_ path: String, in window: UInt64) {
        guard let tree = host.remote.tree(of: window) else { return }
        let alert = NSAlert()
        alert.messageText = localized("Delete “%@”?", (path as NSString).lastPathComponent)
        alert.informativeText = tree.name + "\n" + path + "\n\n" + localized("This cannot be undone.")
        // Retorno no elimina.
        alert.addButton(withTitle: localized("Delete")).keyEquivalent = ""
        alert.addButton(withTitle: localized("Cancel")).keyEquivalent = "\r"
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        run(Int(CE_OPERATION_DELETE), path, "", folder: (path as NSString).deletingLastPathComponent, in: window) {
            _ in false
        }
    }

    /// «handled» recibe el resultado y devuelve true si ya se ocupó del fallo.
    private func run(_ kind: Int, _ path: String, _ target: String, folder: String, in window: UInt64,
                     handled: @escaping (Int) -> Bool) {
        guard let tree = host.remote.tree(of: window) else { return }
        tree.perform(kind, path, target, on: queue) { [weak self, weak tree] error, detail in
            // Desconectado mientras tanto: ya no hay árbol que actualizar.
            guard let self = self, let tree = tree, self.host.remote.tree(of: window) === tree else { return }
            tree.refresh(folder)
            if handled(error) || error == Int(CE_REMOTE_OK) { return }
            let cause: String
            switch error {
            case Int(CE_REMOTE_NOT_FOUND): cause = localized("The file does not exist")
            case Int(CE_REMOTE_DENIED): cause = localized("No permission")
            default: cause = self.host.remote.cause(error, detail: detail, connected: true)
            }
            self.report(localized("Could not complete the operation"), path + "\n\n" + cause)
        }
    }

    private func report(_ title: String, _ text: String) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
    }
}
