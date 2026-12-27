import AppKit

/// La etiqueta oscura de los botones de icono, con el nombre y el atajo. Las nativas no se pueden pintar.
/// Solo hay una a la vez.
enum HoverTip {
    private static var panel: NSPanel?
    private static var pending: Timer?
    private static weak var owner: NSView?
    private static var observer: NSObjectProtocol?
    private static let delay: TimeInterval = 0.5
    private static let gap: CGFloat = 6

    /// El texto visible y el botón al que pertenece; nil si no hay ninguna a la vista.
    static var shown: (text: String, view: NSView)? {
        guard let view = owner, let label = panel?.contentView?.subviews.first as? NSTextField else { return nil }
        return (label.stringValue, view)
    }

    static func schedule(_ title: String, shortcut: String, for view: NSView) {
        hide()
        pending = Timer.scheduledTimer(withTimeInterval: delay, repeats: false) { [weak view] _ in
            if let view = view { present(title, shortcut: shortcut, for: view) }
        }
    }

    static func present(_ title: String, shortcut: String, for view: NSView) {
        hide()
        guard let window = view.window, !view.isHiddenOrHasHiddenAncestor else { return }
        let text = NSMutableAttributedString(string: title, attributes: [
            .font: NSFont.systemFont(ofSize: 12, weight: .semibold), .foregroundColor: NSColor.white])
        if !shortcut.isEmpty {
            text.append(NSAttributedString(string: "   " + shortcut, attributes: [
                .font: NSFont.systemFont(ofSize: 12), .foregroundColor: NSColor(white: 0.66, alpha: 1)]))
        }
        let label = NSTextField(labelWithAttributedString: text)
        label.sizeToFit()
        let size = NSSize(width: ceil(label.frame.width) + 20, height: ceil(label.frame.height) + 12)
        label.frame.origin = NSPoint(x: 10, y: 6)
        let box = NSView(frame: NSRect(origin: .zero, size: size))
        box.wantsLayer = true
        box.layer?.backgroundColor = NSColor(srgbRed: 39 / 255, green: 40 / 255, blue: 46 / 255, alpha: 1).cgColor
        box.layer?.cornerRadius = 6
        box.addSubview(label)

        let tip = NSPanel(contentRect: NSRect(origin: .zero, size: size),
                          styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        tip.isReleasedWhenClosed = false
        tip.isOpaque = false
        tip.backgroundColor = .clear
        tip.hasShadow = true
        tip.ignoresMouseEvents = true
        tip.contentView = box
        let target = window.convertToScreen(view.convert(view.bounds, to: nil))
        var origin = NSPoint(x: target.midX - size.width / 2, y: target.minY - gap - size.height)
        if let screen = window.screen?.visibleFrame {
            if origin.y < screen.minY { origin.y = target.maxY + gap }
            origin.x = min(max(origin.x, screen.minX + 4), screen.maxX - size.width - 4)
        }
        tip.setFrameOrigin(origin)
        window.addChildWindow(tip, ordered: .above)
        panel = tip
        owner = view
        observer = NotificationCenter.default.addObserver(
            forName: NSApplication.didResignActiveNotification, object: nil, queue: nil) { _ in hide() }
    }

    /// Con `view`, solo si la etiqueta es suya.
    static func hide(for view: NSView? = nil) {
        if let view = view, let owner = owner, owner !== view { return }
        pending?.invalidate()
        pending = nil
        if let observer = observer { NotificationCenter.default.removeObserver(observer) }
        observer = nil
        if let tip = panel {
            tip.parent?.removeChildWindow(tip)
            tip.orderOut(nil)
        }
        panel = nil
        owner = nil
    }
}

/// Un botón que puede quedar encima de un campo de texto y conserva la flecha.
class ArrowButton: NSButton {
    private var pointerArea: NSTrackingArea?

    // Encima del campo de texto los rectángulos de puntero de AppKit no bastan: se pone a cada movimiento.
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let area = pointerArea { removeTrackingArea(area) }
        let area = NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .cursorUpdate,
                                                         .activeInKeyWindow, .inVisibleRect], owner: self)
        addTrackingArea(area)
        pointerArea = area
    }

    override func mouseMoved(with event: NSEvent) { NSCursor.arrow.set() }
    override func mouseEntered(with event: NSEvent) { NSCursor.arrow.set() }
    override func cursorUpdate(with event: NSEvent) { NSCursor.arrow.set() }
}

/// Botón de icono o de símbolo: sin borde, con fondo gris claro bajo el puntero, del color de acento muy claro
/// cuando está activo y con la etiqueta oscura.
class IconButton: ArrowButton {
    private(set) var tip = ""
    private(set) var shortcut = ""
    var isRound = false
    private var isHovered = false

    convenience init(_ image: NSImage?, tip: String, shortcut: String = "") {
        self.init(frame: NSRect(x: 0, y: 0, width: 26, height: 24))
        self.image = image
        imagePosition = .imageOnly
        contentTintColor = .secondaryLabelColor
        describe(tip, shortcut: shortcut)
    }

    override init(frame: NSRect) {
        super.init(frame: frame)
        isBordered = false
        refusesFirstResponder = true
    }

    required init?(coder: NSCoder) { fatalError("El botón se crea solo desde código") }

    func describe(_ tip: String, shortcut: String = "") {
        self.tip = tip
        self.shortcut = shortcut
        setAccessibilityLabel(tip)
    }

    static func symbol(_ name: String, size: CGFloat = 13, weight: NSFont.Weight = .regular) -> NSImage? {
        NSImage(systemSymbolName: name, accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: size, weight: weight))
    }

    override var state: NSControl.StateValue {
        didSet { needsDisplay = true }
    }

    override var isEnabled: Bool {
        didSet {
            if !isEnabled { isHovered = false }
            needsDisplay = true
        }
    }

    override func mouseEntered(with event: NSEvent) {
        super.mouseEntered(with: event)
        // Apagado también dice qué es.
        if !tip.isEmpty { HoverTip.schedule(tip, shortcut: shortcut, for: self) }
        isHovered = isEnabled
        needsDisplay = true
    }

    override func mouseExited(with event: NSEvent) {
        HoverTip.hide(for: self)
        isHovered = false
        needsDisplay = true
    }

    override func mouseDown(with event: NSEvent) {
        HoverTip.hide(for: self)
        super.mouseDown(with: event)
        // Tras un menú no llega la salida del puntero.
        if let window = window, !bounds.contains(convert(window.mouseLocationOutsideOfEventStream, from: nil)) {
            resetHover()
        }
    }

    private var resignObserver: NSObjectProtocol?

    // Con un diálogo encima o en otra aplicación tampoco llega: se quita al perder el teclado.
    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if let observer = resignObserver { NotificationCenter.default.removeObserver(observer) }
        resignObserver = window.map { window in
            NotificationCenter.default.addObserver(forName: NSWindow.didResignKeyNotification, object: window,
                                                   queue: nil) { [weak self] _ in self?.resetHover() }
        }
    }

    deinit {
        if let observer = resignObserver { NotificationCenter.default.removeObserver(observer) }
    }

    override func viewDidHide() {
        super.viewDidHide()
        HoverTip.hide(for: self)
        isHovered = false
    }

    override func viewWillMove(toWindow newWindow: NSWindow?) {
        super.viewWillMove(toWindow: newWindow)
        if newWindow == nil {
            HoverTip.hide(for: self)
            isHovered = false
        }
    }

    private func resetHover() {
        isHovered = false
        needsDisplay = true
    }

    /// Los que se quedan activados lo dicen; los demás cambian «state» un instante al pulsarlos.
    var staysActive = false
    var isActive: Bool { staysActive && state == .on }

    override func draw(_ dirtyRect: NSRect) {
        if isActive || isHovered {
            (isActive ? NSColor.controlAccentColor.withAlphaComponent(0.2)
                      : NSColor.labelColor.withAlphaComponent(isHighlighted ? 0.16 : 0.09)).setFill()
            if isRound {
                NSBezierPath(ovalIn: bounds).fill()
            } else {
                NSBezierPath(roundedRect: bounds, xRadius: 5, yRadius: 5).fill()
            }
        }
        drawContent()
    }

    func drawContent() { super.draw(bounds) }
}

/// Cc, W y .*: símbolos de texto que se quedan marcados.
final class ToggleButton: IconButton {
    convenience init(_ title: String, help: String) {
        self.init(frame: NSRect(x: 0, y: 0, width: 24, height: 20))
        self.title = title
        setButtonType(.pushOnPushOff)
        staysActive = true
        describe(help)
    }

    override func drawContent() {
        let text = NSAttributedString(string: title, attributes: [
            .font: NSFont.systemFont(ofSize: 12),
            .foregroundColor: state == .on ? NSColor.labelColor : .secondaryLabelColor])
        let size = text.size()
        text.draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2))
    }
}

/// La × para vaciar un campo: sin fondo en reposo y dentro de un círculo gris muy claro con el puntero encima.
final class ClearButton: IconButton {
    override init(frame: NSRect) {
        super.init(frame: frame)
        imagePosition = .imageOnly
        contentTintColor = .secondaryLabelColor
        image = IconButton.symbol("xmark", size: 10, weight: .medium)
        isRound = true
        describe(localized("Clear"))
    }

    required init?(coder: NSCoder) { fatalError("El botón se crea solo desde código") }
}

/// Imagen que deja pasar los clics al campo que la contiene.
private final class IconView: NSImageView {
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}

/// El campo de búsqueda de toda la app: la × propia y, dentro y a la derecha, un recuento y sus botones.
final class SearchField: NSSearchField, BoxedField {
    override class var cellClass: AnyClass? {
        get { SearchFieldCell.self }
        set {}
    }

    private let clear = ClearButton(frame: NSRect(x: 0, y: 0, width: 18, height: 18))
    private let counter = NSTextField(labelWithString: "")
    /// Separación entre el texto y lo que va a su derecha.
    private static let textGap: CGFloat = 5

    var showsClear = true {
        didSet { needsLayout = true }
    }
    /// Botones dentro del campo, de izquierda a derecha, con su tamaño ya puesto.
    var accessories: [NSView] = [] {
        didSet {
            oldValue.filter { $0.superview === self }.forEach { $0.removeFromSuperview() }
            accessories.forEach(addSubview)
            needsLayout = true
        }
    }
    /// Vacío oculta el recuento y devuelve el ancho al texto.
    var countText = "" {
        didSet {
            guard countText != oldValue else { return }
            counter.stringValue = countText
            counter.sizeToFit()
            setAccessibilityValueDescription(countText.isEmpty ? nil : countText)
            needsLayout = true
        }
    }
    var countColor: NSColor = .secondaryLabelColor {
        didSet { counter.textColor = countColor }
    }

    override var stringValue: String {
        didSet { needsLayout = true }
    }

    /// Relleno distinto del habitual, para avisar de que lo escrito no sirve.
    var tint: NSColor? {
        didSet { needsDisplay = true }
    }

    /// Sin lupa ni ×: el mismo campo de una línea para máscaras, rutas y abreviaturas.
    static func plain() -> SearchField {
        let field = SearchField()
        (field.cell as? NSSearchFieldCell)?.searchButtonCell = nil
        (field.cell as? NSSearchFieldCell)?.sendsWholeSearchString = true
        field.showsClear = false
        field.font = .systemFont(ofSize: NSFont.systemFontSize)
        return field
    }

    // El borde de foco es parte del marco: hay que repintarlo al entrar y al salir.
    override func becomeFirstResponder() -> Bool {
        defer { needsDisplay = true }
        return super.becomeFirstResponder()
    }

    override func textDidEndEditing(_ notification: Notification) {
        super.textDidEndEditing(notification)
        needsDisplay = true
    }

    override var isEnabled: Bool {
        didSet { needsLayout = true }
    }

    override init(frame: NSRect) {
        super.init(frame: frame)
        (cell as? NSSearchFieldCell)?.cancelButtonCell = nil
        // Una sola línea que se desplaza: sin esto el editor de texto no avanza al escribir más de lo que cabe.
        (cell as? NSSearchFieldCell)?.isScrollable = true
        (cell as? NSSearchFieldCell)?.usesSingleLineMode = true
        counter.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        counter.textColor = countColor
        // El anillo del sistema: el foco se marca en el borde del campo.
        focusRingType = .none
        clear.target = self
        clear.action = #selector(clearText)
        clear.isHidden = true
        addSubview(counter)
        addSubview(clear)
    }

    required init?(coder: NSCoder) { fatalError("El campo se crea solo desde código") }

    @objc private func clearText() {
        stringValue = ""
        window?.makeFirstResponder(self)
        delegate?.controlTextDidChange?(
            Notification(name: NSControl.textDidChangeNotification, object: self))
    }

    override func textDidChange(_ notification: Notification) {
        super.textDidChange(notification)
        needsLayout = true
    }

    override func layout() {
        super.layout()
        var x = bounds.maxX - 4
        func place(_ view: NSView, gap: CGFloat) {
            let size = view.frame.size
            x -= size.width
            view.frame = NSRect(x: x, y: ((bounds.height - size.height) / 2).rounded(), width: size.width,
                                height: size.height)
            x -= gap
        }
        for view in accessories.reversed() where !view.isHidden { place(view, gap: 2) }
        clear.isHidden = !showsClear || !isEnabled || stringValue.isEmpty
        if !clear.isHidden { place(clear, gap: 4) }
        counter.isHidden = countText.isEmpty
        if !counter.isHidden { place(counter, gap: 0) }
        let reserved = x < bounds.maxX - 4 ? bounds.maxX - x + SearchField.textGap : 0
        if let search = cell as? SearchFieldCell {
            search.reserved = reserved
            // Si ya se está editando, el editor de texto conserva el ancho de antes: se recorta a mano.
            if let editor = currentEditor() as? NSTextView, let clip = editor.superview {
                clip.frame.size.width = max(0, search.titleRect(forBounds: bounds).maxX - clip.frame.minX)
            }
            window?.invalidateCursorRects(for: self)
        }
        needsDisplay = true
    }
}

/// El marco de todos los campos de texto de la app. Apagado queda sin relleno, del color de lo que lo rodea.
/// El foco solo cambia el color del borde: un anillo por fuera invadiría los márgenes.
func drawFieldBox(_ bounds: NSRect, enabled: Bool = true, focused: Bool = false,
                  fill: NSColor = .textBackgroundColor) {
    let box = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 6, yRadius: 6)
    if enabled {
        fill.setFill()
        box.fill()
    }
    (focused ? NSColor.controlAccentColor : NSColor.labelColor.withAlphaComponent(0.16)).setStroke()
    box.stroke()
}

/// El campo de contraseñas, con el marco y el foco de los demás.
final class SecretField: NSSecureTextField, BoxedField {
    override class var cellClass: AnyClass? {
        get { SecretFieldCell.self }
        set {}
    }

    override init(frame: NSRect) {
        super.init(frame: frame)
        isBordered = false
        drawsBackground = false
        focusRingType = .none
        font = .systemFont(ofSize: NSFont.systemFontSize)
        (cell as? NSTextFieldCell)?.isScrollable = true
        (cell as? NSTextFieldCell)?.usesSingleLineMode = true
        (cell as? NSTextFieldCell)?.isEditable = true
        (cell as? NSTextFieldCell)?.isSelectable = true
    }

    required init?(coder: NSCoder) { fatalError("El campo se crea solo desde código") }

    override func becomeFirstResponder() -> Bool {
        defer { needsDisplay = true }
        return super.becomeFirstResponder()
    }

    override func textDidEndEditing(_ notification: Notification) {
        super.textDidEndEditing(notification)
        needsDisplay = true
    }
}

private final class SecretFieldCell: NSSecureTextFieldCell {
    override func draw(withFrame cellFrame: NSRect, in controlView: NSView) {
        drawFieldBox(cellFrame, enabled: isEnabled,
                     focused: (controlView as? NSTextField)?.currentEditor() != nil
                         && controlView.window?.isKeyWindow == true && !FieldError.isShowing(on: controlView))
        drawInterior(withFrame: cellFrame, in: controlView)
    }

    // El texto y su editor, centrados y separados del borde como en los otros campos.
    override func drawingRect(forBounds rect: NSRect) -> NSRect {
        // «cellSize» devuelve aquí el alto entero: se mide la línea de la fuente.
        let height = ceil(font.map { $0.ascender - $0.descender + $0.leading } ?? 16)
        return NSRect(x: rect.minX + 5, y: rect.minY + ((rect.height - height) / 2).rounded(),
                      width: max(0, rect.width - 10), height: height)
    }

    // Al escribir, el sistema no pregunta por «drawingRect»: sin esto el texto sube.
    override func edit(withFrame rect: NSRect, in view: NSView, editor: NSText, delegate: Any?, event: NSEvent?) {
        super.edit(withFrame: drawingRect(forBounds: rect), in: view, editor: editor, delegate: delegate, event: event)
    }

    override func select(withFrame rect: NSRect, in view: NSView, editor: NSText, delegate: Any?, start: Int,
                         length: Int) {
        super.select(withFrame: drawingRect(forBounds: rect), in: view, editor: editor, delegate: delegate,
                     start: start, length: length)
    }
}

/// Un desplegable con el marco y la flecha del campo de la máscara: se elige, no se escribe.
final class SelectField: NSControl, BoxedField {
    private let arrow: DropButton
    var items: [String] = [] {
        didSet { needsDisplay = true }
    }
    var selectedIndex = 0 {
        didSet {
            needsDisplay = true
            setAccessibilityValue(title)
        }
    }
    private var title: String { items.indices.contains(selectedIndex) ? items[selectedIndex] : "" }

    init(label: String) {
        arrow = DropButton(label: label)
        super.init(frame: .zero)
        focusRingType = .none
        addSubview(arrow)
        setAccessibilityElement(true)
        setAccessibilityRole(.popUpButton)
        setAccessibilityLabel(label)
    }

    required init?(coder: NSCoder) { fatalError("El desplegable se crea solo desde código") }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override var canBecomeKeyView: Bool { true }
    // Toda la caja abre la lista, también sobre la flecha.
    override func hitTest(_ point: NSPoint) -> NSView? { super.hitTest(point) == nil ? nil : self }

    override func becomeFirstResponder() -> Bool {
        needsDisplay = true
        return true
    }

    override func resignFirstResponder() -> Bool {
        needsDisplay = true
        return true
    }

    override func layout() {
        super.layout()
        // Donde la pone el campo de búsqueda entre sus botones.
        arrow.frame = NSRect(x: bounds.maxX - 26, y: 1, width: 22, height: bounds.height - 2)
    }

    override func draw(_ dirtyRect: NSRect) {
        drawFieldBox(bounds, focused: window?.firstResponder === self && window?.isKeyWindow == true
            && !FieldError.isShowing(on: self))
        let text = NSAttributedString(string: title, attributes: [
            .font: NSFont.systemFont(ofSize: NSFont.systemFontSize), .foregroundColor: NSColor.labelColor])
        text.draw(at: NSPoint(x: 10, y: ((bounds.height - text.size().height) / 2).rounded()))
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        open()
    }

    override func keyDown(with event: NSEvent) {
        // Espacio y flecha abajo.
        if [49, 125].contains(event.keyCode) { return open() }
        super.keyDown(with: event)
    }

    override func accessibilityPerformPress() -> Bool {
        open()
        return true
    }

    private func open() {
        let menu = NSMenu()
        for (index, item) in items.enumerated() {
            let entry = menu.addItem(withTitle: item, action: #selector(choose(_:)), keyEquivalent: "")
            entry.target = self
            entry.tag = index
            entry.state = index == selectedIndex ? .on : .off
        }
        menu.minimumWidth = bounds.width
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: bounds.height + 4), in: self)
    }

    @objc private func choose(_ item: NSMenuItem) {
        guard item.tag != selectedIndex else { return }
        selectedIndex = item.tag
        sendAction(action, to: target)
    }
}

/// El texto no pasa por debajo de lo que el campo lleva dentro.
private final class SearchFieldCell: NSSearchFieldCell {
    var reserved: CGFloat = 0

    // El marco del sistema trae un fondo más claro que el de los demás campos.
    override func draw(withFrame cellFrame: NSRect, in controlView: NSView) {
        let field = controlView as? SearchField
        drawFieldBox(cellFrame, enabled: isEnabled,
                     focused: field?.currentEditor() != nil && controlView.window?.isKeyWindow == true
                         && !FieldError.isShowing(on: controlView),
                     fill: field?.tint ?? .textBackgroundColor)
        drawInterior(withFrame: cellFrame, in: controlView)
    }

    /// Idempotente: AppKit puede pedir un rectángulo a partir del otro.
    private func clipped(_ area: NSRect, to bounds: NSRect) -> NSRect {
        var area = area
        area.size.width = max(0, min(area.width, bounds.maxX - reserved - area.minX))
        return area
    }

    override func searchTextRect(forBounds rect: NSRect) -> NSRect {
        clipped(super.searchTextRect(forBounds: rect), to: rect)
    }

    // El editor de texto que el sistema coloca al escribir toma su marco de aquí.
    override func titleRect(forBounds rect: NSRect) -> NSRect {
        clipped(super.titleRect(forBounds: rect), to: rect)
    }

    // Sin editor, el campo pondría el puntero de texto en todo su ancho.
    override func resetCursorRect(_ cellFrame: NSRect, in controlView: NSView) {
        var area = cellFrame
        area.size.width = max(0, area.width - reserved)
        super.resetCursorRect(area, in: controlView)
    }
}

/// Las pestañas del ámbito, al alto del campo de búsqueda.
final class PillButton: ArrowButton {
    private var isHovered = false
    private static let font = NSFont.systemFont(ofSize: 13, weight: .medium)

    convenience init(_ title: String) {
        self.init(frame: .zero)
        self.title = title
        setButtonType(.pushOnPushOff)
        isBordered = false
        refusesFirstResponder = true
        setAccessibilityLabel(title)
    }

    override var intrinsicContentSize: NSSize {
        NSSize(width: ceil((title as NSString).size(withAttributes: [.font: PillButton.font]).width) + 20, height: 28)
    }

    override var state: NSControl.StateValue {
        didSet { needsDisplay = true }
    }

    override func mouseEntered(with event: NSEvent) {
        super.mouseEntered(with: event)
        isHovered = true
        needsDisplay = true
    }

    override func mouseExited(with event: NSEvent) {
        isHovered = false
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        let on = state == .on
        if on || isHovered {
            NSColor.labelColor.withAlphaComponent(on ? 0.13 : 0.06).setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 5, yRadius: 5).fill()
        }
        let text = NSAttributedString(string: title, attributes: [
            .font: PillButton.font, .foregroundColor: on ? NSColor.labelColor : .secondaryLabelColor])
        let size = text.size()
        text.draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2))
    }
}

/// Un botón que es un enlace: el puntero de mano dice que se puede pulsar.
final class LinkButton: NSButton {
    override func resetCursorRects() {
        addCursorRect(bounds, cursor: .pointingHand)
    }
}

/// La flecha de la máscara: un galón plano separado del texto por una línea.
final class DropButton: ArrowButton {
    convenience init(label: String) {
        self.init(frame: NSRect(x: 0, y: 0, width: 22, height: 24))
        isBordered = false
        refusesFirstResponder = true
        title = ""
        setAccessibilityLabel(label)
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.labelColor.withAlphaComponent(0.16).setFill()
        NSRect(x: 0, y: 0, width: 1, height: bounds.height).fill(using: .sourceOver)
        let down: CGFloat = isFlipped ? 1 : -1
        let middle = bounds.midX + 2
        let chevron = NSBezierPath()
        chevron.move(to: NSPoint(x: middle - 3.5, y: bounds.midY - 1.5 * down))
        chevron.line(to: NSPoint(x: middle, y: bounds.midY + 2 * down))
        chevron.line(to: NSPoint(x: middle + 3.5, y: bounds.midY - 1.5 * down))
        chevron.lineWidth = 1.5
        (isEnabled ? NSColor.secondaryLabelColor : .tertiaryLabelColor).setStroke()
        chevron.stroke()
    }
}

/// El campo de la barra de búsqueda, que admite varias líneas: crece hasta tres y después se desplaza. NSSearchField
/// no crece ni tiene barra de desplazamiento, así que se dibuja aquí con su mismo aspecto.
final class SearchArea: NSView, NSTextViewDelegate {
    static let lineHeight: CGFloat = 16
    static let visibleLines = 3
    private static let inset: CGFloat = 6
    private static let textLeft: CGFloat = 27
    /// Unos 15 caracteres: con menos sitio para lo escrito, el recuento pasa a su forma corta.
    private static let minTextWidth: CGFloat = 105

    private let scroll = NSScrollView()
    private let text = PlaceholderTextView(frame: .zero)
    private let icon = IconView()
    private let clear = ClearButton(frame: NSRect(x: 0, y: 0, width: 18, height: 18))
    private let counter = NSTextField(labelWithString: "")

    /// Solo avisa de lo que hace el usuario, no de las asignaciones a «stringValue».
    var onChange: (() -> Void)?
    var onCommand: ((Selector) -> Bool)?
    var onHeightChange: (() -> Void)?
    /// La vista que recibe el teclado.
    var editor: NSTextView { text }

    var stringValue: String {
        get { text.string.replacingOccurrences(of: "\r\n", with: "\n") }
        set {
            text.string = newValue
            text.undoManager?.removeAllActions(withTarget: text)
            contentChanged()
        }
    }
    var placeholderString = "" {
        didSet { text.placeholder = placeholderString }
    }
    var textColor: NSColor = .controlTextColor {
        didSet { text.textColor = textColor }
    }
    var accessories: [NSView] = [] {
        didSet {
            oldValue.filter { $0.superview === self }.forEach { $0.removeFromSuperview() }
            accessories.forEach(addSubview)
            needsLayout = true
        }
    }
    var countText = "" {
        didSet {
            guard countText != oldValue else { return }
            counter.stringValue = countText
            counter.sizeToFit()
            text.setAccessibilityValueDescription(countText.isEmpty ? nil : countText)
            needsLayout = true
        }
    }
    /// Forma corta de «countText», para cuando el campo es estrecho.
    var shortCountText = "" {
        didSet { needsLayout = true }
    }
    var countColor: NSColor = .secondaryLabelColor {
        didSet { counter.textColor = countColor }
    }

    override var isFlipped: Bool { true }
    var preferredHeight: CGFloat {
        let lines = min(SearchArea.visibleLines, max(1, text.string.components(separatedBy: "\n").count))
        return 28 + CGFloat(lines - 1) * SearchArea.lineHeight
    }

    init(symbol: String, weight: NSFont.Weight) {
        super.init(frame: .zero)
        let font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
        text.font = font
        text.textColor = textColor
        text.delegate = self
        text.isRichText = false
        text.allowsUndo = true
        // Se busca código: nada de corregir ni sustituir lo que se escribe.
        text.isAutomaticQuoteSubstitutionEnabled = false
        text.isAutomaticDashSubstitutionEnabled = false
        text.isAutomaticTextReplacementEnabled = false
        text.isAutomaticSpellingCorrectionEnabled = false
        text.isContinuousSpellCheckingEnabled = false
        text.drawsBackground = false
        text.textContainerInset = .zero
        let paragraph = NSMutableParagraphStyle()
        paragraph.minimumLineHeight = SearchArea.lineHeight
        paragraph.maximumLineHeight = SearchArea.lineHeight
        text.defaultParagraphStyle = paragraph
        text.typingAttributes = [.font: font, .foregroundColor: textColor, .paragraphStyle: paragraph]
        // Sin ajuste de línea: cada línea del texto buscado ocupa un renglón.
        let huge = CGFloat.greatestFiniteMagnitude
        text.maxSize = NSSize(width: huge, height: huge)
        text.isHorizontallyResizable = true
        text.isVerticallyResizable = true
        text.textContainer?.widthTracksTextView = false
        text.textContainer?.containerSize = NSSize(width: huge, height: huge)
        text.textContainer?.lineFragmentPadding = 0
        scroll.documentView = text
        scroll.drawsBackground = false
        // Siempre a la vista: es lo que dice que hay más líneas.
        scroll.scrollerStyle = .legacy
        scroll.verticalScroller?.controlSize = .mini
        scroll.autohidesScrollers = false
        icon.contentTintColor = .labelColor
        icon.image = IconButton.symbol(symbol, size: 12, weight: weight)
        counter.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        counter.textColor = countColor
        clear.target = self
        clear.action = #selector(clearText)
        clear.isHidden = true
        for view in [scroll, icon, counter, clear] { addSubview(view) }
    }

    required init?(coder: NSCoder) { fatalError("El campo se crea solo desde código") }

    func focus() {
        window?.makeFirstResponder(text)
        text.selectAll(nil)
    }

    @objc private func clearText() {
        stringValue = ""
        window?.makeFirstResponder(text)
        onChange?()
    }

    private var lastHeight: CGFloat = 28

    private func contentChanged() {
        needsLayout = true
        text.needsDisplay = true
        scroll.hasVerticalScroller = text.string.components(separatedBy: "\n").count > SearchArea.visibleLines
        if preferredHeight != lastHeight {
            lastHeight = preferredHeight
            onHeightChange?()
        }
    }

    func textDidChange(_ notification: Notification) {
        contentChanged()
        onChange?()
        text.scrollRangeToVisible(text.selectedRange())
    }

    func textView(_ textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        onCommand?(selector) ?? false
    }

    override func mouseDown(with event: NSEvent) { window?.makeFirstResponder(text) }

    override func resetCursorRects() { addCursorRect(scroll.frame, cursor: .iBeam) }

    override func layout() {
        super.layout()
        // Los botones y el recuento se quedan junto a la primera línea.
        var x = bounds.maxX - 4
        func place(_ view: NSView, gap: CGFloat) {
            let size = view.frame.size
            x -= size.width
            view.frame = NSRect(x: x, y: ((28 - size.height) / 2).rounded(), width: size.width, height: size.height)
            x -= gap
        }
        for view in accessories.reversed() where !view.isHidden { place(view, gap: 2) }
        clear.isHidden = stringValue.isEmpty
        if !clear.isHidden { place(clear, gap: 4) }
        counter.isHidden = countText.isEmpty
        if !counter.isHidden {
            counter.stringValue = countText
            counter.sizeToFit()
            if !shortCountText.isEmpty, x - counter.frame.width - 5 - SearchArea.textLeft < SearchArea.minTextWidth {
                counter.stringValue = shortCountText
                counter.sizeToFit()
            }
            place(counter, gap: 0)
        }
        let size = icon.image?.size ?? .zero
        icon.frame = NSRect(x: 15 - size.width / 2, y: ((28 - size.height) / 2).rounded(), width: size.width,
                            height: size.height)
        scroll.frame = NSRect(x: SearchArea.textLeft, y: SearchArea.inset,
                              width: max(0, x - 5 - SearchArea.textLeft),
                              height: max(0, bounds.height - 2 * SearchArea.inset))
        text.minSize = scroll.contentSize
        text.sizeToFit()
        window?.invalidateCursorRects(for: self)
        needsDisplay = true
    }

    var isFocused: Bool { window?.firstResponder === text }

    override func draw(_ dirtyRect: NSRect) {
        drawFieldBox(bounds, focused: isFocused && window?.isKeyWindow == true && !FieldError.isShowing(on: self))
    }
}

/// El texto de ejemplo de un campo vacío, que NSTextView no tiene.
private final class PlaceholderTextView: NSTextView {
    var placeholder = "" {
        didSet { needsDisplay = true }
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard string.isEmpty, let font = font else { return }
        (placeholder as NSString).draw(at: NSPoint(x: 0, y: 0), withAttributes: [
            .font: font, .foregroundColor: NSColor.placeholderTextColor])
    }

    // El borde de foco lo dibuja el campo, que es quien tiene el marco.
    override func becomeFirstResponder() -> Bool {
        defer { enclosingScrollView?.superview?.needsDisplay = true }
        return super.becomeFirstResponder()
    }

    override func resignFirstResponder() -> Bool {
        defer { enclosingScrollView?.superview?.needsDisplay = true }
        return super.resignFirstResponder()
    }
}
