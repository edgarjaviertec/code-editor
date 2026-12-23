import AppKit

/// Las líneas de un archivo, vengan de un documento abierto o del disco.
protocol PreviewSource {
    var lineCount: Int { get }
    func line(_ index: Int) -> [UInt8]
    func spans(_ index: Int) -> [CESpan]
}

/// Un archivo sin abrir, leído del disco por el motor.
final class FilePreviewSource: PreviewSource {
    private let handle: OpaquePointer
    let lineCount: Int

    /// Lee el archivo: fuera del hilo principal.
    init?(url: URL, line: Int) {
        let loaded = url.withUnsafeFileSystemRepresentation { path -> OpaquePointer? in
            guard let path = path else { return nil }
            return path.withMemoryRebound(to: UInt8.self, capacity: strlen(path)) {
                ce_preview_load(CEBytes(data: $0, size: strlen(path)), Int32(line))
            }
        }
        guard let handle = loaded else { return nil }
        self.handle = handle
        lineCount = Int(ce_preview_line_count(handle))
    }

    deinit { ce_preview_destroy(handle) }

    func line(_ index: Int) -> [UInt8] {
        var bytes = CEBytes(data: nil, size: 0)
        guard ce_preview_line(handle, Int32(index), &bytes) == Int32(CE_OK) else { return [] }
        return Array(UnsafeBufferPointer(start: bytes.data, count: bytes.size))
    }

    func spans(_ index: Int) -> [CESpan] {
        var count = 0
        guard ce_preview_spans(handle, Int32(index), nil, 0, &count) == Int32(CE_OK), count > 0 else { return [] }
        var spans = [CESpan](repeating: CESpan(), count: count)
        guard ce_preview_spans(handle, Int32(index), &spans, count, &count) == Int32(CE_OK) else { return [] }
        return spans
    }
}

/// Vista de solo lectura alrededor de la coincidencia elegida.
final class ContentPreviewView: NSView {
    static let headerHeight: CGFloat = 20
    static let lineHeight: CGFloat = 15
    private static let maximumBytes = 600

    private var source: PreviewSource?
    private var active: ContentMatch?
    /// Coincidencias conocidas de ese archivo, por línea.
    private var marks: [Int: [Range<Int>]] = [:]
    private var title = ""
    /// Líneas desplazadas con la rueda respecto a la activa.
    private var offset = 0

    override var isFlipped: Bool { true }

    func show(_ source: PreviewSource?, match: ContentMatch?, title: String, marks: [Int: [Range<Int>]]) {
        self.source = source
        active = match
        self.title = title
        self.marks = marks
        offset = 0
        setAccessibilityLabel(title)
        needsDisplay = true
    }

    var shownTitle: String { source == nil ? "" : title }

    /// La línea activa, en el centro.
    private var firstLine: Int {
        guard let source = source, let active = active else { return 0 }
        let visible = max(1, Int((bounds.height - ContentPreviewView.headerHeight) / ContentPreviewView.lineHeight))
        return min(max(0, active.line - visible / 2 + offset), max(0, source.lineCount - visible))
    }

    override func scrollWheel(with event: NSEvent) {
        guard let source = source, let active = active, event.scrollingDeltaY != 0 else { return }
        let step = event.scrollingDeltaY > 0 ? -1 : 1
        offset = min(max(offset + step, -active.line), source.lineCount - active.line)
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let source = source, let active = active else { return }
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let theme = EditorTheme.current(dark: dark)
        theme.background.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: 0, width: bounds.width, height: 1).fill(using: .sourceOver)
        (title as NSString).draw(in: NSRect(x: 12, y: 4, width: bounds.width - 24, height: 14), withAttributes: [
            .font: NSFont.systemFont(ofSize: 11, weight: .semibold), .foregroundColor: theme.text])

        let font = NSFont.monospacedSystemFont(ofSize: 11.5, weight: .regular)
        let digit = ("0" as NSString).size(withAttributes: [.font: font]).width
        let gutter = digit * CGFloat(max(3, String(source.lineCount).count)) + 12
        let mark = dark ? NSColor(srgbRed: 0.71, green: 0.54, blue: 0.16, alpha: 0.55)
            : NSColor(srgbRed: 1, green: 0.85, blue: 0.4, alpha: 0.75)
        var y = ContentPreviewView.headerHeight
        var index = firstLine
        NSBezierPath.clip(NSRect(x: 0, y: y, width: bounds.width, height: bounds.height - y))
        // Si la coincidencia activa queda muy a la derecha, todo el fragmento se corre hasta verla.
        let activeBytes = source.line(active.line)
        let lead = String(decoding: activeBytes.prefix(active.column), as: UTF8.self)
        let shift = max(0, (lead as NSString).size(withAttributes: [.font: font]).width - (bounds.width - gutter) * 0.6)
        while index < source.lineCount && y < bounds.height {
            if index == active.line {
                theme.currentLine.setFill()
                NSRect(x: 0, y: y, width: bounds.width, height: ContentPreviewView.lineHeight).fill()
            }
            let number = String(index + 1) as NSString
            let numberWidth = number.size(withAttributes: [.font: font]).width
            number.draw(at: NSPoint(x: gutter - 8 - numberWidth, y: y), withAttributes: [
                .font: font, .foregroundColor: index == active.line ? theme.text : theme.gutterText])
            NSGraphicsContext.saveGraphicsState()
            NSBezierPath.clip(NSRect(x: gutter, y: y, width: bounds.width - gutter - 4,
                                     height: ContentPreviewView.lineHeight))
            attributed(source.line(index), spans: source.spans(index), marks: marks[index] ?? [],
                       theme: theme, mark: mark, font: font)
                .draw(at: NSPoint(x: gutter - shift, y: y))
            NSGraphicsContext.restoreGraphicsState()
            y += ContentPreviewView.lineHeight
            index += 1
        }
    }

    private func attributed(_ bytes: [UInt8], spans: [CESpan], marks: [Range<Int>], theme: EditorTheme,
                            mark: NSColor, font: NSFont) -> NSAttributedString {
        // Una línea minificada no se dibuja entera: basta con pasar de la coincidencia activa.
        var end = min(bytes.count, max(ContentPreviewView.maximumBytes,
                                       (active?.column ?? 0) + ContentPreviewView.maximumBytes))
        while end < bytes.count && end > 0 && bytes[end] & 0xC0 == 0x80 { end -= 1 }
        var cuts: Set<Int> = [0, end]
        for span in spans {
            cuts.insert(min(end, Int(span.start)))
            cuts.insert(min(end, Int(span.start + span.length)))
        }
        for range in marks {
            cuts.insert(min(end, range.lowerBound))
            cuts.insert(min(end, range.upperBound))
        }
        let ordered = cuts.sorted()
        let result = NSMutableAttributedString()
        for (from, to) in zip(ordered, ordered.dropFirst()) {
            let style = spans.first { Int($0.start) <= from && from < Int($0.start + $0.length) }?.style ?? 0
            var attributes: [NSAttributedString.Key: Any] = [
                .font: font, .foregroundColor: theme.styles[min(Int(style), theme.styles.count - 1)]]
            if marks.contains(where: { $0.contains(from) }) { attributes[.backgroundColor] = mark }
            let piece = String(decoding: bytes[from..<to], as: UTF8.self).replacingOccurrences(of: "\t", with: "    ")
            result.append(NSAttributedString(string: piece, attributes: attributes))
        }
        return result
    }
}
