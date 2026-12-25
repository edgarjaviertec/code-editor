import AppKit

/// El canal de números de línea: la preferencia, que comparten todas las
/// ventanas, y su geometría. El número es el índice de línea más uno.
enum LineGutter {
    static let didChange = Notification.Name("LineGutterDidChange")
    private static let key = "ShowLineNumbers"
    /// Espacio a la izquierda del número y entre el número y el texto.
    private static let leading: CGFloat = 14
    static let trailing: CGFloat = 14

    /// Activo por defecto.
    static var isShown: Bool {
        get { UserDefaults.standard.object(forKey: key) as? Bool ?? true }
        set {
            UserDefaults.standard.set(newValue, forKey: key)
            NotificationCenter.default.post(name: didChange, object: nil)
        }
    }

    /// Dos cifras como mínimo, para que el texto no se mueva al pasar de 9 a 10 líneas.
    private static func digits(_ lineCount: Int) -> Int { max(2, String(lineCount).count) }

    private static func attributes(_ font: NSFont, current: Bool, theme: EditorTheme) -> [NSAttributedString.Key: Any] {
        [.font: font, .foregroundColor: current ? theme.currentGutterText : theme.gutterText]
    }

    /// Dónde empieza el texto, contando el canal.
    static func width(lineCount: Int, font: NSFont) -> CGFloat {
        let digit = ("0" as NSString).size(withAttributes: [.font: font]).width
        return leading + ceil(CGFloat(digits(lineCount)) * digit) + trailing
    }

    /// Dibuja el número pegado al borde derecho del canal.
    static func draw(number: Int, top: CGFloat, textLeft: CGFloat, font: NSFont, current: Bool, theme: EditorTheme) {
        let label = NSAttributedString(string: String(number), attributes: attributes(font, current: current, theme: theme))
        label.draw(at: NSPoint(x: textLeft - trailing - label.size().width, y: top))
    }
}
