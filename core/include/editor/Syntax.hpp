// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace editor {

class TextBuffer;

enum class SyntaxStyle : std::uint32_t {
    Keyword = 1, Type, Constant, String, Escape, Number, Comment, Preprocessor, Function,
    Tag, Attribute, Variable, Property, Key,
    /// Cantidad de estilos con el cero (texto normal); las vistas dimensionan su paleta con él.
    Count,
};

/// Intervalo en bytes UTF-8 de una línea.
struct SyntaxSpan {
    int start;
    int length;
    std::uint32_t style;
    friend bool operator==(const SyntaxSpan &, const SyntaxSpan &) = default;
};

class Syntax {
public:
    static constexpr std::size_t maxBytes = 4 * 1024 * 1024;
    static constexpr std::size_t maxLineUnits = 20000;
    /// Más líneas que esto no se resaltan: el estado de cada línea ocupa memoria y un archivo así es de datos.
    static constexpr int maxLines = 1000000;

    /// Identificador por extensión. Una cadena vacía representa texto plano.
    static std::string_view languageForExtension(std::string_view extension);
    void setLanguage(std::string_view id);
    /// El identificador del lenguaje actual: "" (texto plano), "c", "cpp", "html", "css", "js", "json" o "php".
    std::string_view language() const;
    /// Número de líneas completas sustituidas desde firstLine, incluida la línea donde se edita.
    void invalidate(int firstLine, int removed, int added);
    void clear();
    std::vector<SyntaxSpan> spans(const TextBuffer &buffer, int line);
    /// La vista prestada vence al consultar otra línea, invalidar la caché o cambiar de lenguaje.
    std::span<const SyntaxSpan> spanView(const TextBuffer &buffer, int line);

    /// Si «line» está dentro de un heredoc o nowdoc de PHP marcado HTML; no cuentan la que lo abre ni la que lo
    /// cierra. Siempre false si el archivo es demasiado grande para resaltarlo.
    bool insideHtmlHeredoc(const TextBuffer &buffer, int line);

    /// Los intervalos que tendrían «line» y las siguientes, hasta «count», si «line» dijera «text». No cambia
    /// el documento ni lo que ya está resaltado. «visit» devuelve false para parar.
    void preview(const TextBuffer &buffer, int line, std::string_view text, int count,
                 const std::function<bool(int, std::string_view, std::span<const SyntaxSpan>)> &visit);

private:
    enum class Language { Plain, C, Cpp, Html, Css, Js, Json, Php };

    /// Cómo se lee el texto: cada modo interpreta su propio subestado, que es lo que una línea deja
    /// abierto para la siguiente (un comentario, una cadena o una etiqueta). El modo viaja en el
    /// estado para que un lenguaje pueda incrustar a otro sin cambiar el resto del motor.
    enum class Mode : std::uint8_t { Code, Markup, Css, Js, Json, Php, Unknown };
    /// Los campos van ordenados para que ocupe 16 bytes: se guardan dos por cada línea del archivo.
    struct State {
        Mode mode = Mode::Code;
        std::uint8_t sub = 0;
        /// Subestado del lenguaje incrustado, cuando el modo contiene a otro (JavaScript o CSS dentro de HTML).
        std::uint8_t inner = 0;
        /// Datos del modo que no caben en el subestado: en CSS, la pila de bloques abiertos; en JavaScript, la de llaves de cada ${ } abierto; en PHP, el hash de la etiqueta de un heredoc.
        std::uint32_t data = 0;
        /// El estado del texto que rodea a un bloque PHP, empaquetado, para volver a él en el «?>».
        std::uint64_t host = 0;
        friend bool operator==(const State &, const State &) = default;
    };
    /// Construye un estado por nombre de campo, sin depender del orden en que están declarados.
    static State makeState(Mode mode, std::uint8_t sub, std::uint32_t data = 0, std::uint8_t inner = 0, std::uint64_t host = 0);
    static constexpr State unknownState{Mode::Unknown, 0, 0, 0, 0};

    /// Subestados del modo Code (C y C++).
    enum CodeSub : std::uint8_t { CodeNormal, BlockComment, DoubleQuote, SingleQuote, LineComment };
    /// Subestados del modo Markup (HTML).
    /// Subestado del modo Markup. Los tres primeros bits son lo que queda abierto; el resto son banderas.
    /// En MarkupEmbedded el texto es de otro lenguaje (kind) hasta el cierre de </script> o </style>, y el
    /// estado de ese lenguaje viaja en `State::inner` y `State::data`.
    enum MarkupSub : std::uint8_t {
        MarkupNormal, MarkupComment, MarkupTag, MarkupDoubleQuote, MarkupSingleQuote, MarkupCData, MarkupEmbedded,
        MarkupStateMask = 7,
        MarkupKindShift = 3, MarkupKindMask = 7 << MarkupKindShift,
        MarkupPendingTag = 0x40,  // la etiqueta abierta es <script> o <style>: al cerrarla empieza el bloque
        MarkupAwaitType = 0x80,   // se acaba de leer el atributo type de un <script>
    };
    /// El lenguaje de un bloque incrustado, en los bits `MarkupKindMask`.
    enum EmbeddedKind : std::uint8_t { EmbedNone, EmbedJs, EmbedCss, EmbedJson, EmbedRaw };
    /// Subestado del modo Php, que es el interior de un bloque <?php … ?>: código, y los comentarios de bloque,
    /// las cadenas y los heredoc siguen en la línea siguiente. El texto de fuera es de otro modo (HTML), que
    /// se guarda empaquetado en `State::host` mientras dura el bloque.
    enum PhpSub : std::uint8_t {
        PhpCode, PhpBlockComment, PhpSingleQuote, PhpDoubleQuote, PhpHeredoc, PhpNowdoc,
    };
    /// Subestado del modo Js: los tres primeros bits son lo que queda abierto y los tres siguientes, cuántas
    /// interpolaciones ${ } hay abiertas dentro de plantillas (hasta 7).
    enum JsSub : std::uint8_t {
        JsNormal, JsBlockComment, JsTemplate, JsDoubleQuote, JsSingleQuote, JsKindMask = 7,
        JsLevelShift = 3,
    };
    /// Subestado del modo Css: los dos primeros bits son lo que queda abierto (nada, comentario o cadena) y
    /// el resto son banderas de la sentencia en curso.
    enum CssSub : std::uint8_t {
        CssNormal, CssComment, CssDoubleQuote, CssSingleQuote, CssKindMask = 3,
        CssInValue = 4,     // después de «propiedad:» y hasta «;» o «}»
        CssAtPrelude = 8,   // entre «@regla» y su «{» o «;»
        CssContainer = 16,  // la regla @ abre un bloque que contiene otras reglas (@media, @supports…)
    };

    struct LineState {
        State incoming = unknownState;
        State outgoing;
    };

    struct CachedSpans {
        int line = -1;
        std::uint64_t generation = 0;
        State incoming = unknownState;
        std::vector<SyntaxSpan> spans;
    };

    State initialState() const;
    State highlight(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const;
    State highlightCode(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const;
    /// `continued` dice que el texto no acaba la línea sino que sigue tras un bloque PHP: una cadena sin cerrar
    /// continúa en la pieza siguiente en lugar de terminar.
    State highlightMarkup(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued = false) const;
    State highlightCss(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued = false) const;
    State highlightJs(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued = false) const;
    State highlightJson(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans, bool continued = false) const;
    /// Un archivo .php: HTML con bloques PHP, que pueden abrirse en cualquier punto de la línea.
    State highlightPhpTemplate(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const;
    /// El código PHP desde `i` hasta el «?>» o el fin de la línea; true si encontró el «?>».
    bool scanPhp(std::string_view text, std::size_t &i, std::uint8_t &sub, std::uint32_t &data,
                 std::vector<SyntaxSpan> *spans) const;
    static std::uint64_t packState(State state);
    static State unpackState(std::uint64_t packed);
    void updateStates(const TextBuffer &buffer, int line);

    Language m_language = Language::Plain;
    // Conservar estados compactos para el prefijo recorrido y colores solo cerca de las vistas.
    std::vector<LineState> m_states;
    std::vector<CachedSpans> m_spans;
    std::uint64_t m_generation = 0;
    int m_firstDirty = 0;
    int m_lastChanged = -1;
};

}
