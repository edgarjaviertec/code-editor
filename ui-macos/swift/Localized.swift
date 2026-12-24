import Foundation

/// Texto visible en el idioma del sistema. La clave es el texto en inglés, que se muestra si falta la traducción.
func localized(_ key: String) -> String {
    NSLocalizedString(key, comment: "")
}

/// Para mensajes con datos: la traducción conserva los marcadores de formato de la clave.
func localized(_ key: String, _ arguments: CVarArg...) -> String {
    String(format: localized(key), arguments: arguments)
}

/// Un recuento con los millares separados como en el resto del sistema.
func counted(_ key: String, _ count: Int) -> String {
    String(format: localized(key), locale: Locale.current, count)
}
