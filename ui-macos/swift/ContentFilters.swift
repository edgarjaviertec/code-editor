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
    /// El motor separa con comas: un «;» no filtraría nada y parecería que no hay coincidencias.
    var hasMaskError: Bool { activeMask.contains(";") }
    var directoryPath: String { (directory as NSString).expandingTildeInPath }

    /// Los filtros que pueden dejar la lista vacía; la carpeta no cuenta.
    var activeFilters: [String] {
        var names: [String] = []
        if caseSensitive { names.append(localized("Match case")) }
        if wholeWords { names.append(localized("Words")) }
        if regex { names.append(localized("Regex")) }
        if !activeMask.isEmpty { names.append(localized("File mask")) }
        return names
    }

    /// «Match case, Words & Regex».
    var filterList: String {
        let names = activeFilters
        guard let last = names.last, names.count > 1 else { return names.first ?? "" }
        return names.dropLast().joined(separator: ", ") + " & " + last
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
    /// El ámbito que eligió el usuario, para todas las pestañas y solo mientras la app esté abierta.
    static var chosenInDirectory: Bool?
    let caseButton = ToggleButton("Cc", help: localized("Match Case"))
    let wordsButton = ToggleButton("W", help: localized("Whole Words"))
    let regexButton = ToggleButton(".*", help: localized("Regular Expression"))
    let projectButton = PillButton(localized("All Folders"))
    let directoryButton = PillButton(localized("One Folder"))
    let maskCheck = NSButton(checkboxWithTitle: localized("Mask"), target: nil, action: nil)
    let maskField = ContentControls.field()
    let maskArrow = DropButton(label: localized("Choose Mask"))
    /// Las máscaras que ofrece la flecha.
    var maskItems: [String] = []
    let directoryField = ContentControls.field()
    let chooseButton = IconButton(IconButton.symbol("folder", size: 12), tip: localized("Choose Folder"))
    let clearButton = NSButton(title: localized("Clear all options"), target: nil, action: nil)

    private(set) var options = ContentOptions()
    var onChange: (() -> Void)?
    /// La carpeta que se propone al elegir «Directorio».
    var defaultDirectory: (() -> String)?
    /// Teclas de la lista, también desde estos campos.
    var onCommand: ((Selector) -> Bool)?

    var toggles: [NSButton] { [caseButton, wordsButton, regexButton] }
    var views: [NSView] {
        toggles + [projectButton, directoryButton, maskCheck, maskField, directoryField, chooseButton, clearButton]
    }

    override init() {
        super.init()
        for button in toggles + [projectButton, directoryButton, maskCheck, chooseButton, clearButton] {
            button.target = self
            button.action = #selector(changed(_:))
            button.refusesFirstResponder = true
        }
        // Se ve como un enlace.
        clearButton.isBordered = false
        setClearTitle(localized("Clear all options"))
        maskArrow.target = self
        maskArrow.action = #selector(showMasks)
        maskField.accessories = [maskArrow]
        maskField.showsClear = true
        chooseButton.frame.size = NSSize(width: 22, height: 20)
        directoryField.accessories = [chooseButton]
        maskField.delegate = self
        directoryField.delegate = self
        // De una ruta importa el final; de la máscara, el principio.
        directoryField.lineBreakMode = .byTruncatingHead
        maskField.lineBreakMode = .byTruncatingTail
        maskField.placeholderString = "*.php,!*.min.js"
        maskField.setAccessibilityLabel(localized("Mask"))
        directoryField.setAccessibilityLabel(localized("Folder"))
    }

    /// Un campo de búsqueda sin lupa ni ×: así su borde es idéntico al del campo principal.
    private static func field() -> SearchField {
        let field = SearchField()
        (field.cell as? NSSearchFieldCell)?.searchButtonCell = nil
        (field.cell as? NSSearchFieldCell)?.sendsWholeSearchString = true
        field.showsClear = false
        field.focusRingType = .none
        field.font = .systemFont(ofSize: NSFont.systemFontSize)
        return field
    }

    func setClearTitle(_ title: String) {
        clearButton.attributedTitle = NSAttributedString(string: title, attributes: [
            .font: NSFont.systemFont(ofSize: NSFont.systemFontSize), .foregroundColor: NSColor.linkColor])
    }

    @objc private func showMasks() {
        let menu = NSMenu()
        if maskItems.isEmpty {
            menu.addItem(withTitle: localized("No extensions"), action: nil, keyEquivalent: "")
        }
        for mask in maskItems {
            let item = menu.addItem(withTitle: mask, action: #selector(pickMask(_:)), keyEquivalent: "")
            item.target = self
        }
        menu.minimumWidth = maskField.bounds.width
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: maskField.bounds.height + 4), in: maskField)
    }

    @objc private func pickMask(_ item: NSMenuItem) { choose(mask: item.title) }

    /// Elegir una máscara de la lista es querer usarla.
    func choose(mask: String) {
        var next = options
        next.mask = mask
        next.maskEnabled = true
        apply(next)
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
        maskField.isEnabled = options.maskEnabled
        maskArrow.isEnabled = options.maskEnabled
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
        case projectButton:
            next.inDirectory = false
            ContentControls.chosenInDirectory = false
        case directoryButton:
            ContentControls.chosenInDirectory = true
            next.inDirectory = true
            if next.directory.isEmpty { next.directory = defaultDirectory?() ?? "" }
        case maskCheck:
            next.maskEnabled = sender.state == .on
            apply(next)
            if next.maskEnabled { maskField.window?.makeFirstResponder(maskField) }
            return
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
