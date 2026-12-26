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

    fileprivate let handle: OpaquePointer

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

/// El árbol de una conexión: lo que hay desplegado y las lecturas en curso.
final class RemoteTree {
    struct Row {
        let kind: Int
        let path: String
        let name: String
        let depth: Int
        let expanded: Bool
    }

    /// El nombre del perfil.
    let name: String
    var onChange: (() -> Void)?
    /// La carpeta que no se pudo leer y por qué.
    var onFailure: ((_ folder: String, _ error: Int, _ detail: String) -> Void)?
    private let handle: OpaquePointer

    /// Con la conexión de una prueba que salió bien.
    init?(_ test: ServerTest, name: String) {
        guard let handle = ce_remote_tree_new(test.handle) else { return nil }
        self.handle = handle
        self.name = name
    }

    private init(_ handle: OpaquePointer, name: String) {
        self.handle = handle
        self.name = name
    }

    deinit { ce_remote_tree_free(handle) }

    /// La misma conexión vista desde «folder», sin tocar lo desplegado aquí.
    func branch(_ folder: String) -> RemoteTree? {
        guard let handle = ce_remote_tree_branch(self.handle, folder) else { return nil }
        let branch = RemoteTree(handle, name: name)
        if ce_remote_tree_listed(handle, folder) == 0 { branch.load(folder) }
        return branch
    }

    /// La copia local de un archivo de esta conexión.
    func file(_ path: String, local: String) -> RemoteFile? {
        ce_remote_file_new(handle, path, local).map { RemoteFile($0, path: path, local: local) }
    }

    /// Un lote con su propia conexión a este servidor.
    func transfer(upload: Bool) -> RemoteTransfer? {
        ce_remote_transfer_new(handle, upload ? 1 : 0).map { RemoteTransfer($0, upload: upload) }
    }

    /// Bloquea en «queue» y responde en el hilo principal.
    func perform(_ kind: Int, _ path: String, _ target: String, on queue: DispatchQueue,
                 done: @escaping (_ error: Int, _ detail: String) -> Void) {
        guard let operation = ce_remote_operation_new(handle, Int32(kind), path, target) else { return }
        queue.async {
            let error = Int(ce_remote_operation_run(operation))
            DispatchQueue.main.async {
                done(error, String(cString: ce_remote_operation_detail(operation)))
                ce_remote_operation_free(operation)
            }
        }
    }

    /// Antes de subir: puede que se haya vuelto a conectar.
    func attach(_ file: RemoteFile) { ce_remote_file_attach(file.handle, handle) }

    var root: String { String(cString: ce_remote_tree_root(handle)) }
    var isRefreshing: Bool { ce_remote_tree_refreshing(handle) != 0 }

    var rows: [Row] {
        (0..<ce_remote_tree_count(handle)).compactMap { index in
            var row = CERemoteRow()
            guard ce_remote_tree_get(handle, index, &row) != 0 else { return nil }
            return Row(kind: Int(row.kind), path: String(cString: row.path), name: String(cString: row.name),
                       depth: Int(row.depth), expanded: row.expanded != 0)
        }
    }

    func toggle(_ path: String) {
        if ce_remote_tree_toggle(handle, path) != 0 { load(path) } else { onChange?() }
    }

    func refresh(_ folder: String? = nil) { load(folder ?? root) }

    /// Tras un fallo: una carpeta que quedó sin desplegar se despliega otra vez.
    func retry(_ folder: String) {
        if folder != root, ce_remote_tree_expanded(handle, folder) == 0 { toggle(folder) } else { load(folder) }
    }

    private func load(_ folder: String) {
        guard let load = ce_remote_load_new(handle, folder) else { return }
        onChange?()
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let error = Int(ce_remote_load_run(load))
            DispatchQueue.main.async {
                defer { ce_remote_load_free(load) }
                // Desconectada mientras leía: no hay dónde ponerlo.
                guard let self = self else { return }
                ce_remote_load_apply(load, self.handle)
                self.onChange?()
                if error != Int(CE_REMOTE_OK), error != Int(CE_REMOTE_CANCELLED) {
                    self.onFailure?(folder, error, String(cString: ce_remote_load_detail(load)))
                }
            }
        }
    }
}

/// Un archivo remoto abierto. «fetch» y «publish» bloquean: van fuera del hilo principal y de uno en uno.
final class RemoteFile {
    fileprivate let handle: OpaquePointer
    let path: String
    let local: String

    fileprivate init(_ handle: OpaquePointer, path: String, local: String) {
        self.handle = handle
        self.path = path
        self.local = local
    }

    deinit { ce_remote_file_free(handle) }

    var detail: String { String(cString: ce_remote_file_detail(handle)) }
    func fetch() -> Int { Int(ce_remote_file_fetch(handle)) }
    func snapshot() -> Int { Int(ce_remote_file_snapshot(handle)) }

    /// «state» es distinto de CE_FILE_UNCHANGED cuando no se subió nada.
    func publish(overwrite: Bool) -> (error: Int, state: Int) {
        var state: Int32 = 0
        let error = ce_remote_file_publish(handle, overwrite ? 1 : 0, &state)
        return (Int(error), Int(state))
    }
}

/// Un lote de archivos. «check» y «copy» bloquean: van fuera del hilo principal y de uno en uno.
final class RemoteTransfer {
    enum Resolution { case replace, skip }

    private let handle: OpaquePointer
    let upload: Bool
    /// Lo elegido «para todos los conflictos de esta transferencia».
    var remembered: Resolution?

    fileprivate init(_ handle: OpaquePointer, upload: Bool) {
        self.handle = handle
        self.upload = upload
    }

    deinit { ce_remote_transfer_free(handle) }

    func add(local: String, remote: String) { ce_remote_transfer_add(handle, local, remote) }
    var count: Int { Int(ce_remote_transfer_count(handle)) }
    var index: Int { Int(ce_remote_transfer_index(handle)) }
    func next(failed: Bool = false) { ce_remote_transfer_next(handle, failed ? 1 : 0) }
    var hasMore: Bool { ce_remote_transfer_has_more(handle) != 0 }
    var shownCount: Int { Int(ce_remote_transfer_shown_count(handle)) }
    var shownIndex: Int { Int(ce_remote_transfer_shown_index(handle)) }
    /// Bloquea. Después hay que llamar a `apply` en el hilo principal.
    func scan() -> Int { Int(ce_remote_transfer_scan(handle)) }
    func apply() { ce_remote_transfer_apply(handle) }
    var hasFolders: Bool { ce_remote_transfer_has_folders(handle) != 0 }
    var skipped: [String] {
        (0..<ce_remote_transfer_skipped_count(handle)).map { String(cString: ce_remote_transfer_skipped(handle, $0)) }
    }
    var missing: [String] {
        (0..<ce_remote_transfer_missing_count(handle)).map { String(cString: ce_remote_transfer_missing(handle, $0)) }
    }
    var local: String { ce_remote_transfer_local(handle).map { String(cString: $0) } ?? "" }
    var remote: String { ce_remote_transfer_remote(handle).map { String(cString: $0) } ?? "" }
    var detail: String { String(cString: ce_remote_transfer_detail(handle)) }

    func check() -> (error: Int, source: CEFileInfo, destination: CEFileInfo) {
        var source = CEFileInfo()
        var destination = CEFileInfo()
        let error = ce_remote_transfer_check(handle, &source, &destination)
        return (Int(error), source, destination)
    }

    func copy() -> Int { Int(ce_remote_transfer_copy(handle)) }
    func cancel() { ce_remote_transfer_cancel(handle) }

    var progress: (done: UInt64, total: UInt64) {
        var done: UInt64 = 0
        var total: UInt64 = 0
        ce_remote_transfer_progress(handle, &done, &total)
        return (done, total)
    }
}
