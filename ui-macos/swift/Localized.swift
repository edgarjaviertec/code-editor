import Foundation

/// Texto visible en el idioma del sistema. La clave es el texto en inglés, que se muestra si falta la traducción.
func localized(_ key: String) -> String {
    NSLocalizedString(key, comment: "")
}

/// Para mensajes con datos: la traducción conserva los marcadores de formato de la clave.
func localized(_ key: String, _ arguments: CVarArg...) -> String {
    String(format: localized(key), arguments: arguments)
}
