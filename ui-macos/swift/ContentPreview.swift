import AppKit

/// Lo que la vista previa necesita de quien abre los documentos.
protocol PreviewHost: AnyObject {
    var engine: Engine { get }
    /// Carga el archivo en el motor sin darle pestaña. Si al terminar «current» es false, no carga nada.
    func loadPreview(_ url: URL, while current: @escaping () -> Bool, done: @escaping (UInt64?) -> Void)
    /// La vista previa lo deja: se cierra si no llegó a tener pestaña.
    func releasePreview(_ document: UInt64)
    /// Se escribió en la vista previa: el documento tiene que estar entre los abiertos.
    func previewEdited(_ document: UInt64)
}

/// Con el cursor en la vista previa, «Guardar» es de su archivo y no de la pestaña.
func documentToSave(focused responder: NSResponder?, tab: UInt64?) -> UInt64? {
    if let canvas = responder as? CodeCanvasView, canvas.isPreview { return canvas.document }
    return tab
}

/// El archivo de la coincidencia elegida, en el mismo editor que las pestañas: se puede escribir en él.
final class ContentPreviewView: NSView {
    static let headerHeight: CGFloat = 30

    weak var host: PreviewHost?
    var onEscape: (() -> Void)?
    private let title = NSTextField(labelWithString: "")
    private let separator = NSBox()
    private let scroll = NSScrollView()
    private(set) var canvas: CodeCanvasView?
    private(set) var url: URL?
    /// Los archivos en los que se escribió desde que se abrió la búsqueda.
    private(set) var editedURLs: Set<URL> = []
    /// Las selecciones que tenía el documento: son las de su pestaña, que no deben moverse solo por mirar.
    private var saved: (items: [TextSelection], primary: Int, revision: UInt64)?
    /// Dónde dejar el cursor en cuanto la vista tenga tamaño.
    private var target: TextPosition?
    private var shown: (url: URL, line: Int, column: Int)?

    var shownTitle: String { canvas == nil ? "" : title.stringValue }

    override init(frame: NSRect) {
        super.init(frame: frame)
        separator.boxType = .separator
        title.font = .systemFont(ofSize: 11, weight: .semibold)
        title.lineBreakMode = .byTruncatingHead
        // Sin barra horizontal: ocuparía una línea; la rueda y el cursor desplazan igual.
        scroll.hasHorizontalScroller = false
        scroll.autohidesScrollers = true
        // Visible sin tener que desplazar: avisa de que hay más líneas.
        scroll.scrollerStyle = .legacy
        for view in [separator, title, scroll] { addSubview(view) }
    }

    required init?(coder: NSCoder) { fatalError("La vista previa se crea solo desde código") }

    func show(_ document: UInt64, url: URL, match: ContentMatch, title text: String, matches: [ContentMatch],
              like editor: CodeCanvasView?) {
        guard let engine = host?.engine else { return }
        if canvas?.document != document {
            drop()
            saved = (try? engine.selections(of: document)).map {
                ($0.items, $0.primary, (try? engine.revision(of: document)) ?? 0)
            }
            let next = CodeCanvasView(engine: engine, document: document)
            next.isPreview = true
            next.onEscape = { [weak self] in self?.onEscape?() }
            next.onChange = { [weak self] in
                guard let self = self else { return }
                self.editedURLs.insert(url)
                self.host?.previewEdited(document)
            }
            if let editor = editor {
                next.changeTextSize(editor.fontSize)
                next.wraps = editor.wraps
            }
            scroll.documentView = next
            canvas = next
            shown = nil
        }
        self.url = url
        title.stringValue = text
        setAccessibilityLabel(text)
        var marks: [Int: [(range: Range<Int>, bytes: [UInt8])]] = [:]
        for other in matches where other.url == url {
            // El resto de una coincidencia de varias líneas: las de en medio enteras y la última hasta donde acaba.
            var line = other.line + 1
            while line <= other.endLine, let text = try? engine.line(line, in: document) {
                let bytes = Array(text.utf8)
                let end = line == other.endLine ? min(other.endColumn, bytes.count) : bytes.count
                marks[line, default: []].append((0..<end, Array(bytes[0..<end])))
                line += 1
            }
            marks[other.line, default: []] += other.ranges.compactMap {
                range -> (range: Range<Int>, bytes: [UInt8])? in
                let inSnippet = (range.lowerBound - other.snippetStart)..<(range.upperBound - other.snippetStart)
                guard inSnippet.lowerBound >= 0, inSnippet.upperBound <= other.snippet.count else { return nil }
                return (range, Array(other.snippet[inSnippet]))
            }
        }
        canvas?.matchMarks = marks
        canvas?.chosenMarks = (match.line, match.ranges)
        // La misma fila otra vez, al repetirse la búsqueda, no deshace lo que se haya movido.
        if let shown = shown, shown == (url, match.line, match.column) { return }
        shown = (url, match.line, match.column)
        target = TextPosition(line: match.line, column: match.column)
        needsLayout = true
        layoutSubtreeIfNeeded()
    }

    func clear() {
        drop()
        editedURLs = []
    }

    private func drop() {
        guard let old = canvas else { return }
        let document = old.document
        if let engine = host?.engine, let saved = saved, (try? engine.revision(of: document)) == saved.revision {
            try? engine.restore(saved.items, primary: saved.primary, in: document)
        }
        old.onChange = {}
        scroll.documentView = nil
        canvas = nil
        url = nil
        saved = nil
        target = nil
        shown = nil
        host?.releasePreview(document)
    }

    override func layout() {
        super.layout()
        separator.frame = NSRect(x: 0, y: bounds.height - 1, width: bounds.width, height: 1)
        // 8 arriba y 8 abajo del nombre.
        title.frame = NSRect(x: 14, y: bounds.height - 22, width: max(0, bounds.width - 28), height: 14)
        scroll.frame = NSRect(x: 0, y: 0, width: bounds.width,
                              height: max(0, bounds.height - ContentPreviewView.headerHeight))
        guard let canvas = canvas, scroll.frame.height > 0 else { return }
        // Con «más allá del final» siempre habría barra: solo se pone si el archivo no cabe.
        let lines = (try? host?.engine.lineCount(of: canvas.document)) ?? 1
        scroll.hasVerticalScroller = CGFloat(lines) * canvas.lineHeight > scroll.frame.height
        scroll.tile()
        if let target = target {
            self.target = nil
            canvas.jump(to: canvas.clamped(target))
        }
    }
}
