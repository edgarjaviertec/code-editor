import AppKit

/// Borde rojo y globo con el motivo para cualquier vista.
/// Aparece y se quita al momento; `delay` permite esperar a que se deje de escribir. El globo va arriba; con
/// `below`, debajo, para los campos pegados al borde superior de la ventana.
enum FieldError {
    private static var states: [ObjectIdentifier: State] = [:]

    static func show(_ message: String, on control: NSView, delay: TimeInterval = 0, below: Bool = false) {
        let key = ObjectIdentifier(control)
        let state = states[key] ?? State(control)
        states[key] = state
        state.below = below
        state.schedule(message, after: delay)
    }

    /// El motivo que se está mostrando sobre «control», si hay alguno.
    static func message(on control: NSView) -> String? {
        states[ObjectIdentifier(control)]?.message
    }

    static func hide(on control: NSView) {
        states.removeValue(forKey: ObjectIdentifier(control))?.remove()
    }

    private static let red = NSColor(srgbRed: 224 / 255, green: 82 / 255, blue: 82 / 255, alpha: 1)
    private static let gap: CGFloat = 8

    private final class Border: NSView {
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }

    private final class State {
        private weak var control: NSView?
        private var pending: Timer?
        var below = false
        private(set) var message = ""
        private var border: Border?
        private var panel: NSPanel?
        private var label: NSTextField?
        private var observers: [NSObjectProtocol] = []
        private var focusRing = NSFocusRingType.default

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
            border.layer?.borderColor = FieldError.red.cgColor
            border.layer?.borderWidth = 1
            border.layer?.cornerRadius = 5
            control.addSubview(border)
            self.border = border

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
            box.layer?.backgroundColor = NSColor(srgbRed: 1, green: 242 / 255, blue: 243 / 255, alpha: 1).cgColor
            box.layer?.borderColor = NSColor(srgbRed: 237 / 255, green: 155 / 255, blue: 163 / 255, alpha: 1).cgColor
            box.layer?.borderWidth = 1
            box.layer?.cornerRadius = 6
            let label = NSTextField(wrappingLabelWithString: "")
            label.font = .systemFont(ofSize: 12)
            label.textColor = NSColor(srgbRed: 60 / 255, green: 30 / 255, blue: 30 / 255, alpha: 1)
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
            let insets = control.alignmentRectInsets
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
            if let panel {
                panel.parent?.removeChildWindow(panel)
                panel.orderOut(nil)
                if let control, let window = control.window { setFocusRing(focusRing, on: control, in: window) }
                control?.setAccessibilityHelp(nil)
            }
        }
    }
}
