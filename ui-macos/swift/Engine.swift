struct EngineError: Error {
    let code: Int32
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

    func line(_ index: Int, in document: UInt64) throws -> String {
        guard let line = Int32(exactly: index) else { throw EngineError(code: Int32(CE_NOT_FOUND)) }
        var bytes = CEBytes(data: nil, size: 0)
        let code = ce_line(handle, document, line, &bytes)
        guard code == Int32(CE_OK) else { throw EngineError(code: code) }
        // Se copia ya: los bytes son prestados del motor.
        return String(decoding: UnsafeBufferPointer(start: bytes.data, count: bytes.size), as: UTF8.self)
    }
}
