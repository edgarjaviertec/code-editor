import AppKit

/// Un nivel de la ruta del documento. El del archivo no tiene carpeta.
struct PathSegment: Equatable {
    let title: String
    let symbol: String
    let folder: String?
}

/// La ruta del documento: en este equipo, o dentro de la conexión con un perfil.
struct PathTrail: Equatable {
    var segments: [PathSegment]
    let file: String
    /// Nil en los archivos de este equipo.
    let profile: String?

    /// Desde la carpeta personal si el archivo está dentro; si no, desde la raíz del disco.
    static func local(_ file: String) -> PathTrail {
        // Las dos, sin enlaces: si no, una dentro de la otra no se reconoce.
        let path = (file as NSString).resolvingSymlinksInPath
        let home = (NSHomeDirectory() as NSString).resolvingSymlinksInPath
        var segments: [PathSegment] = []
        var folder = ""
        if path.hasPrefix(home + "/") {
            folder = home
            segments.append(PathSegment(title: (home as NSString).lastPathComponent, symbol: "house", folder: home))
        }
        let parts = path.dropFirst(folder.count).split(separator: "/").map(String.init)
        for (index, part) in parts.enumerated() {
            folder += "/" + part
            let last = index == parts.count - 1
            segments.append(PathSegment(title: part, symbol: last ? "doc.text" : "folder", folder: last ? nil : folder))
        }
        return PathTrail(segments: segments, file: path, profile: nil)
    }

    /// El perfil, la carpeta conectada y lo que cuelga de ella.
    static func remote(_ path: String, profile: String, server: String, root: String?) -> PathTrail {
        var segments = [PathSegment(title: server, symbol: "server.rack", folder: root ?? "/")]
        var folder = ""
        var rest = Substring(path)
        if let root = root, root != "/", path.hasPrefix(root + "/") {
            folder = root
            rest = path.dropFirst(root.count)
            segments.append(PathSegment(title: (root as NSString).lastPathComponent, symbol: "folder", folder: root))
        }
        let parts = rest.split(separator: "/").map(String.init)
        for (index, part) in parts.enumerated() {
            folder += "/" + part
            let last = index == parts.count - 1
            segments.append(PathSegment(title: part, symbol: last ? "doc.text" : "folder", folder: last ? nil : folder))
        }
        return PathTrail(segments: segments, file: path, profile: profile)
    }
}

private let pathFont = NSFont.systemFont(ofSize: 12)

private func isDark(_ view: NSView) -> Bool {
    view.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
}

private func drawSymbol(_ symbol: String, in slot: NSRect, color: NSColor = .labelColor, points: CGFloat = 12) {
    guard let base = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
        .withSymbolConfiguration(.init(pointSize: points, weight: .regular)) else { return }
    let size = base.size
    let image = NSImage(size: size, flipped: false) { area in
        base.draw(in: area)
        color.set()
        area.fill(using: .sourceAtop)
        return true
    }
    image.draw(in: NSRect(x: round(slot.midX - size.width / 2), y: round(slot.midY - size.height / 2),
                          width: size.width, height: size.height),
               from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
}

private func drawText(_ text: String, in area: NSRect, color: NSColor) {
    let style = NSMutableParagraphStyle()
    style.lineBreakMode = .byTruncatingMiddle
    let attributes: [NSAttributedString.Key: Any] =
        [.font: pathFont, .foregroundColor: color, .paragraphStyle: style]
    let height = (text as NSString).size(withAttributes: attributes).height
    (text as NSString).draw(in: NSRect(x: area.minX, y: round(area.midY - height / 2),
                                       width: area.width, height: ceil(height)), withAttributes: attributes)
}

private final class SegmentButton: NSButton {
    let segment: PathSegment
    var isOpen = false { didSet { needsDisplay = true } }

    init(_ segment: PathSegment) {
        self.segment = segment
        super.init(frame: .zero)
        title = segment.title
        isBordered = false
        refusesFirstResponder = true
        setAccessibilityLabel(segment.title)
    }

    required init?(coder: NSCoder) { fatalError("El nivel se crea solo desde código") }

    /// El de los niveles agrupados no lleva icono.
    var naturalWidth: CGFloat {
        let text = ceil((segment.title as NSString).size(withAttributes: [.font: pathFont]).width) + 1
        return segment.symbol.isEmpty ? text : 21 + text
    }

    override func draw(_ dirtyRect: NSRect) {
        if isOpen {
            NSColor.labelColor.withAlphaComponent(0.09).setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 5, yRadius: 5).fill()
        }
        let inset: CGFloat = 5
        var x = inset
        if !segment.symbol.isEmpty {
            drawSymbol(segment.symbol, in: NSRect(x: inset, y: 0, width: 16, height: bounds.height))
            x += 21
        }
        drawText(segment.title, in: NSRect(x: x, y: 0, width: max(0, bounds.width - inset - x),
                                           height: bounds.height), color: .labelColor)
    }
}

/// `origen › carpeta › … › archivo`, encima del código y con su mismo fondo.
final class PathBar: NSView {
    static let height: CGFloat = 24
    /// Los niveles van abajo: con el margen que el código deja encima quedan 8 a la vista a cada lado.
    private static let row: CGFloat = 18
    /// El índice del `…`, que agrupa las carpetas que no caben.
    static let more = -1

    var trail: PathTrail? {
        didSet {
            guard trail != oldValue else { return }
            rebuild()
        }
    }
    /// El nivel pulsado y su centro, en coordenadas de la barra.
    var onPick: ((_ index: Int, _ center: CGFloat) -> Void)?
    private var buttons: [SegmentButton] = []
    private var chevrons: [NSRect] = []
    private let moreButton = SegmentButton(PathSegment(title: "…", symbol: "", folder: nil))
    private(set) var hiddenLevels = 1..<1

    /// El nivel con el panel a la vista.
    var openIndex: Int? {
        didSet {
            buttons.enumerated().forEach { $1.isOpen = $0 == openIndex }
            moreButton.isOpen = openIndex == Self.more
        }
    }

    private func rebuild() {
        buttons.forEach { $0.removeFromSuperview() }
        buttons = (trail?.segments ?? []).map { segment in
            let button = SegmentButton(segment)
            button.target = self
            button.action = #selector(pressed)
            // El del archivo no hace nada.
            button.isEnabled = segment.folder != nil
            (button.cell as? NSButtonCell)?.imageDimsWhenDisabled = false
            addSubview(button)
            return button
        }
        moreButton.target = self
        moreButton.action = #selector(pressed)
        moreButton.isHidden = true
        if moreButton.superview == nil { addSubview(moreButton) }
        needsLayout = true
        needsDisplay = true
    }

    func contains(segment index: Int, windowPoint: NSPoint) -> Bool {
        let button = index == Self.more ? moreButton : buttons.indices.contains(index) ? buttons[index] : nil
        return button.map { !$0.isHidden && $0.frame.contains(convert(windowPoint, from: nil)) } ?? false
    }

    override func layout() {
        super.layout()
        let gap: CGFloat = 9, chevron: CGFloat = 6, between = 2 * gap + chevron
        hiddenLevels = collapsed(between: between)
        moreButton.isHidden = hiddenLevels.isEmpty
        var shown: [SegmentButton] = []
        for (index, button) in buttons.enumerated() {
            button.isHidden = hiddenLevels.contains(index)
            if index == hiddenLevels.lowerBound && !hiddenLevels.isEmpty { shown.append(moreButton) }
            if !button.isHidden { shown.append(button) }
        }
        chevrons = []
        var x: CGFloat = 12
        for (index, button) in shown.enumerated() {
            if index > 0 {
                chevrons.append(NSRect(x: x + gap, y: 0, width: chevron, height: Self.row))
                x += between
            }
            let width = max(16, min(button.naturalWidth, bounds.width - 12 - x))
            // El fondo del nivel pulsado sobresale 5 puntos a cada lado.
            button.frame = NSRect(x: x - 5, y: 0, width: width + 10, height: Self.row)
            x += width
            button.needsDisplay = true
        }
        needsDisplay = true
    }

    /// Las carpetas que no caben. Quedan siempre el origen y el archivo, y las más cercanas a este.
    private func collapsed(between: CGFloat) -> Range<Int> {
        let widths = buttons.map { $0.naturalWidth }
        let room = bounds.width - 24
        let all = widths.reduce(0, +) + CGFloat(max(0, widths.count - 1)) * between
        guard widths.count > 2, all > room else { return 1..<1 }
        var used = widths[0] + moreButton.naturalWidth + widths[widths.count - 1] + 2 * between
        var first = widths.count - 1
        while first > 2 && used + widths[first - 1] + between <= room {
            first -= 1
            used += widths[first] + between
        }
        return 1..<first
    }

    override func draw(_ dirtyRect: NSRect) {
        EditorTheme.current(dark: isDark(self)).background.setFill()
        bounds.fill()
        for area in chevrons { drawText("›", in: area, color: .secondaryLabelColor) }
    }

    @objc private func pressed(_ sender: SegmentButton) {
        guard let index = sender === moreButton ? Self.more : buttons.firstIndex(of: sender) else { return }
        onPick?(index, sender.frame.midX)
    }
}

/// Una fila del panel. `note` es el aviso de carpeta vacía, en lectura o que no se pudo leer.
struct PathRow {
    let path: String
    let name: String
    let depth: Int
    let directory: Bool
    let expanded: Bool
    var note: String? = nil
    /// El nivel de la ruta, en la lista de los que no caben en la barra.
    var level: Int? = nil
}

/// Lo que cuelga de una carpeta, con su propio desplegado: no mueve el de la barra lateral.
protocol PathBranch: AnyObject {
    var rows: [PathRow] { get }
    var onChange: (() -> Void)? { get set }
    func toggle(_ path: String)
}

/// Los niveles agrupados en `…`. Al elegir uno, el panel pasa a mostrar su carpeta.
final class LevelsBranch: PathBranch {
    var onChange: (() -> Void)?
    let rows: [PathRow]

    init(_ trail: PathTrail, levels: Range<Int>) {
        rows = levels.map { index in
            let segment = trail.segments[index]
            return PathRow(path: segment.folder ?? "", name: segment.title, depth: 0, directory: true,
                           expanded: false, level: index)
        }
    }

    func toggle(_ path: String) {}
}

/// Una carpeta de este equipo, leída como las de la barra lateral.
final class LocalBranch: PathBranch {
    var onChange: (() -> Void)?
    private let workspace = ProjectWorkspace()

    init?(_ folder: String) {
        guard (try? workspace.addRoot(URL(fileURLWithPath: folder, isDirectory: true))) != nil,
              let root = workspace.rows.first else { return nil }
        workspace.onChange = { [weak self] in self?.onChange?() }
        _ = workspace.activate(root.id)
    }

    var rows: [PathRow] {
        var result: [PathRow] = []
        for row in workspace.rows {
            if row.depth > 0 {
                result.append(PathRow(path: (row.url.path as NSString).standardizingPath, name: row.name, depth: row.depth - 1,
                                      directory: row.directory, expanded: row.expanded))
            }
            if !row.error.isEmpty {
                result.append(PathRow(path: row.url.path, name: "", depth: row.depth, directory: false,
                                      expanded: false, note: row.error))
            } else if row.expanded && row.empty {
                result.append(PathRow(path: row.url.path, name: "", depth: row.depth, directory: false,
                                      expanded: false, note: localized("Empty")))
            }
        }
        return result
    }

    func toggle(_ path: String) {
        if let row = workspace.rows.first(where: { ($0.url.path as NSString).standardizingPath == path }) { _ = workspace.activate(row.id) }
    }
}

/// Una carpeta del servidor, sobre la misma conexión que la barra lateral.
final class RemoteBranch: PathBranch {
    var onChange: (() -> Void)?
    private let tree: RemoteTree
    private var failure: String?

    init?(_ source: RemoteTree, folder: String) {
        guard let tree = source.branch(folder) else { return nil }
        self.tree = tree
        tree.onChange = { [weak self] in self?.onChange?() }
        tree.onFailure = { [weak self] _, _, _ in
            self?.failure = localized("Could not open the folder")
            self?.onChange?()
        }
    }

    var rows: [PathRow] {
        var result: [PathRow] = tree.rows.dropFirst().map { row in
            let note = row.kind == Int(CE_ROW_LOADING) ? localized("Loading…")
                : row.kind == Int(CE_ROW_EMPTY) ? localized("Empty") : nil
            return PathRow(path: row.path, name: row.name, depth: row.depth - 1,
                           directory: row.kind == Int(CE_ROW_DIRECTORY), expanded: row.expanded, note: note)
        }
        // La carpeta del panel aún no se ha leído: su árbol solo trae la fila raíz.
        if result.isEmpty {
            result.append(PathRow(path: tree.root, name: "", depth: 0, directory: false, expanded: false,
                                  note: failure ?? localized("Loading…")))
        }
        return result
    }

    func toggle(_ path: String) {
        failure = nil
        tree.toggle(path)
    }
}

private final class PathList: NSView {
    static let rowHeight: CGFloat = 24

    var rows: [PathRow] = [] {
        didSet {
            hovered = nil
            needsDisplay = true
        }
    }
    var current = ""
    var onClick: ((PathRow) -> Void)?
    private var hovered: Int? { didSet { needsDisplay = true } }

    override var isFlipped: Bool { true }

    // El panel nunca es la ventana activa: sin esto, el primer clic se perdería.
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero,
                                       options: [.mouseMoved, .mouseEnteredAndExited, .activeAlways, .inVisibleRect],
                                       owner: self))
    }

    private func index(of event: NSEvent) -> Int? {
        let index = Int(floor(convert(event.locationInWindow, from: nil).y / Self.rowHeight))
        return rows.indices.contains(index) && rows[index].note == nil ? index : nil
    }

    override func mouseMoved(with event: NSEvent) {
        // El texto de debajo pone su cursor de escritura.
        NSCursor.arrow.set()
        hovered = index(of: event)
    }

    override func mouseExited(with event: NSEvent) { hovered = nil }

    override func mouseDown(with event: NSEvent) {
        if let index = index(of: event) { onClick?(rows[index]) }
    }

    override func draw(_ dirtyRect: NSRect) {
        for (index, row) in rows.enumerated() {
            let area = NSRect(x: 0, y: CGFloat(index) * Self.rowHeight, width: bounds.width, height: Self.rowHeight)
            guard area.intersects(dirtyRect) else { continue }
            let marked = row.note == nil && row.path == current
            if marked || hovered == index {
                NSColor.labelColor.withAlphaComponent(marked ? 0.1 : 0.05).setFill()
                NSBezierPath(roundedRect: area.insetBy(dx: 5, dy: 1), xRadius: 5, yRadius: 5).fill()
            }
            var x = 11 + CGFloat(row.depth) * 14
            if row.level != nil {
                x -= 18
            } else if row.directory {
                drawSymbol(row.expanded ? "chevron.down" : "chevron.right",
                           in: NSRect(x: x, y: area.minY, width: 10, height: area.height),
                           color: .secondaryLabelColor, points: 9)
            }
            x += 18
            if let note = row.note {
                drawText(note, in: NSRect(x: x, y: area.minY, width: max(0, bounds.width - x - 8), height: area.height),
                         color: .secondaryLabelColor)
                continue
            }
            drawSymbol(row.directory ? "folder" : "doc.text",
                       in: NSRect(x: x, y: area.minY, width: 16, height: area.height))
            x += 22
            drawText(row.name, in: NSRect(x: x, y: area.minY, width: max(0, bounds.width - x - 8), height: area.height),
                     color: .labelColor)
        }
    }
}

/// El panel con el contenido de un nivel, con flecha y borde. Va en su propia ventana para poder salir de la
/// del editor. Es tan alto como su contenido hasta `maximumHeight`; de ahí en adelante se desplaza.
final class PathPopover: NSView {
    static let width: CGFloat = 275
    private static let maximumHeight: CGFloat = 320
    private static let padding: CGFloat = 11
    private static let arrowHeight: CGFloat = 8
    private static let margin: CGFloat = 8

    private var branch: PathBranch
    private let scroll = NSScrollView()
    private let list = PathList()
    /// La punta de la flecha desde el origen de la ventana del editor, que puede moverse.
    private var offset = NSPoint.zero
    private var tip: CGFloat = 0
    /// Sin sitio debajo, el panel se abre sobre la barra, con la flecha hacia abajo.
    private var upward = false
    private weak var host: NSWindow?

    /// Con el archivo que se eligió.
    var onOpen: ((String) -> Void)?
    /// Con el nivel que se eligió entre los agrupados.
    var onLevel: ((Int) -> Void)?

    init(branch: PathBranch, current: String) {
        self.branch = branch
        super.init(frame: .zero)
        list.current = current
        list.onClick = { [weak self] row in
            guard let self = self else { return }
            if let level = row.level { self.onLevel?(level) }
            else if row.directory { self.branch.toggle(row.path) }
            else { self.onOpen?(row.path) }
        }
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.scrollerStyle = .overlay
        scroll.documentView = list
        addSubview(scroll)
        branch.onChange = { [weak self] in self?.reload() }
    }

    required init?(coder: NSCoder) { fatalError("El panel se crea solo desde código") }

    /// `anchor` es el borde inferior de la barra bajo el nivel pulsado, en coordenadas de `host`.
    func show(at anchor: NSPoint, over host: NSWindow) {
        self.host = host
        offset = anchor
        let panel = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel],
                            backing: .buffered, defer: true)
        panel.isReleasedWhenClosed = false
        panel.hidesOnDeactivate = false
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.animationBehavior = .none
        panel.appearance = host.effectiveAppearance
        panel.contentView = self
        reload()
        host.addChildWindow(panel, ordered: .above)
    }

    func replace(_ branch: PathBranch) {
        self.branch.onChange = nil
        self.branch = branch
        branch.onChange = { [weak self] in self?.reload() }
        reload()
        list.scroll(.zero)
    }

    func dismiss() {
        guard let panel = window else { return }
        panel.parent?.removeChildWindow(panel)
        panel.orderOut(nil)
    }

    private func reload() {
        guard let panel = window, let host = host, let screen = host.screen ?? NSScreen.main else { return }
        list.rows = branch.rows
        let area = screen.visibleFrame
        let anchor = NSPoint(x: host.frame.minX + offset.x, y: host.frame.minY + offset.y)
        let content = CGFloat(list.rows.count) * PathList.rowHeight
        let wanted = min(content + 2 * Self.padding, Self.maximumHeight)
        let below = anchor.y - area.minY - Self.arrowHeight - Self.margin
        let above = area.maxY - anchor.y - PathBar.height - Self.arrowHeight - Self.margin
        upward = wanted > below && above > below
        let body = max(0, min(wanted, upward ? above : below))
        // Hacia arriba deja la barra a la vista.
        let y = upward ? anchor.y + PathBar.height : anchor.y - body - Self.arrowHeight
        let x = round(max(area.minX + Self.margin,
                          min(anchor.x - Self.width / 2, area.maxX - Self.width - Self.margin)))
        tip = anchor.x - x
        panel.setFrame(NSRect(x: x, y: y, width: Self.width, height: body + Self.arrowHeight), display: false)
        scroll.frame = NSRect(x: 1, y: Self.padding + (upward ? Self.arrowHeight : 0), width: Self.width - 2,
                              height: max(0, body - 2 * Self.padding))
        list.frame = NSRect(x: 0, y: 0, width: scroll.contentSize.width, height: content)
        needsDisplay = true
        panel.display()
        // La sombra sigue la forma dibujada: hay que rehacerla al cambiar de alto.
        panel.invalidateShadow()
    }

    private var outline: NSBezierPath {
        let area = bounds.insetBy(dx: 0.5, dy: 0.5)
        let top = area.maxY - Self.arrowHeight, radius: CGFloat = 10
        let point = max(radius + 8, min(tip, bounds.width - radius - 8))
        let path = NSBezierPath()
        path.move(to: NSPoint(x: area.minX + radius, y: top))
        path.line(to: NSPoint(x: point - 8, y: top))
        path.line(to: NSPoint(x: point, y: area.maxY))
        path.line(to: NSPoint(x: point + 8, y: top))
        path.appendArc(from: NSPoint(x: area.maxX, y: top), to: NSPoint(x: area.maxX, y: area.minY), radius: radius)
        path.appendArc(from: NSPoint(x: area.maxX, y: area.minY), to: NSPoint(x: area.minX, y: area.minY),
                       radius: radius)
        path.appendArc(from: NSPoint(x: area.minX, y: area.minY), to: NSPoint(x: area.minX, y: top), radius: radius)
        path.appendArc(from: NSPoint(x: area.minX, y: top), to: NSPoint(x: area.maxX, y: top), radius: radius)
        path.close()
        if upward {
            var mirror = AffineTransform(translationByX: 0, byY: bounds.height)
            mirror.scale(x: 1, y: -1)
            path.transform(using: mirror)
        }
        return path
    }

    override func draw(_ dirtyRect: NSRect) {
        let value: CGFloat = isDark(self) ? 0x2E / 255 : 0xF6 / 255
        let path = outline
        NSColor(srgbRed: value, green: value, blue: value + (isDark(self) ? 3 / 255 : 1 / 255), alpha: 1).setFill()
        path.fill()
        NSColor.labelColor.withAlphaComponent(0.28).setStroke()
        path.stroke()
    }

    override func mouseDown(with event: NSEvent) {}
}
