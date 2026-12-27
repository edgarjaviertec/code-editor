#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

/// Como «expand», para el HTML de un heredoc de PHP: `$nombre` y `{$…}` se conservan en lugar de leerse como
/// numeración o texto de Emmet. Una variable sola no se expande.
std::optional<Expansion> expandInPhpString(std::string_view abbreviation, std::string_view language,
                                           std::string_view indent);

/// Lo que rodea a un contenido. «text» usa LF y lleva «contentMark» en cada sitio donde va.
struct Wrapping {
    static constexpr char contentMark = '\x01';
    std::string text;
    /// El primer atributo o elemento que quedó vacío; -1 si no hay.
    int field = -1;
    /// El contenido sigue a un elemento sin cierre, como «br»: el cursor va detrás de él.
    bool afterContent = false;
};

/// Envuelve como «Surround with Emmet» de PhpStorm: el contenido va en el elemento más interior del último
/// hermano, y en todas sus repeticiones. Admite palabras desconocidas y un «>» final.
std::optional<Wrapping> wrap(std::string_view abbreviation, std::string_view indent);

/// Cuántos bytes del final de «lineBeforeCursor» forman la abreviatura (0 si no hay). En HTML admite
/// espacios dentro de `[]`, `{}` y `()`, y se detiene en el final de una etiqueta (`<div>`).
std::size_t abbreviationLength(std::string_view lineBeforeCursor, std::string_view language);

/// Si «name» es un elemento HTML sin contenido ni cierre, como «br» o «img»; no distingue mayúsculas.
bool isVoidElement(std::string_view name);

/// Recorre un archivo hacia delante y recuerda qué bloques siguen abiertos, para preguntar el lenguaje
/// en varios puntos sin releer desde el principio.
class LanguageContext {
public:
    explicit LanguageContext(std::string_view fileLanguage) : m_fileLanguage(fileLanguage) {}

    /// Avanza sobre «text», que debe acabar en un final de línea o en el punto que se consulta: una
    /// etiqueta partida entre dos llamadas no se reconoce.
    void advance(std::string_view text);
    /// Igual que «languageAt» para todo lo recorrido.
    std::string_view language() const;
    /// El lenguaje de las etiquetas en ese punto, sin mirar si está dentro de `<?php … ?>`.
    std::string_view markupLanguage() const;

private:
    std::string_view m_fileLanguage;
    bool m_php = false;
    bool m_style = false;
    bool m_script = false;
};

/// Lenguaje que corresponde al punto donde acaba «textBeforeCursor» en un archivo de «fileLanguage»:
/// «css» dentro de `<style>`, «html» fuera de `<?php … ?>`, y vacío dentro de PHP o de `<script>`.
std::string_view languageAt(std::string_view textBeforeCursor, std::string_view fileLanguage);

}
