import AppKit

/// Lo que acota una búsqueda en archivos. Se recuerda por ventana.
struct ContentOptions: Equatable {
    var caseSensitive = false
    var wholeWords = false
    var regex = false
    /// false: todas las carpetas de la ventana.
    var inDirectory = false
    var directory = ""
    var maskEnabled = false
    var mask = ""

    var flags: UInt32 {
        (caseSensitive ? UInt32(CE_FIND_CASE_SENSITIVE) : 0) | (wholeWords ? UInt32(CE_FIND_WHOLE_WORDS) : 0)
            | (regex ? UInt32(CE_FIND_REGEX) : 0)
    }
    var activeMask: String { maskEnabled ? mask.trimmingCharacters(in: .whitespaces) : "" }
    var directoryPath: String { (directory as NSString).expandingTildeInPath }

    /// Los filtros que pueden dejar la lista vacía; la carpeta no cuenta.
    var activeFilters: [String] {
        var names: [String] = []
        if caseSensitive { names.append("Cc") }
        if wholeWords { names.append("W") }
        if regex { names.append(".*") }
        if !activeMask.isEmpty { names.append(localized("mask %@", activeMask)) }
        return names
    }

    mutating func clearFilters() {
        caseSensitive = false
        wholeWords = false
        regex = false
        maskEnabled = false
    }
}

/// Los controles de «Buscar en archivos». La paleta los coloca; aquí vive lo que significan.
final class ContentControls: NSObject, NSSearchFieldDelegate {
    let caseButton = ContentControls.pill("Cc", help: localized("Match Case"))
    let wordsButton = ContentControls.pill("W", help: localized("Whole Words"))
    let regexButton = ContentControls.pill(".*", help: localized("Regular Expression"))
    let scopeLabel = NSTextField(labelWithString: localized("Search in:"))
    let projectButton = ContentControls.pill(localized("Open Folders"), help: localized("Open Folders"))
    let directoryButton = ContentControls.pill(localized("Folder"), help: localized("Folder"))
    let maskCheck = NSButton(checkboxWithTitle: localized("Mask"), target: nil, action: nil)
    let maskField = ContentControls.field()
    let directoryField = ContentControls.field()
    let chooseButton = NSButton(title: "…", target: nil, action: nil)
    let clearButton = NSButton(title: localized("Clear Filters"), target: nil, action: nil)

    private(set) var options = ContentOptions()
    var onChange: (() -> Void)?
    /// La carpeta que se propone al elegir «Directorio».
    var defaultDirectory: (() -> String)?
    /// Teclas de la lista, también desde estos campos.
    var onCommand: ((Selector) -> Bool)?

    var toggles: [NSButton] { [caseButton, wordsButton, regexButton] }
    var views: [NSView] {
        toggles + [scopeLabel, projectButton, directoryButton, maskCheck, maskField, directoryField, chooseButton, clearButton]
    }

    override init() {
        super.init()
        for button in toggles + [projectButton, directoryButton, maskCheck, chooseButton, clearButton] {
            button.target = self
            button.action = #selector(changed(_:))
            button.refusesFirstResponder = true
        }
        for button in [chooseButton, clearButton] {
            button.bezelStyle = .rounded
            button.controlSize = .small
            button.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        }
        maskCheck.controlSize = .small
        chooseButton.setAccessibilityLabel(localized("Choose Folder"))
        scopeLabel.textColor = .secondaryLabelColor
        scopeLabel.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        for field in [maskField, directoryField] {
            field.delegate = self
            field.usesSingleLineMode = true
        }
        // De una ruta importa el final; de la máscara, el principio.
        directoryField.lineBreakMode = .byTruncatingHead
        maskField.lineBreakMode = .byTruncatingTail
        maskField.placeholderString = "*.php,!*.min.js"
        maskField.setAccessibilityLabel(localized("Mask"))
        directoryField.setAccessibilityLabel(localized("Folder"))
    }

    /// Un campo de búsqueda sin lupa ni ×: así su borde es idéntico al del campo principal.
    private static func field() -> NSSearchField {
        let field = NSSearchField()
        let cell = field.cell as? NSSearchFieldCell
        cell?.searchButtonCell = nil
        cell?.cancelButtonCell = nil
        cell?.sendsWholeSearchString = true
        field.focusRingType = .none
        field.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        return field
    }

    private static func pill(_ title: String, help: String) -> NSButton {
        let button = ArrowButton(title: title, target: nil, action: nil)
        button.bezelStyle = .recessed
        button.setButtonType(.pushOnPushOff)
        button.showsBorderOnlyWhileMouseInside = true
        button.toolTip = help
        button.setAccessibilityLabel(help)
        return button
    }

    /// Pone los controles como dicen las opciones.
    func show(_ options: ContentOptions) {
        self.options = options
        caseButton.state = options.caseSensitive ? .on : .off
        wordsButton.state = options.wholeWords ? .on : .off
        regexButton.state = options.regex ? .on : .off
        projectButton.state = options.inDirectory ? .off : .on
        directoryButton.state = options.inDirectory ? .on : .off
        maskCheck.state = options.maskEnabled ? .on : .off
        if maskField.stringValue != options.mask { maskField.stringValue = options.mask }
        if directoryField.stringValue != options.directory { directoryField.stringValue = options.directory }
    }

    func apply(_ options: ContentOptions) {
        guard options != self.options else { return show(options) }
        show(options)
        onChange?()
    }

    /// Busca en una carpeta concreta.
    func search(directory: String) {
        var next = options
        next.inDirectory = true
        next.directory = directory
        apply(next)
    }

    @objc private func changed(_ sender: NSButton) {
        var next = options
        switch sender {
        case caseButton: next.caseSensitive = sender.state == .on
        case wordsButton: next.wholeWords = sender.state == .on
        case regexButton: next.regex = sender.state == .on
        case projectButton: next.inDirectory = false
        case directoryButton:
            next.inDirectory = true
            if next.directory.isEmpty { next.directory = defaultDirectory?() ?? "" }
        case maskCheck: next.maskEnabled = sender.state == .on
        case clearButton: next.clearFilters()
        case chooseButton: return choose()
        default: return
        }
        apply(next)
    }

    private func choose() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        if !options.directory.isEmpty { panel.directoryURL = URL(fileURLWithPath: options.directoryPath) }
        guard let window = chooseButton.window else { return }
        panel.beginSheetModal(for: window) { [weak self] response in
            if response == .OK, let url = panel.url { self?.search(directory: url.path) }
        }
    }

    func controlTextDidChange(_ notification: Notification) {
        var next = options
        if notification.object as? NSTextField === maskField {
            next.mask = maskField.stringValue
            // Escribir una máscara es querer usarla.
            next.maskEnabled = true
        } else {
            next.directory = directoryField.stringValue
        }
        apply(next)
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        onCommand?(selector) ?? false
    }
}
