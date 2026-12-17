import AppKit
import CoreText

/// Muestra las primeras líneas del documento. Desplazamiento y edición llegan con las vistas de texto.
final class CodeCanvasView: NSView {
    /// La línea pedida, o nil pasado el final.
    var line: (Int) -> String? = { _ in nil }
    var openDropped: ([URL]) -> Void = { _ in }

    override init(frame: NSRect) {
        super.init(frame: frame)
        registerForDraggedTypes([.fileURL])
    }

    required init?(coder: NSCoder) {
        fatalError("La vista se crea solo desde código")
    }

    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.textBackgroundColor.setFill()
        dirtyRect.fill()

        let font = NSFont.monospacedSystemFont(ofSize: 14, weight: .regular)
        let attributes: [NSAttributedString.Key: Any] = [.font: font, .foregroundColor: NSColor.textColor]
        let height = ceil(font.ascender - font.descender + font.leading) + 2
        var top: CGFloat = 12
        var index = 0
        while top < bounds.height, let text = line(index) {
            if top + height >= dirtyRect.minY && top <= dirtyRect.maxY {
                NSAttributedString(string: text, attributes: attributes).draw(at: NSPoint(x: 16, y: top))
            }
            top += height
            index += 1
        }
    }

    private func files(_ info: NSDraggingInfo) -> [URL] {
        let options: [NSPasteboard.ReadingOptionKey: Any] = [.urlReadingFileURLsOnly: true]
        return info.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: options) as? [URL] ?? []
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        files(sender).isEmpty ? [] : .copy
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        let urls = files(sender)
        openDropped(urls)
        return !urls.isEmpty
    }
}
