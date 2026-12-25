import AppKit

/// Un campo que dibuja su propio marco hasta el borde de la vista.
protocol BoxedField: NSView {}

/// Borde rojo y globo con el motivo para cualquier vista.
/// El globo sale debajo del campo, con su flecha; si no cabe en la ventana, encima. Solo está a la vista mientras
/// el campo tiene el foco: sin él queda un borde más suave. `delay` permite esperar a que se deje de escribir.
enum FieldError {
    private static var states: [ObjectIdentifier: State] = [:]

    static func show(_ message: String, on control: NSView, delay: TimeInterval = 0) {
        let key = ObjectIdentifier(control)
        let state = states[key] ?? State(control)
        states[key] = state
        state.schedule(message, after: delay)
    }

    /// El motivo del error de «control», si lo tiene, esté o no el globo a la vista.
    static func message(on control: NSView) -> String? {
        states[ObjectIdentifier(control)]?.message
    }

    /// Con el borde de error a la vista, el campo no dibuja el de foco: asomaría en las esquinas.
    static func isShowing(on control: NSView) -> Bool {
        states[ObjectIdentifier(control)]?.isVisible == true
    }

    static func hide(on control: NSView) {
        states.removeValue(forKey: ObjectIdentifier(control))?.remove()
    }

    private static func color(_ light: Int, _ dark: Int) -> NSColor {
        func rgb(_ value: Int) -> NSColor {
            NSColor(srgbRed: CGFloat(value >> 16 & 255) / 255, green: CGFloat(value >> 8 & 255) / 255,
                    blue: CGFloat(value & 255) / 255, alpha: 1)
        }
        return NSColor(name: nil) {
            $0.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua ? rgb(dark) : rgb(light)
        }
    }

    private static let edge = color(0xFF3B30, 0xFF453A)
    private static let softEdge = color(0xE57373, 0x8E3532)
    private static let fill = color(0xFFEDED, 0x3A1A1C)
    private static let text = color(0xB3261E, 0xFFB4AE)

    // Las mismas medidas que en Cutefish.
    private static let gap: CGFloat = 2
    private static let radius: CGFloat = 6
    private static let arrowWidth: CGFloat = 14
    private static let arrowLength: CGFloat = 6
    private static let arrowOffset: CGFloat = 20

    private final class Border: NSView {
        var focused = false { didSet { needsDisplay = true } }
        var cornerRadius: CGFloat = 5

        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        override func draw(_ dirtyRect: NSRect) {
            let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5),
                                    xRadius: cornerRadius - 0.5, yRadius: cornerRadius - 0.5)
            (focused ? FieldError.edge : FieldError.softEdge).setStroke()
            path.stroke()
        }
    }

    /// El cuerpo redondeado con la flecha fundida en su borde.
    private final class Balloon: NSView {
        var arrowX = FieldError.arrowOffset
        /// Con el globo debajo del campo, la flecha apunta hacia arriba.
        var pointsUp = true

        override func draw(_ dirtyRect: NSRect) {
            let radius = FieldError.radius, half = FieldError.arrowWidth / 2, tall = FieldError.arrowLength
            var body = bounds.insetBy(dx: 0.5, dy: 0.5)
            body.size.height -= tall
            if !pointsUp { body.origin.y += tall }
            let (x0, x1, y0, y1) = (body.minX, body.maxX, body.minY, body.maxY)
            let path = NSBezierPath()
            path.move(to: NSPoint(x: x0 + radius, y: y0))
            if !pointsUp {
                path.line(to: NSPoint(x: arrowX - half, y: y0))
                path.line(to: NSPoint(x: arrowX, y: y0 - tall))
                path.line(to: NSPoint(x: arrowX + half, y: y0))
            }
            path.appendArc(from: NSPoint(x: x1, y: y0), to: NSPoint(x: x1, y: y1), radius: radius)
            path.appendArc(from: NSPoint(x: x1, y: y1), to: NSPoint(x: x0, y: y1), radius: radius)
            if pointsUp {
                path.line(to: NSPoint(x: arrowX + half, y: y1))
                path.line(to: NSPoint(x: arrowX, y: y1 + tall))
                path.line(to: NSPoint(x: arrowX - half, y: y1))
            }
            path.appendArc(from: NSPoint(x: x0, y: y1), to: NSPoint(x: x0, y: y0), radius: radius)
            path.appendArc(from: NSPoint(x: x0, y: y0), to: NSPoint(x: x1, y: y0), radius: radius)
            path.close()
            path.lineJoinStyle = .round
            FieldError.fill.setFill()
            path.fill()
            FieldError.edge.setStroke()
            path.stroke()
        }
    }

    private final class State {
        private weak var control: NSView?
        private var pending: Timer?
        private(set) var message = ""
        private var border: Border?
        private var panel: NSPanel?
        private var label: NSTextField?
        private var observers: [NSObjectProtocol] = []
        private var focusObserver: NSKeyValueObservation?
        private var focusRing = NSFocusRingType.default

        var isVisible: Bool { border != nil }

        init(_ control: NSView) { self.control = control }

        func schedule(_ message: String, after delay: TimeInterval) {
            self.message = message
            pending?.invalidate()
            // Ya visible: el texto cambia sin parpadear.
            if border != nil || delay <= 0 { return present() }
            pending = Timer.scheduledTimer(withTimeInterval: delay, repeats: false) { [weak self] _ in
                self?.present()
            }
        }

        private func present() {
            guard let control, let window = control.window else { return }
            if border == nil { build(control, window) }
            label?.stringValue = message
            control.setAccessibilityHelp(message)
            update()
        }

        private func build(_ control: NSView, _ window: NSWindow) {
            focusRing = control.focusRingType
            // El anillo azul de foco taparía el borde rojo.
            setFocusRing(.none, on: control, in: window)

            let border = Border()
            control.addSubview(border)
            self.border = border
            control.needsDisplay = true

            for (name, object) in [(NSWindow.didResizeNotification, window as AnyObject),
                                   (NSView.frameDidChangeNotification, control as AnyObject)] {
                observers.append(NotificationCenter.default.addObserver(forName: name, object: object, queue: .main) {
                    [weak self] _ in DispatchQueue.main.async { self?.update() }
                })
            }
            control.postsFrameChangedNotifications = true
            focusObserver = window.observe(\.firstResponder) { [weak self] _, _ in
                // El editor del campo aún no tiene su delegado cuando cambia el foco.
                DispatchQueue.main.async { self?.update() }
            }
        }

        private func hasFocus(_ control: NSView, _ window: NSWindow) -> Bool {
            // Si no puede tomarlo, su motivo no tendría cuándo verse.
            // Solo en controles: un contenedor no lo toma él, sino su texto.
            if control is NSControl && !control.acceptsFirstResponder { return true }
            guard let view = window.firstResponder as? NSView else { return false }
            if let editor = view as? NSText, editor.isFieldEditor { return editor.delegate === control }
            return view.isDescendant(of: control)
        }

        /// Pone el globo si el campo tiene el foco, y lo quita si no.
        private func update() {
            guard let control, let window = control.window, border != nil else { return }
            let focused = hasFocus(control, window)
            border?.focused = focused
            if !focused {
                closePanel()
            } else if panel == nil {
                openPanel(window)
            }
            place()
        }

        private func openPanel(_ window: NSWindow) {
            let panel = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel],
                                backing: .buffered, defer: false)
            panel.isOpaque = false
            panel.backgroundColor = .clear
            panel.hasShadow = true
            panel.ignoresMouseEvents = true
            // Acompaña a su campo, que sigue a la vista al cambiar de aplicación.
            panel.hidesOnDeactivate = false
            let balloon = Balloon()
            let label = NSTextField(wrappingLabelWithString: message)
            label.font = .systemFont(ofSize: 12)
            label.textColor = FieldError.text
            label.isSelectable = false
            balloon.addSubview(label)
            panel.contentView = balloon
            window.addChildWindow(panel, ordered: .above)
            self.panel = panel
            self.label = label
        }

        private func closePanel() {
            guard let panel else { return }
            panel.parent?.removeChildWindow(panel)
            panel.orderOut(nil)
            self.panel = nil
            label = nil
        }

        /// Con el control enfocado, AppKit no repinta el anillo al cambiar su tipo:
        /// hay que soltar el foco y devolverlo, con la selección donde estaba.
        private func setFocusRing(_ type: NSFocusRingType, on control: NSView, in window: NSWindow) {
            guard control.focusRingType != type else { return }
            control.focusRingType = type
            let editor = (control as? NSControl)?.currentEditor()
            guard editor != nil || window.firstResponder === control else { return }
            let selection = editor?.selectedRange
            window.makeFirstResponder(nil)
            window.makeFirstResponder(control)
            if let selection { (control as? NSControl)?.currentEditor()?.selectedRange = selection }
        }

        private func place() {
            guard let control, let window = control.window, let border else { return }
            // Algunos controles (desplegables) reservan margen alrededor de lo que dibujan.
            // En los campos con marco propio, el rojo va justo encima: con margen se vería también el de foco.
            let boxed = control is BoxedField
            let insets = boxed ? NSEdgeInsetsZero : control.alignmentRectInsets
            border.cornerRadius = boxed ? 6.5 : 5
            var visible = control.bounds
            visible.origin.x += insets.left
            visible.origin.y += control.isFlipped ? insets.top : insets.bottom
            visible.size.width -= insets.left + insets.right
            visible.size.height -= insets.top + insets.bottom
            border.frame = visible
            border.needsDisplay = true

            guard let panel, let label, let balloon = panel.contentView as? Balloon else { return }
            let size = label.sizeThatFits(NSSize(width: 300, height: 1000))
            let width = ceil(size.width) + 20
            let body = ceil(size.height) + 12
            let height = body + FieldError.arrowLength
            let inWindow = control.convert(visible, to: nil)
            // Encima solo si debajo se saldría de la ventana.
            let up = inWindow.minY - FieldError.gap - height >= 0
            let target = window.convertToScreen(inWindow)
            var origin = NSPoint(x: target.minX, y: up ? target.minY - FieldError.gap - height
                                                       : target.maxY + FieldError.gap)
            if let screen = window.screen?.visibleFrame {
                origin.x = min(max(origin.x, screen.minX), screen.maxX - width)
            }
            balloon.pointsUp = up
            balloon.arrowX = min(max(target.minX + FieldError.arrowOffset - origin.x, FieldError.arrowOffset),
                                 width - FieldError.arrowOffset)
            label.frame = NSRect(x: 10, y: (up ? 6 : 6 + FieldError.arrowLength), width: width - 20,
                                 height: ceil(size.height))
            panel.setFrame(NSRect(origin: origin, size: NSSize(width: width, height: height)), display: true)
            balloon.needsDisplay = true
            panel.invalidateShadow()
        }

        func remove() {
            pending?.invalidate()
            focusObserver = nil
            observers.forEach(NotificationCenter.default.removeObserver)
            closePanel()
            control?.needsDisplay = true
            guard border != nil else { return }
            border?.removeFromSuperview()
            border = nil
            if let control, let window = control.window { setFocusRing(focusRing, on: control, in: window) }
            control?.setAccessibilityHelp(nil)
        }
    }
}
