import AppKit

final class FindBar: NSView, NSTextFieldDelegate {
    private let engine: Engine
    private let document: UInt64
    private weak var canvas: CodeCanvasView?
    private let query = NSTextField()
    private let status = NSTextField(labelWithString: "")
    private let matchCase = NSButton(checkboxWithTitle: "Mayúsculas", target: nil, action: nil)
    private let wholeWords = NSButton(checkboxWithTitle: "Palabra completa", target: nil, action: nil)
    private let regex = NSButton(checkboxWithTitle: "Regex", target: nil, action: nil)
    private let inSelection = NSButton(checkboxWithTitle: "En selección", target: nil, action: nil)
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
        query.setContentHuggingPriority(.defaultLow, for: .horizontal)
        query.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        status.textColor = .secondaryLabelColor
        status.lineBreakMode = .byTruncatingTail

        let commands = NSStackView(views: [
            query,
            button("↑", label: "Coincidencia anterior", action: #selector(previousAction)),
            button("↓", label: "Coincidencia siguiente", action: #selector(nextAction)),
            button("Todas", label: "Seleccionar todas las coincidencias", action: #selector(allAction)),
            button("×", label: "Cerrar búsqueda", action: #selector(closeAction))
        ])
        let options = NSStackView(views: [matchCase, wholeWords, regex, inSelection])
        let layout = NSStackView(views: [commands, options, status])
        layout.orientation = .vertical
        layout.alignment = .leading
        layout.spacing = 4
        layout.translatesAutoresizingMaskIntoConstraints = false
        addSubview(layout)
        NSLayoutConstraint.activate([
            layout.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10),
            layout.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            layout.topAnchor.constraint(equalTo: topAnchor, constant: 6),
            layout.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -6),
            commands.widthAnchor.constraint(equalTo: layout.widthAnchor),
            status.widthAnchor.constraint(equalTo: layout.widthAnchor)
        ])
        isHidden = true
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    private func button(_ title: String, label: String, action: Selector) -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        button.toolTip = label
        button.setAccessibilityLabel(label)
        return button
    }

    func open() {
        if isHidden {
            canvas?.unmarkText()
            let selection = try? engine.selection(of: document)
            originalScope = selection?.isEmpty == false ? selection : nil
            scopeRevision = try? engine.revision(of: document)
            inSelection.state = .off
            inSelection.isEnabled = originalScope != nil
            status.stringValue = ""
            isHidden = false
            superview?.needsLayout = true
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

    @objc private func previousAction() { run(backwards: true, all: false) }
    @objc private func nextAction() { run(backwards: false, all: false) }
    @objc private func allAction() { findAll() }
    @objc private func closeAction() { close(restoreFocus: true) }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch NSStringFromSelector(selector) {
        case "insertNewline:", "insertNewlineIgnoringFieldEditor:":
            run(backwards: NSApp.currentEvent?.modifierFlags.contains(.shift) == true, all: false)
            return true
        case "cancelOperation:":
            close(restoreFocus: true)
            return true
        default:
            return false
        }
    }

    func controlTextDidChange(_ notification: Notification) { status.stringValue = "" }

    private func run(backwards: Bool, all: Bool) {
        guard !query.stringValue.isEmpty else {
            status.stringValue = "Escribe qué quieres buscar"
            return
        }
        var flags: UInt32 = 0
        if backwards { flags |= UInt32(CE_FIND_BACKWARD) }
        if all { flags |= UInt32(CE_FIND_ALL) }
        if matchCase.state == .on { flags |= UInt32(CE_FIND_CASE_SENSITIVE) }
        if wholeWords.state == .on { flags |= UInt32(CE_FIND_WHOLE_WORDS) }
        if regex.state == .on { flags |= UInt32(CE_FIND_REGEX) }
        let scope = inSelection.state == .on ? originalScope : nil
        if scope != nil && (try? engine.revision(of: document)) != scopeRevision {
            status.stringValue = "El documento cambió. Vuelve a abrir la búsqueda."
            return
        }

        do {
            let count = try engine.find(query.stringValue, flags: flags, scope: scope, in: document)
            status.stringValue = count == 0 ? "Sin coincidencias" : ""
            guard count > 0 else { return }
            if all { close(restoreFocus: true) }
            superview?.layoutSubtreeIfNeeded()
            canvas?.selectionChanged()
        } catch let error as EngineError where error.code == Int32(CE_INVALID_PATTERN) {
            status.stringValue = "Patrón de búsqueda inválido"
        } catch let error as EngineError where error.code == Int32(CE_CANCELLED) {
            status.stringValue = "Búsqueda cancelada"
        } catch {
            status.stringValue = "No se pudo completar la búsqueda"
        }
    }
}
