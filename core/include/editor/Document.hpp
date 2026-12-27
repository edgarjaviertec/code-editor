#pragma once

#include "editor/EditBatch.hpp"
#include "editor/FileIO.hpp"
#include "editor/Syntax.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace editor {

class Searcher;

/// Cómo se guarda un documento. Sin ruta mientras no tenga archivo.
struct FileInfo {
    fs::path path;
    std::optional<FileStamp> stamp;
    bool bom = false;
    LineEnding lineEnding = LineEnding::Lf;
    /// Con la que se lee y se escribe: un identificador de `TextCodec`.
    std::string encoding = "UTF-8";
};

/// Cómo se sangra un documento, con los valores por defecto de Sublime Text:
/// tabulaciones y ancho 4. El ancho es a la vez el de una tabulación al dibujarla
/// y el de los espacios que inserta una sangría.
struct Indentation {
    bool insertSpaces = false;
    int tabSize = 4;
    friend bool operator==(const Indentation &, const Indentation &) = default;
};

/// Lo que pide una entrada de «Ir a línea».
struct LineTarget {
    /// «Incomplete» es una entrada a medias, como «», «:» o «25:».
    enum class Status { Incomplete, Ok, BadFormat, NoSuchLine };
    Status status = Status::BadFormat;
    TextPosition position{0, 0};
};

/// Los dos extremos de una pareja: cada delimitador o, en una etiqueta, solo su nombre.
struct MatchingPair {
    TextRange open;
    TextRange close;
};

/// Un bloque que se puede plegar. «anchor» es su apertura («{», «[», «(», «<nombre» o «<!--») y «hidden», lo que
/// el marcador sustituye: los delimitadores con su contenido, o lo que va entre una etiqueta y su cierre.
struct Fold {
    TextPosition anchor;
    TextRange hidden;
    std::string_view label;
};

/// Por qué no se puede envolver. «Unavailable»: no hay una sola selección en HTML.
enum class WrapStatus { Ok, Invalid, Unavailable };

/// Desde «first», «removed» líneas dieron paso a «added».
struct LineChange {
    int first;
    int removed;
    int added;
};

/// Texto, selecciones e historial de un documento.
class Document {
public:
    static constexpr int minTabSize = 1;
    static constexpr int maxTabSize = 8;

    /// «initial» debe ser UTF-8 válido. Con texto sangrado, detecta la sangría como al abrir en Sublime.
    explicit Document(std::string_view initial);

    const TextBuffer &buffer() const { return m_buffer; }
    const Selections &selections() const { return m_selections; }
    /// Lee «línea» o «línea:columna», con o sin «:» delante, contadas desde uno como en la barra de estado: una tabulación
    /// avanza hasta su parada y una columna que caiga dentro de ella queda antes. No mueve el cursor.
    /// La posición es frontera de carácter, no de grafema: eso lo ajusta la interfaz.
    LineTarget lineTarget(std::string_view query) const;
    /// La pareja del delimitador que toca el cursor, o de la etiqueta en cuyo nombre está. No devuelve nada
    /// si no la tiene o si, sin resaltado, no puede saberse qué es texto y qué es código.
    std::optional<MatchingPair> matchingPair(TextPosition caret) const;
    /// La del cursor principal sin selección, para pintarla: se calcula una vez por texto y posición.
    std::optional<MatchingPair> highlightedPair() const;
    /// Si hay una sola selección y empieza y acaba en HTML, también en el de un archivo PHP.
    bool canWrap() const;
    /// Si «abbreviation» sirve para envolver la selección, sin cambiar nada.
    WrapStatus checkWrap(std::string_view abbreviation) const;
    /// Envuelve la selección en un solo paso de deshacer, con el cursor en el primer campo vacío o antes del texto.
    WrapStatus wrapWithAbbreviation(std::string_view abbreviation);
    /// Envolver escribiendo la apertura: cada «setTagWrapName» muestra «<nombre atributos>…</nombre>», con el
    /// cursor en la apertura. «cancel» deja texto, selección e historial como antes; «commit» falla sin un
    /// nombre válido y sigue abierto. Otra edición lo da por terminado.
    bool beginTagWrap();
    bool setTagWrapName(std::string_view name);
    WrapStatus commitTagWrap();
    void cancelTagWrap();
    bool tagWrapActive() const { return m_tagWrap && m_tagWrap->revision == m_revision; }
    /// El bloque multilínea que abre en «anchor», o el más exterior de los que abren en la línea.
    std::optional<Fold> foldFrom(TextPosition anchor) const;
    std::optional<Fold> foldableAt(int line) const;
    /// Los plegados que se ven, en orden y sin los que quedan dentro de otro; esos conservan su estado.
    const std::vector<Fold> &folds() const;
    /// Cambia cada vez que se pliega o se abre algo.
    std::uint64_t foldVersion() const { return m_foldVersion; }
    /// Pliega o abre el bloque de la línea. No pliega si escondería una selección o varios cursores.
    bool toggleFold(int line);
    /// El bloque más interior sin plegar que contiene el cursor principal; y abrir el de su línea.
    bool foldAtCursor();
    bool unfoldAtCursor();
    bool unfold(TextPosition anchor);
    /// Abre lo necesario para que «position» se vea.
    bool reveal(TextPosition position);
    /// Como «reveal», pero «endFoldPreview» vuelve a plegar lo que había.
    void previewReveal(TextPosition position);
    void endFoldPreview();
    /// Una posición escondida pasa al principio o al final de lo plegado.
    TextPosition skipFold(TextPosition position, bool forward) const;
    /// La primera y la última línea del texto que comparten la fila visible de «line».
    int viewStart(int line) const;
    int viewEnd(int line) const;
    /// Lleva cada cursor sin selección al otro extremo de su pareja, en el mismo punto relativo si desde ahí
    /// se puede volver. Los cursores sin pareja y las selecciones no cambian. false si ninguno se movió.
    bool jumpToMatchingPair();
    /// La columna de «position» como la cuenta la barra de estado, desde uno.
    int visualColumn(TextPosition position) const;
    /// Ajusta y normaliza las posiciones. Ignora una lista vacía o un principal fuera de ella.
    void setSelections(Selections next);

    /// Sustituye todas las selecciones. CR y CRLF se convierten en LF.
    /// Devuelve false, sin tocar el historial, si el texto no cambia o no es UTF-8.
    bool insertText(std::string_view utf8);
    /// Lo que escribe una tecla; lo pegado y las composiciones van por «insertText». Empareja `()[]{}`, las
    /// comillas y, en JavaScript, la comilla invertida: cierra, salta el cierre que ya sigue o envuelve la
    /// selección. «}» y «>» hacen además lo de «typeClosingBrace» y «typeTagEnd».
    bool typeText(std::string_view utf8);
    /// Borra cada selección o, si está vacía, un carácter o una palabra.
    bool erase(bool backward, bool word);
    /// Borra la selección o, si está vacía, hasta «other»: la interfaz, que conoce
    /// los grafemas, decide cuánto ocupa un carácter. Actúa sobre la selección principal.
    bool eraseTo(TextPosition other, bool backward);
    /// Cada posición corresponde a una selección en el orden de selections().
    bool eraseToAll(const std::vector<TextPosition> &others, bool backward);
    bool toggleCaret(TextPosition position);
    bool selectNextOccurrence();
    void keepPrimary();
    std::string clipboardText() const;
    /// Sin nada seleccionado, las líneas de los cursores, cada una con su salto; con alguna selección, vacío.
    std::string lineClipboardText() const;
    /// El corte de «lineClipboardText»: quita esas líneas. false, sin tocar nada, si hay alguna selección.
    bool eraseLines();
    /// Pega lo que se copió como línea entera: encima de la línea de cada cursor, que conserva su sitio. Sobre una
    /// selección se pega como con «insertText».
    bool pasteLines(std::string_view utf8);
    TextRange primaryRange() const;
    bool findNext(const Searcher &query, bool backwards, std::optional<TextRange> scope = std::nullopt);
    std::size_t selectAllMatches(const Searcher &query, std::optional<TextRange> scope);
    /// Con «all», reemplaza todas las coincidencias del alcance por el texto literal (sin grupos de captura) en
    /// un solo paso del historial. Sin «all», si la selección principal es justo una coincidencia la reemplaza y
    /// selecciona la siguiente; si no, solo selecciona la siguiente. Devuelve cuántas reemplazó. Un reemplazo
    /// nunca se fusiona con la escritura anterior.
    std::size_t replaceMatches(const Searcher &query, std::string_view text, bool all, std::optional<TextRange> scope);
    /// Cuenta sin tocar las selecciones.
    std::size_t countMatches(const Searcher &query, std::optional<TextRange> scope) const;
    /// Aplica los reemplazos en coordenadas originales. Cada origen es un índice de selecciones().
    bool applyBatch(std::vector<Replacement> changes);
    /// Con «autoIndent» copia la sangría. Además, cada cursor sin selección que siga a «{», «(» o «[» fuera
    /// de comentarios y cadenas gana un nivel; si le sigue su cierre, este baja a una tercera línea. En HTML y
    /// PHP hace lo mismo tras una etiqueta de apertura que no sea vacía ni se cierre sola.
    bool insertNewline(bool autoIndent);
    /// Para una «}» tecleada; la que llega pegada va por «insertText». Cada cursor sin selección que solo tenga
    /// espacios o tabuladores delante retira además un nivel de sangría, salvo dentro de comentarios y cadenas.
    bool typeClosingBrace();
    /// Para un «>» tecleado. En HTML y en el HTML de PHP, si termina una apertura que admite contenido y aún
    /// no tiene cierre, lo añade en el mismo paso de deshacer y deja el cursor dentro. Si en cambio termina un cierre que está solo en su línea y más
    /// sangrado que su apertura, lo alinea con ella. Lo pegado va por «insertText».
    bool typeTagEnd();
    /// Expande con Emmet la abreviatura que hay antes de cada cursor (o la selección, si es de una línea) y deja
    /// el cursor en el primer punto de escritura. «language» es el del archivo («html», «css» o «php»);
    /// «indent» es lo que se añade por nivel. Las abreviaturas que no se reconocen no cambian. Es un solo paso del
    /// historial; devuelve false, sin tocar nada, si ninguna se expande.
    bool expandAbbreviation(std::string_view language, std::string_view indent);
    /// Aumenta o reduce la sangría una vez por cada línea alcanzada por las selecciones.
    bool indent(bool unindent);
    const Indentation &indentation() const { return m_indentation; }
    /// El ancho se limita a 1–8. No es una edición: no entra en el historial.
    void setIndentation(Indentation next);
    /// Vuelve a deducir la sangría del texto. Con muy poco texto sangrado no decide:
    /// conserva el ajuste y devuelve false.
    bool detectIndentation();
    /// Reescribe la sangría inicial de todas las líneas con tabulaciones o con espacios al ancho actual
    /// y deja ese modo como ajuste. Es una sola orden en el historial y conserva las selecciones.
    /// Devuelve false si el texto no cambia.
    bool convertIndentation(bool toSpaces);
    bool undo();
    bool redo();

    const FileInfo &file() const { return m_file; }
    void setFile(FileInfo file);
    std::span<const SyntaxSpan> syntaxSpans(int line) const { return m_syntax.spanView(m_buffer, line); }

    /// Cambiar el BOM o el fin de línea también deja el documento modificado, aunque el texto sea el mismo.
    bool modified() const
    {
        return !m_undo.isClean() || m_file.bom != m_savedBom || m_file.lineEnding != m_savedLineEnding
            || m_file.encoding != m_savedEncoding;
    }
    /// Fin de línea (LF, CRLF o CR) y BOM con los que se guardará. No son ediciones: no entran en el historial.
    /// Devuelven false si ya valía eso.
    bool setLineEnding(LineEnding lineEnding);
    bool setBom(bool bom);
    /// Elige la codificación con la que se guardará: una de `TextCodec::encodings()`. Pasar a una sin marca de orden
    /// de bytes la quita; UTF-16 la pone, como es costumbre en Windows. Devuelve false si ya valía o no se conoce.
    bool setEncoding(std::string_view id);
    /// El formato que acaba de escribirse o leerse del disco: respecto a él se calcula `modified()`.
    void markFormatSaved(bool bom, LineEnding lineEnding, std::string_view encoding)
    {
        m_savedBom = bom;
        m_savedLineEnding = lineEnding;
        m_savedEncoding = encoding;
    }
    /// Sustituye todo el contenido, con selecciones e historial nuevos, por el recién leído del disco.
    /// Conserva el lenguaje elegido; el documento queda limpio.
    void reload(std::string_view utf8, FileInfo file);
    /// El lenguaje de resaltado: por la extensión del archivo, o el que se elija. "" es texto plano, además de "c", "cpp", "html", "css", "js", "json" y "php".
    std::string_view language() const { return m_syntax.language(); }
    bool setLanguage(std::string_view id);
    /// Marca el estado actual como el guardado.
    void markClean() { m_undo.setClean(); }
    /// Para marcar después como guardado el texto de ahora, aunque se siga editando.
    std::uint64_t checkpoint() { return m_undo.checkpoint(); }
    void markClean(std::uint64_t checkpoint) { m_undo.setClean(checkpoint); }
    /// Sube una vez por cada orden que cambia el texto.
    std::uint64_t revision() const { return m_revision; }
    /// Cuántos cambios de líneas ha habido, para pedir luego los posteriores.
    std::uint64_t lineChangeCount() const { return m_lineChangeCount; }
    /// Los cambios desde que había «count», en orden; nada si ya no se guardan todos.
    std::optional<std::vector<LineChange>> lineChangesSince(std::uint64_t count) const;

private:
    TextRange searchScope(std::optional<TextRange> scope) const;
    /// El estilo que tendría una palabra escrita tras «added», puesto en «at».
    SyntaxStyle styleAfter(TextPosition at, std::string_view added, std::string_view word);
    bool inJavaScript(TextPosition at);
    bool pairsBefore(char key, TextPosition at);
    /// Si «range» es el borrado hacia atrás de la apertura de una pareja vacía, incluye también su cierre.
    TextRange withEmptyPair(TextRange range);
    /// Las líneas de los cursores, sin repetir, si ninguno tiene selección; si no, vacío.
    std::vector<std::pair<int, std::size_t>> cursorLines() const;
    bool applyBatch(std::vector<Replacement> changes, UndoGroup::Kind kind, bool preserveSelections = false);
    void apply(const EditStep &step, bool reverse);

    /// Si el cambio tocaría a medias algo plegado: lo abre y no se aplica, para no borrar lo que no se ve.
    bool revealInstead(const std::vector<Replacement> &changes);
    /// Tras recargar no hay cambios que seguir: cada pliegue se busca por el texto de su línea.
    void restoreFolds(const std::vector<std::pair<TextPosition, std::string>> &previous);
    void revealSelections();
    void foldsChanged() { ++m_foldVersion; }

    /// Las aperturas plegadas, incluidas las que quedan dentro de otra.
    std::vector<TextPosition> m_folded;
    std::optional<std::vector<TextPosition>> m_foldPreview;
    std::uint64_t m_foldVersion = 0;
    mutable std::vector<Fold> m_folds;
    mutable std::uint64_t m_foldsRevision = 0;
    mutable std::uint64_t m_foldsVersion = 0;
    mutable std::string m_foldsLanguage;
    mutable std::unordered_map<int, std::optional<Fold>> m_foldable;
    mutable std::uint64_t m_foldableRevision = 0;
    mutable std::string m_foldableLanguage;

    TextBuffer m_buffer;
    Selections m_selections{{Selection{{0, 0}, {0, 0}}}, 0};
    UndoStack m_undo;
    std::uint64_t m_revision = 0;
    /// Solo los últimos: quien se quede atrás lo mide todo otra vez.
    std::deque<LineChange> m_lineChanges;
    std::uint64_t m_lineChangeCount = 0;
    FileInfo m_file;
    bool m_savedBom = false;
    LineEnding m_savedLineEnding = LineEnding::Lf;
    std::string m_savedEncoding = "UTF-8";
    Indentation m_indentation;
    mutable Syntax m_syntax;
    struct TagWrap {
        Selections selections;
        UndoStack undo;
        std::uint64_t revision;
        std::string name;
    };
    std::optional<TagWrap> m_tagWrap;
    void applyTagWrap(std::string_view name);
    void revertTagWrap();
    /// El cambio que pone «range» en cada marca de «markup»; el cursor queda en «field» o, sin él, antes del
    /// contenido (detrás si «afterContent»).
    Replacement wrapping(TextRange range, std::string_view markup, int field, bool afterContent) const;
    struct PairCache {
        std::uint64_t revision;
        TextPosition caret;
        std::string language;
        std::optional<MatchingPair> pair;
    };
    mutable std::optional<PairCache> m_pairCache;
};

}
