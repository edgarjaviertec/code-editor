#pragma once

#include "ContentFilters.h"
#include "ContentPreview.h"
#include "ContentSearch.h"
#include "editor/Searcher.hpp"
#include "base/thread_pool.h"
#include "editor/Document.hpp"
#include "editor/FileIndex.hpp"
#include "editor/Workspace.hpp"
#include "ui/view.h"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cutefish::ui {
class Button;
class DialogButton;
class Label;
class ListView;
}

/// Goto Anything: un campo y la lista de archivos de las carpetas de la ventana. El índice
/// se recorre en segundo plano, de un tramo en un tramo, y se reutiliza mientras las raíces
/// sigan vigentes.
class SearchArea;
class Spinner;

class FilePalette final : public cutefish::ui::View {
public:
    explicit FilePalette(editor::Workspace &workspace);
    ~FilePalette() override;

    void open();
    /// «Ir a línea»: el campo con la posición del cursor y sin lista; no necesita carpetas ni índice.
    void openLine();
    /// «Buscar en archivos». Sin `query`, el texto seleccionado o la consulta anterior.
    void openContent(std::optional<std::string> query = {}, std::string notice = {}, std::string directory = {},
                     bool replace = false);
    bool isReplaceMode() const { return m_replaceMode; }
    void setReplacement(const std::string &text);
    void replaceSelected();
    /// Pide confirmación y reemplaza en todos los archivos encontrados.
    void replaceAll();
    ContentControls &controls() { return *m_controls; }
    /// Lo que se ofrece hacer bajo un mensaje.
    enum class EmptyLink { None, OpenFolder, ChooseFolder };
    EmptyLink emptyLink() const { return m_emptyLink; }
    ContentPreview &preview() const { return *m_preview; }
    /// El documento de la vista previa, si el cursor está en ella.
    std::optional<editor::DocumentId> focusedPreview() const;
    bool isContentMode() const { return m_contentMode; }
    const std::vector<ContentMatch> &contentMatches() const { return m_matches; }
    std::string query() const;
    bool isLineMode() const { return m_lineMode; }
    /// «Ir a línea», con su ventana propia y más estrecha.
    bool isLineDialog() const { return m_lineOnly; }
    void close(bool restoreFocus = true);
    void moveSelection(int delta);
    /// Abre el archivo seleccionado; sin carpetas, ofrece agregar una.
    void accept();
    /// Agrupa las pulsaciones unos 40 ms antes de consultar.
    void updateQuery(const std::string &query);

    bool isOpen() const { return isVisible(); }
    bool acceptsPointer() const override { return true; }
    /// Lo que muestra la lista, de mejor a peor.
    const std::vector<editor::FileHit> &hits() const { return m_hits; }
    int selected() const { return m_selected; }
    const std::string &status() const;
    /// Alto que pide el contenido, sin pasar de `available`: se muestran menos filas, hasta 3.
    double preferredHeight(double available) const;
    /// El alto con que se centra la ventana: el mismo para archivos y para su contenido.
    double fullHeight(double available) const;
    enum class Focus { Query, Replace, Preview };
    Focus focusedPart() const;
    /// Los globos de error son ventanas hijas de la del panel: se quitan antes de cambiarla y se vuelven a poner.
    void hideErrors();
    void restoreErrors();
    /// El motivo del error que se señala junto a un campo.
    std::string fieldError() const;
    /// El teclado vuelve a donde estaba, sin tocar la selección.
    void restoreFocus(Focus part);
    /// Del borde del panel al campo y a la selección: 8 a la vista, más el grosor del borde.
    double edge() const;

    std::function<void(const std::string &path)> onOpenFile;
    std::function<void()> onAddFolder;
    /// El texto elegido en el documento; vacío si no hay.
    std::function<std::string()> onSelectedText;
    /// Los documentos modificados, para buscar en ellos en vez de en el disco.
    std::function<std::vector<editor::UnsavedText>()> onUnsavedTexts;
    struct ReplaceOrder {
        std::vector<std::filesystem::path> files;
        std::string query;
        std::string text;
        editor::Searcher::Options options;
        std::optional<ContentMatch> only;
        editor::DocumentId previewed = 0;
    };
    std::function<void(ReplaceOrder, std::function<void(std::size_t, std::vector<std::filesystem::path>)>)> onReplace;
    /// Pregunta antes de reemplazar todo; llama a «accept» solo si se confirma.
    std::function<void(const std::string &question, std::function<void()> accept)> onConfirmReplace;
    std::function<void(const std::string &title, const std::string &text)> onReport;
    /// El aviso que cuenta antes de reemplazar todo: se abre, se actualiza y se cierra desde aquí.
    std::function<void(std::function<void()> accept, std::function<void()> cancel)> onCountStart;
    std::function<void(const std::string &text, bool ready)> onCountUpdate;
    std::function<void()> onCountEnd;
    /// «edited»: se escribió en ese archivo desde la vista previa.
    std::function<void(const ContentMatch &match, const std::string &query, bool edited)> onOpenMatch;
    /// Carga el archivo en el motor sin darle pestaña y lo entrega a «done»; 0 si no pudo. Si al terminar
    /// «current» es false, no carga nada.
    std::function<void(const std::filesystem::path &path, std::function<bool()> current,
                       std::function<void(editor::DocumentId)> done)> onLoadPreview;
    /// El zoom del editor, para que las filas y la vista previa usen su letra.
    std::function<double()> onZoom;
    /// La ruta del documento activo; vacía si no tiene.
    std::function<std::string()> onCurrentPath;
    /// Pide una carpeta al usuario y la entrega a «done».
    std::function<void(std::function<void(const std::string &)> done)> onChooseDirectory;
    std::function<void()> onRestoreFocus;
    /// Se abrió, se cerró o cambió de alto: quien la coloca ajusta su ventana.
    std::function<void()> onRelayout;
    /// «línea:columna» del cursor, con lo que se abre «Ir a línea».
    std::function<std::string()> onCurrentLine;
    /// Lo que pide «:línea:columna» en el documento a la vista.
    std::function<editor::LineTarget(const std::string &query)> onLineTarget;
    /// Muestra un destino sin mover el cursor; sin valor, devuelve la vista a como estaba.
    std::function<void(std::optional<editor::TextPosition>)> onLinePreview;
    std::function<void(editor::TextPosition)> onLineAccept;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void pointerPress(const cutefish::ui::PointerEvent &) override {}

private:
    class Field;
    class Row;
    struct Step {
        std::shared_ptr<editor::FileIndex> index;
        std::string query;
        std::vector<editor::FileHit> hits;
        bool complete = false;
    };

    std::size_t rowCount() const;
    /// Franja del contador: aire arriba, su texto y aire abajo.
    double statusStrip() const;
    void select(int row);
    /// Crea el índice si no hay uno vigente. Siempre en el hilo de la interfaz.
    void ensureIndex();
    void startStep();
    void finishStep(Step step);
    void showHits(std::vector<editor::FileHit> hits);
    void cancelTimer();
    void showLine(const std::string &query);
    void leaveLineMode();
    /// Vuelve a la lista de archivos de una paleta recién abierta o que deja de pedir una línea.
    void startSearch(const std::string &query);
    void relayout();
    /// Primero se coloca: sin estar en una ventana, el campo no puede tomar el foco.
    void focusField();
    /// Deja la paleta lista para otro modo: detiene la búsqueda y quita sus filas y su cabecera.
    void leaveContentMode();
    void scheduleContentSearch(const std::string &query);
    void startContentSearch();
    void showMatches(std::vector<ContentMatch> matches, std::size_t from);
    void acceptContent();
    void optionsChanged();
    void layoutContent();
    void layoutLine();
    /// Las máscaras que ofrece el desplegable: las extensiones de donde se va a buscar.
    void loadExtensions();
    /// La carpeta abierta que contiene el archivo activo; si ninguna, la primera.
    std::string proposedDirectory() const;
    /// La zona de «sin resultados» o de un error, con su aviso; sin «title» vuelve la lista.
    /// «nothingFound» añade las opciones que pueden haberlo causado y el enlace que las quita.
    void showEmpty(const std::string &title, EmptyLink link = EmptyLink::None, bool nothingFound = false);
    void followEmptyLink();
    void setSearching(bool searching);
    void countAndReplace();
    void endCounting();
    void layoutHeader();
    double headerHeight() const;
    void schedulePreview();
    void loadPreview();
    void showPreview(editor::DocumentId document, const ContentMatch &match);
    void dropPreview();
    std::string placeOf(const ContentMatch &match) const;
    double zoom() const { return onZoom ? onZoom() : 1; }
    double contentRowHeight() const;
    double fixedContentHeight() const;
    /// Las teclas de la lista, desde cualquiera de los campos.
    bool handleKey(const cutefish::ui::KeyEvent &event);

    std::unique_ptr<ContentControls> m_controls;
    ContentPreview *m_preview = nullptr;
    /// Los filtros que la ventana recuerda.
    ContentOptions m_options;
    cutefish::ui::Label *m_emptyTitle = nullptr;
    cutefish::ui::Label *m_emptyHeading = nullptr;
    cutefish::ui::Label *m_emptyDetail = nullptr;
    bool m_empty = false;
    EmptyLink m_emptyLink = EmptyLink::None;
    Pill *m_folderLink = nullptr;
    cutefish::ui::Label *m_headerTitle = nullptr;
    Spinner *m_spinner = nullptr;
    bool m_counting = false;
    /// Las respuestas del aviso llegan más tarde: con otro número, son de una cuenta ya abandonada.
    int m_countToken = 0;
    void replace(std::optional<ContentMatch> only);
    void updateReplaceButtons();
    void clearErrors();
    ReplaceOrder replaceOrder(std::optional<ContentMatch> only) const;

    bool m_replaceMode = false;
    bool m_replacing = false;
    /// La búsqueda terminó: hasta entonces no se sabe en qué archivos reemplazar.
    bool m_searched = false;
    std::size_t m_found = 0;
    /// La fila que se reemplazó: la elección se queda en ese sitio.
    int m_pendingRow = -1;
    SearchArea *m_replaceField = nullptr;
    cutefish::ui::DialogButton *m_replaceButton = nullptr;
    cutefish::ui::DialogButton *m_replaceAllButton = nullptr;
    cutefish::base::Job m_extensionsJob;
    std::string m_extensionsKey;
    int m_previewTimer = -1;
    /// Anula una carga en vuelo.
    std::uint64_t m_previewToken = 0;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    bool m_contentMode = false;
    std::unique_ptr<ContentSearch> m_content;
    std::vector<ContentMatch> m_matches;
    std::uint64_t m_contentRevision = 0;
    /// Las filas son de una consulta anterior: se ven, pero no se pueden abrir.
    bool m_stale = false;
    std::string m_notice;
    /// La última búsqueda de la ventana y la fila en que se dejó.
    std::string m_lastQuery;
    std::filesystem::path m_lastPath;
    int m_lastLine = 0;
    /// Volver a esa fila si la búsqueda la encuentra y el usuario no se ha movido.
    bool m_restore = false;

    editor::Workspace &m_workspace;
    std::shared_ptr<editor::FileIndex> m_index;
    std::uint64_t m_indexRevision = 0;
    bool m_indexComplete = false;
    /// Hay un tramo en vuelo sobre m_index: nadie más toca el índice hasta que vuelva.
    bool m_busy = false;
    cutefish::base::Job m_job;
    std::shared_ptr<std::atomic_bool> m_cancel;
    std::string m_query;
    int m_timer = -1;
    bool m_offersFolder = false;
    bool m_lineMode = false;
    /// Abierta como «Ir a línea»: borrar el «:» no la convierte en la paleta de archivos.
    bool m_lineOnly = false;
    cutefish::ui::Label *m_lineTitle = nullptr;
    cutefish::ui::Label *m_lineCaption = nullptr;
    cutefish::ui::Button *m_lineCancel = nullptr;
    cutefish::ui::Button *m_lineAccept = nullptr;
    std::string m_lineQuery;
    /// La entrada con que se abrió «Ir a línea»; dejarla igual no mueve nada.
    std::string m_currentLine;
    std::vector<editor::FileHit> m_hits;
    int m_selected = -1;
    std::string m_status;
    /// El recuento de contenido en sus dos formas; la corta solo vale mientras «m_status» sea la completa.
    std::string m_fullCount;
    std::string m_briefCount;
    Field *m_field = nullptr;
    /// El campo de «Buscar en archivos».
    SearchArea *m_contentField = nullptr;
    cutefish::ui::Label *m_statusLabel = nullptr;
    /// Oculta: mide el recuento completo sin cambiar el texto a la vista.
    cutefish::ui::Label *m_statusMeasure = nullptr;
    cutefish::ui::ListView *m_list = nullptr;
};
