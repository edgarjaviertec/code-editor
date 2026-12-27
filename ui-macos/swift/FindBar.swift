import AppKit

final class FindBar: NSView {
    private let engine: Engine
    private let document: UInt64
    private weak var canvas: CodeCanvasView?
    private let query = SearchArea(symbol: "magnifyingglass", weight: .semibold)
    // Trazo grueso: con el peso por omisión el lápiz se ve demasiado fino junto a la lupa.
    private let replaceField = SearchArea(symbol: "pencil", weight: .heavy)
    private let status = NSTextField(labelWithString: "")
    private let caseButton = ToggleButton("Cc", help: localized("Match Case"))
    private let wordsButton = ToggleButton("W", help: localized("Whole Words"))
    private let regexButton = ToggleButton(".*", help: localized("Regular Expression"))
    private let previousButton = IconButton(IconButton.symbol("arrow.up"), tip: localized("Previous Match"),
                                            shortcut: "⇧⌘G")
    private let nextButton = IconButton(IconButton.symbol("arrow.down"), tip: localized("Next Match"), shortcut: "⌘G")
    private let moreButton = IconButton(FindBar.moreIcon, tip: localized("More"))
    private let closeButton = IconButton(IconButton.symbol("xmark"), tip: localized("Close"), shortcut: "⎋")
    private lazy var replaceOne = button(localized("Replace"), action: #selector(replaceOneAction))
    private lazy var replaceEvery = button(localized("Replace All"), action: #selector(replaceAllAction))
    private static let margin: CGFloat = 10
    private static let fieldHeight: CGFloat = 28
    private static let rowGap: CGFloat = 8

    override var isFlipped: Bool { true }

    init(engine: Engine, document: UInt64, canvas: CodeCanvasView) {
        self.engine = engine
        self.document = document
        self.canvas = canvas
        super.init(frame: .zero)

        setAccessibilityIdentifier("editor:find")
        query.placeholderString = localized("Find")
        query.editor.setAccessibilityLabel(localized("Find in document"))
        query.editor.setAccessibilityIdentifier("editor:findQuery")
        query.accessories = [caseButton, wordsButton, regexButton]
        replaceField.placeholderString = localized("Replace")
        replaceField.editor.setAccessibilityLabel(localized("Replace with"))
        replaceField.editor.setAccessibilityIdentifier("editor:replaceField")
        query.onChange = { [weak self] in self?.updateCount() }
        for field in [query, replaceField] {
            field.onCommand = { [weak self, weak field] selector in
                guard let self = self, let field = field else { return false }
                return self.command(selector, in: field)
            }
            field.onHeightChange = { [weak self] in
                self?.needsLayout = true
                self?.superview?.needsLayout = true
            }
        }
        for toggle in [caseButton, wordsButton, regexButton] {
            toggle.target = self
            toggle.action = #selector(criteriaChanged)
        }
        for (button, action) in [(previousButton, #selector(previousAction)), (nextButton, #selector(nextAction)),
                                 (moreButton, #selector(moreAction)), (closeButton, #selector(closeAction))] {
            button.target = self
            button.action = action
        }

        status.textColor = .secondaryLabelColor
        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        status.lineBreakMode = .byTruncatingTail
        status.isHidden = true

        for view in [query, previousButton, nextButton, moreButton, status, closeButton, replaceField, replaceOne,
                     replaceEvery] {
            addSubview(view)
        }
        showReplace(false)
        isHidden = true
    }

    /// Lo que mide la barra: una fila, o dos con «Reemplazar».
    var preferredHeight: CGFloat {
        let replace = replaceField.isHidden ? 0 : FindBar.rowGap + replaceField.preferredHeight
        return 2 * FindBar.margin + query.preferredHeight + replace
    }

    private func showReplace(_ show: Bool) {
        [replaceField, replaceOne, replaceEvery].forEach { $0.isHidden = !show }
        needsLayout = true
    }

    override func layout() {
        super.layout()
        let margin = FindBar.margin, height = FindBar.fieldHeight
        replaceOne.sizeToFit()
        replaceEvery.sizeToFit()
        // Los dos campos miden igual: ceden ancho a lo más largo que tengan a su derecha. Los botones se miden por
        // lo que se ve, sin el margen invisible que reserva AppKit.
        let gap: CGFloat = 8
        let insets = replaceOne.alignmentRectInsets
        let arrows: CGFloat = 3 * 26 + 8 + 26
        let buttons = replaceField.isHidden ? 0 : replaceOne.frame.width + replaceEvery.frame.width
            - 2 * (insets.left + insets.right) + gap
        let width = min(440, max(160, bounds.width - 3 * margin - max(arrows, buttons)))
        query.frame = NSRect(x: margin, y: margin, width: width, height: query.preferredHeight)
        var x = query.frame.maxX + gap
        for button in [previousButton, nextButton, moreButton] {
            if button === moreButton { x += 8 }
            button.frame = NSRect(x: x, y: margin + 2, width: 26, height: 24)
            x += 26
        }
        closeButton.frame = NSRect(x: bounds.width - margin - 26, y: margin + 2, width: 26, height: 24)
        status.frame = NSRect(x: x + 8, y: margin + 7, width: max(0, closeButton.frame.minX - x - 16), height: 14)
        let second = query.frame.maxY + FindBar.rowGap
        replaceField.frame = NSRect(x: margin, y: second, width: width, height: replaceField.preferredHeight)
        var left = replaceField.frame.maxX + gap
        for button in [replaceOne, replaceEvery] {
            let size = button.frame.size
            button.frame = NSRect(x: left - insets.left, y: second + ((height - size.height) / 2).rounded(),
                                  width: size.width, height: size.height)
            left += size.width - insets.left - insets.right + gap
        }
    }

    // Fondo y línea inferior: sin ellos el margen se confunde con el editor.
    override func draw(_ dirtyRect: NSRect) {
        StatusBar.background.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: bounds.height - 1, width: bounds.width, height: 1).fill(using: .sourceOver)
    }

    private static let moreIcon: NSImage = {
        let image = NSImage(size: NSSize(width: 4, height: 14), flipped: false) { _ in
            NSColor.black.setFill()
            for y: CGFloat in [0, 5.5, 11] { NSBezierPath(ovalIn: NSRect(x: 0.5, y: y, width: 3, height: 3)).fill() }
            return true
        }
        image.isTemplate = true
        return image
    }()

    deinit { countJob?.cancel() }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    private func button(_ title: String, action: Selector) -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        button.bezelStyle = .rounded
        button.refusesFirstResponder = true
        return button
    }

    /// Con «replace» muestra además la fila de reemplazo. Se rellena con lo seleccionado y deja el foco en la
    /// búsqueda.
    func open(replace: Bool = false) {
        showReplace(replace)
        if replace { superview?.needsLayout = true }
        let filled = fillFromSelection()
        if !reveal() && filled { updateCount() }
        query.focus()
    }

    /// Muestra la barra sin tocar el foco; dice si estaba cerrada.
    @discardableResult
    private func reveal() -> Bool {
        guard isHidden else { return false }
        canvas?.unmarkText()
        isHidden = false
        superview?.needsLayout = true
        updateCount()
        return true
    }

    /// Lo seleccionado pasa a ser lo que se busca; dice si cambió el campo.
    private func fillFromSelection() -> Bool {
        guard let text = engine.selectedText(of: document) else { return false }
        // Si ya es una coincidencia de lo escrito, se respeta: con expresiones regulares no es el mismo texto.
        if !isHidden && countedPosition > 0 { return false }
        if regexButton.state == .on && text.contains("\n") { regexButton.state = .off }
        let next = regexButton.state == .on ? NSRegularExpression.escapedPattern(for: text) : text
        guard next != query.stringValue else { return false }
        query.stringValue = next
        return true
    }

    func findAll() { run(backwards: false, all: true) }

    /// ⌘G y ⇧⌘G: muestran la barra y saltan, sin sacar el cursor del código; sin nada que buscar, la abren.
    func step(backwards: Bool) {
        guard !query.stringValue.isEmpty else { return open() }
        reveal()
        run(backwards: backwards, all: false)
    }

    /// ⌃⌘G. Con la barra cerrada manda lo seleccionado; sin nada que buscar, la abre.
    func selectAllOccurrences() {
        if isHidden { _ = fillFromSelection() }
        guard !query.stringValue.isEmpty else { return open() }
        findAll()
    }

    var isOpen: Bool { !isHidden }

    func close(restoreFocus: Bool) {
        cancelCount()
        FieldError.hide(on: query)
        HoverTip.hide()
        countedRevision = nil
        canvas?.search = nil
        isHidden = true
        superview?.needsLayout = true
        if restoreFocus, let canvas = canvas { window?.makeFirstResponder(canvas) }
    }

    @objc private func previousAction() { run(backwards: true, all: false) }
    @objc private func nextAction() { run(backwards: false, all: false) }
    @objc private func criteriaChanged() { updateCount() }
    @objc private func allAction() { findAll() }
    @objc private func closeAction() { close(restoreFocus: true) }

    @objc private func moreAction() {
        let menu = NSMenu()
        let next = menu.addItem(withTitle: localized("Select Next Occurrence"), action: #selector(selectNextAction),
                                keyEquivalent: "d")
        let every = menu.addItem(withTitle: localized("Select All Occurrences"), action: #selector(allAction),
                                 keyEquivalent: "g")
        every.keyEquivalentModifierMask = [.control, .command]
        [next, every].forEach { $0.target = self }
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: moreButton.bounds.height + 4), in: moreButton)
    }

    /// Amplía la selección con la coincidencia siguiente; si el cursor no está en ninguna, va a la primera.
    @objc private func selectNextAction() {
        if countedPosition == 0 { return run(backwards: false, all: false) }
        canvas?.selectNextOccurrence(nil)
    }

    @objc private func replaceOneAction() { replace(all: false) }
    @objc private func replaceAllAction() { replace(all: true) }

    /// Option+Enter añade una línea: lo hace el propio editor de texto.
    private func command(_ selector: Selector, in field: SearchArea) -> Bool {
        switch NSStringFromSelector(selector) {
        case "insertNewline:":
            if field === replaceField {
                replace(all: false)
            } else {
                run(backwards: NSApp.currentEvent?.modifierFlags.contains(.shift) == true, all: false)
            }
            return true
        case "insertTab:", "insertBacktab:":
            let other = field === query ? replaceField : query
            if !other.isHidden { other.focus() }
            return true
        case "cancelOperation:":
            close(restoreFocus: true)
            return true
        default:
            return false
        }
    }

    /// Las expresiones regulares no cruzan líneas.
    private var patternError: String {
        regexButton.state == .on && query.stringValue.contains("\n")
            ? localized("Regular expressions can't span lines") : localized("Invalid pattern")
    }

    private var flags: UInt32 {
        var flags: UInt32 = 0
        if caseButton.state == .on { flags |= UInt32(CE_FIND_CASE_SENSITIVE) }
        if wordsButton.state == .on { flags |= UInt32(CE_FIND_WHOLE_WORDS) }
        if regexButton.state == .on { flags |= UInt32(CE_FIND_REGEX) }
        return flags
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
    private var countedSelection: TextSelection?
    private var countedPosition = 0
    private var recount: DispatchWorkItem?

    /// El canvas avisa de cualquier cambio de estado. Si cambió el texto o la selección desde el último recuento,
    /// se recuenta tras una pausa corta, para no hacerlo en cada tecla de una ráfaga.
    func documentMayHaveChanged() {
        guard !isHidden, !query.stringValue.isEmpty,
              let revision = try? engine.revision(of: document),
              revision != countedRevision || (try? engine.selection(of: document)) != countedSelection else { return }
        recount?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.updateCount() }
        recount = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.12, execute: work)
    }

    private func updateCount() {
        cancelCount()
        canvas?.search = query.stringValue.isEmpty ? nil : (query.stringValue, flags)
        countedRevision = try? engine.revision(of: document)
        countedSelection = try? engine.selection(of: document)
        guard !query.stringValue.isEmpty else {
            message("")
            return
        }
        let job: CountJob
        do {
            job = try engine.prepareCount(query.stringValue, flags: flags, scope: nil, in: document)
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
                    self.show(count: try engine.finish(job), position: job.position)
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
    private func show(count: Int, position: Int = 0) {
        FieldError.hide(on: query)
        status.stringValue = ""
        status.isHidden = true
        countedPosition = position
        query.shortCountText = position > 0 ? "\(position)/\(count)" : "\(count)"
        query.countText = position > 0 ? localized("%ld of %ld", position, count)
            : count == 1 ? localized("1 match") : localized("%ld matches", count)
        mark(none: count == 0)
    }

    /// Sin resultados: el texto y el recuento en rojo, y nada a donde ir.
    private func mark(none: Bool) {
        query.textColor = none ? .systemRed : .controlTextColor
        query.countColor = none ? .systemRed : .secondaryLabelColor
        [previousButton, nextButton, moreButton].forEach { $0.isEnabled = !none }
    }

    private func message(_ text: String, detail: String? = nil) {
        FieldError.hide(on: query)
        mark(none: false)
        countedPosition = 0
        query.countText = ""
        status.stringValue = text
        status.toolTip = detail
        status.isHidden = text.isEmpty
    }

    private func show(_ error: Error) {
        switch (error as? EngineError)?.code {
        case Int32(CE_INVALID_PATTERN):
            // El motivo va junto al campo, sin texto en la barra.
            mark(none: false)
            [previousButton, nextButton, moreButton].forEach { $0.isEnabled = false }
            query.countText = ""
            status.stringValue = ""
            status.isHidden = true
            FieldError.show(patternError, on: query)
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
        var flags = self.flags
        if all { flags |= UInt32(CE_FIND_ALL) }
        do {
            let replace = { try self.engine.replace(self.query.stringValue, with: self.replaceField.stringValue,
                                                     flags: flags, scope: nil, in: self.document) }
            let replaced = try canvas?.performEdit(replace) ?? replace()
            if all {
                message(replaced == 0 ? localized("No matches")
                    : replaced == 1 ? localized("1 replacement") : localized("%ld replacements", replaced))
                if replaced > 0 { close(restoreFocus: true) }
            } else {
                // El motor ya seleccionó la siguiente.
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
        var flags = self.flags
        if backwards { flags |= UInt32(CE_FIND_BACKWARD) }
        if all { flags |= UInt32(CE_FIND_ALL) }

        do {
            guard try engine.find(query.stringValue, flags: flags, scope: nil, in: document) > 0 else {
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

