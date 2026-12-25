import AppKit

/// Una pieza de la barra: una etiqueta que, si tiene acción, se resalta al pasar el ratón.
final class StatusItem: NSView {
    private let label = NSTextField(labelWithString: "")
    private var naturalWidth: CGFloat = 0
    private var hovering = false
    private var tracking: NSTrackingArea?
    /// Sin acción, la pieza solo informa.
    var onClick: ((StatusItem) -> Void)?

    override init(frame: NSRect) {
        super.init(frame: frame)
        label.font = .systemFont(ofSize: 11)
        label.textColor = .secondaryLabelColor
        // Si la pieza se queda corta (ventana estrecha), el texto se acorta en vez de pisar a la vecina.
        label.lineBreakMode = .byTruncatingTail
        addSubview(label)
    }

    required init?(coder: NSCoder) { fatalError("La pieza se crea solo desde código") }

    var text: String {
        get { label.stringValue }
        set {
            label.stringValue = newValue
            label.sizeToFit()
            naturalWidth = label.frame.width
            invalidateIntrinsicContentSize()
            needsLayout = true
        }
    }

    private static let padding: CGFloat = 8

    override var intrinsicContentSize: NSSize {
        NSSize(width: naturalWidth + 2 * StatusItem.padding, height: NSView.noIntrinsicMetric)
    }

    override func layout() {
        super.layout()
        label.frame = NSRect(x: StatusItem.padding, y: round((bounds.height - label.frame.height) / 2),
                             width: max(0, min(naturalWidth, bounds.width - 2 * StatusItem.padding)),
                             height: label.frame.height)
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

/// Un selector de la barra de estado: un `NSPopUpButton` nativo, sin borde y pequeño, como los de BBEdit.
/// Muestra un texto propio y no el del elemento elegido, porque sus menús mezclan valores y órdenes.
/// Al abrirse, el elemento marcado como actual queda sobre el botón y el menú se extiende por encima y por debajo.
final class StatusPopUp: NSPopUpButton, NSMenuDelegate {
    /// Llena el menú con `addAction`, `addHeader`, `addSeparator` y `addSubmenu`. Se llama cada vez que se abre.
    var build: (StatusPopUp) -> Void = { _ in }
    private var current: Int?
    private(set) var displayedTitle = ""

    private static let titleFont = NSFont.systemFont(ofSize: 11)
    /// Hueco de los chevrones arriba y abajo, y el aire a los lados del texto.
    private static let chrome: CGFloat = 22

    init() {
        super.init(frame: .zero, pullsDown: false)
        isBordered = false
        controlSize = .small
        font = StatusPopUp.titleFont
        autoenablesItems = false
        if let popUpCell = cell as? NSPopUpButtonCell {
            popUpCell.arrowPosition = .arrowAtCenter
            popUpCell.usesItemFromMenu = false
        }
        menu?.delegate = self
    }

    required init?(coder: NSCoder) { fatalError("El selector se crea solo desde código") }

    /// El texto que se ve en la barra, sea cual sea el elemento elegido.
    func setDisplayedTitle(_ title: String) {
        displayedTitle = title
        (cell as? NSPopUpButtonCell)?.menuItem = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        invalidateIntrinsicContentSize()
        needsLayout = true
        superview?.needsLayout = true
    }

    override var intrinsicContentSize: NSSize {
        let width = (displayedTitle as NSString).size(withAttributes: [.font: StatusPopUp.titleFont]).width
        return NSSize(width: ceil(width) + StatusPopUp.chrome, height: 16)
    }

    /// Vuelve a llenar el menú desde el estado actual.
    func rebuild() {
        removeAllItems()
        current = nil
        build(self)
        if let current = current { selectItem(at: current) }
        // removeAllItems olvida el elemento mostrado.
        setDisplayedTitle(displayedTitle)
    }

    func menuNeedsUpdate(_ menu: NSMenu) { rebuild() }

    func addAction(_ title: String, current isCurrent: Bool = false, checked: Bool = false, enabled: Bool = true,
                   _ handler: @escaping () -> Void) {
        let item = ClosureMenuItem(title, checked: isCurrent || checked, enabled: enabled, handler: handler)
        menu?.addItem(item)
        if isCurrent { current = (menu?.numberOfItems ?? 1) - 1 }
    }

    /// Un título que no se puede elegir.
    func addHeader(_ title: String) {
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.isEnabled = false
        menu?.addItem(item)
    }

    func addSeparator() { menu?.addItem(.separator()) }

    func addSubmenu(_ title: String, enabled: Bool = true, fill: (NSMenu) -> Void) {
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        let submenu = NSMenu(title: title)
        submenu.autoenablesItems = false
        fill(submenu)
        item.submenu = submenu
        item.isEnabled = enabled
        menu?.addItem(item)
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
    /// Dinámico, para que se adapte a la apariencia clara u oscura. La barra de búsqueda usa el mismo fondo.
    static let background = NSColor(name: nil) { appearance in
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
    private let indentation = StatusPopUp()
    private let language = StatusPopUp()
    private let lineEnding = StatusPopUp()
    private let encoding = StatusPopUp()
    /// Solo con la barra lateral oculta.
    let transferView = TransferView(.status)
    var transfer: TransferProgress? {
        didSet {
            guard transfer != oldValue else { return }
            transferView.show(transfer)
            needsLayout = true
        }
    }
    /// De izquierda a derecha en la barra, salvo la posición, que va a la izquierda.
    private var rightViews: [NSView] { [zoom, indentation, language, lineEnding, encoding] }

    /// Pulsar el zoom lo restablece.
    var onZoomClicked: () -> Void = {}

    override init(frame: NSRect) {
        super.init(frame: frame)
        [position, zoom, indentation, language, lineEnding, encoding, transferView].forEach(addSubview)
        zoom.onClick = { [weak self] _ in self?.onZoomClicked() }
        setAccessibilityRole(.group)
    }

    required init?(coder: NSCoder) { fatalError("La barra se crea solo desde código") }

    override var isFlipped: Bool { true }

    /// Las piezas por nombre, para las pruebas y para que la ventana llene sus menús.
    var items: (position: StatusItem, zoom: StatusItem) { (position, zoom) }
    var popUps: (indentation: StatusPopUp, language: StatusPopUp, lineEnding: StatusPopUp, encoding: StatusPopUp) {
        (indentation, language, lineEnding, encoding)
    }

    func apply(_ state: State) {
        var text = localized("Ln %ld, col %ld", state.line, state.column)
        if state.selected > 0 {
            text += "  (" + (state.selected == 1 ? localized("1 selected") : localized("%ld selected", state.selected)) + ")"
        }
        position.text = text
        zoom.isHidden = state.zoomPercent == 100
        zoom.text = "\(state.zoomPercent)%"
        // Los menús se llenan al abrirse: aquí solo cambia lo que se ve.
        indentation.setDisplayedTitle(state.indentation)
        language.setDisplayedTitle(state.language)
        lineEnding.setDisplayedTitle(state.lineEnding)
        encoding.setDisplayedTitle(state.encoding)
        needsLayout = true
    }

    override func layout() {
        super.layout()
        var right = bounds.width - StatusBar.margin
        // Desde el borde derecho: codificación, fin de línea, lenguaje, sangría y zoom.
        for view in rightViews.reversed() where !view.isHidden {
            let size = view.intrinsicContentSize
            let height = size.height == NSView.noIntrinsicMetric ? bounds.height : size.height
            right -= size.width
            view.frame = NSRect(x: right, y: round((bounds.height - height) / 2), width: size.width, height: height)
            right -= 2
        }
        // La posición ocupa lo que dejan los selectores; si no cabe, se acorta.
        let available = max(0, right - StatusBar.margin)
        position.frame = NSRect(x: StatusBar.margin, y: 0,
                                width: min(position.intrinsicContentSize.width, available), height: bounds.height)
        // El indicador, centrado en el hueco entre la posición y los selectores.
        if !transferView.isHidden {
            let width = transferView.intrinsicContentSize.width
            let from = position.frame.maxX + 8
            transferView.frame = NSRect(x: round(from + max(0, (right - from - width) / 2)), y: 0,
                                        width: width, height: bounds.height)
            transferView.needsLayout = true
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

/// El menú de sangría, como Ver › Indentación de Sublime Text. Sus acciones van al lienzo que tenga el foco.
func makeIndentationMenu() -> NSMenu {
    let menu = NSMenu(title: localized("Indentation"))
    func add(_ title: String, _ action: Selector, tag: Int = 0) {
        let item = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
        item.tag = tag
    }
    add(localized("Indent Using Spaces"), #selector(CodeCanvasView.toggleIndentWithSpaces(_:)))
    menu.addItem(.separator())
    for width in 1...8 {
        add(localized("Tab Width: %ld", width), #selector(CodeCanvasView.setTabSize(_:)), tag: width)
    }
    menu.addItem(.separator())
    add(localized("Guess Settings From Document"), #selector(CodeCanvasView.guessIndentation(_:)))
    menu.addItem(.separator())
    add(localized("Convert Indentation to Spaces"), #selector(CodeCanvasView.convertIndentationToSpaces(_:)))
    add(localized("Convert Indentation to Tabs"), #selector(CodeCanvasView.convertIndentationToTabs(_:)))
    return menu
}
