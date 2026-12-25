import Foundation

struct ProjectRow {
    let id: UInt64
    let path: Data
    let depth: Int
    let expanded: Bool
    let directory: Bool
    /// Desplegada, ya leída y sin nada dentro.
    let empty: Bool
    /// Vacío salvo que fallara la última lectura de la carpeta.
    let error: String

    var url: URL {
        path.withUnsafeBytes { buffer in
            var bytes = buffer.bindMemory(to: CChar.self).map { $0 }
            bytes.append(0)
            return URL(fileURLWithFileSystemRepresentation: bytes, isDirectory: directory, relativeTo: nil)
        }
    }
    var name: String { url.lastPathComponent }
}

/// El listado puede sobrevivir a su árbol: se libera aunque nadie lo recoja.
private final class Listing {
    let handle: OpaquePointer?

    init(path: Data) {
        var out: OpaquePointer?
        path.withUnsafeBytes { buffer in
            _ = ce_read_children(CEBytes(data: buffer.bindMemory(to: UInt8.self).baseAddress, size: buffer.count), &out)
        }
        handle = out
    }

    deinit {
        ce_listing_destroy(handle)
    }
}

/// Las carpetas de una ventana lógica. Úsese desde el hilo principal.
final class ProjectWorkspace {
    private let handle: OpaquePointer
    private(set) var rows: [ProjectRow] = []
    /// Las comparten las pestañas de la ventana.
    var isSidebarVisible = false
    var scrollOffset: CGFloat = 0
    var sidebarWidth: CGFloat = 220
    /// La carpeta señalada en la barra lateral, si fue lo último que se usó: ahí empieza «Buscar en archivos».
    var sidebarFolder: String?
    var onChange: (() -> Void)?

    init() {
        guard let handle = ce_workspace_create() else { fatalError("Sin memoria para el proyecto") }
        self.handle = handle
    }

    deinit {
        ce_workspace_destroy(handle)
    }

    var hasRoots: Bool { !rows.isEmpty }
    private var indexer: FileIndexer?
    /// La última búsqueda en archivos de la ventana: la consulta y la fila en que se dejó.
    var lastSearch: (query: String, url: URL?, line: Int)?
    var searchOptions = ContentOptions()
    var firstRootPath: String { rows.first { $0.depth == 0 }.map { String(decoding: $0.path, as: UTF8.self) } ?? "" }
    var rootCount: Int { rows.filter { $0.depth == 0 }.count }
    var rootPaths: [String] { rows.filter { $0.depth == 0 }.map { String(decoding: $0.path, as: UTF8.self) } }
    private weak var engine: Engine?

    /// El motor de los documentos, para buscar en lo que aún no se ha guardado.
    func attach(_ engine: Engine) { self.engine = engine }

    func contentSearch(for query: String, options: ContentOptions) -> ContentSearch? {
        engine?.makeSearch(workspace: handle, query: query, options: options).map(ContentSearch.init(handle:))
    }

    /// Las máscaras («*.php») de los archivos de «directory», o de las raíces si está vacío.
    func extensions(in directory: String, done: @escaping ([String]) -> Void) {
        let path = Array(directory.utf8)
        guard let job = path.withUnsafeBufferPointer({
            ce_extensions_create(handle, CEBytes(data: $0.baseAddress, size: $0.count))
        }) else { return done([]) }
        DispatchQueue.global(qos: .utility).async {
            let list = ce_extensions_run(job)
            let text = String(decoding: UnsafeBufferPointer(start: list.data, count: list.size), as: UTF8.self)
            ce_extensions_destroy(job)
            DispatchQueue.main.async { done(text.split(separator: "\n").map(String.init)) }
        }
    }

    /// Cambia cuando se agregan o quitan raíces o se refresca una rama.
    var revision: UInt64 { ce_workspace_revision(handle) }

    /// El índice de nombres de la ventana: se reutiliza mientras las raíces sigan vigentes.
    func fileIndexer() -> FileIndexer? {
        if let current = indexer, current.revision == revision { return current }
        indexer?.pause()
        indexer = FileIndexer(workspace: handle, revision: revision)
        return indexer
    }

    func addRoot(_ url: URL) throws {
        var root: UInt64 = 0
        let code = url.withUnsafeFileSystemRepresentation { path -> Int32 in
            guard let path = path else { return Int32(CE_INVALID_ARGUMENT) }
            return path.withMemoryRebound(to: UInt8.self, capacity: strlen(path)) { bytes in
                ce_add_root(handle, CEBytes(data: bytes, size: strlen(path)), &root)
            }
        }
        guard code == Int32(CE_OK) || code == Int32(CE_NO_CHANGE) else {
            throw EngineError(code: code, message: localized("Could not add the folder"))
        }
        // La carpeta recién agregada se muestra contraída.
        changed()
    }

    func removeRoot(_ root: UInt64) {
        if ce_remove_root(handle, root) == Int32(CE_OK) { changed() }
    }

    /// Abre o cierra una carpeta. Si la fila es un archivo, devuelve su ruta.
    func activate(_ node: UInt64) -> URL? {
        guard let row = rows.first(where: { $0.id == node }) else { return nil }
        guard row.directory else { return row.url }
        // Activar una carpeta que falló reintenta la lectura.
        if row.expanded && row.error.isEmpty {
            ce_collapse(handle, node)
            changed()
        } else {
            expand(row)
        }
        return nil
    }

    func refresh(_ node: UInt64) {
        guard ce_refresh(handle, node) == Int32(CE_OK) else { return }
        changed()
        if let row = rows.first(where: { $0.id == node }), row.expanded { expand(row) }
    }

    private func expand(_ row: ProjectRow) {
        var generation: UInt64 = 0
        let code = ce_expand(handle, row.id, &generation)
        changed()
        guard code == Int32(CE_OK) else { return }
        // A la cola solo viaja una copia de la ruta, nunca el árbol.
        let node = row.id, path = row.path
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let listing = Listing(path: path)
            DispatchQueue.main.async {
                guard let self = self, let result = listing.handle,
                      ce_accept(self.handle, node, generation, result) == Int32(CE_OK) else { return }
                self.changed()
            }
        }
    }

    private func changed() {
        reload()
        onChange?()
    }

    private func reload() {
        var count = 0
        ce_rows(handle, nil, 0, &count)
        var raw = [CERow](repeating: CERow(), count: count)
        raw.withUnsafeMutableBufferPointer { buffer in
            _ = ce_rows(handle, buffer.baseAddress, buffer.count, &count)
        }
        // Los punteros son prestados: se copian antes de volver a tocar el árbol.
        rows = raw.map { row in
            ProjectRow(id: row.id, path: Data(bytes: row.path.data, count: row.path.size),
                       depth: Int(row.depth), expanded: row.expanded != 0, directory: row.directory != 0,
                       empty: row.empty != 0, error: row.error.size == 0 ? "" : String(
                           decoding: UnsafeBufferPointer(start: row.error.data, count: row.error.size), as: UTF8.self))
        }
    }

    /// Reparte las ventanas lógicas entre los grupos de pestañas, que AppKit reordena sin
    /// avisar. Devuelve una por grupo, o nil si el grupo estrena una.
    static func assignWindows(_ groups: [(owners: [UInt64], isKey: Bool)],
                              hasRoots: (UInt64) -> Bool) -> [UInt64?] {
        struct Claim { let group: Int; let owner: UInt64; let count: Int; let roots: Bool; let isKey: Bool }
        var claims: [Claim] = []
        for (index, group) in groups.enumerated() {
            for owner in Set(group.owners) {
                claims.append(Claim(group: index, owner: owner, count: group.owners.filter { $0 == owner }.count,
                                    roots: hasRoots(owner), isKey: group.isKey))
            }
        }
        // Gana quien conserva un proyecto, luego quien tiene más pestañas y, en empate,
        // la que no es clave: la pestaña que se separa pasa a serlo.
        claims.sort { a, b in
            if a.roots != b.roots { return a.roots }
            if a.count != b.count { return a.count > b.count }
            if a.isKey != b.isKey { return !a.isKey }
            return (a.owner, a.group) < (b.owner, b.group)
        }
        var result = [UInt64?](repeating: nil, count: groups.count)
        var used: Set<UInt64> = []
        for claim in claims where result[claim.group] == nil && !used.contains(claim.owner) {
            result[claim.group] = claim.owner
            used.insert(claim.owner)
        }
        return result
    }
}
