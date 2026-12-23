import AppKit

final class FindBar: NSView, NSSearchFieldDelegate {
    private let engine: Engine
    private let document: UInt64
    private weak var canvas: CodeCanvasView?
    private let query = CountSearchField()
    private let status = NSTextField(labelWithString: "")
    private let mode = NSPopUpButton()
    private let options = NSSegmentedControl(images: [FindBar.caseIcon, FindBar.selectionIcon],
                                             trackingMode: .selectAny, target: nil, action: nil)
    private let arrows = NSSegmentedControl(images: [
        NSImage(systemSymbolName: "chevron.left", accessibilityDescription: localized("Previous Match"))!,
        NSImage(systemSymbolName: "chevron.right", accessibilityDescription: localized("Next Match"))!
    ], trackingMode: .momentary, target: nil, action: nil)
    private lazy var all = button(localized("Find All"), label: localized("Select all matches"), action: #selector(allAction))
    private lazy var done = button(localized("Done"), label: localized("Close search"), action: #selector(closeAction))
    private let replaceField = ReplaceField()
    private lazy var replaceOne = button(localized("Replace"), label: localized("Replace the match"), action: #selector(replaceOneAction))
    private lazy var replaceEvery = button(localized("Replace All"), label: localized("Replace all matches"), action: #selector(replaceAllAction))
    private let first = NSStackView()
    private let second = NSStackView()
    private let third = NSStackView()
    private var narrow: Bool?
    /// Los modos del menú, en su orden.
    private static let modes: [(title: String, flags: UInt32)] = [
        (localized("Contains"), 0),
        (localized("Whole Word"), UInt32(CE_FIND_WHOLE_WORDS)),
        (localized("Starts With"), UInt32(CE_FIND_WORD_START)),
        (localized("Ends With"), UInt32(CE_FIND_WORD_END)),
        (localized("Regular Expression"), UInt32(CE_FIND_REGEX))
    ]
    private var originalScope: TextSelection?
    private var scopeRevision: UInt64?

    init(engine: Engine, document: UInt64, canvas: CodeCanvasView) {
        self.engine = engine
        self.document = document
        self.canvas = canvas
        super.init(frame: .zero)

        setAccessibilityIdentifier("editor:find")
        query.placeholderString = localized("Find")
        query.setAccessibilityLabel(localized("Find in document"))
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
        status.isHidden = true

        for (index, item) in FindBar.modes.enumerated() {
            if index == FindBar.modes.count - 1 { mode.menu?.addItem(.separator()) }
            mode.addItem(withTitle: item.title)
            mode.lastItem?.tag = index
        }
        mode.isBordered = false
        mode.setAccessibilityLabel(localized("Search mode"))
        mode.target = self
        mode.action = #selector(criteriaChanged)

        options.setToolTip(localized("Match Case"), forSegment: 0)
        options.setToolTip(localized("Find in selection only"), forSegment: 1)
        options.target = self
        options.action = #selector(criteriaChanged)
        arrows.setToolTip(localized("Previous Match"), forSegment: 0)
        arrows.setToolTip(localized("Next Match"), forSegment: 1)
        arrows.target = self
        arrows.action = #selector(arrowAction)
        for segment in 0..<2 {
            options.setWidth(31, forSegment: segment)
            arrows.setWidth(23, forSegment: segment)
        }

        replaceField.placeholderString = localized("Replace")
        replaceField.setAccessibilityLabel(localized("Replace with"))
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

    // Fondo y línea superior: sin ellos el margen se confunde con el editor. El fondo es el de la barra de estado,
    // que va justo debajo, para que las dos se vean como un solo bloque.
    override func draw(_ dirtyRect: NSRect) {
        StatusBar.background.setFill()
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
        image.accessibilityDescription = localized("Match Case")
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
        image.accessibilityDescription = localized("In selection only")
        return image
    }()

    deinit { countJob?.cancel() }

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
        cancelCount()
        FieldError.hide(on: query)
        countedRevision = nil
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

    /// Conteo en segundo plano. Cada petición invalida la anterior; solo la última puede publicar su resultado.
    private var countJob: CountJob?
    private var countToken = 0

    private func cancelCount() {
        countJob?.cancel()
        countJob = nil
        countToken += 1
        recount?.cancel()
        recount = nil
    }

    /// Revisión sobre la que se pidió el último recuento; nil si no hay ninguno vigente.
    private var countedRevision: UInt64?
    private var recount: DispatchWorkItem?

    /// El canvas avisa de cualquier cambio de estado. Si el texto cambió desde el último recuento, se recuenta
    /// tras una pausa corta, para no hacerlo en cada tecla de una ráfaga.
    func documentMayHaveChanged() {
        guard !isHidden, !query.stringValue.isEmpty,
              let revision = try? engine.revision(of: document), revision != countedRevision else { return }
        recount?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.updateCount() }
        recount = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.12, execute: work)
    }

    private func updateCount() {
        cancelCount()
        countedRevision = try? engine.revision(of: document)
        guard !query.stringValue.isEmpty else {
            message("")
            return
        }
        if scopeIsStale {
            message(localized("The document changed. Reopen the search."))
            return
        }
        let job: CountJob
        do {
            job = try engine.prepareCount(query.stringValue, flags: flags, scope: scope, in: document)
        } catch {
            show(error)
            return
        }
        countJob = job
        let token = countToken
        let engine = self.engine
        DispatchQueue.global(qos: .userInitiated).async {
            job.perform()
            DispatchQueue.main.async { [weak self] in
                // Si hubo otra petición o la barra se cerró, este resultado ya no sirve.
                guard let self = self, token == self.countToken else { return }
                self.countJob = nil
                do {
                    self.show(count: try engine.finish(job))
                } catch {
                    if (error as? EngineError)?.code == Int32(CE_CANCELLED) {
                        // El texto cambió mientras se contaba: se cuenta de nuevo sobre el texto visible.
                        self.updateCount()
                    } else {
                        self.show(error)
                    }
                }
            }
        }
    }

    /// El recuento va dentro del campo de búsqueda; cualquier otro aviso, en la etiqueta de al lado.
    private func show(count: Int) {
        FieldError.hide(on: query)
        status.stringValue = ""
        status.isHidden = true
        query.countText = count == 1 ? localized("1 match") : localized("%ld matches", count)
    }

    private func message(_ text: String, detail: String? = nil) {
        FieldError.hide(on: query)
        query.countText = ""
        status.stringValue = text
        status.toolTip = detail
        status.isHidden = text.isEmpty
    }

    private func show(_ error: Error) {
        switch (error as? EngineError)?.code {
        case Int32(CE_INVALID_PATTERN):
            // El motivo va junto al campo, sin texto en la barra.
            query.countText = ""
            status.stringValue = ""
            status.isHidden = true
            FieldError.show(localized("Invalid pattern"), on: query)
        case Int32(CE_CANCELLED): message(localized("Search cancelled"))
        case Int32(CE_LIMIT_EXCEEDED):
            message(localized("Costly expression"), detail: localized("The expression takes too long to evaluate. Simplify it; avoid nested repetitions such as (a+)+."))
        default: message(localized("Could not complete the search"))
        }
    }

    private func replace(all: Bool) {
        guard !query.stringValue.isEmpty else {
            message(localized("Type what you want to find"))
            return
        }
        if scopeIsStale {
            message(localized("The document changed. Reopen the search."))
            return
        }
        var flags = self.flags
        if all { flags |= UInt32(CE_FIND_ALL) }
        do {
            let replace = { try self.engine.replace(self.query.stringValue, with: self.replaceField.stringValue,
                                                     flags: flags, scope: self.scope, in: self.document) }
            let replaced = try canvas?.performEdit(replace) ?? replace()
            if all {
                message(replaced == 0 ? localized("No matches")
                    : replaced == 1 ? localized("1 replacement") : localized("%ld replacements", replaced))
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
            message(localized("Type what you want to find"))
            return
        }
        if scopeIsStale {
            message(localized("The document changed. Reopen the search."))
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


/// Imagen que deja pasar los clics al campo que la contiene.
private final class IconView: NSImageView {
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}

/// Campo de búsqueda con un símbolo propio a la izquierda (lupa o lápiz). El de la celda se dibujaba más abajo
/// que el texto la primera vez que se abría la barra; aquí la celda solo conserva el hueco con un botón en blanco
/// y el símbolo es una vista centrada por cálculo, así que no depende de cómo la celda lo dibuje.
class SymbolSearchField: NSSearchField {
    private let icon = IconView()

    override init(frame: NSRect) {
        super.init(frame: frame)
        prepare()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        prepare()
    }

    private func prepare() {
        let blank = NSButtonCell()
        blank.isBordered = false
        blank.image = NSImage(size: NSSize(width: 16, height: 16))
        (cell as? NSSearchFieldCell)?.searchButtonCell = blank
        icon.contentTintColor = .labelColor
        addSubview(icon)
    }

    /// Un símbolo del sistema de 12 pt con el trazo indicado.
    func setSymbol(_ name: String, weight: NSFont.Weight) {
        icon.image = NSImage(systemSymbolName: name, accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 12, weight: weight))
        needsLayout = true
    }

    override func layout() {
        super.layout()
        guard let search = cell as? NSSearchFieldCell else { return }
        let slot = search.searchButtonRect(forBounds: bounds)
        let size = icon.image?.size ?? .zero
        icon.frame = NSRect(x: slot.midX - size.width / 2, y: ((bounds.height - size.height) / 2).rounded(),
                            width: size.width, height: size.height)
    }
}

/// Celda del campo de búsqueda que deja a la derecha del texto un hueco para el recuento.
private final class CountSearchFieldCell: NSSearchFieldCell {
    /// Ancho que se descuenta del texto; lo fija el campo según el recuento que muestre.
    var reserved: CGFloat = 0

    /// Texto en reposo.
    override func searchTextRect(forBounds rect: NSRect) -> NSRect {
        var area = super.searchTextRect(forBounds: rect)
        area.size.width = max(0, area.width - reserved)
        return area
    }

    /// El editor de texto que el sistema coloca al escribir toma su marco de aquí y no de `searchTextRect`:
    /// sin este recorte el texto largo se dibujaba encima del recuento.
    override func titleRect(forBounds rect: NSRect) -> NSRect {
        var area = super.titleRect(forBounds: rect)
        area.size.width = max(0, area.width - reserved)
        return area
    }
}

/// Campo de búsqueda con el número de coincidencias dentro, entre el texto y la «×».
final class CountSearchField: SymbolSearchField {
    override class var cellClass: AnyClass? {
        get { CountSearchFieldCell.self }
        set {}
    }

    private let counter = NSTextField(labelWithString: "")
    /// Separación entre el texto y el recuento, y entre el recuento y la «×»: se midieron en CodeRunner.
    private static let textGap: CGFloat = 5
    private static let cancelOverlap: CGFloat = 3

    /// Vacío oculta el recuento y devuelve todo el ancho al texto.
    var countText: String = "" {
        didSet {
            guard countText != oldValue else { return }
            counter.stringValue = countText
            counter.sizeToFit()
            counter.isHidden = countText.isEmpty
            (cell as? CountSearchFieldCell)?.reserved = countText.isEmpty ? 0
                : counter.frame.width + CountSearchField.textGap
            toolTip = countText.isEmpty ? nil : countText
            setAccessibilityValueDescription(countText.isEmpty ? nil : countText)
            needsLayout = true
        }
    }

    override init(frame: NSRect) {
        super.init(frame: frame)
        setup()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        setup()
    }

    private func setup() {
        setSymbol("magnifyingglass", weight: .semibold)
        // Una sola línea que se desplaza: sin esto el editor de texto no avanza al escribir más de lo que cabe.
        (cell as? NSSearchFieldCell)?.isScrollable = true
        (cell as? NSSearchFieldCell)?.usesSingleLineMode = true
        counter.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        counter.textColor = .secondaryLabelColor
        counter.alignment = .right
        counter.isHidden = true
        addSubview(counter)
    }

    override func layout() {
        super.layout()
        // Si ya se está editando (la barra abre el campo con el recuento vacío), el editor de texto conserva el
        // ancho de entonces: hay que recortarlo a mano cuando aparece o cambia el recuento.
        if let search = cell as? NSSearchFieldCell, let editor = currentEditor() as? NSTextView,
           let clip = editor.superview {
            clip.frame.size.width = search.titleRect(forBounds: bounds).width
        }
        let cancel = (cell as? NSSearchFieldCell)?.cancelButtonRect(forBounds: bounds) ?? .zero
        let right = cancel.width > 0 ? cancel.minX : bounds.maxX - 8
        let size = counter.frame.size
        counter.frame = NSRect(x: right - size.width + CountSearchField.cancelOverlap,
                               y: (bounds.height - size.height) / 2 - 1, width: size.width, height: size.height)
    }
}

/// Campo de reemplazo: mismo aspecto que el de búsqueda, con un lápiz en lugar de la lupa.
final class ReplaceField: SymbolSearchField {
    override init(frame: NSRect) {
        super.init(frame: frame)
        setup()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        setup()
    }

    private func setup() {
        // Trazo grueso: con el peso por omisión el lápiz se ve demasiado fino junto a la lupa de al lado.
        setSymbol("pencil", weight: .heavy)
    }
}
