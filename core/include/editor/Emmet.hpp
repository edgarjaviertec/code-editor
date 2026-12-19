#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace editor::emmet {

/// Resultado de expandir una abreviatura. El texto usa LF y la sangría que se pidió, sin la base de la línea.
struct Expansion {
    std::string text;
    /// Desplazamiento en bytes dentro de «text»: el primer punto donde escribir (un atributo vacío, el
    /// contenido de una etiqueta vacía o el valor de una propiedad) o, si no hay, el final.
    int caret = 0;
};

/// Expande «abbreviation» en «language» («html» o «css»; cualquier otro no expande). «indent» es lo que
/// se añade por nivel. Devuelve nullopt si la abreviatura no es válida o no se reconoce: una palabra suelta
/// que no es una etiqueta conocida no se expande, y tampoco una propiedad CSS desconocida.
std::optional<Expansion> expand(std::string_view abbreviation, std::string_view language, std::string_view indent);

/// Cuántos bytes del final de «lineBeforeCursor» forman la abreviatura (0 si no hay). En HTML admite
/// espacios dentro de `[]`, `{}` y `()`, y se detiene en el final de una etiqueta (`<div>`).
std::size_t abbreviationLength(std::string_view lineBeforeCursor, std::string_view language);

/// Lenguaje que corresponde al punto donde acaba «textBeforeCursor» en un archivo de «fileLanguage»:
/// «css» dentro de `<style>`, «html» fuera de `<?php … ?>`, y vacío dentro de PHP o de `<script>`.
std::string_view languageAt(std::string_view textBeforeCursor, std::string_view fileLanguage);

}
