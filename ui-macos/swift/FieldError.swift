import AppKit

/// Un campo que dibuja su propio marco hasta el borde de la vista.
protocol BoxedField: NSView {}

/// Borde rojo y globo con el motivo para cualquier vista.
/// Aparece y se quita al momento; `delay` permite esperar a que se deje de escribir. El globo va arriba; con
/// `below`, debajo, para los campos pegados al borde superior de la ventana. Con `warning` va en amarillo:
/// avisa de algo que no impide seguir.
enum FieldError {
    private static var states: [ObjectIdentifier: State] = [:]

    static func show(_ message: String, on control: NSView, delay: TimeInterval = 0, below: Bool = false,
                     warning: Bool = false) {
        let key = ObjectIdentifier(control)
        let state = states[key] ?? State(control)
        states[key] = state
        state.below = below
        state.colors = warning ? amber : error
        state.schedule(message, after: delay)
    }

    /// El motivo que se está mostrando sobre «control», si hay alguno.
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

    private struct Colors {
        /// Borde del campo, fondo, borde y texto del globo.
        let field, fill, edge, text: NSColor
    }

    private static func rgb(_ red: CGFloat, _ green: CGFloat, _ blue: CGFloat) -> NSColor {
        NSColor(srgbRed: red / 255, green: green / 255, blue: blue / 255, alpha: 1)
    }

    private static let error = Colors(field: rgb(224, 82, 82), fill: rgb(255, 242, 243),
                                      edge: rgb(237, 155, 163), text: rgb(60, 30, 30))
    private static let amber = Colors(field: rgb(214, 158, 0), fill: rgb(255, 248, 220),
                                      edge: rgb(232, 196, 84), text: rgb(70, 52, 0))
    private static let gap: CGFloat = 8

    private final class Border: NSView {
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }

    private final class State {
        private weak var control: NSView?
        private var pending: Timer?
        var below = false
        var colors = FieldError.error
        private(set) var message = ""
        private var border: Border?
        private var panel: NSPanel?
        private var label: NSTextField?
        private var observers: [NSObjectProtocol] = []
        private var focusRing = NSFocusRingType.default

        var isVisible: Bool { panel != nil }

        init(_ control: NSView) { self.control = control }

        func schedule(_ message: String, after delay: TimeInterval) {
            self.message = message
            pending?.invalidate()
            // Ya visible: el texto cambia sin parpadear.
            if panel != nil || delay <= 0 { return present(message) }
            pending = Timer.scheduledTimer(withTimeInterval: delay, repeats: false) { [weak self] _ in
                self?.present(message)
            }
        }

        private func present(_ message: String) {
            guard let control, let window = control.window else { return }
            if panel == nil { build(control, window) }
            label?.stringValue = message
            control.setAccessibilityHelp(message)
            place()
        }

        private func build(_ control: NSView, _ window: NSWindow) {
            focusRing = control.focusRingType
            // El anillo azul de foco taparía el borde rojo.
            setFocusRing(.none, on: control, in: window)

            let border = Border()
            border.wantsLayer = true
            border.layer?.borderColor = colors.field.cgColor
            border.layer?.borderWidth = 1
            border.layer?.cornerRadius = 5
            control.addSubview(border)
            self.border = border
            control.needsDisplay = true

            let panel = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel],
                                backing: .buffered, defer: false)
            panel.isOpaque = false
            panel.backgroundColor = .clear
            panel.hasShadow = true
            panel.ignoresMouseEvents = true
            // Acompaña a su campo, que sigue a la vista al cambiar de aplicación.
            panel.hidesOnDeactivate = false
            let box = NSView()
            box.wantsLayer = true
            box.layer?.backgroundColor = colors.fill.cgColor
            box.layer?.borderColor = colors.edge.cgColor
            box.layer?.borderWidth = 1
            box.layer?.cornerRadius = 6
            let label = NSTextField(wrappingLabelWithString: "")
            label.font = .systemFont(ofSize: 12)
            label.textColor = colors.text
            label.isSelectable = false
            box.addSubview(label)
            panel.contentView = box
            window.addChildWindow(panel, ordered: .above)
            self.panel = panel
            self.label = label

            control.postsFrameChangedNotifications = true
            for (name, object) in [(NSWindow.didResizeNotification, window as AnyObject),
                                   (NSView.frameDidChangeNotification, control as AnyObject)] {
                observers.append(NotificationCenter.default.addObserver(forName: name, object: object, queue: .main) {
                    [weak self] _ in DispatchQueue.main.async { self?.place() }
                })
            }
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
            guard let control, let window = control.window, let panel, let label, let border else { return }
            // Algunos controles (desplegables) reservan margen alrededor de lo que dibujan.
            // En los campos con marco propio, el rojo va justo encima: con margen se vería también el de foco.
            let boxed = control is BoxedField
            let insets = boxed ? NSEdgeInsetsZero : control.alignmentRectInsets
            border.layer?.cornerRadius = boxed ? 6.5 : 5
            var visible = control.bounds
            visible.origin.x += insets.left
            visible.origin.y += control.isFlipped ? insets.top : insets.bottom
            visible.size.width -= insets.left + insets.right
            visible.size.height -= insets.top + insets.bottom
            border.frame = visible

            let size = label.sizeThatFits(NSSize(width: 300, height: 1000))
            let width = ceil(size.width) + 20
            let height = ceil(size.height) + 12
            label.frame = NSRect(x: 10, y: 6, width: width - 20, height: ceil(size.height))
            let target = window.convertToScreen(control.convert(visible, to: nil))
            let under = target.minY - FieldError.gap - height
            var origin = NSPoint(x: target.maxX - width, y: below ? under : target.maxY + FieldError.gap)
            if let screen = window.screen?.visibleFrame {
                // Sin sitio arriba, va debajo.
                if origin.y + height > screen.maxY { origin.y = under }
                origin.x = min(max(origin.x, screen.minX), screen.maxX - width)
            }
            panel.setFrame(NSRect(origin: origin, size: NSSize(width: width, height: height)), display: true)
            panel.invalidateShadow()
        }

        func remove() {
            pending?.invalidate()
            observers.forEach(NotificationCenter.default.removeObserver)
            border?.removeFromSuperview()
            control?.needsDisplay = true
            if let panel {
                panel.parent?.removeChildWindow(panel)
                panel.orderOut(nil)
                if let control, let window = control.window { setFocusRing(focusRing, on: control, in: window) }
                control?.setAccessibilityHelp(nil)
            }
        }
    }
}
