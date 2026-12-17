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

    func line(_ index: Int, in document: UInt64) throws -> String {
        guard let line = Int32(exactly: index) else { throw EngineError(code: Int32(CE_NOT_FOUND)) }
        var bytes = CEBytes(data: nil, size: 0)
        let code = ce_line(handle, document, line, &bytes)
        guard code == Int32(CE_OK) else { throw EngineError(code: code) }
        // Se copia ya: los bytes son prestados del motor.
        return String(decoding: UnsafeBufferPointer(start: bytes.data, count: bytes.size), as: UTF8.self)
    }
}
