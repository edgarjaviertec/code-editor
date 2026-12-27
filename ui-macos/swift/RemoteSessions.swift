import AppKit

/// Las conexiones de las ventanas lógicas: una por ventana y cada perfil en una sola. La conexión dura lo que
/// viva su «ServerTest».
final class RemoteSessions {
    struct Connection {
        let profile: String
        let tree: RemoteTree
    }

    /// Se crea al usarlo y es el mismo para todo: en él viven las contraseñas no recordadas.
    private(set) lazy var store = ServerStore()
    private(set) var connections: [UInt64: Connection] = [:]
    private var attempt: (window: UInt64, profile: String, session: ServerTest)?
    private let palette = ServerPalette()
    private unowned let host: MainWindow
    /// La ventana lógica para la que está abierto el panel.
    private var window: UInt64 = 0

    init(host: MainWindow) {
        self.host = host
        palette.onPick = { [weak self] in self?.pick($0) }
        palette.onManage = { [weak self] in
            guard let self = self else { return }
            self.host.manageServers()
        }
        palette.onDismiss = { [weak self] in self?.cancelAttempt() }
    }

    func isConnected(_ window: UInt64) -> Bool { connections[window] != nil }

    func windowConnected(to profile: String) -> UInt64? {
        connections.first { $0.value.profile == profile }?.key
    }

    func browse(from window: UInt64) {
        guard let store = store, let anchor = host.pageView(of: window) else { return }
        // Una conexión en marcha no se abandona, tampoco desde otra ventana.
        guard attempt == nil else { return NSSound.beep() }
        self.window = window
        palette.showList(store.profiles, connected: Set(connections.values.map(\.profile)), over: anchor)
    }

    func disconnect(_ window: UInt64) {
        connections[window] = nil
        host.applyTabbing()
        host.remoteChanged(window)
    }

    func tree(of window: UInt64) -> RemoteTree? { connections[window]?.tree }
    func tree(of profile: String) -> RemoteTree? { connections.values.first { $0.profile == profile }?.tree }
    func profile(of window: UInt64) -> String? { connections[window]?.profile }

    /// Las ventanas lógicas que desaparecen pierden su conexión.
    func keep(_ windows: Set<UInt64>) {
        connections = connections.filter { windows.contains($0.key) }
        // Cerrar la ventana es la única forma de abandonar la espera.
        if let attempt = attempt, !windows.contains(attempt.window) {
            cancelAttempt()
            palette.close()
        }
    }

    private func cancelAttempt() {
        attempt?.session.cancel()
        attempt = nil
    }

    private func pick(_ profile: ServerProfile) {
        if let other = windowConnected(to: profile.id), other != window {
            palette.close()
            host.showWindow(other)
            return
        }
        if connections[window]?.profile == profile.id {
            palette.close()
            return
        }
        // Cambiar de servidor pasa primero por la desconexión, con sus preguntas.
        if connections[window] != nil {
            palette.close()
            let target = window
            return host.disconnect(target) { [weak self] in
                // Otra hoja o aviso pudo cerrarse justo ahora.
                DispatchQueue.main.async {
                    self?.window = target
                    self?.pick(profile)
                }
            }
        }
        guard let password = store?.password(profile.id) else {
            return askPassword(profile)
        }
        connect(profile, password: password, remember: nil)
    }

    private func askPassword(_ profile: ServerProfile, error: String? = nil) {
        guard let anchor = host.pageView(of: window) else { return }
        palette.onPassword = { [weak self] password, remember in
            self?.connect(profile, password: password, remember: remember)
        }
        palette.showPassword(for: profile.name, remember: profile.remember, error: error, over: anchor)
    }

    /// Con «remember», la contraseña se acaba de escribir y se guarda si sirve.
    private func connect(_ profile: ServerProfile, password: String, remember: Bool?) {
        guard let anchor = host.pageView(of: window), let session = ServerTest(profile, password: password)
        else { return }
        cancelAttempt()
        palette.showConnecting(to: profile.name, over: anchor)
        let window = self.window
        attempt = (window, profile.id, session)
        session.run { [weak self] result in
            // Un intento cancelado o sustituido ya no cuenta.
            guard let self = self, self.attempt?.session === session else { return }
            self.attempt = nil
            self.finish(result, profile: profile, password: password, remember: remember, session: session)
        }
    }

    private func finish(_ result: ServerTest.Result, profile: ServerProfile, password: String, remember: Bool?,
                        session: ServerTest) {
        switch result.error {
        case Int(CE_REMOTE_OK):
            palette.close()
            if let remember = remember {
                var saved = profile
                saved.remember = remember
                _ = store?.save(saved, password: password)
            }
            guard let tree = RemoteTree(session, name: profile.name) else { return }
            let window = self.window
            tree.onChange = { [weak self] in self?.host.remoteChanged(window) }
            tree.onFailure = { [weak self, weak tree] folder, error, detail in
                guard let self = self, let tree = tree else { return }
                self.failed(folder, error: error, detail: detail, in: tree)
            }
            connections[window] = Connection(profile: profile.id, tree: tree)
            host.applyTabbing()
            host.showRemote(window)
        case Int(CE_REMOTE_LOGIN):
            var shown = profile
            shown.remember = remember ?? profile.remember
            askPassword(shown, error: localized("Wrong user name or password"))
        case Int(CE_REMOTE_UNKNOWN_HOST):
            palette.close()
            confirm(result.fingerprint, profile: profile, password: password, remember: remember)
        case Int(CE_REMOTE_CHANGED_HOST):
            palette.close()
            let alert = HostKeyAlert.make(profile, offered: result.fingerprint)
            let escape = HostKeyAlert.escapeCancels(alert)
            let response = alert.runModal()
            NSEvent.removeMonitor(escape)
            guard response == .alertSecondButtonReturn else { return }
            trust(result.fingerprint, profile: profile, password: password, remember: remember)
        case Int(CE_REMOTE_CANCELLED):
            palette.close()
        default:
            palette.close()
            report(result, profile: profile)
        }
    }

    private func confirm(_ offered: String, profile: ServerProfile, password: String, remember: Bool?) {
        let question = NSAlert()
        question.messageText = localized("First connection to “%@”", profile.host)
        question.informativeText = localized("The server identifies itself with this key fingerprint:\n\n%@\n\nAccept it only if it is the one your hosting gives you.", offered)
        question.addButton(withTitle: localized("Accept"))
        question.addButton(withTitle: localized("Cancel"))
        guard question.runModal() == .alertFirstButtonReturn else { return }
        trust(offered, profile: profile, password: password, remember: remember)
    }

    private func trust(_ offered: String, profile: ServerProfile, password: String, remember: Bool?) {
        var trusted = profile
        trusted.fingerprint = offered
        _ = store?.save(trusted, password: nil)
        connect(trusted, password: password, remember: remember)
    }

    private func report(_ result: ServerTest.Result, profile: ServerProfile) {
        let alert = NSAlert()
        alert.messageText = profile.name
        alert.informativeText = result.error == Int(CE_REMOTE_NOT_FOUND) && result.connected
            ? localized("The remote path does not exist")
            : cause(result.error, detail: result.detail, connected: result.connected)
        alert.runModal()
    }

    func cause(_ error: Int, detail: String, connected: Bool) -> String {
        switch error {
        case Int(CE_REMOTE_CHANGED_HOST): return localized("The server key is not the accepted one")
        case Int(CE_REMOTE_CERTIFICATE): return localized("The server certificate is not valid")
        case Int(CE_REMOTE_NETWORK): return localized("The server was not found or does not respond")
        case Int(CE_REMOTE_ENCRYPTION): return localized("The server does not accept encryption")
        case Int(CE_REMOTE_NOT_FOUND) where connected: return localized("The folder does not exist")
        case Int(CE_REMOTE_DENIED) where connected: return localized("No permission to open the folder")
        default: return localized("Could not connect: %@", detail)
        }
    }

    /// Los fallos de una carpeta ya conectada salen en un aviso, con la opción de repetir.
    private func failed(_ folder: String, error: Int, detail: String, in tree: RemoteTree) {
        let alert = NSAlert()
        alert.messageText = localized("Could not open the folder")
        alert.informativeText = folder + "\n\n" + cause(error, detail: detail, connected: true)
        alert.addButton(withTitle: localized("Retry"))
        alert.addButton(withTitle: localized("Cancel"))
        if alert.runModal() == .alertFirstButtonReturn { tree.retry(folder) }
    }
}

/// El aviso de una clave SFTP que ya no es la aceptada. Cancelar es el botón por omisión y va primero; la segunda
/// respuesta acepta la nueva.
enum HostKeyAlert {
    static func make(_ profile: ServerProfile, offered: String) -> NSAlert {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = localized("The key of “%@” changed", profile.host)
        alert.informativeText = localized("The hosting may have reinstalled the server, or someone may be impersonating it. Accept it only if your hosting confirms the change.\n\nBefore:\n%@\n\nNow:\n%@", profile.fingerprint, offered)
        alert.addButton(withTitle: localized("Cancel"))
        alert.addButton(withTitle: localized("Accept the New One"))
        return alert
    }

    /// El botón por omisión ya tiene Intro y AppKit no le asigna además Escape. Quien llama quita el observador al
    /// cerrarse el aviso.
    static func escapeCancels(_ alert: NSAlert) -> Any {
        NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak alert] event in
            guard let alert = alert, event.keyCode == 53, event.window === alert.window else { return event }
            alert.buttons[0].performClick(nil)
            return nil
        } as Any
    }
}
