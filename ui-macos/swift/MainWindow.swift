import AppKit

final class MainWindow {
    private let window: NSWindow

    init(title: String, subtitle: String, firstLine: String) {
        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 640, height: 400),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false)
        window.title = title
        window.subtitle = subtitle
        // La propiedad es de esta clase, no de AppKit al cerrar.
        window.isReleasedWhenClosed = false
        window.contentView = CodeCanvasView(text: firstLine)
        window.center()
    }

    func show() {
        window.makeKeyAndOrderFront(nil)
    }
}
