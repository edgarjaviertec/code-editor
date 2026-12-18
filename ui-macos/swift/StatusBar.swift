import AppKit

/// Una pieza de la barra: una etiqueta que, si tiene acción, se resalta al pasar el ratón.
final class StatusItem: NSView {
    private let label = NSTextField(labelWithString: "")
    private var hovering = false
    private var tracking: NSTrackingArea?
    /// Sin acción, la pieza solo informa.
    var onClick: ((StatusItem) -> Void)?

    override init(frame: NSRect) {
        super.init(frame: frame)
        label.font = .systemFont(ofSize: 11)
        label.textColor = .secondaryLabelColor
        label.lineBreakMode = .byClipping
        addSubview(label)
    }

    required init?(coder: NSCoder) { fatalError("La pieza se crea solo desde código") }

    var text: String {
        get { label.stringValue }
        set {
            label.stringValue = newValue
            label.sizeToFit()
            invalidateIntrinsicContentSize()
            needsLayout = true
        }
    }

    private static let padding: CGFloat = 8

    override var intrinsicContentSize: NSSize {
        NSSize(width: label.frame.width + 2 * StatusItem.padding, height: NSView.noIntrinsicMetric)
    }

    override func layout() {
        super.layout()
        label.frame.origin = NSPoint(x: StatusItem.padding, y: round((bounds.height - label.frame.height) / 2))
    }

    override func draw(_ dirtyRect: NSRect) {
        guard onClick != nil && hovering else { return }
        NSColor.labelColor.withAlphaComponent(0.08).setFill()
        let plate = bounds.insetBy(dx: 0, dy: 3)
        NSBezierPath(roundedRect: plate, xRadius: 4, yRadius: 4).fill()
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let tracking = tracking { removeTrackingArea(tracking) }
        let area = NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                                  owner: self)
        addTrackingArea(area)
        tracking = area
    }

    override func mouseEntered(with event: NSEvent) { hovering = true; needsDisplay = true }
    override func mouseExited(with event: NSEvent) { hovering = false; needsDisplay = true }

    override func mouseDown(with event: NSEvent) {
        if onClick == nil { super.mouseDown(with: event) }
    }

    override func mouseUp(with event: NSEvent) {
        guard onClick != nil, bounds.contains(convert(event.locationInWindow, from: nil)) else { return }
        onClick?(self)
    }
}

/// La barra inferior del editor, con los colores y la tipografía del sistema: posición del cursor,
/// zoom, sangría, lenguaje, fin de línea y codificación.
final class StatusBar: NSView {
    struct State: Equatable {
        var line = 1
        var column = 1
        /// Unidades UTF-16 seleccionadas; 0 si no hay selección.
        var selected = 0
        var zoomPercent = 100
        var indentation = ""
        var language = ""
        var lineEnding = ""
        var encoding = ""
    }

    /// Casi el color del texto, apenas teñido de ventana: más clara que la barra de título y la lateral.
    /// Dinámico, para que se adapte a la apariencia clara u oscura.
    private static let background = NSColor(name: nil) { appearance in
        var result = NSColor.windowBackgroundColor
        appearance.performAsCurrentDrawingAppearance {
            result = NSColor.windowBackgroundColor.blended(withFraction: 0.6, of: .textBackgroundColor)
                ?? NSColor.windowBackgroundColor
        }
        return result
    }

    static let height: CGFloat = 24
    private static let margin: CGFloat = 8

    private let position = StatusItem()
    private let zoom = StatusItem()
    private let indentation = StatusItem()
    private let language = StatusItem()
    private let lineEnding = StatusItem()
    private let encoding = StatusItem()
    /// De izquierda a derecha en la barra, salvo la posición, que va a la izquierda.
    private var rightItems: [StatusItem] { [zoom, indentation, language, lineEnding, encoding] }

    /// Pulsar el zoom lo restablece.
    var onZoomClicked: () -> Void = {}
    /// Pulsar la sangría, el lenguaje, el fin de línea o la codificación abre su menú; recibe la pieza.
    var onIndentationClicked: (NSView) -> Void = { _ in }
    var onLanguageClicked: (NSView) -> Void = { _ in }
    var onLineEndingClicked: (NSView) -> Void = { _ in }
    var onEncodingClicked: (NSView) -> Void = { _ in }

    override init(frame: NSRect) {
        super.init(frame: frame)
        [position, zoom, indentation, language, lineEnding, encoding].forEach(addSubview)
        zoom.onClick = { [weak self] _ in self?.onZoomClicked() }
        indentation.onClick = { [weak self] item in self?.onIndentationClicked(item) }
        language.onClick = { [weak self] item in self?.onLanguageClicked(item) }
        lineEnding.onClick = { [weak self] item in self?.onLineEndingClicked(item) }
        encoding.onClick = { [weak self] item in self?.onEncodingClicked(item) }
        setAccessibilityRole(.group)
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    override var isFlipped: Bool { true }

    /// Pieza por nombre, para las pruebas.
    var items: (position: StatusItem, zoom: StatusItem, indentation: StatusItem, language: StatusItem,
                lineEnding: StatusItem, encoding: StatusItem) {
        (position, zoom, indentation, language, lineEnding, encoding)
    }

    func apply(_ state: State) {
        var text = "Lín. \(state.line), col. \(state.column)"
        if state.selected > 0 {
            text += "  (\(state.selected) \(state.selected == 1 ? "seleccionado" : "seleccionados"))"
        }
        position.text = text
        zoom.isHidden = state.zoomPercent == 100
        zoom.text = "\(state.zoomPercent)%"
        indentation.text = state.indentation
        language.text = state.language
        lineEnding.text = state.lineEnding
        encoding.text = state.encoding
        needsLayout = true
    }

    override func layout() {
        super.layout()
        position.frame = NSRect(x: StatusBar.margin, y: 0, width: position.intrinsicContentSize.width, height: bounds.height)
        var right = bounds.width - StatusBar.margin
        // Desde el borde derecho: codificación, fin de línea, lenguaje, sangría y zoom.
        for item in rightItems.reversed() where !item.isHidden {
            let width = item.intrinsicContentSize.width
            right -= width
            item.frame = NSRect(x: right, y: 0, width: width, height: bounds.height)
            right -= 2
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        StatusBar.background.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: 0, width: bounds.width, height: 1).fill()
    }
}

/// Un elemento de menú que ejecuta un cierre, con marca opcional.
final class ClosureMenuItem: NSMenuItem {
    private let handler: () -> Void

    init(_ title: String, checked: Bool = false, enabled: Bool = true, handler: @escaping () -> Void) {
        self.handler = handler
        super.init(title: title, action: #selector(run), keyEquivalent: "")
        target = self
        state = checked ? .on : .off
        isEnabled = enabled
    }

    required init(coder: NSCoder) { fatalError("El elemento se crea solo desde código") }

    @objc private func run() { handler() }
}

/// Abre el menú sobre la pieza de la barra, que está en el borde inferior: hacia arriba, pegado a la barra
/// y con su borde derecho en el de la pieza, sin salirse de la ventana por la izquierda.
func popUpAbove(_ menu: NSMenu, from item: NSView) {
    let left = max(-item.convert(item.bounds.origin, to: nil).x, item.bounds.width - menu.size.width)
    menu.popUp(positioning: nil, at: NSPoint(x: left, y: item.bounds.height + menu.size.height), in: item)
}

/// El menú de sangría, como Ver › Indentación de Sublime Text. Sus acciones van al lienzo que tenga el foco.
func makeIndentationMenu() -> NSMenu {
    let menu = NSMenu(title: "Sangría")
    func add(_ title: String, _ action: Selector, tag: Int = 0) {
        let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
        item.tag = tag
    }
    add("Indentar con espacios", #selector(CodeCanvasView.toggleIndentWithSpaces(_:)))
    menu.addItem(.separator())
    for width in 1...8 {
        add("Ancho de tabulación: \(width)", #selector(CodeCanvasView.setTabSize(_:)), tag: width)
    }
    menu.addItem(.separator())
    add("Adivinar ajustes del documento", #selector(CodeCanvasView.guessIndentation(_:)))
    menu.addItem(.separator())
    add("Convertir sangría a espacios", #selector(CodeCanvasView.convertIndentationToSpaces(_:)))
    add("Convertir sangría a tabulaciones", #selector(CodeCanvasView.convertIndentationToTabs(_:)))
    return menu
}
