import AppKit

private final class TopDownView: NSView {
    override var isFlipped: Bool { true }

    /// El fondo de los paneles, no el de la hoja de macOS, que es el mismo de los campos.
    override func draw(_ dirtyRect: NSRect) {
        StatusBar.background.setFill()
        bounds.fill()
    }
}

/// Coloca un control por su borde visible; el marco de AppKit es mayor que lo que dibuja. El control ya tiene
/// que estar en su vista: sin ella no se sabe hacia dónde crece la coordenada vertical.
private func align(_ view: NSView, _ visible: NSRect) {
    view.frame = view.frame(forAlignmentRect: visible)
}

/// El título, donde lo pone «Buscar en archivos»: a 16 del borde, en una fila de 26.
private func heading(_ text: String) -> NSTextField {
    let title = NSTextField(labelWithString: text)
    title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
    title.frame = NSRect(x: 14, y: 13, width: 200, height: 17)
    return title
}

/// La fila elegida, a 8 de los bordes de la lista.
private final class ServerRow: NSTableRowView {
    override func drawSelection(in dirtyRect: NSRect) {
        (isEmphasized ? NSColor.selectedContentBackgroundColor : .unemphasizedSelectedContentBackgroundColor).setFill()
        NSBezierPath(roundedRect: bounds.insetBy(dx: 7, dy: 0), xRadius: 6, yRadius: 6).fill()
    }
}

/// Una hoja sin barra de título que Escape cierra.
private final class Sheet: NSPanel {
    var onCancel: (() -> Void)?

    init(width: CGFloat, height: CGFloat) {
        super.init(contentRect: NSRect(x: 0, y: 0, width: width, height: height), styleMask: [.titled],
                   backing: .buffered, defer: false)
        isReleasedWhenClosed = false
        contentView = TopDownView(frame: NSRect(x: 0, y: 0, width: width, height: height))
    }

    override func cancelOperation(_ sender: Any?) { onCancel?() }
}

/// La lista: Intro edita la fila elegida. Se atiende antes que el botón por omisión.
private final class ServerTable: NSTableView {
    var onReturn: (() -> Void)?
    /// La fila sobre la que se abrió el menú. Sin llamar a «super», AppKit no le dibuja su borde alrededor.
    private(set) var menuRow = -1

    override func menu(for event: NSEvent) -> NSMenu? {
        menuRow = row(at: convert(event.locationInWindow, from: nil))
        return menu
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if [36, 76].contains(event.keyCode), window?.firstResponder === self, selectedRow >= 0 {
            onReturn?()
            return true
        }
        return super.performKeyEquivalent(with: event)
    }
}

private final class ServerCell: NSTableCellView {
    private let icon = NSImageView()
    private let name = NSTextField(labelWithString: "")
    private let host = NSTextField(labelWithString: "")

    override init(frame: NSRect) {
        super.init(frame: frame)
        icon.image = IconButton.symbol("server.rack", size: 14)
        host.alignment = .right
        name.lineBreakMode = .byTruncatingTail
        host.lineBreakMode = .byTruncatingMiddle
        [icon, name, host].forEach(addSubview)
        applyColors()
    }

    required init?(coder: NSCoder) { fatalError("La celda se crea solo desde código") }

    func show(_ profile: ServerProfile) {
        name.stringValue = profile.name
        host.stringValue = profile.host
        needsLayout = true
    }

    override func layout() {
        super.layout()
        let middle = bounds.midY
        icon.frame = NSRect(x: 14, y: middle - 9, width: 20, height: 18)
        let hostWidth = min(ceil(host.cell?.cellSize.width ?? 0) + 2, bounds.width * 0.55)
        host.frame = NSRect(x: bounds.maxX - hostWidth - 13, y: middle - 8.5, width: hostWidth, height: 17)
        name.frame = NSRect(x: 39, y: middle - 8.5, width: max(0, host.frame.minX - 47), height: 17)
    }

    override var backgroundStyle: NSView.BackgroundStyle {
        didSet { applyColors() }
    }

    private func applyColors() {
        let selected = backgroundStyle == .emphasized
        name.textColor = selected ? .alternateSelectedControlTextColor : .labelColor
        host.textColor = selected ? .alternateSelectedControlTextColor : .secondaryLabelColor
        icon.contentTintColor = host.textColor
    }
}

/// Administrar servidores: la lista, con buscador, y el formulario en una hoja encima.
final class ServersWindow: NSObject, NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate,
                           NSMenuDelegate {
    private let store: ServerStore
    private let sheet = Sheet(width: 520, height: 301)
    private let table = ServerTable()
    private let search = SearchField()
    private var shown: [ServerProfile] = []
    private var form: ServerForm?
    /// Al cerrar la hoja.
    var onClose: (() -> Void)?
    /// Un perfil conectado no se elimina ni cambia de destino: antes hay que desconectarlo en su ventana.
    var isInUse: (String) -> Bool = { _ in false }
    var showWindowUsing: (String) -> Void = { _ in }

    init(store: ServerStore) {
        self.store = store
        super.init()
        build()
    }

    func present(on window: NSWindow) {
        reload()
        window.beginSheet(sheet) { [weak self] _ in self?.onClose?() }
        sheet.makeFirstResponder(table)
        if !store.isReadable {
            alert(localized("The saved servers could not be read."),
                  localized("The file will not be changed."))
        }
    }

    private func build() {
        let view = sheet.contentView!
        sheet.onCancel = { [weak self] in self?.close() }

        view.addSubview(heading(localized("Servers")))
        search.frame = NSRect(x: 332, y: 8, width: 180, height: 26)
        search.placeholderString = localized("Search")
        search.delegate = self
        view.addSubview(search)

        let box = NSBox(frame: NSRect(x: 8, y: 42, width: 504, height: 222))
        box.boxType = .custom
        box.titlePosition = .noTitle
        box.fillColor = .textBackgroundColor
        box.borderColor = NSColor.labelColor.withAlphaComponent(0.16)
        box.cornerRadius = 6
        view.addSubview(box)
        let line = NSBox(frame: NSRect(x: 9, y: 231, width: 502, height: 1))
        line.boxType = .separator
        view.addSubview(line)

        // La mitad del espacio entre filas queda sobre la primera: así empieza a 8 del borde.
        let scroll = NSScrollView(frame: NSRect(x: 9, y: 48, width: 502, height: 183))
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("server"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.headerView = nil
        table.rowHeight = 28
        table.intercellSpacing = NSSize(width: 0, height: 4)
        table.style = .plain
        table.backgroundColor = .clear
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.doubleAction = #selector(editClicked)
        table.onReturn = { [weak self] in self?.editSelected() }
        table.setAccessibilityLabel(localized("Servers"))
        let menu = NSMenu()
        menu.delegate = self
        table.menu = menu
        scroll.documentView = table
        column.width = scroll.contentSize.width
        view.addSubview(scroll)

        for (x, symbol, tip, action) in [(CGFloat(10), "plus", "New Server", #selector(addServer)),
                                         (CGFloat(36), "minus", "Delete Server", #selector(deleteSelected))] {
            let button = IconButton(IconButton.symbol(symbol, size: 14), tip: localized(tip))
            button.frame.origin = NSPoint(x: x, y: 236)
            button.target = self
            button.action = action
            view.addSubview(button)
        }

        let done = NSButton(title: localized("Close"), target: self, action: #selector(close))
        done.keyEquivalent = "\r"
        view.addSubview(done)
        align(done, NSRect(x: 440, y: 272, width: 72, height: 21))
    }

    @objc private func close() {
        sheet.sheetParent?.endSheet(sheet)
    }

    // MARK: Lista

    private func reload(selecting id: String? = nil) {
        let selected = id ?? selectedProfile?.id
        let text = search.stringValue
        shown = store.profiles
            .filter { text.isEmpty || $0.name.localizedCaseInsensitiveContains(text)
                || $0.host.localizedCaseInsensitiveContains(text) }
            .sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
        table.reloadData()
        if let row = shown.firstIndex(where: { $0.id == selected }) {
            table.selectRowIndexes([row], byExtendingSelection: false)
            table.scrollRowToVisible(row)
        }
    }

    private var selectedProfile: ServerProfile? {
        shown.indices.contains(table.selectedRow) ? shown[table.selectedRow] : nil
    }

    func controlTextDidChange(_ notification: Notification) { reload() }

    func numberOfRows(in tableView: NSTableView) -> Int { shown.count }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? { ServerRow() }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let cell = ServerCell()
        cell.show(shown[row])
        return cell
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        let row = table.menuRow
        guard shown.indices.contains(row) else { return }
        table.selectRowIndexes([row], byExtendingSelection: false)
        for (title, action) in [("Edit…", #selector(editSelected)), ("Duplicate", #selector(duplicateSelected)),
                                ("Delete…", #selector(deleteSelected))] {
            menu.addItem(withTitle: localized(title), action: action, keyEquivalent: "").target = self
        }
    }

    // MARK: Acciones

    @objc private func addServer() {
        edit(ServerProfile())
    }

    @objc private func editClicked() {
        if shown.indices.contains(table.clickedRow) { editSelected() }
    }

    @objc private func editSelected() {
        if let profile = selectedProfile { edit(profile) }
    }

    private func edit(_ profile: ServerProfile) {
        let form = ServerForm(store: store, profile: profile)
        form.mayChange = { [weak self] draft in
            guard let self = self, self.isInUse(profile.id) else { return true }
            let same = draft.kind == profile.kind && draft.host == profile.host && draft.port == profile.port
                && draft.user == profile.user && draft.path == profile.path
            if !same, let over = self.form?.window { self.refuse(profile, over: over) }
            return same
        }
        form.onClose = { [weak self] saved in
            guard let self = self else { return }
            self.form = nil
            if saved != nil { self.search.stringValue = "" }
            self.reload(selecting: saved)
            self.sheet.makeFirstResponder(self.table)
        }
        self.form = form
        form.present(on: sheet)
    }

    /// Todo menos la contraseña, que de una cuenta a otra suele cambiar.
    @objc private func duplicateSelected() {
        guard var copy = selectedProfile else { return }
        copy.id = ""
        copy.name = localized("%@ copy", copy.name)
        let saved = store.save(copy, password: "")
        if saved.id.isEmpty {
            alert(localized("The server could not be saved."))
        } else {
            search.stringValue = ""
            reload(selecting: saved.id)
        }
    }

    @objc private func deleteSelected() {
        guard let profile = selectedProfile else { return }
        if isInUse(profile.id) { return refuse(profile, over: sheet) }
        let question = NSAlert()
        question.messageText = localized("Delete “%@”?", profile.name)
        question.informativeText = localized("Its saved password is deleted too.")
        question.addButton(withTitle: localized("Delete"))
        question.addButton(withTitle: localized("Cancel"))
        question.beginSheetModal(for: sheet) { [weak self] response in
            guard let self = self, response == .alertFirstButtonReturn else { return }
            if !self.store.remove(profile.id) {
                DispatchQueue.main.async { self.alert(localized("The server could not be deleted.")) }
            }
            self.reload()
        }
    }

    private func refuse(_ profile: ServerProfile, over window: NSWindow) {
        let question = NSAlert()
        question.messageText = localized("“%@” is connected", profile.name)
        question.informativeText = localized("Disconnect it first.")
        question.addButton(withTitle: localized("Show Window"))
        question.addButton(withTitle: localized("Cancel"))
        question.beginSheetModal(for: window) { [weak self] response in
            guard let self = self, response == .alertFirstButtonReturn else { return }
            // Primero se van las hojas de encima.
            DispatchQueue.main.async {
                self.form?.dismiss()
                self.close()
                self.showWindowUsing(profile.id)
            }
        }
    }

    private func alert(_ message: String, _ detail: String = "") {
        let alert = NSAlert()
        alert.messageText = message
        alert.informativeText = detail
        alert.beginSheetModal(for: sheet, completionHandler: nil)
    }
}

/// La marca junto a «Probar conexión»: palomita en verde o tacha en rojo.
private final class TestMark: NSView {
    var isValid = true {
        didSet { needsDisplay = true }
    }

    override func draw(_ dirtyRect: NSRect) {
        (isValid ? NSColor.systemGreen : .systemRed).setFill()
        NSBezierPath(ovalIn: bounds.insetBy(dx: 0.5, dy: 0.5)).fill()
        let glyph = NSBezierPath()
        glyph.lineWidth = 1.8
        glyph.lineCapStyle = .round
        glyph.lineJoinStyle = .round
        if isValid {
            glyph.move(to: NSPoint(x: 4.6, y: 7.8))
            glyph.line(to: NSPoint(x: 7, y: 5.4))
            glyph.line(to: NSPoint(x: 11.6, y: 10.6))
        } else {
            glyph.move(to: NSPoint(x: 5.4, y: 5.4))
            glyph.line(to: NSPoint(x: 10.6, y: 10.6))
            glyph.move(to: NSPoint(x: 5.4, y: 10.6))
            glyph.line(to: NSPoint(x: 10.6, y: 5.4))
        }
        NSColor.white.setStroke()
        glyph.stroke()
    }
}

/// El formulario de un servidor. Los errores salen en el globo del campo que los causa.
private final class ServerForm: NSObject, NSTextFieldDelegate {
    private let store: ServerStore
    private var profile: ServerProfile
    /// La huella aceptada vale para este servidor y puerto; al cambiarlos se descarta.
    private var trustedHost: String
    private var trustedPort: Int
    private var fingerprint: String

    private let sheet = Sheet(width: ServerForm.width, height: 325)
    // Los campos de la app: borde de 1 px, que se colorea con el foco.
    private let name = SearchField.plain()
    private let kind = SelectField(label: localized("Protocol"))
    private let host = SearchField.plain()
    private let port = SearchField.plain()
    private let user = SearchField.plain()
    private let password = SecretField()
    private let remember = NSButton(checkboxWithTitle: localized("Remember password"), target: nil, action: nil)
    private let path = SearchField.plain()
    private let passive = NSButton(checkboxWithTitle: localized("Passive mode"), target: nil, action: nil)
    private static let width: CGFloat = 416
    private let cancelButton = NSButton(title: localized("Cancel"), target: nil, action: nil)
    private let saveButton = NSButton(title: localized("Save"), target: nil, action: nil)
    private let testButton = NSButton(title: localized("Test Connection"), target: nil, action: nil)
    private let spinner = NSProgressIndicator()
    private let mark = TestMark()
    private var test: ServerTest?
    /// El campo con un error a la vista.
    private var marked: NSView?
    private var portKind: Int
    /// Había que recordarla y no se pudo leer (p. ej., el archivo es de otro equipo): el campo vacío no la borra.
    private var unreadPassword = false
    /// Con el identificador guardado, o nil si se canceló.
    var onClose: ((String?) -> Void)?
    private var savedID: String?

    init(store: ServerStore, profile: ServerProfile) {
        self.store = store
        self.profile = profile
        trustedHost = profile.host
        trustedPort = profile.port
        fingerprint = profile.fingerprint
        portKind = profile.kind
        super.init()
        build()
    }

    func present(on window: NSWindow) {
        window.beginSheet(sheet) { [weak self] _ in
            guard let self = self else { return }
            self.onClose?(self.savedID)
        }
        sheet.makeFirstResponder(name)
    }

    private func build() {
        let view = sheet.contentView!
        sheet.onCancel = { [weak self] in self?.cancel() }
        view.addSubview(heading(localized(profile.id.isEmpty ? "New Server" : "Edit Server")))

        // La columna de etiquetas mide lo que la más larga.
        let texts = ["Name:", "Protocol:", "Server:", "User:", "Password:", "Remote path:"]
        let labels = texts.map { NSTextField(labelWithString: localized($0)) }
        // «cellSize» cuenta los 2 puntos de relleno a cada lado; el texto queda a 16 del borde y a 8 del campo.
        let column = ceil(labels.map { $0.cell?.cellSize.width ?? 0 }.max() ?? 0)
        let left: CGFloat = 16, right = ServerForm.width - 16, start = left + column + 4
        // Nombre, protocolo, servidor, usuario, contraseña y carpeta.
        let rows: [CGFloat] = [42, 78, 114, 150, 186, 244]
        for (label, y) in zip(labels, rows) {
            label.alignment = .right
            label.frame = NSRect(x: left - 2, y: y + 5, width: column, height: 17)
            view.addSubview(label)
        }
        func place(_ field: NSControl, _ x: CGFloat, _ y: CGFloat, _ width: CGFloat, _ accessibility: String) {
            field.frame = NSRect(x: x, y: y, width: width, height: 28)
            field.setAccessibilityLabel(localized(accessibility))
            if let text = field as? NSTextField {
                text.delegate = self
                // NSSearchField trae «Buscar» de fábrica.
                text.placeholderString = ""
                text.usesSingleLineMode = true
                text.cell?.isScrollable = true
            }
            view.addSubview(field)
        }

        let portLabel = NSTextField(labelWithString: localized("Port:"))
        let portWidth = ceil(portLabel.cell?.cellSize.width ?? 0)
        let portX = right - 70, labelX = portX - 6 - portWidth
        portLabel.frame = NSRect(x: labelX, y: rows[2] + 5, width: portWidth, height: 17)
        view.addSubview(portLabel)

        place(name, start, rows[0], right - start, "Name")
        // El orden es el de CE_SFTP, CE_FTPS y CE_FTP.
        kind.items = ["SFTP", localized("FTPS (encrypted)"), localized("FTP (unencrypted)")]
        kind.selectedIndex = profile.kind
        kind.target = self
        kind.action = #selector(kindChanged)
        place(kind, start, rows[1], right - start, "Protocol")
        place(host, start, rows[2], labelX - 6 - start, "Server")
        place(port, portX, rows[2], 70, "Port")
        place(user, start, rows[3], right - start, "User")
        place(password, start, rows[4], right - start, "Password")
        place(path, start, rows[5], right - start, "Remote path")
        path.placeholderString = localized("The account’s home folder")
        for (box, y) in [(remember, CGFloat(222)), (passive, CGFloat(280))] {
            box.sizeToFit()
            box.target = self
            box.action = #selector(changed)
            view.addSubview(box)
            align(box, NSRect(x: start, y: y, width: right - start, height: 14))
        }
        let order: [NSView] = [name, kind, host, port, user, password, path]
        for (index, control) in order.enumerated() { control.nextKeyView = order[(index + 1) % order.count] }

        name.stringValue = profile.name
        host.stringValue = profile.host
        port.stringValue = String(profile.port == 0 ? ServerProfile.defaultPort(profile.kind) : profile.port)
        user.stringValue = profile.user
        path.stringValue = profile.path
        remember.state = profile.remember ? .on : .off
        passive.state = profile.passive ? .on : .off
        if !profile.id.isEmpty {
            let saved = store.password(profile.id)
            password.stringValue = saved ?? ""
            unreadPassword = profile.remember && saved == nil
        }

        testButton.target = self
        testButton.action = #selector(testConnection)
        spinner.style = .spinning
        spinner.controlSize = .small
        spinner.isDisplayedWhenStopped = false
        mark.isHidden = true
        cancelButton.target = self
        cancelButton.action = #selector(cancel)
        cancelButton.keyEquivalent = "\u{1b}"
        saveButton.target = self
        saveButton.action = #selector(save)
        saveButton.keyEquivalent = "\r"
        [testButton, spinner, mark, cancelButton, saveButton].forEach(view.addSubview)
        fit()
    }

    /// El modo pasivo solo existe en FTP y FTPS: la hoja mide lo que ocupa, con los botones debajo.
    private func fit() {
        let passiveShown = kind.selectedIndex != Int(CE_SFTP)
        passive.isHidden = !passiveShown
        let buttons: CGFloat = passiveShown ? 310 : 288
        var frame = sheet.frameRect(forContentRect: NSRect(x: 0, y: 0, width: ServerForm.width,
                                                           height: buttons + 21 + 16))
        frame.origin = NSPoint(x: sheet.frame.minX, y: sheet.frame.maxY - frame.height)
        sheet.setFrame(frame, display: true)

        func width(_ button: NSButton, _ minimum: CGFloat) -> CGFloat {
            max(minimum, ceil(button.intrinsicContentSize.width))
        }
        let testWidth = width(testButton, 122), saveWidth = width(saveButton, 66)
        let cancelWidth = width(cancelButton, 72)
        align(testButton, NSRect(x: 16, y: buttons, width: testWidth, height: 21))
        align(saveButton, NSRect(x: ServerForm.width - 16 - saveWidth, y: buttons, width: saveWidth, height: 21))
        align(cancelButton, NSRect(x: ServerForm.width - 24 - saveWidth - cancelWidth, y: buttons,
                                   width: cancelWidth, height: 21))
        spinner.frame = NSRect(x: 24 + testWidth, y: buttons + 2.5, width: 16, height: 16)
        mark.frame = spinner.frame
    }

    /// Lo escrito. Un puerto que no es un número queda fuera de rango.
    private var draft: ServerProfile {
        var draft = profile
        let trimmed = { (field: NSTextField) in field.stringValue.trimmingCharacters(in: .whitespaces) }
        draft.name = trimmed(name)
        draft.kind = kind.selectedIndex
        draft.host = trimmed(host)
        let number = trimmed(port).isEmpty ? 0 : Int(trimmed(port)).map { $0 > 0 ? $0 : -1 } ?? -1
        draft.port = number == ServerProfile.defaultPort(draft.kind) ? 0 : number
        draft.user = trimmed(user)
        draft.path = path.stringValue
        draft.passive = passive.state == .on
        draft.remember = remember.state == .on
        draft.fingerprint = draft.host == trustedHost && draft.port == trustedPort ? fingerprint : ""
        return draft
    }

    // MARK: Cambios

    func controlTextDidChange(_ notification: Notification) { changed() }

    /// La marca y el error eran de los datos anteriores.
    @objc private func changed() {
        test?.cancel()
        test = nil
        spinner.stopAnimation(nil)
        testButton.isEnabled = true
        mark.isHidden = true
        clearError()
    }

    @objc private func kindChanged() {
        let next = kind.selectedIndex
        if port.stringValue == String(ServerProfile.defaultPort(portKind)) {
            port.stringValue = String(ServerProfile.defaultPort(next))
        }
        portKind = next
        fit()
        changed()
    }

    private func show(_ message: String, on view: NSView) {
        clearError()
        marked = view
        FieldError.hide(on: view)
        // El motivo solo se ve con el foco en su campo.
        view.window?.makeFirstResponder(view)
        FieldError.show(message, on: view)
    }

    private func clearError() {
        guard let view = marked else { return }
        marked = nil
        FieldError.hide(on: view)
    }

    /// True si el perfil se puede usar; si no, señala el campo.
    private func check(_ draft: ServerProfile) -> Bool {
        switch draft.problem {
        case Int(CE_PROFILE_OK): return true
        case Int(CE_PROFILE_NAME): show(localized("Enter a name"), on: name)
        case Int(CE_PROFILE_HOST): show(localized("Enter only the server name, without ftp:// or folders"), on: host)
        case Int(CE_PROFILE_USER): show(localized("Enter the user name"), on: user)
        case Int(CE_PROFILE_PORT): show(localized("The port is a number from 1 to 65535"), on: port)
        default: show(localized("Line breaks are not allowed"), on: path)
        }
        return false
    }

    // MARK: Probar

    @objc private func testConnection() {
        var draft = self.draft
        // Para probar no hace falta haberle puesto nombre.
        if draft.name.isEmpty { draft.name = draft.host }
        clearError()
        mark.isHidden = true
        guard check(draft), let test = ServerTest(draft, password: password.stringValue) else { return }
        self.test = test
        testButton.isEnabled = false
        spinner.startAnimation(nil)
        test.run { [weak self, weak test] result in
            // Una prueba cancelada o sustituida ya no cuenta.
            guard let self = self, let current = test, current === self.test else { return }
            self.test = nil
            self.spinner.stopAnimation(nil)
            self.testButton.isEnabled = true
            self.finish(result, draft)
        }
    }

    private func finish(_ result: ServerTest.Result, _ draft: ServerProfile) {
        if result.error == Int(CE_REMOTE_UNKNOWN_HOST) { return confirm(result.fingerprint, draft) }
        mark.isValid = result.error == Int(CE_REMOTE_OK)
        mark.isHidden = false
        switch result.error {
        case Int(CE_REMOTE_OK): break
        case Int(CE_REMOTE_LOGIN): show(localized("Wrong user name or password"), on: password)
        case Int(CE_REMOTE_CHANGED_HOST): show(localized("The server key is not the accepted one"), on: host)
        case Int(CE_REMOTE_CERTIFICATE): show(localized("The server certificate is not valid"), on: host)
        case Int(CE_REMOTE_NETWORK): show(localized("The server was not found or does not respond"), on: host)
        case Int(CE_REMOTE_ENCRYPTION): show(localized("The server does not accept encryption"), on: kind)
        case Int(CE_REMOTE_NOT_FOUND) where result.connected: show(localized("The remote path does not exist"), on: path)
        case Int(CE_REMOTE_DENIED) where result.connected:
            show(localized("No permission to open the folder"), on: path)
        default: show(localized("Could not connect: %@", result.detail), on: testButton)
        }
    }

    private func confirm(_ offered: String, _ draft: ServerProfile) {
        let question = NSAlert()
        question.messageText = localized("First connection to “%@”", draft.host)
        question.informativeText = localized("The server identifies itself with this key fingerprint:\n\n%@\n\nAccept it only if it is the one your hosting gives you.", offered)
        question.addButton(withTitle: localized("Accept"))
        question.addButton(withTitle: localized("Cancel"))
        question.beginSheetModal(for: sheet) { [weak self] response in
            guard let self = self, response == .alertFirstButtonReturn else { return }
            // La huella aceptada se guarda con el perfil al pulsar Guardar.
            guard self.draft.host == draft.host, self.draft.port == draft.port else { return }
            self.trustedHost = draft.host
            self.trustedPort = draft.port
            self.fingerprint = offered
            self.testConnection()
        }
    }

    // MARK: Cerrar

    var mayChange: (ServerProfile) -> Bool = { _ in true }
    var window: NSWindow { sheet }
    func dismiss() { finishSheet() }

    @objc private func save() {
        let draft = self.draft
        clearError()
        guard check(draft), mayChange(draft) else { return }
        let keep = unreadPassword && password.stringValue.isEmpty
        let saved = store.save(draft, password: keep ? nil : password.stringValue)
        if saved.code == Int(CE_SAVE_FAILED) {
            return show(localized("The server could not be saved."), on: name)
        }
        profile.id = saved.id
        savedID = saved.id
        if saved.code == Int(CE_SAVE_PASSWORD_FAILED) {
            return show(localized("The server was saved, but not the password"), on: password)
        }
        finishSheet()
    }

    @objc private func cancel() {
        finishSheet()
    }

    private func finishSheet() {
        test?.cancel()
        test = nil
        clearError()
        FieldError.hide(on: kind)
        sheet.sheetParent?.endSheet(sheet)
    }
}
