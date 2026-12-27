#pragma once

#include "base/timer.h"
#include "editor/Searcher.hpp"
#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/RowMap.hpp"
#include "editor/ViewLine.hpp"
#include "editor/UndoStack.hpp"
#include "ui/view.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cutefish::ui {
class ScrollView;
}

namespace ui = cutefish::ui;

class CodeLayout;
class SurroundField;

/// Dónde estaba el desplazamiento de cada documento, aunque cambie de ventana.
using ScrollPositions = std::map<editor::DocumentId, ui::PointF>;

/// El ajuste de línea de un documento y las medidas con que se calcularon sus filas.
struct WrapState {
    bool wraps = false;
    /// También sirve sin ajuste, mientras haya algo plegado.
    editor::RowMap rows;
    double width = 0;
    double zoom = 0;
    int tabSize = 0;
    /// La composición cuenta filas de líneas que aún no existen: al acabar se mide otra vez.
    bool composing = false;
};
/// Los documentos con ajuste activo; se quitan al cerrarlos.
using WrapStates = std::map<editor::DocumentId, WrapState>;

/// El texto de un documento, dentro de un ScrollView. Solo pide al motor las
/// líneas que dibuja.
class CodeCanvas : public ui::View {
public:
    CodeCanvas(editor::EditorEngine &engine, ui::ScrollView &scroll, ScrollPositions &positions,
               WrapStates &wraps);

    ~CodeCanvas() override;

    void setDocument(editor::DocumentId id);
    editor::DocumentId documentId() const { return m_id; }
    /// La vista previa de «Buscar en archivos»: sin flechas de plegado y con desplazamiento más allá del final.
    void setSearchPreview() { m_searchPreview = true; }
    /// Una coincidencia se marca mientras la línea conserve esos bytes.
    struct Mark {
        int from, to;
        std::string bytes;
        /// La del resultado elegido: lleva borde.
        bool chosen = false;
    };
    void setMatchMarks(std::map<int, std::vector<Mark>> marks);
    /// Lo que busca la barra de buscar, o nada: se marcan sus coincidencias en las líneas que se ven.
    void setSearch(std::shared_ptr<const editor::Searcher> search);
    /// Los tramos de una línea que se marcan por esa búsqueda, en bytes.
    std::vector<std::pair<int, int>> searchMatches(int line) const;
    /// Si está puesto, Escape es suyo y el editor no hace nada con él.
    std::function<void()> onEscape;
    /// El usuario pulsó o tecleó en el editor.
    std::function<void()> onUserInput;
    /// La posición más cercana que existe: el texto pudo cambiar desde que se buscó.
    editor::TextPosition clamped(editor::TextPosition position) const;
    void setZoom(double zoom);
    bool wraps() const
    {
        const auto found = m_wraps.find(m_id);
        return found != m_wraps.end() && found->second.wraps;
    }
    void setWraps(bool wraps);
    /// El bloque más interior que contiene el cursor, y el de su fila.
    void foldBlock();
    void unfoldBlock();
    void selectionChanged();
    /// Tras un cambio del texto hecho desde fuera del lienzo, como el reemplazo de la barra de búsqueda.
    void textEdited() { changed(); }
    /// Dónde empieza el texto: el margen, o el canal de números de línea.
    double textLeft() const;
    /// Dónde se dibuja el cursor en esa posición, en coordenadas del lienzo.
    ui::RectF caretRectAt(editor::TextPosition position) const { return caretRect(position); }
    /// El ancho de una tabulación en el documento actual.
    int tabSize() const;
    /// Tras cambiar la sangría del documento; con `textChanged`, también marca el cambio del texto.
    void indentationChanged(bool textChanged);
    /// Tras mostrar u ocultar el canal de números de línea.
    void gutterChanged();
    /// Expande con Emmet la abreviatura antes de cada cursor, en el lenguaje del documento.
    /// false, sin cambiar nada, si ninguna se reconoce.
    bool expandAbbreviation();
    /// Si hay una selección que envolver.
    bool canSurround() const;
    /// El menú «Etiqueta / Emmet» junto a la selección.
    void surround();
    void surroundWithTag();
    void surroundWithEmmet();
    /// Cierra la etiqueta que se esté escribiendo: la aplica si el nombre sirve y, si no, la cancela.
    void finishTagWrap();
    /// «línea:columna» del cursor principal, como las muestra la barra de estado.
    std::string currentLineQuery() const;
    /// Como el motor, pero sin partir un grafema.
    editor::LineTarget lineTarget(const std::string &query) const;
    /// Muestra un destino sin mover el cursor. Sin valor devuelve la vista a como estaba.
    void preview(std::optional<editor::TextPosition> position);
    void endPreview(bool restoreScroll);
    /// Deja un solo cursor en el destino, a media altura si hay sitio.
    void jumpTo(editor::TextPosition position);
    std::optional<editor::TextPosition> previewPosition() const { return m_preview; }
    /// Se llama antes de cambiar de documento, todavía con el anterior a la vista.
    std::function<void()> onDocumentLeaving;
    /// La primera línea.
    std::string text() const;
    /// La posición del texto más cercana a un punto de la vista.
    editor::TextPosition positionAt(ui::PointF point);
    /// Se llama tras cada cambio del texto.
    std::function<void()> onChange;
    /// Se llama cuando cambia la selección, el texto o el zoom.
    std::function<void()> onStateChanged;
    /// Cierra la paleta si está abierta y dice si lo hizo. Un clic en el texto la cierra y Escape también,
    /// aunque el foco ya no esté en su campo, como en Sublime Text.
    std::function<bool()> dismissPalette;
    double zoom() const { return m_zoom; }
    void resetZoom() { setZoom(1); }

    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }
    bool acceptsTextInput() const override { return true; }
    ui::TextInputState textInputState() const override;
    ui::SizeF sizeHint() const override;

    void paint(ui::Painter &painter) override;
    bool keyPress(const ui::KeyEvent &event) override;
    void textInput(const ui::TextInputEvent &event) override;

protected:
    void layout() override;
    void pointerPress(const ui::PointerEvent &event) override;
    void pointerMove(const ui::PointerEvent &event) override;
    void hoverMove(const ui::PointerEvent &event) override;
    void hoverChanged() override;
    void pointerRelease(const ui::PointerEvent &event) override;
    void focusIn(ui::FocusReason reason) override;
    void focusOut() override;

private:
    const editor::Document *document() const;
    editor::Selection selection() const;
    SurroundField &surroundOverlay();
    /// La altura de la selección en la ventana, junto a la que se abre el menú o el campo.
    ui::RectF selectionAnchor() const;
    void showTagName(const std::string &name);
    void typeTagName(const std::string &text);
    /// La tecla mientras se escribe la etiqueta; false si debe seguir su curso tras cerrarla.
    bool tagWrapKey(const ui::KeyEvent &event);
    int lineCount() const;
    std::string line(int index) const;
    /// La línea como se ve, con la composición en curso.
    std::string displayLine(int index) const;
    int displayLineCount() const;
    CodeLayout lineLayout(int displayIndex, ui::TextLayoutMode mode, std::optional<cutefish::ui::Color> ink = {}) const;
    editor::TextPosition caret() const;
    ui::RectF caretRect(editor::TextPosition position) const;

    /// El mapa del documento al día con el texto y las medidas, o nada sin ajuste.
    editor::RowMap *rows() const;
    double wrapWidth() const;
    /// Las columnas donde empieza cada fila de la línea; anota cuántas son.
    std::vector<int> breaks(int index, const CodeLayout &layout) const;
    /// Las mismas columnas, sin anotarlas.
    std::vector<int> rowStarts(const std::string &text, const CodeLayout &layout) const;
    /// La fila visible que empieza en «index».
    editor::ViewLine viewAt(int index) const;
    int visibleStart(int line) const;
    /// Tras plegar o abrir sin mover el cursor: no se desplaza la vista hasta él.
    void foldsChanged();
    /// Un clic en la flecha del margen o en un marcador; false si no cayó en ninguno.
    bool clickFold(ui::PointF point);
    std::optional<std::pair<editor::ViewLine, editor::ViewLine::Marker>> markerAt(ui::PointF point) const;
    void updatePointer(ui::PointF point);
    bool onFoldArrow(ui::PointF point) const;
    void drawFoldArrow(ui::Painter &painter, int line, double top, double height) const;
    void hoverGutter(bool inside);
    /// Con el ratón sobre el margen se ven las flechas de plegado.
    bool m_gutterHovered = false;
    /// Mide lo que falte de un documento que no es muy grande, y así no salta la vista al subir.
    void measureAll() const;
    /// Lo que se repite de la sangría en las filas de continuación.
    double continuationIndent(const CodeLayout &layout, const std::string &text) const;
    /// Cuánto se corre una fila respecto a donde caería la línea sin ajustar.
    double shift(int row, const std::vector<int> &starts, const CodeLayout &layout, const std::string &text) const;
    int firstRow(int index) const;
    int rowCount() const;
    /// La fila de la posición y su x desde donde empieza el texto.
    std::pair<int, double> place(editor::TextPosition position) const;
    editor::TextPosition positionInRow(int row, double x) const;
    void select(editor::Selection next, bool keepX = false);
    void moveTo(editor::TextPosition position, bool extend, bool keepX = false);
    void moveVertically(int lines, bool extend);
    editor::TextPosition previous(editor::TextPosition position, bool word) const;
    editor::TextPosition next(editor::TextPosition position, bool word) const;
    void insert(const std::string &text);
    void erase(bool backward, bool word);
    bool copy();
    void paste();
    void restartBlink();
    void changed();
    void reveal();
    void center(editor::TextPosition position, double fraction = 0.5);
    /// Una tarea para después que se anula si la vista ya no existe.
    void post(std::function<void()> task);

    editor::EditorEngine &m_engine;
    ui::ScrollView &m_scroll;
    ScrollPositions &m_positions;
    int m_laidRows = 0;
    WrapStates &m_wraps;
    editor::DocumentId m_id = 0;
    bool m_searchPreview = false;
    std::map<int, std::vector<Mark>> m_marks;
    std::shared_ptr<const editor::Searcher> m_search;
    /// El nombre y atributos que se están escribiendo para envolver con una etiqueta.
    std::optional<std::string> m_tagName;
    /// Pertenece a la capa superior de la ventana; se crea la primera vez.
    SurroundField *m_surroundField = nullptr;
    std::string m_lastAbbreviation;
    /// Composición en curso: se ve aquí y no llega al motor hasta confirmarse.
    std::string m_preedit;
    int m_preeditCursor = 0;
    /// La columna en puntos que intentan conservar las flechas verticales.
    double m_desiredX = -1;
    /// El destino de «Ir a línea» mientras se escribe: las selecciones del motor no cambian hasta confirmar.
    std::optional<editor::TextPosition> m_preview;
    /// Dónde estaba el desplazamiento antes de la primera vista previa.
    std::optional<ui::PointF> m_previewOrigin;
    /// Anula un centrado pendiente cuando la vista previa ya es otra.
    std::uint64_t m_previewGeneration = 0;
    /// El ancho crece con las líneas vistas: medirlas todas obligaría a copiarlas.
    double m_widest = 0;
    double m_zoom = 1;
    /// El inicio del texto con el que se calculó el tamaño, para notar un cambio hecho desde otra ventana.
    double m_laidLeft = 0;
    bool m_caretVisible = true;
    cutefish::base::Timer m_blink;
    std::uint64_t m_documentGeneration = 0;
    bool m_dragging = false;
    bool m_restore = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};
