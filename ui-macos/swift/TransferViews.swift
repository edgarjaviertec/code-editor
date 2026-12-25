import AppKit

/// Cómo va el lote de una ventana, tal como se enseña.
struct TransferProgress: Equatable {
    var upload: Bool
    var name: String
    /// Desde 1.
    var file: Int
    var count: Int
    /// Bytes del archivo en curso; el total es 0 mientras no se conoce.
    var done: UInt64
    var total: UInt64
    var cancelling: Bool

    var title: String {
        if cancelling { return localized("Canceling…") }
        return upload ? localized("Uploading %@", name) : localized("Downloading %@", name)
    }

    var size: String {
        let format = { (bytes: UInt64) in ByteCountFormatter.string(fromByteCount: Int64(bytes), countStyle: .file) }
        return total > 0 ? localized("%@ of %@", format(done), format(total)) : format(done)
    }
}

/// Anillo grueso del color del texto. Sin total conocido, un arco que gira.
private final class ProgressRing: NSView {
    static let size: CGFloat = 16
    private static let stroke: CGFloat = 4
    private var fraction: CGFloat?
    private var turn: CGFloat = 0
    private var timer: Timer?

    func show(_ fraction: CGFloat?) {
        self.fraction = fraction
        if fraction != nil {
            timer?.invalidate()
            timer = nil
        } else if timer == nil {
            let timer = Timer(timeInterval: 1.0 / 30, repeats: true) { [weak self] _ in
                self?.turn += 12
                self?.needsDisplay = true
            }
            // También mientras hay un menú abierto o se redimensiona.
            RunLoop.main.add(timer, forMode: .common)
            self.timer = timer
        }
        needsDisplay = true
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window == nil { show(0) }
    }

    override func draw(_ dirtyRect: NSRect) {
        let center = NSPoint(x: bounds.midX, y: bounds.midY)
        let radius = (ProgressRing.size - ProgressRing.stroke) / 2
        let track = NSBezierPath()
        track.appendArc(withCenter: center, radius: radius, startAngle: 0, endAngle: 360)
        track.lineWidth = ProgressRing.stroke
        NSColor.labelColor.withAlphaComponent(0.18).setStroke()
        track.stroke()
        let start = 90 - turn
        let sweep = 360 * (fraction ?? 0.25)
        guard sweep > 0 else { return }
        let arc = NSBezierPath()
        arc.appendArc(withCenter: center, radius: radius, startAngle: start, endAngle: start - sweep, clockwise: true)
        arc.lineWidth = ProgressRing.stroke
        NSColor.labelColor.setStroke()
        arc.stroke()
    }
}

/// El indicador de «Subir archivos…» y «Descargar en…»: en dos líneas al pie de la barra lateral o, con ella
/// oculta, mínimo en la barra de estado.
final class TransferView: NSView {
    enum Place { case sidebar, status }

    static let sidebarHeight: CGFloat = 46
    /// Por debajo, el nombre del archivo ya no se lee: queda el avance del lote.
    private static let narrow: CGFloat = 180

    var onCancel: () -> Void = {}
    private let place: Place
    private let ring = ProgressRing()
    private let title = NSTextField(labelWithString: "")
    private let detail = NSTextField(labelWithString: "")
    private let cancel = ClearButton(frame: NSRect(x: 0, y: 0, width: 18, height: 18))
    private var progress: TransferProgress?

    init(_ place: Place) {
        self.place = place
        super.init(frame: .zero)
        setAccessibilityIdentifier("editor:transfer")
        title.font = place == .sidebar ? .monospacedDigitSystemFont(ofSize: 11.5, weight: .semibold)
                                       : .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        detail.font = .monospacedDigitSystemFont(ofSize: 10.5, weight: .regular)
        detail.textColor = .secondaryLabelColor
        title.lineBreakMode = .byTruncatingMiddle
        detail.lineBreakMode = .byTruncatingTail
        cancel.describe(localized("Cancel"))
        cancel.target = self
        cancel.action = #selector(cancelAction)
        cancel.refusesFirstResponder = true
        [ring, title, detail, cancel].forEach(addSubview)
        isHidden = true
    }

    required init?(coder: NSCoder) { fatalError("El indicador se crea solo desde código") }

    override var isFlipped: Bool { true }

    func show(_ progress: TransferProgress?) {
        guard progress != self.progress else { return }
        self.progress = progress
        isHidden = progress == nil
        ring.show(progress.flatMap { $0.total > 0 ? CGFloat(min($0.done, $0.total)) / CGFloat($0.total) : nil })
        guard let progress = progress else { return }
        cancel.isHidden = progress.cancelling
        // La versión mínima no dice qué archivo va ni en qué sentido: lo dice la ayuda.
        toolTip = place == .status ? progress.title : nil
        updateText()
        needsLayout = true
    }

    private func updateText() {
        guard let progress = progress else { return }
        let batch = localized("%ld of %ld", progress.file, progress.count)
        switch place {
        case .status:
            title.stringValue = progress.cancelling ? progress.title : "\(progress.file)/\(progress.count)"
            detail.stringValue = ""
        case .sidebar:
            let narrow = bounds.width < TransferView.narrow
            if progress.cancelling {
                title.stringValue = progress.title
                detail.stringValue = ""
            } else if narrow {
                title.stringValue = batch
                detail.stringValue = ""
            } else {
                title.stringValue = progress.title
                detail.stringValue = batch + " · " + progress.size
            }
        }
    }

    /// Lo que necesita la celda para no recortar: un rótulo que puede acortarse no lo dice en su tamaño natural.
    private var titleWidth: CGFloat { ceil(title.cell?.cellSize.width ?? 0) }

    override var intrinsicContentSize: NSSize {
        var width = ProgressRing.size
        if !title.stringValue.isEmpty { width += 8 + titleWidth }
        if !cancel.isHidden { width += 6 + cancel.frame.width }
        return NSSize(width: width, height: NSView.noIntrinsicMetric)
    }

    override func layout() {
        super.layout()
        updateText()
        let margin: CGFloat = place == .sidebar ? 10 : 0
        ring.frame = NSRect(x: margin, y: round((bounds.height - ProgressRing.size) / 2),
                            width: ProgressRing.size, height: ProgressRing.size)
        let left = ring.frame.maxX + (place == .sidebar ? 6 : 8)
        let button = cancel.frame.size
        var right = bounds.width - (place == .sidebar ? 6 : 0)
        if !cancel.isHidden {
            let natural = left + titleWidth + 6
            let x = place == .sidebar ? right - button.width
                : title.stringValue.isEmpty ? ring.frame.maxX + 6 : natural
            cancel.frame.origin = NSPoint(x: x, y: round((bounds.height - button.height) / 2))
            right = x - (place == .sidebar ? 2 : 6)
        }
        let width = max(0, right - left)
        let first = title.intrinsicContentSize.height
        if detail.stringValue.isEmpty {
            title.frame = NSRect(x: left, y: round((bounds.height - first) / 2), width: width, height: first)
            detail.frame = .zero
        } else {
            let second = detail.intrinsicContentSize.height
            let top = round((bounds.height - first - second) / 2)
            title.frame = NSRect(x: left, y: top, width: width, height: first)
            detail.frame = NSRect(x: left, y: top + first, width: width, height: second)
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        guard place == .sidebar else { return }
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: 0, width: bounds.width, height: 1).fill()
    }

    @objc private func cancelAction() { onCancel() }
}
