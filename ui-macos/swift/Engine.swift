import Foundation

struct EngineError: LocalizedError {
    let code: Int32
    var message = ""
    var errorDescription: String? { message.isEmpty ? "Error del motor (\(code))" : message }
}

/// Un trabajo de archivo. perform() puede ir en otro hilo: no toca el motor.
final class FileJob {
    fileprivate let handle: OpaquePointer

    fileprivate init(_ handle: OpaquePointer) {
        self.handle = handle
    }

    deinit {
        ce_file_job_destroy(handle)
    }

    func perform() {
        // El resultado, también el fallo, se recoge al terminar.
        ce_perform_file_job(handle)
    }
}

/// Dueña del puntero opaco del motor. Úsese solo desde el hilo principal.
final class Engine {
    private let handle: OpaquePointer

    static var version: String { String(cString: ce_version()) }

    init() throws {
        guard let handle = ce_create() else { throw EngineError(code: Int32(CE_FAILURE)) }
        self.handle = handle
    }

    deinit {
        ce_destroy(handle)
    }

    func newDocument(_ text: String) throws -> UInt64 {
        var id: CEDocument = 0
        let code = Array(text.utf8).withUnsafeBufferPointer { buffer in
            ce_new_document(handle, CEBytes(data: buffer.baseAddress, size: buffer.count), &id)
        }
        guard code == Int32(CE_OK) else { throw EngineError(code: code) }
        return id
    }

    /// Las órdenes de edición devuelven false si no había nada que hacer.
    func insert(_ text: String, in document: UInt64) throws -> Bool {
        try changed(Array(text.utf8).withUnsafeBufferPointer { buffer in
            ce_insert(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count))
        })
    }

    func erase(backward: Bool, word: Bool, in document: UInt64) throws -> Bool {
        try changed(ce_erase(handle, document, backward ? 1 : 0, word ? 1 : 0))
    }

    func undo(in document: UInt64) throws -> Bool {
        try changed(ce_undo(handle, document))
    }

    func redo(in document: UInt64) throws -> Bool {
        try changed(ce_redo(handle, document))
    }

    func revision(of document: UInt64) throws -> UInt64 {
        var revision: UInt64 = 0
        let code = ce_revision(handle, document, &revision)
        guard code == Int32(CE_OK) else { throw EngineError(code: code) }
        return revision
    }

    private func changed(_ code: Int32) throws -> Bool {
        if code == Int32(CE_OK) { return true }
        if code == Int32(CE_NO_CHANGE) { return false }
        throw EngineError(code: code)
    }

    func open(_ url: URL) throws -> UInt64 {
        var id: CEDocument = 0
        try check(withPath(url) { ce_open(handle, $0, &id) })
        return id
    }

    /// Con «overwrite» pisa lo que haya: solo tras confirmarlo el usuario.
    func save(_ document: UInt64, to url: URL, overwrite: Bool = false) throws {
        try check(withPath(url) { path in
            overwrite ? ce_save_overwrite(handle, document, path) : ce_save_as(handle, document, path)
        })
    }

    func save(_ document: UInt64) throws {
        try check(ce_save(handle, document))
    }

    func close(_ document: UInt64, discard: Bool) throws {
        try check(ce_close(handle, document, discard ? 1 : 0))
    }

    func isModified(_ document: UInt64) throws -> Bool {
        var modified: Int32 = 0
        try check(ce_modified(handle, document, &modified))
        return modified != 0
    }

    func path(of document: UInt64) throws -> String {
        var bytes = CEBytes(data: nil, size: 0)
        try check(ce_path(handle, document, &bytes))
        return string(bytes)
    }

    private func check(_ code: Int32) throws {
        guard code != Int32(CE_OK) else { return }
        var bytes = CEBytes(data: nil, size: 0)
        ce_error_message(handle, &bytes)
        throw EngineError(code: code, message: string(bytes))
    }

    /// Los bytes de la ruta tal como los entiende el sistema de archivos.
    private func withPath(_ url: URL, _ body: (CEBytes) -> Int32) -> Int32 {
        url.withUnsafeFileSystemRepresentation { path in
            guard let path = path else { return Int32(CE_INVALID_ARGUMENT) }
            let size = strlen(path)
            return path.withMemoryRebound(to: UInt8.self, capacity: size) {
                body(CEBytes(data: $0, size: size))
            }
        }
    }

    private func string(_ bytes: CEBytes) -> String {
        String(decoding: UnsafeBufferPointer(start: bytes.data, count: bytes.size), as: UTF8.self)
    }

    func prepareOpen(_ url: URL) throws -> FileJob {
        var job: OpaquePointer?
        try check(withPath(url) { ce_prepare_open(handle, $0, &job) })
        guard let prepared = job else { throw EngineError(code: Int32(CE_FAILURE)) }
        return FileJob(prepared)
    }

    func prepareSave(_ document: UInt64, to url: URL, overwrite: Bool) throws -> FileJob {
        var job: OpaquePointer?
        try check(withPath(url) { ce_prepare_save(handle, document, $0, overwrite ? 1 : 0, &job) })
        guard let prepared = job else { throw EngineError(code: Int32(CE_FAILURE)) }
        return FileJob(prepared)
    }

    func finish(_ job: FileJob) throws -> UInt64 {
        var id: CEDocument = 0
        try check(ce_finish_file_job(handle, job.handle, &id))
        return id
    }

    func tabOwner(_ document: UInt64) -> UInt64? {
        var window: UInt64 = 0
        return ce_tab_owner(handle, document, &window) == Int32(CE_OK) ? window : nil
    }

    /// Añade la pestaña si no tenía ventana y la deja en su posición.
    func placeTab(_ document: UInt64, window: UInt64, at index: Int) {
        ce_tab_attach(handle, window, document)
        ce_tab_move(handle, document, window, index)
    }

    func line(_ index: Int, in document: UInt64) throws -> String {
        guard let line = Int32(exactly: index) else { throw EngineError(code: Int32(CE_NOT_FOUND)) }
        var bytes = CEBytes(data: nil, size: 0)
        let code = ce_line(handle, document, line, &bytes)
        guard code == Int32(CE_OK) else { throw EngineError(code: code) }
        // Se copia ya: los bytes son prestados del motor.
        return String(decoding: UnsafeBufferPointer(start: bytes.data, count: bytes.size), as: UTF8.self)
    }
}
