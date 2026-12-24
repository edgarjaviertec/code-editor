import Foundation

/// Un servidor guardado, tal como lo ve la interfaz.
struct ServerProfile {
    var id = ""
    var name = ""
    var kind = Int(CE_SFTP)
    var host = ""
    /// 0: el del protocolo.
    var port = 0
    var user = ""
    var path = ""
    var fingerprint = ""
    var passive = true
    var remember = true

    static func defaultPort(_ kind: Int) -> Int { Int(ce_server_default_port(Int32(kind))) }

    fileprivate init(_ c: CEServerProfile) {
        id = String(cString: c.id)
        name = String(cString: c.name)
        kind = Int(c.protocol)
        host = String(cString: c.host)
        port = Int(c.port)
        user = String(cString: c.user)
        path = String(cString: c.path)
        fingerprint = String(cString: c.fingerprint)
        passive = c.passive != 0
        remember = c.remember != 0
    }

    init() {}

    /// La versión en C solo vale dentro de «body».
    fileprivate func withC<T>(_ body: (UnsafePointer<CEServerProfile>) -> T) -> T {
        let strings = [id, name, host, user, path, fingerprint].map { (text: String) in strdup(text)! }
        defer { strings.forEach { free($0) } }
        var c = CEServerProfile(id: strings[0], name: strings[1], protocol: Int32(kind), host: strings[2],
                                port: Int32(clamping: port), user: strings[3], path: strings[4],
                                fingerprint: strings[5], passive: passive ? 1 : 0, remember: remember ? 1 : 0)
        return body(&c)
    }

    /// CE_PROFILE_OK o el campo que impide guardarlo.
    var problem: Int { withC { Int(ce_server_problem($0)) } }
}

/// Los perfiles y sus contraseñas. Se crea al abrir la ventana, no al arrancar.
final class ServerStore {
    private let handle: OpaquePointer

    init?() {
        let identifier = Bundle.main.bundleIdentifier ?? "code-editor"
        let folder = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent(identifier, isDirectory: true)
        guard let handle = ce_servers_open(folder.appendingPathComponent("servers.ini").path,
                                           folder.appendingPathComponent("passwords").path)
        else { return nil }
        self.handle = handle
    }

    deinit { ce_servers_free(handle) }

    var isReadable: Bool { ce_servers_readable(handle) != 0 }

    var profiles: [ServerProfile] {
        (0..<ce_servers_count(handle)).compactMap { index in
            var c = CEServerProfile()
            return ce_servers_get(handle, index, &c) != 0 ? ServerProfile(c) : nil
        }
    }

    func password(_ id: String) -> String? {
        ce_servers_password(handle, id).map { String(cString: $0) }
    }

    /// El código es CE_SAVE_…; el identificador vale también si solo falló la contraseña.
    /// Con nil no toca la contraseña guardada.
    func save(_ profile: ServerProfile, password: String?) -> (code: Int, id: String) {
        var id = [CChar](repeating: 0, count: 64)
        let code = profile.withC { c in
            id.withUnsafeMutableBufferPointer { out in
                if let password = password {
                    return ce_servers_save(handle, c, password, out.baseAddress, Int32(out.count))
                }
                return ce_servers_save(handle, c, nil, out.baseAddress, Int32(out.count))
            }
        }
        return (Int(code), String(cString: id))
    }

    func remove(_ id: String) -> Bool { ce_servers_remove(handle, id) != 0 }
}

/// Una prueba de conexión en un hilo aparte.
final class ServerTest {
    struct Result {
        let error: Int
        let connected: Bool
        let fingerprint: String
        let detail: String
    }

    private let handle: OpaquePointer

    init?(_ profile: ServerProfile, password: String) {
        guard let handle = profile.withC({ ce_server_test_new($0, password) }) else { return nil }
        self.handle = handle
    }

    deinit { ce_server_test_free(handle) }

    /// «done» llega al hilo principal, también si se canceló.
    func run(_ done: @escaping (Result) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async { [self] in
            let error = Int(ce_server_test_run(handle))
            let result = Result(error: error, connected: ce_server_test_connected(handle) != 0,
                                fingerprint: String(cString: ce_server_test_fingerprint(handle)),
                                detail: String(cString: ce_server_test_detail(handle)))
            DispatchQueue.main.async { done(result) }
        }
    }

    func cancel() { ce_server_test_cancel(handle) }
}
