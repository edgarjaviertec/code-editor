import AppKit

final class FindBar: NSView, NSSearchFieldDelegate {
    private let engine: Engine
    private let document: UInt64
    private weak var canvas: CodeCanvasView?
    private let query = NSSearchField()
    private let status = NSTextField(labelWithString: "")
    private let mode = NSPopUpButton()
    private let options = NSSegmentedControl(images: [FindBar.caseIcon, FindBar.selectionIcon],
                                             trackingMode: .selectAny, target: nil, action: nil)
    private let arrows = NSSegmentedControl(images: [
        NSImage(systemSymbolName: "chevron.left", accessibilityDescription: "Coincidencia anterior")!,
        NSImage(systemSymbolName: "chevron.right", accessibilityDescription: "Coincidencia siguiente")!
    ], trackingMode: .momentary, target: nil, action: nil)
    private lazy var all = button("Todas", label: "Seleccionar todas las coincidencias", action: #selector(allAction))
    private lazy var done = button("Listo", label: "Cerrar búsqueda", action: #selector(closeAction))
    private let replaceField = NSTextField()
    private lazy var replaceOne = button("Reemplazar", label: "Reemplazar la coincidencia", action: #selector(replaceOneAction))
    private lazy var replaceEvery = button("Reemplazar todas", label: "Reemplazar todas las coincidencias", action: #selector(replaceAllAction))
    private let first = NSStackView()
    private let second = NSStackView()
    private let third = NSStackView()
    private var narrow: Bool?
    /// Los modos del menú, en su orden.
    private static let modes: [(title: String, flags: UInt32)] = [
        ("Contiene", 0),
        ("Palabra completa", UInt32(CE_FIND_WHOLE_WORDS)),
        ("Empieza por", UInt32(CE_FIND_WORD_START)),
        ("Termina en", UInt32(CE_FIND_WORD_END)),
        ("Expresión regular", UInt32(CE_FIND_REGEX))
    ]
    private var originalScope: TextSelection?
    private var scopeRevision: UInt64?

    init(engine: Engine, document: UInt64, canvas: CodeCanvasView) {
        self.engine = engine
        self.document = document
        self.canvas = canvas
        super.init(frame: .zero)

        setAccessibilityIdentifier("editor:find")
        query.placeholderString = "Buscar en el documento"
        query.setAccessibilityLabel("Buscar en el documento")
        query.setAccessibilityIdentifier("editor:findQuery")
        query.delegate = self
        // La «x» del campo borra sin pasar por el delegado.
        query.target = self
        query.action = #selector(criteriaChanged)
        query.setContentHuggingPriority(.defaultLow, for: .horizontal)
        query.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        query.widthAnchor.constraint(greaterThanOrEqualToConstant: 80).isActive = true

        status.textColor = .secondaryLabelColor
        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        status.lineBreakMode = .byTruncatingTail
        status.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        for (index, item) in FindBar.modes.enumerated() {
            if index == FindBar.modes.count - 1 { mode.menu?.addItem(.separator()) }
            mode.addItem(withTitle: item.title)
            mode.lastItem?.tag = index
        }
        mode.isBordered = false
        mode.setAccessibilityLabel("Modo de búsqueda")
        mode.target = self
        mode.action = #selector(criteriaChanged)

        options.setToolTip("Distinguir mayúsculas", forSegment: 0)
        options.setToolTip("Buscar solo en la selección", forSegment: 1)
        options.target = self
        options.action = #selector(criteriaChanged)
        arrows.setToolTip("Coincidencia anterior", forSegment: 0)
        arrows.setToolTip("Coincidencia siguiente", forSegment: 1)
        arrows.target = self
        arrows.action = #selector(arrowAction)
        for segment in 0..<2 {
            options.setWidth(31, forSegment: segment)
            arrows.setWidth(23, forSegment: segment)
        }

        replaceField.placeholderString = "Reemplazar con"
        replaceField.setAccessibilityLabel("Reemplazar con")
        replaceField.setAccessibilityIdentifier("editor:replaceField")
        replaceField.delegate = self
        replaceField.setContentHuggingPriority(.defaultLow, for: .horizontal)
        replaceField.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        replaceField.widthAnchor.constraint(greaterThanOrEqualToConstant: 80).isActive = true
        third.spacing = 7
        [replaceField, replaceOne, replaceEvery].forEach { third.addArrangedSubview($0) }
        third.isHidden = true

        let rows = NSStackView(views: [first, second, third])
        rows.orientation = .vertical
        rows.alignment = .leading
        rows.spacing = 8
        rows.translatesAutoresizingMaskIntoConstraints = false
        first.spacing = 7
        second.spacing = 7
        addSubview(rows)
        NSLayoutConstraint.activate([
            rows.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10),
            rows.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            rows.topAnchor.constraint(equalTo: topAnchor, constant: 10),
            rows.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -10),
            first.widthAnchor.constraint(equalTo: rows.widthAnchor),
            third.widthAnchor.constraint(equalTo: rows.widthAnchor)
        ])
        arrange(width: 800)
        isHidden = true
    }

    /// En una fila si cabe; si no, en dos. Hay que llamarlo antes de medir el alto.
    func arrange(width: CGFloat) {
        let narrow = width < 600
        guard narrow != self.narrow else { return }
        self.narrow = narrow
        for stack in [first, second] {
            stack.arrangedSubviews.forEach { $0.removeFromSuperview() }
        }
        let top: [NSView] = narrow ? [query, status, arrows, done]
            : [query, status, mode, options, arrows, all, done]
        top.forEach { first.addArrangedSubview($0) }
        if narrow { [mode, options, all].forEach { second.addArrangedSubview($0) } }
        second.isHidden = !narrow
    }

    // Fondo y línea superior: sin ellos el margen se confunde con el editor.
    override func draw(_ dirtyRect: NSRect) {
        NSColor.windowBackgroundColor.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: bounds.height - 1, width: bounds.width, height: 1).fill(using: .sourceOver)
    }

    /// «Aa»: la mayúscula marcada y la minúscula atenuada.
    private static let caseIcon: NSImage = {
        let image = NSImage(size: NSSize(width: 18, height: 13), flipped: false) { _ in
            ("A" as NSString).draw(at: NSPoint(x: 1, y: -1), withAttributes: [
                .font: NSFont.boldSystemFont(ofSize: 11), .foregroundColor: NSColor.black])
            ("a" as NSString).draw(at: NSPoint(x: 11, y: -1), withAttributes: [
                .font: NSFont.systemFont(ofSize: 11), .foregroundColor: NSColor.black.withAlphaComponent(0.5)])
            return true
        }
        image.isTemplate = true
        image.accessibilityDescription = "Distinguir mayúsculas"
        return image
    }()

    /// Un bloque marcado que empieza y termina a media línea.
    private static let selectionIcon: NSImage = {
        let image = NSImage(size: NSSize(width: 16, height: 10), flipped: false) { _ in
            NSColor.black.setFill()
            NSRect(x: 6, y: 5, width: 10, height: 4).fill()
            NSRect(x: 0, y: 1, width: 10, height: 4).fill()
            NSColor.black.withAlphaComponent(0.45).setFill()
            NSRect(x: 0, y: 7, width: 4, height: 2).fill()
            NSRect(x: 12, y: 1, width: 4, height: 2).fill()
            return true
        }
        image.isTemplate = true
        image.accessibilityDescription = "Solo en la selección"
        return image
    }()

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    private func button(_ title: String, label: String, action: Selector) -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        button.toolTip = label
        button.setAccessibilityLabel(label)
        return button
    }

    /// Con «replace» muestra además la fila de reemplazo y deja el foco en la búsqueda.
    func open(replace: Bool = false) {
        third.isHidden = !replace
        if replace { superview?.needsLayout = true }
        if isHidden {
            canvas?.unmarkText()
            let selection = try? engine.selection(of: document)
            originalScope = selection?.isEmpty == false ? selection : nil
            scopeRevision = try? engine.revision(of: document)
            options.setSelected(false, forSegment: 1)
            options.setEnabled(originalScope != nil, forSegment: 1)
            isHidden = false
            superview?.needsLayout = true
            updateCount()
        }
        window?.makeFirstResponder(query)
        query.selectText(nil)
    }

    func findAll() { run(backwards: false, all: true) }

    func close(restoreFocus: Bool) {
        isHidden = true
        superview?.needsLayout = true
        originalScope = nil
        scopeRevision = nil
        if restoreFocus, let canvas = canvas { window?.makeFirstResponder(canvas) }
    }

    @objc private func arrowAction() { run(backwards: arrows.selectedSegment == 0, all: false) }
    @objc private func criteriaChanged() { updateCount() }
    @objc private func allAction() { findAll() }
    @objc private func closeAction() { close(restoreFocus: true) }

    @objc private func replaceOneAction() { replace(all: false) }
    @objc private func replaceAllAction() { replace(all: true) }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch NSStringFromSelector(selector) {
        case "insertNewline:", "insertNewlineIgnoringFieldEditor:":
            if control === replaceField {
                replace(all: false)
                return true
            }
            run(backwards: NSApp.currentEvent?.modifierFlags.contains(.shift) == true, all: false)
            return true
        case "cancelOperation:":
            close(restoreFocus: true)
            return true
        default:
            return false
        }
    }

    func controlTextDidChange(_ notification: Notification) { updateCount() }

    private var flags: UInt32 {
        var flags = FindBar.modes[mode.selectedItem?.tag ?? 0].flags
        if options.isSelected(forSegment: 0) { flags |= UInt32(CE_FIND_CASE_SENSITIVE) }
        return flags
    }

    private var scope: TextSelection? {
        options.isSelected(forSegment: 1) ? originalScope : nil
    }

    private var scopeIsStale: Bool {
        scope != nil && (try? engine.revision(of: document)) != scopeRevision
    }

    private func updateCount() {
        guard !query.stringValue.isEmpty else {
            status.stringValue = ""
            return
        }
        if scopeIsStale {
            status.stringValue = "El documento cambió. Vuelve a abrir la búsqueda."
            return
        }
        do {
            show(count: try engine.count(query.stringValue, flags: flags, scope: scope, in: document))
        } catch {
            show(error)
        }
    }

    private func show(count: Int) {
        status.stringValue = count == 0 ? "Sin coincidencias" : count == 1 ? "1 coincidencia" : "\(count) coincidencias"
    }

    private func show(_ error: Error) {
        switch (error as? EngineError)?.code {
        case Int32(CE_INVALID_PATTERN): status.stringValue = "Patrón inválido"
        case Int32(CE_CANCELLED): status.stringValue = "Búsqueda cancelada"
        default: status.stringValue = "No se pudo completar la búsqueda"
        }
    }

    private func replace(all: Bool) {
        guard !query.stringValue.isEmpty else {
            status.stringValue = "Escribe qué quieres buscar"
            return
        }
        if scopeIsStale {
            status.stringValue = "El documento cambió. Vuelve a abrir la búsqueda."
            return
        }
        var flags = self.flags
        if all { flags |= UInt32(CE_FIND_ALL) }
        do {
            let replace = { try self.engine.replace(self.query.stringValue, with: self.replaceField.stringValue,
                                                     flags: flags, scope: self.scope, in: self.document) }
            let replaced = try canvas?.performEdit(replace) ?? replace()
            if all {
                status.stringValue = replaced == 0 ? "Sin coincidencias"
                    : replaced == 1 ? "1 reemplazo" : "\(replaced) reemplazos"
                if replaced > 0 { close(restoreFocus: true) }
            } else {
                // El motor ya seleccionó la siguiente; la barra puede tener el alcance desfasado.
                updateCount()
            }
        } catch {
            show(error)
        }
    }

    private func run(backwards: Bool, all: Bool) {
        guard !query.stringValue.isEmpty else {
            status.stringValue = "Escribe qué quieres buscar"
            return
        }
        if scopeIsStale {
            status.stringValue = "El documento cambió. Vuelve a abrir la búsqueda."
            return
        }
        var flags = self.flags
        if backwards { flags |= UInt32(CE_FIND_BACKWARD) }
        if all { flags |= UInt32(CE_FIND_ALL) }

        do {
            guard try engine.find(query.stringValue, flags: flags, scope: scope, in: document) > 0 else {
                show(count: 0)
                return
            }
            updateCount()
            if all { close(restoreFocus: true) }
            superview?.layoutSubtreeIfNeeded()
            canvas?.selectionChanged()
        } catch {
            show(error)
        }
    }
}
