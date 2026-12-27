import Foundation

struct EngineError: LocalizedError {
    let code: Int32
    var message = ""
    /// Uno de `CE_FILE_*`: las causas propias se traducen; las del sistema llegan ya redactadas en `message`.
    var fileError = Int32(CE_FILE_NO_ERROR)
    var errorDescription: String? {
        if let own = fileErrorDescription { return own }
        return message.isEmpty ? localized("Engine error (%d)", code) : message
    }

    private var fileErrorDescription: String? {
        switch Int(fileError) {
        case CE_FILE_NOT_REGULAR: return localized("Not a regular file")
        case CE_FILE_BINARY: return localized("The file appears to be binary")
        case CE_FILE_INVALID_UTF8: return localized("The file is not valid UTF-8")
        case CE_FILE_MIXED_LINE_ENDINGS: return localized("The file mixes LF and CRLF line endings")
        case CE_FILE_CONFLICT: return localized("The file changed on disk or already exists")
        case CE_FILE_ALREADY_OPEN: return localized("The destination is already open in another document")
        case CE_FILE_NO_PATH: return localized("The document has no path yet")
        case CE_FILE_UNDECODABLE: return localized("The file is not valid in that encoding")
        case CE_FILE_UNENCODABLE: return localized("Some characters cannot be represented in the chosen encoding")
        case CE_FILE_UNSAVED: return localized("The document has unsaved changes")
        default: return nil
        }
    }
}

/// Un trabajo de archivo. perform() puede ir en otro hilo: no toca el motor.
/// Los valores de CEWrapStatus.
enum WrapStatus: Int32 {
    case ok, invalid, unavailable
}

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

/// Un conteo de coincidencias en segundo plano. perform() y cancel() sirven desde cualquier hilo.
final class CountJob {
    fileprivate let handle: OpaquePointer

    fileprivate init(_ handle: OpaquePointer) {
        self.handle = handle
    }

    deinit {
        ce_count_job_destroy(handle)
    }

    func perform() { ce_perform_count_job(handle) }
    func cancel() { ce_cancel_count_job(handle) }
    /// El lugar de la selección entre las coincidencias, desde 1; 0 si no era una.
    var position: Int { Int(ce_count_job_position(handle)) }
}

/// Línea desde cero y columna en bytes UTF-8.
struct TextPosition: Equatable, Comparable {
    var line: Int
    var column: Int

    static func < (a: TextPosition, b: TextPosition) -> Bool {
        (a.line, a.column) < (b.line, b.column)
    }

    fileprivate var c: CEPosition { CEPosition(line: Int32(line), column: Int32(column)) }

    fileprivate init(_ position: CEPosition) {
        self.init(line: Int(position.line), column: Int(position.column))
    }

    init(line: Int, column: Int) {
        self.line = line
        self.column = column
    }
}

struct TextSelection: Equatable {
    var anchor: TextPosition
    var cursor: TextPosition

    var start: TextPosition { min(anchor, cursor) }
    var end: TextPosition { max(anchor, cursor) }
    var isEmpty: Bool { anchor == cursor }

    init(anchor: TextPosition, cursor: TextPosition) {
        self.anchor = anchor
        self.cursor = cursor
    }

    init(_ position: TextPosition) {
        self.init(anchor: position, cursor: position)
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
    @discardableResult
    func insert(_ text: String, in document: UInt64) throws -> Bool {
        try changed(Array(text.utf8).withUnsafeBufferPointer { buffer in
            ce_insert(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count))
        })
    }

    /// Como «insert», para lo que escribe una tecla: empareja paréntesis y comillas.
    @discardableResult
    func type(_ text: String, in document: UInt64) throws -> Bool {
        try changed(Array(text.utf8).withUnsafeBufferPointer { buffer in
            ce_type_text(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count))
        })
    }

    @discardableResult
    func erase(backward: Bool, word: Bool, in document: UInt64) throws -> Bool {
        try changed(ce_erase(handle, document, backward ? 1 : 0, word ? 1 : 0))
    }

    @discardableResult
    func undo(in document: UInt64) throws -> Bool {
        try changed(ce_undo(handle, document))
    }

    @discardableResult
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

    /// Cómo se guarda el documento y su lenguaje de resaltado: "", "c", "cpp", "html", "css", "js", "json" o "php".
    /// Cómo termina cada línea en el archivo; en memoria el texto siempre usa LF.
    enum LineEnding: Int, CaseIterable {
        case lf = 0, crlf, cr

        /// Como se ve en la barra de estado.
        var shortName: String { ["LF", "CRLF", "CR"][rawValue] }
        /// Como se ve en el menú, con los mismos nombres que text-editor.
        var label: String { ["Unix (LF)", "Windows (CRLF)", "Classic Mac (CR)"][rawValue] }
    }

    struct DocumentInfo: Equatable {
        var bom: Bool
        var lineEnding: LineEnding
        var language: String
        /// Un identificador de `Encoding.all`: "UTF-8", "WINDOWS-1252"…
        var encoding: String
    }

    /// Una codificación que el motor sabe leer y escribir.
    struct Encoding: Equatable {
        let id: String
        let label: String
        let shortName: String
        /// Solo UTF-8 y UTF-16 admiten marca de orden de bytes.
        var supportsBom: Bool { id.hasPrefix("UTF-") }
    }

    /// Las siete, en orden de menú.
    lazy var encodings: [Encoding] = (0..<ce_encoding_count()).compactMap { index in
        var value = CEEncodingInfo()
        guard ce_encoding_at(index, &value) == Int32(CE_OK) else { return nil }
        return Encoding(id: string(value.id), label: string(value.label), shortName: string(value.short_name))
    }

    func info(of document: UInt64) throws -> DocumentInfo {
        var value = CEDocumentInfo()
        try check(ce_document_info(handle, document, &value))
        return DocumentInfo(bom: value.bom != 0, lineEnding: LineEnding(rawValue: Int(value.line_ending)) ?? .lf, language: string(value.language),
                            encoding: string(value.encoding))
    }

    /// Eligen cómo se guarda; dejan el documento modificado. false si ya valía eso.
    func setLineEnding(_ lineEnding: LineEnding, in document: UInt64) throws -> Bool {
        try changed(ce_set_line_ending(handle, document, Int32(lineEnding.rawValue)))
    }

    func setBom(_ bom: Bool, in document: UInt64) throws -> Bool {
        try changed(ce_set_bom(handle, document, bom ? 1 : 0))
    }

    /// "" (texto plano), "c", "cpp", "html", "css", "js", "json" o "php"; cualquier otro es texto plano.
    func setLanguage(_ language: String, in document: UInt64) throws -> Bool {
        var utf8 = Array(language.utf8)
        return try utf8.withUnsafeMutableBufferPointer { buffer in
            try changed(ce_set_language(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count)))
        }
    }

    /// La codificación con la que se guardará; deja el documento modificado. false si ya valía eso.
    func setEncoding(_ id: String, in document: UInt64) throws -> Bool {
        var utf8 = Array(id.utf8)
        return try utf8.withUnsafeMutableBufferPointer { buffer in
            try changed(ce_set_encoding(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count)))
        }
    }

    /// Vuelve a leer el archivo con esa codificación. Pide ruta y que no haya cambios sin guardar.
    /// Descarta los cambios sin guardar y vuelve a leer el archivo con su codificación.
    func reloadFromDisk(_ document: UInt64) throws {
        try check(ce_reload_from_disk(handle, document))
    }

    func reopen(_ document: UInt64, encoding id: String) throws {
        var utf8 = Array(id.utf8)
        try utf8.withUnsafeMutableBufferPointer { buffer in
            try check(ce_reopen_with_encoding(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count)))
        }
    }

    private func check(_ code: Int32) throws {
        guard code != Int32(CE_OK) else { return }
        var bytes = CEBytes(data: nil, size: 0)
        ce_error_message(handle, &bytes)
        throw EngineError(code: code, message: string(bytes), fileError: ce_file_error(handle))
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

    /// Para ce_search_create: copia las raíces y los documentos sin guardar.
    func makeSearch(workspace: OpaquePointer, query: String, options: ContentOptions) -> OpaquePointer? {
        let pattern = Array(query.utf8)
        let directory = Array((options.inDirectory ? options.directoryPath : "").utf8)
        let mask = Array(options.activeMask.utf8)
        return pattern.withUnsafeBufferPointer { pattern in
            directory.withUnsafeBufferPointer { directory in
                mask.withUnsafeBufferPointer { mask in
                    ce_search_create(workspace, handle, CEBytes(data: pattern.baseAddress, size: pattern.count),
                                     options.flags | UInt32(CE_SEARCH_PAUSE_AT_LIMIT),
                                     CEBytes(data: directory.baseAddress, size: directory.count),
                                     CEBytes(data: mask.baseAddress, size: mask.count))
                }
            }
        }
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

    /// Líneas copiadas desde el motor, para comprobar que solo se pide lo visible.
    private(set) var linesCopied = 0

    func lineCount(of document: UInt64) throws -> Int {
        var count: Int32 = 0
        try check(ce_line_count(handle, document, &count))
        return Int(count)
    }

    func lines(_ first: Int, count: Int, in document: UInt64) throws -> [String] {
        guard count > 0 else { return [] }
        var views = [CEBytes](repeating: CEBytes(data: nil, size: 0), count: count)
        try check(ce_lines(handle, document, Int32(first), count, &views))
        linesCopied += count
        return views.map(string)
    }

    func syntaxSpans(on line: Int, in document: UInt64) throws -> [CESpan] {
        var count = 0
        try check(ce_spans(handle, document, Int32(line), nil, 0, &count))
        guard count > 0 else { return [] }
        var spans = Array(repeating: CESpan(), count: count)
        let capacity = spans.count
        try check(ce_spans(handle, document, Int32(line), &spans, capacity, &count))
        return spans
    }

    /// Selecciones en orden de documento y el índice de la principal.
    func selections(of document: UInt64) throws -> (items: [TextSelection], primary: Int) {
        var count = 0
        var primary = 0
        try check(ce_selections(handle, document, nil, 0, &count, &primary))
        let zero = CEPosition(line: 0, column: 0)
        var all = [CESelection](repeating: CESelection(cursor: zero, anchor: zero), count: count)
        let capacity = all.count
        try check(ce_selections(handle, document, &all, capacity, &count, &primary))
        return (all.map { TextSelection(anchor: TextPosition($0.anchor), cursor: TextPosition($0.cursor)) }, primary)
    }

    func selection(of document: UInt64) throws -> TextSelection {
        let state = try selections(of: document)
        return state.items[state.primary]
    }

    func toggleCaret(_ at: TextPosition, in document: UInt64) throws -> Bool {
        try changed(ce_toggle_caret(handle, document, at.c))
    }

    func selectNext(in document: UInt64) throws -> Bool {
        try changed(ce_select_next(handle, document))
    }

    func keepPrimary(in document: UInt64) throws -> Bool {
        try changed(ce_keep_primary(handle, document))
    }

    /// Lo que pide «:línea:columna»: `status` es un CE_LINE_*, y la posición solo vale con CE_LINE_OK.
    func lineTarget(_ query: String, in document: UInt64) throws -> (status: Int, position: TextPosition) {
        var status: Int32 = 0
        var position = CEPosition(line: 0, column: 0)
        let code = Array(query.utf8).withUnsafeBufferPointer { bytes in
            ce_line_target(handle, document, CEBytes(data: bytes.baseAddress, size: bytes.count), &status, &position)
        }
        try check(code)
        return (Int(status), TextPosition(position))
    }

    /// La apertura y el cierre que toca el cursor principal, o nada.
    func highlightedPair(in document: UInt64) throws -> [TextSelection] {
        var found: Int32 = 0
        let zero = CEPosition(line: 0, column: 0)
        var ranges = [CERange](repeating: CERange(start: zero, end: zero), count: 2)
        try check(ce_highlighted_pair(handle, document, &found, &ranges))
        guard found != 0 else { return [] }
        return ranges.map { TextSelection(anchor: TextPosition($0.start), cursor: TextPosition($0.end)) }
    }

    func sync(_ rows: OpaquePointer, document: UInt64) {
        _ = ce_rows_sync(rows, handle, document)
    }

    // MARK: - Plegado

    func hasFolds(in document: UInt64) -> Bool { ce_has_folds(handle, document) != 0 }
    func viewStart(_ line: Int, in document: UInt64) -> Int { Int(ce_view_start(handle, document, Int32(line))) }
    /// 0 sin plegado, 1 se puede plegar, 2 plegado.
    func foldState(_ line: Int, in document: UInt64) -> Int { Int(ce_fold_state(handle, document, Int32(line))) }
    func isFolded(_ line: Int, in document: UInt64) -> Bool { ce_is_folded(handle, document, Int32(line)) != 0 }
    @discardableResult
    func toggleFold(_ line: Int, in document: UInt64) -> Bool { ce_toggle_fold(handle, document, Int32(line)) != 0 }
    func foldAtCursor(in document: UInt64) -> Bool { ce_fold_at_cursor(handle, document) != 0 }
    func unfoldAtCursor(in document: UInt64) -> Bool { ce_unfold_at_cursor(handle, document) != 0 }
    func unfold(_ anchor: TextPosition, in document: UInt64) {
        _ = ce_unfold(handle, document, CEPosition(line: Int32(anchor.line), column: Int32(anchor.column)))
    }
    func previewReveal(_ position: TextPosition, in document: UInt64) {
        ce_preview_reveal(handle, document, CEPosition(line: Int32(position.line), column: Int32(position.column)))
    }
    func endFoldPreview(in document: UInt64) { ce_end_fold_preview(handle, document) }
    func skipFold(_ position: TextPosition, forward: Bool, in document: UInt64) -> TextPosition {
        TextPosition(ce_skip_fold(handle, document,
                                  CEPosition(line: Int32(position.line), column: Int32(position.column)),
                                  forward ? 1 : 0))
    }

    /// Los trozos y marcadores de la fila visible que empieza en «line».
    func viewParts(_ line: Int, in document: UInt64) -> ([ViewLine.Piece], [(column: Int, label: String, anchor: TextPosition)]) {
        let count = Int(ce_view_line(handle, document, Int32(line), nil, nil, 0))
        guard count > 0 else { return ([], []) }
        var pieces = [CEViewPiece](repeating: CEViewPiece(), count: count)
        var markers = [CEViewMarker](repeating: CEViewMarker(), count: count)
        _ = ce_view_line(handle, document, Int32(line), &pieces, &markers, Int32(count))
        return (pieces.map { ViewLine.Piece(column: Int($0.column), line: Int($0.line), from: Int($0.from), to: Int($0.to)) },
                markers.prefix(count - 1).map { marker in
                    var raw = marker.label
                    let label = withUnsafeBytes(of: &raw) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
                    return (Int(marker.column), label, TextPosition(marker.anchor))
                })
    }

    func canWrap(in document: UInt64) throws -> Bool {
        var can: Int32 = 0
        try check(ce_can_wrap(handle, document, &can))
        return can != 0
    }

    private func withBytes<T>(_ text: String, _ body: (CEBytes) throws -> T) rethrows -> T {
        var utf8 = Array(text.utf8)
        return try utf8.withUnsafeMutableBufferPointer { try body(CEBytes(data: $0.baseAddress, size: $0.count)) }
    }

    func checkWrap(_ abbreviation: String, in document: UInt64) throws -> WrapStatus {
        var status: Int32 = 0
        try withBytes(abbreviation) { try check(ce_check_wrap(handle, document, $0, &status)) }
        return WrapStatus(rawValue: status) ?? .unavailable
    }

    func wrap(_ abbreviation: String, in document: UInt64) throws -> WrapStatus {
        var status: Int32 = 0
        try withBytes(abbreviation) { _ = try changed(ce_wrap(handle, document, $0, &status)) }
        return WrapStatus(rawValue: status) ?? .unavailable
    }

    func beginTagWrap(in document: UInt64) throws -> Bool {
        try changed(ce_begin_tag_wrap(handle, document))
    }

    func setTagWrapName(_ name: String, in document: UInt64) throws {
        try withBytes(name) { _ = try changed(ce_set_tag_wrap_name(handle, document, $0)) }
    }

    func commitTagWrap(in document: UInt64) throws -> WrapStatus {
        var status: Int32 = 0
        _ = try changed(ce_commit_tag_wrap(handle, document, &status))
        return WrapStatus(rawValue: status) ?? .unavailable
    }

    func cancelTagWrap(in document: UInt64) throws {
        _ = try changed(ce_cancel_tag_wrap(handle, document))
    }

    func typeTagEnd(in document: UInt64) throws {
        _ = try changed(ce_type_tag_end(handle, document))
    }

    func jumpToMatchingPair(in document: UInt64) throws -> Bool {
        try changed(ce_jump_to_matching_pair(handle, document))
    }

    func newline(in document: UInt64) throws -> Bool {
        try changed(ce_newline(handle, document, 1))
    }

    @discardableResult
    func typeClosingBrace(in document: UInt64) throws -> Bool {
        try changed(ce_type_closing_brace(handle, document))
    }

    func indent(in document: UInt64, unindent: Bool) throws -> Bool {
        try changed(ce_indent(handle, document, unindent ? 1 : 0))
    }

    /// La sangría de un documento: como Sublime Text, tabulaciones y ancho 4 salvo que el texto diga otra cosa.
    struct Indentation: Equatable {
        var insertSpaces: Bool
        var tabSize: Int
    }

    func indentation(of document: UInt64) throws -> Indentation {
        var value = CEIndentation()
        try check(ce_indentation(handle, document, &value))
        return Indentation(insertSpaces: value.insert_spaces != 0, tabSize: Int(value.tab_size))
    }

    func setIndentation(_ value: Indentation, in document: UInt64) throws {
        try check(ce_set_indentation(handle, document,
                                     CEIndentation(insert_spaces: value.insertSpaces ? 1 : 0,
                                                   tab_size: Int32(value.tabSize))))
    }

    /// Vuelve a deducirla del texto; false si hay muy poco texto sangrado para decidir.
    func detectIndentation(in document: UInt64) throws -> Bool {
        try changed(ce_detect_indentation(handle, document))
    }

    /// false si el texto no cambia (el ajuste sí se actualiza).
    func convertIndentation(toSpaces: Bool, in document: UInt64) throws -> Bool {
        try changed(ce_convert_indentation(handle, document, toSpaces ? 1 : 0))
    }

    /// Expande con Emmet la abreviatura antes de cada cursor. «language» es el del archivo («html», «css» o «php»)
    /// e «indent» lo que se añade por nivel. false si ninguna se expandió, sin cambiar nada.
    func expandAbbreviation(language: String, indent: String, in document: UInt64) throws -> Bool {
        var languageBytes = Array(language.utf8)
        var indentBytes = Array(indent.utf8)
        var expanded: Int32 = 0
        try languageBytes.withUnsafeMutableBufferPointer { languageBuffer in
            try indentBytes.withUnsafeMutableBufferPointer { indentBuffer in
                try check(ce_expand_abbreviation(handle, document,
                                                 CEBytes(data: languageBuffer.baseAddress, size: languageBuffer.count),
                                                 CEBytes(data: indentBuffer.baseAddress, size: indentBuffer.count),
                                                 &expanded))
            }
        }
        return expanded != 0
    }

    func erase(to positions: [TextPosition], in document: UInt64, backward: Bool) throws -> Bool {
        let values = positions.map(\.c)
        return try values.withUnsafeBufferPointer {
            try changed(ce_erase_to_all(handle, document, $0.baseAddress, $0.count, backward ? 1 : 0))
        }
    }

    func clipboardText(in document: UInt64) throws -> String {
        var value = CEBytes()
        try check(ce_clipboard_text(handle, document, &value))
        return string(value)
    }

    func lineClipboardText(in document: UInt64) throws -> String {
        var value = CEBytes()
        try check(ce_line_clipboard_text(handle, document, &value))
        return string(value)
    }

    func eraseLines(in document: UInt64) throws -> Bool {
        try changed(ce_erase_lines(handle, document))
    }

    func pasteLines(_ text: String, in document: UInt64) throws -> Bool {
        try changed(Array(text.utf8).withUnsafeBufferPointer { buffer in
            ce_paste_lines(handle, document, CEBytes(data: buffer.baseAddress, size: buffer.count))
        })
    }

    func find(_ pattern: String, flags: UInt32, scope: TextSelection?, in document: UInt64) throws -> Int {
        var count = 0
        let result = Array(pattern.utf8).withUnsafeBufferPointer { buffer -> Int32 in
            let bytes = CEBytes(data: buffer.baseAddress, size: buffer.count)
            if let scope = scope {
                var range = CERange(start: scope.start.c, end: scope.end.c)
                return ce_find_in_range(handle, document, bytes, flags, &range, &count)
            }
            return ce_find(handle, document, bytes, flags, &count)
        }
        if result != Int32(CE_NO_CHANGE) { try check(result) }
        return count
    }

    /// Reemplaza por texto literal. Con «all», todas las coincidencias en un solo paso del historial; sin él, la
    /// seleccionada y pasa a la siguiente. Devuelve cuántas reemplazó.
    func replace(_ pattern: String, with replacement: String, flags: UInt32, scope: TextSelection?,
                 in document: UInt64) throws -> Int {
        var replaced = 0
        let result = Array(pattern.utf8).withUnsafeBufferPointer { query -> Int32 in
            Array(replacement.utf8).withUnsafeBufferPointer { text -> Int32 in
                let find = CEBytes(data: query.baseAddress, size: query.count)
                let with = CEBytes(data: text.baseAddress, size: text.count)
                if let scope = scope {
                    var range = CERange(start: scope.start.c, end: scope.end.c)
                    return ce_replace(handle, document, find, flags, with, &range, &replaced)
                }
                return ce_replace(handle, document, find, flags, with, nil, &replaced)
            }
        }
        if result != Int32(CE_NO_CHANGE) { try check(result) }
        return replaced
    }

    /// Los tramos de una línea que coinciden, en bytes; nada con un patrón que no vale.
    func matches(_ pattern: String, flags: UInt32, on line: Int, in document: UInt64) -> [Range<Int>] {
        var pattern = Array(pattern.utf8)
        var columns = [Int32](repeating: 0, count: 64)
        var count = 0
        func read() -> Bool {
            pattern.withUnsafeMutableBufferPointer { buffer in
                columns.withUnsafeMutableBufferPointer { out in
                    ce_line_matches(handle, document, Int32(line), CEBytes(data: buffer.baseAddress, size: buffer.count),
                                    flags, out.baseAddress, out.count / 2, &count) == Int32(CE_OK)
                }
            }
        }
        guard read() else { return [] }
        if count > columns.count / 2 {
            columns = [Int32](repeating: 0, count: count * 2)
            guard read() else { return [] }
        }
        return (0..<count).map { Int(columns[2 * $0])..<Int(columns[2 * $0 + 1]) }
    }

    /// Cuenta sin mover las selecciones.
    func count(_ pattern: String, flags: UInt32, scope: TextSelection?, in document: UInt64) throws -> Int {
        var count = 0
        let result = Array(pattern.utf8).withUnsafeBufferPointer { buffer -> Int32 in
            let bytes = CEBytes(data: buffer.baseAddress, size: buffer.count)
            if let scope = scope {
                var range = CERange(start: scope.start.c, end: scope.end.c)
                return ce_count_matches(handle, document, bytes, flags, &range, &count)
            }
            return ce_count_matches(handle, document, bytes, flags, nil, &count)
        }
        try check(result)
        return count
    }

    /// Primer paso del conteo en segundo plano: copia lo necesario y cancela el conteo anterior del documento.
    func prepareCount(_ pattern: String, flags: UInt32, scope: TextSelection?, in document: UInt64) throws -> CountJob {
        var job: OpaquePointer?
        let result = Array(pattern.utf8).withUnsafeBufferPointer { buffer -> Int32 in
            let bytes = CEBytes(data: buffer.baseAddress, size: buffer.count)
            if let scope = scope {
                var range = CERange(start: scope.start.c, end: scope.end.c)
                return ce_prepare_count(handle, document, bytes, flags, &range, &job)
            }
            return ce_prepare_count(handle, document, bytes, flags, nil, &job)
        }
        try check(result)
        return CountJob(job!)
    }

    /// Último paso: da el total, o CE_CANCELLED si se canceló o el texto cambió desde que se preparó.
    func finish(_ job: CountJob) throws -> Int {
        var count = 0
        try check(ce_finish_count_job(handle, job.handle, &count))
        return count
    }

    func select(_ selection: TextSelection, in document: UInt64) throws {
        var value = CESelection(cursor: selection.cursor.c, anchor: selection.anchor.c)
        try check(ce_set_selections(handle, document, &value, 1, 0))
    }

    /// Devuelve las selecciones que dio «selections(of:)».
    func restore(_ items: [TextSelection], primary: Int, in document: UInt64) throws {
        var values = items.map { CESelection(cursor: $0.cursor.c, anchor: $0.anchor.c) }
        try check(ce_set_selections(handle, document, &values, values.count, primary))
    }

    func position(utf16 offset: Int, in document: UInt64) throws -> TextPosition {
        var position = CEPosition(line: 0, column: 0)
        try check(ce_position_from_utf16(handle, document, offset, &position))
        return TextPosition(position)
    }

    func utf16(_ position: TextPosition, in document: UInt64) throws -> Int {
        var offset = 0
        try check(ce_utf16_from_position(handle, document, position.c, &offset))
        return offset
    }

    @discardableResult
    func erase(to other: TextPosition, in document: UInt64, backward: Bool) throws -> Bool {
        try changed(ce_erase_to(handle, document, other.c, backward ? 1 : 0))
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

extension Engine {
    /// Lo seleccionado, con sus saltos de línea; nil si no hay nada.
    func selectedText(of document: UInt64) -> String? {
        guard let selection = try? selection(of: document), !selection.isEmpty,
              let lines = try? lines(selection.start.line, count: selection.end.line - selection.start.line + 1,
                                     in: document), let first = lines.first, let last = lines.last
        else { return nil }
        func piece(_ line: String, _ from: Int, _ to: Int) -> String {
            let bytes = Array(line.utf8)
            let low = min(from, bytes.count)
            return String(decoding: bytes[low..<max(low, min(to, bytes.count))], as: UTF8.self)
        }
        if lines.count == 1 { return piece(first, selection.start.column, selection.end.column) }
        return ([piece(first, selection.start.column, .max)] + lines.dropFirst().dropLast()
                + [piece(last, 0, selection.end.column)]).joined(separator: "\n")
    }
}
