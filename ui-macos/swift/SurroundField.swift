import AppKit

/// El campo flotante de «Envolver con… → Emmet»: se pone rojo mientras la abreviatura no sirve.
final class SurroundField: NSViewController, NSTextFieldDelegate {
    private let field = NSTextField()
    private let check: (String) -> WrapStatus
    private let accept: (String) -> Void
    private let cancel: () -> Void

    init(initial: String, check: @escaping (String) -> WrapStatus, accept: @escaping (String) -> Void,
         cancel: @escaping () -> Void) {
        self.check = check
        self.accept = accept
        self.cancel = cancel
        super.init(nibName: nil, bundle: nil)
        field.stringValue = initial
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    override func loadView() {
        // El anillo de foco sobresale del campo: con 10 entre las cajas se ven 8 alrededor.
        let margin: CGFloat = 10
        view = NSView()
        field.placeholderString = localized("Abbreviation")
        field.delegate = self
        field.drawsBackground = true
        field.backgroundColor = .textBackgroundColor
        field.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(field)
        NSLayoutConstraint.activate([
            field.widthAnchor.constraint(equalToConstant: 260),
            field.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: margin),
            field.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -margin),
            field.topAnchor.constraint(equalTo: view.topAnchor, constant: margin),
            field.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -margin),
        ])
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        view.window?.makeFirstResponder(field)
        field.currentEditor()?.selectAll(nil)
    }

    func controlTextDidChange(_ notification: Notification) {
        let valid = check(field.stringValue) == .ok
        let color = valid ? .textBackgroundColor
            : NSColor.textBackgroundColor.blended(withFraction: 0.25, of: .systemRed) ?? .systemRed
        field.backgroundColor = color
        // Mientras se escribe, quien pinta el fondo es el editor del campo.
        (field.currentEditor() as? NSTextView)?.backgroundColor = color
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.insertNewline(_:)):
            if check(field.stringValue) == .ok { accept(field.stringValue) }
            return true
        case #selector(NSResponder.cancelOperation(_:)):
            cancel()
            return true
        default: return false
        }
    }
}
