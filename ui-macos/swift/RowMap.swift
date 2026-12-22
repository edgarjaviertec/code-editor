import Foundation

/// Las filas visibles de una pestaña con ajuste de línea: el CERows del motor.
final class RowMap {
    private let rows: OpaquePointer

    init() {
        rows = ce_rows_create()
    }

    deinit { ce_rows_destroy(rows) }

    /// Olvida las medidas, al cambiar el ancho, la fuente o las tabulaciones.
    func reset() { ce_rows_reset(rows) }
    func sync(_ engine: Engine, document: UInt64) { engine.sync(rows, document: document) }
    var count: Int { Int(ce_rows_count(rows)) }
    func measured(_ line: Int) -> Bool { ce_rows_measured(rows, Int32(line)) != 0 }
    func set(_ line: Int, rows count: Int) { ce_rows_set(rows, Int32(line), Int32(count)) }
    func first(_ line: Int) -> Int { Int(ce_rows_first(rows, Int32(line))) }

    func at(_ row: Int) -> (line: Int, index: Int) {
        var line: Int32 = 0
        var index: Int32 = 0
        ce_rows_at(rows, Int32(row), &line, &index)
        return (Int(line), Int(index))
    }

    /// Las columnas donde empieza cada fila; «fit» dice hasta dónde cabe la que empieza en «from».
    static func columns(_ line: String, fit: (Int) -> Int) -> [Int] {
        var utf8 = Array(line.utf8)
        var columns = [Int32](repeating: 0, count: utf8.count + 1)
        let found = withoutActuallyEscaping(fit) { fit -> Int32 in
            var closure = fit
            return withUnsafeMutablePointer(to: &closure) { context in
                utf8.withUnsafeMutableBufferPointer { bytes in
                    ce_wrap_columns(CEBytes(data: bytes.baseAddress, size: bytes.count), { context, from in
                        Int32(context!.assumingMemoryBound(to: ((Int) -> Int).self).pointee(Int(from)))
                    }, context, &columns, Int32(columns.count))
                }
            }
        }
        return columns.prefix(Int(found)).map { Int($0) }
    }
}
