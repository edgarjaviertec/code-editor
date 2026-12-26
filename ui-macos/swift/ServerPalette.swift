import AppKit

private final class TopDown: NSView {
    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        StatusBar.background.setFill()
        bounds.fill()
    }
}

/// Un panel sin barra de título que Escape cierra, salvo que esté bloqueado.
private final class Floating: NSPanel {
    var onCancel: (() -> Void)?
    /// Mientras conecta no pasan los atajos de la ventana: solo ocultar, minimizar y salir.
    var isBlocking = false
    override var canBecomeKey: Bool { true }
    override func cancelOperation(_ sender: Any?) { onCancel?() }

    /// ⌘W cierra el panel, no la pestaña de detrás.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if isBlocking, event.modifierFlags.contains(.command),
           !["q", "h", "m"].contains(event.charactersIgnoringModifiers ?? "") {
            return true
        }
        if event.modifierFlags.intersection(.deviceIndependentFlagsMask) == .command,
           event.charactersIgnoringModifiers == "w" {
            onCancel?()
            return true
        }
        return super.performKeyEquivalent(with: event)
    }
}

/// Una fila: icono, nombre y «Connected»; a la derecha, el servidor. «Manage Servers» es una fila más, sin ellos.
private final class ServerChoiceCell: NSView {
    private let icon = NSImageView()
    private let name = NSTextField(labelWithString: "")
    private let state = NSTextField(labelWithString: localized("Connected"))
    private let host = NSTextField(labelWithString: "")
    private let isServer: Bool

    init(profile: ServerProfile?, connected: Bool, selected: Bool) {
        isServer = profile != nil
        super.init(frame: .zero)
        name.stringValue = profile?.name ?? localized("Manage Servers")
        host.stringValue = profile?.host ?? ""
        host.alignment = .right
        name.lineBreakMode = .byTruncatingTail
        host.lineBreakMode = .byTruncatingMiddle
        state.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        state.isHidden = !connected
        icon.image = IconButton.symbol("server.rack", size: 14)
        icon.isHidden = !isServer
        name.textColor = selected ? .white : .labelColor
        let secondary = selected ? NSColor.white.withAlphaComponent(0.75) : .secondaryLabelColor
        state.textColor = secondary
        host.textColor = secondary
        icon.contentTintColor = secondary
        [icon, name, state, host].forEach(addSubview)
    }

    required init?(coder: NSCoder) { fatalError("La celda se crea solo desde código") }

    override func layout() {
        super.layout()
        func y(_ height: CGFloat) -> CGFloat { ((bounds.height - height) / 2).rounded() }
        icon.frame = NSRect(x: 16, y: y(18), width: 20, height: 18)
        let left: CGFloat = isServer ? 40 : 17
        let right = bounds.width - 17
        let hostWidth = isServer ? min(ceil(host.cell?.cellSize.width ?? 0), bounds.width * 0.45) : 0
        host.frame = NSRect(x: right - hostWidth, y: y(17), width: hostWidth, height: 17)
        let stateWidth = state.isHidden ? 0 : ceil(state.cell?.cellSize.width ?? 0)
        let room = max(0, host.frame.minX - 8 - left - (stateWidth > 0 ? stateWidth + 8 : 0))
        name.frame = NSRect(x: left, y: y(17), width: min(ceil(name.cell?.cellSize.width ?? 0), room), height: 17)
        state.frame = NSRect(x: name.frame.maxX + 8, y: y(14), width: stateWidth, height: 14)
    }
}

/// Lo que se ve al explorar un servidor: la lista, la contraseña que falta o la espera. Las dos primeras se cierran
/// con Escape o con un clic en la ventana; la espera no se puede cerrar y bloquea la ventana hasta que termina.
final class ServerPalette: NSObject, NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate {
    private enum Mode { case closed, list, password, name, connecting }

    private static let width: CGFloat = 600
    private static let dialogWidth: CGFloat = 340
    private static let rowHeight: CGFloat = 26
    private static let visibleRows = 6

    private let panel = Floating(contentRect: NSRect(x: 0, y: 0, width: 600, height: 100),
                                 styleMask: [.borderless], backing: .buffered, defer: true)
    private let content = TopDown()
    private let search = SearchField()
    private let table = NSTableView()
    private let scroll = NSScrollView()
    private var mode = Mode.closed
    private var monitor: Any?
    private var observer: NSObjectProtocol?
    private weak var anchor: NSView?

    private var profiles: [ServerProfile] = []
    private var shown: [ServerProfile] = []
    private var connected: Set<String> = []
    private var password: SecretField?
    private var remember: NSButton?
    private var passwordName = ""
    private var nameField: SearchField?
    private var onName: ((String) -> Void)?

    var onPick: ((ServerProfile) -> Void)?
    var onManage: (() -> Void)?
    var onPassword: ((_ password: String, _ remember: Bool) -> Void)?
    /// Se cerró sin elegir: cancela lo que estuviera en marcha.
    var onDismiss: (() -> Void)?

    override init() {
        super.init()
        panel.isReleasedWhenClosed = false
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.animationBehavior = .none
        content.wantsLayer = true
        content.layer?.cornerRadius = 10
        content.layer?.masksToBounds = true
        panel.contentView = content
        panel.onCancel = { [weak self] in self?.dismiss() }

        search.controlSize = .large
        search.focusRingType = .none
        search.placeholderString = localized("Go to Server")
        search.setAccessibilityLabel(localized("Go to Server"))
        search.delegate = self

        table.addTableColumn(NSTableColumn(identifier: NSUserInterfaceItemIdentifier("server")))
        table.headerView = nil
        table.style = .plain
        table.backgroundColor = .clear
        table.rowHeight = ServerPalette.rowHeight
        table.intercellSpacing = .zero
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.action = #selector(rowClicked)
        table.setAccessibilityLabel(localized("Servers"))
        scroll.documentView = table
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = false
    }

    // MARK: Estados

    func showList(_ profiles: [ServerProfile], connected: Set<String>, over anchor: NSView) {
        self.profiles = profiles.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
        self.connected = connected
        search.stringValue = ""
        start(.list, over: anchor)
        filter()
        panel.makeFirstResponder(search)
    }

    /// Con las medidas de «Ir a línea». Con «error», sale en el globo del campo.
    func showPassword(for name: String, remember checked: Bool, error: String? = nil, over anchor: NSView) {
        passwordName = name
        start(.password, over: anchor)
        let width = ServerPalette.dialogWidth
        let title = NSTextField(labelWithString: localized("Password for “%@”", name))
        title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        title.lineBreakMode = .byTruncatingTail
        title.frame = NSRect(x: 14, y: 13, width: width - 28, height: 18)
        let caption = NSTextField(labelWithString: localized("Password"))
        caption.sizeToFit()
        caption.frame.origin = NSPoint(x: 16, y: 49)
        let left = caption.frame.maxX + 8
        let field = SecretField(frame: NSRect(x: left, y: 42, width: width - 16 - left, height: 28))
        field.setAccessibilityLabel(localized("Password"))
        let box = NSButton(checkboxWithTitle: localized("Remember password"), target: nil, action: nil)
        box.state = checked ? .on : .off
        box.sizeToFit()
        box.frame.origin = NSPoint(x: left, y: 80)
        let accept = NSButton(title: localized("Connect"), target: self, action: #selector(acceptPassword))
        let cancel = NSButton(title: localized("Cancel"), target: self, action: #selector(cancelClicked))
        accept.keyEquivalent = "\r"
        var right = width - 10
        for button in [accept, cancel] {
            button.bezelStyle = .rounded
            button.sizeToFit()
            let size = max(80, button.frame.width)
            button.frame = NSRect(x: right - size, y: 104, width: size, height: 32)
            right -= size
        }
        [title, caption, field, box, accept, cancel].forEach(content.addSubview)
        password = field
        remember = box
        place(width: width, height: 142)
        panel.makeFirstResponder(field)
        if let error = error { FieldError.show(error, on: field) }
    }

    /// Como el de la contraseña, para nombrar un archivo o una carpeta. «selected» son los caracteres que se
    /// seleccionan desde el principio.
    func showName(title heading: String, value: String, selected: Int, accept label: String, error: String?,
                  over anchor: NSView, done: @escaping (String) -> Void) {
        start(.name, over: anchor)
        let width = ServerPalette.dialogWidth
        let title = NSTextField(labelWithString: heading)
        title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        title.lineBreakMode = .byTruncatingMiddle
        title.frame = NSRect(x: 14, y: 13, width: width - 28, height: 18)
        let caption = NSTextField(labelWithString: localized("Name"))
        caption.sizeToFit()
        caption.frame.origin = NSPoint(x: 16, y: 49)
        let left = caption.frame.maxX + 8
        let field = SearchField.plain()
        field.frame = NSRect(x: left, y: 42, width: width - 16 - left, height: 28)
        field.stringValue = value
        field.placeholderString = ""
        field.setAccessibilityLabel(localized("Name"))
        field.delegate = self
        let accept = NSButton(title: label, target: self, action: #selector(acceptName))
        let cancel = NSButton(title: localized("Cancel"), target: self, action: #selector(cancelClicked))
        accept.keyEquivalent = "\r"
        var right = width - 10
        for button in [accept, cancel] {
            button.bezelStyle = .rounded
            button.sizeToFit()
            let size = max(80, button.frame.width)
            button.frame = NSRect(x: right - size, y: 78, width: size, height: 32)
            right -= size
        }
        [title, caption, field, accept, cancel].forEach(content.addSubview)
        nameField = field
        onName = done
        place(width: width, height: 116)
        panel.makeFirstResponder(field)
        field.currentEditor()?.selectedRange = NSRange(location: 0, length: selected)
        if let error = error { FieldError.show(error, on: field) }
    }

    @objc private func acceptName() {
        guard let field = nameField else { return }
        let name = field.stringValue
        guard ce_remote_valid_name(name) != 0 else {
            return FieldError.show(localized("That name is not valid"), on: field)
        }
        let done = onName
        close()
        done?(name)
    }

    /// Sin botones: un indicador y a quién se conecta, con 16 alrededor.
    func showConnecting(to name: String, over anchor: NSView) {
        start(.connecting, over: anchor)
        panel.isBlocking = true
        let label = NSTextField(labelWithString: localized("Connecting to “%@”…", name))
        label.lineBreakMode = .byTruncatingTail
        let text = min(ceil(label.cell?.cellSize.width ?? 0), 400)
        let spinner = NSProgressIndicator(frame: NSRect(x: 16, y: 16, width: 16, height: 16))
        spinner.style = .spinning
        spinner.controlSize = .small
        spinner.startAnimation(nil)
        label.frame = NSRect(x: 38, y: 15.5, width: text, height: 17)
        content.addSubview(spinner)
        content.addSubview(label)
        place(width: 38 + text + 16, height: 48)
        panel.makeFirstResponder(content)
    }

    /// Cierra sin avisar: quien llama ya sabe qué sigue.
    func close() {
        guard mode != .closed else { return }
        mode = .closed
        panel.isBlocking = false
        if let field = password { FieldError.hide(on: field) }
        if let field = nameField { FieldError.hide(on: field) }
        if let monitor = monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        if let observer = observer { NotificationCenter.default.removeObserver(observer) }
        observer = nil
        let wasKey = panel.isKeyWindow
        let host = panel.parent
        host?.removeChildWindow(panel)
        panel.orderOut(nil)
        content.subviews.forEach { $0.removeFromSuperview() }
        password = nil
        remember = nil
        nameField = nil
        onName = nil
        if wasKey { host?.makeKey() }
    }

    /// Lo que pide la persona; la espera no se abandona.
    func dismiss() {
        guard mode != .closed, mode != .connecting else { return }
        close()
        onDismiss?()
    }

    private func start(_ next: Mode, over anchor: NSView) {
        close()
        mode = next
        self.anchor = anchor
        guard let host = anchor.window else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown]) {
            [weak self, weak host] event in
            guard let self = self, let host = host, event.window === host else { return event }
            if self.mode != .connecting {
                self.dismiss()
                return event
            }
            // Bloqueada: el clic no llega, salvo a cerrar, minimizar y ampliar.
            let onWindowButton = [NSWindow.ButtonType.closeButton, .miniaturizeButton, .zoomButton].contains {
                guard let button = host.standardWindowButton($0) else { return false }
                return button.bounds.contains(button.convert(event.locationInWindow, from: nil))
            }
            return onWindowButton ? event : nil
        }
        // Otra ventana o pestaña con el teclado lo cierra.
        observer = NotificationCenter.default.addObserver(
            forName: NSWindow.didBecomeKeyNotification, object: nil, queue: nil) { [weak self, weak host] note in
            guard let self = self, let key = note.object as? NSWindow, key !== self.panel else { return }
            if key !== host {
                self.dismiss()
            } else if self.mode == .connecting {
                // Más tarde: AppKit aún está dando el teclado a la ventana.
                DispatchQueue.main.async { if self.mode == .connecting { self.panel.makeKey() } }
            }
        }
    }

    /// Centrado sobre el editor; la lista, con su borde de arriba donde lo tendría la paleta de archivos.
    private func place(width: CGFloat, height: CGFloat) {
        guard let anchor = anchor, let host = anchor.window else { return }
        let screen = (host.screen ?? NSScreen.main)?.visibleFrame ?? host.frame
        let area = host.convertToScreen(anchor.convert(anchor.safeAreaRect, to: nil))
        let top = mode == .list ? min(area.midY + 160, screen.maxY - 8) : area.midY + height / 2
        let x = min(max(area.midX - width / 2, screen.minX + 8), screen.maxX - 8 - width)
        let y = max(top - height, screen.minY + 8)
        panel.setFrame(NSRect(x: x.rounded(), y: y.rounded(), width: width.rounded(), height: height), display: true)
        panel.invalidateShadow()
        if panel.parent == nil {
            host.addChildWindow(panel, ordered: .above)
            panel.makeKey()
        }
    }

    // MARK: Lista

    private func filter() {
        let text = search.stringValue
        shown = profiles.filter { text.isEmpty || $0.name.localizedCaseInsensitiveContains(text)
            || $0.host.localizedCaseInsensitiveContains(text) }
        if search.superview == nil {
            content.addSubview(search)
            content.addSubview(scroll)
        }
        table.reloadData()
        table.selectRowIndexes([0], byExtendingSelection: false)
        guard let anchor = anchor, let host = anchor.window else { return }
        let width = min(ServerPalette.width, max(host.frame.width - 120, ServerPalette.dialogWidth))
        let rows = CGFloat(min(shown.count + 1, ServerPalette.visibleRows))
        let list = rows * ServerPalette.rowHeight
        // Del campo a la primera fila, 6; bajo la última, 7, que con el borde suman 8.
        let height = 8 + 28 + 6 + list + 7
        search.frame = NSRect(x: 8, y: 8, width: width - 16, height: 28)
        scroll.frame = NSRect(x: 0, y: 42, width: width, height: list)
        table.tableColumns[0].width = width
        place(width: width, height: height)
    }

    func numberOfRows(in tableView: NSTableView) -> Int { shown.count + 1 }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? { PaletteRowView() }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let profile = shown.indices.contains(row) ? shown[row] : nil
        return ServerChoiceCell(profile: profile, connected: profile.map { connected.contains($0.id) } ?? false,
                                selected: tableView.selectedRow == row)
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        table.reloadData(forRowIndexes: IndexSet(integersIn: 0..<table.numberOfRows),
                         columnIndexes: IndexSet(integer: 0))
    }

    func controlTextDidChange(_ notification: Notification) {
        if let field = nameField { return FieldError.hide(on: field) }
        filter()
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        if mode == .name {
            switch NSStringFromSelector(selector) {
            case "insertNewline:": acceptName()
            case "cancelOperation:": dismiss()
            default: return false
            }
            return true
        }
        switch NSStringFromSelector(selector) {
        case "moveDown:": move(1)
        case "moveUp:": move(-1)
        case "insertNewline:": accept()
        case "cancelOperation:": dismiss()
        default: return false
        }
        return true
    }

    private func move(_ delta: Int) {
        let row = min(max(table.selectedRow + delta, 0), table.numberOfRows - 1)
        table.selectRowIndexes([row], byExtendingSelection: false)
        table.scrollRowToVisible(row)
    }

    private func accept() {
        let row = table.selectedRow
        if shown.indices.contains(row) {
            onPick?(shown[row])
        } else {
            close()
            onManage?()
        }
    }

    @objc private func rowClicked() {
        guard table.clickedRow >= 0 else { return }
        table.selectRowIndexes([table.clickedRow], byExtendingSelection: false)
        accept()
    }

    @objc private func acceptPassword() {
        guard let field = password else { return }
        onPassword?(field.stringValue, remember?.state == .on)
    }

    @objc private func cancelClicked() { dismiss() }
}
