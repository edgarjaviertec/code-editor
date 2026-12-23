#pragma once

#include "ContentFilters.h"
#include "ContentPreview.h"
#include "ContentSearch.h"
#include "editor/FilePreview.hpp"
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
class Label;
class ListView;
}

/// Goto Anything: un campo y la lista de archivos de las carpetas de la ventana. El índice
/// se recorre en segundo plano, de un tramo en un tramo, y se reutiliza mientras las raíces
/// sigan vigentes.
class FilePalette final : public cutefish::ui::View {
public:
    explicit FilePalette(editor::Workspace &workspace);
    ~FilePalette() override;

    void open();
    /// «Ir a línea»: el campo con la posición del cursor y sin lista; no necesita carpetas ni índice.
    void openLine();
    /// «Buscar en archivos». Sin `query`, el texto seleccionado o la consulta anterior.
    void openContent(std::optional<std::string> query = {}, std::string notice = {}, std::string directory = {});
    ContentControls &controls() { return *m_controls; }
    const ContentPreview &preview() const { return *m_preview; }
    bool isContentMode() const { return m_contentMode; }
    const std::vector<ContentMatch> &contentMatches() const { return m_matches; }
    std::string query() const;
    bool isLineMode() const { return m_lineMode; }
    void close(bool restoreFocus = true);
    void moveSelection(int delta);
    /// Abre el archivo seleccionado; sin carpetas, ofrece agregar una.
    void accept();
    /// Agrupa las pulsaciones unos 40 ms antes de consultar.
    void updateQuery(const std::string &query);

    bool isOpen() const { return isVisible(); }
    /// Lo que muestra la lista, de mejor a peor.
    const std::vector<editor::FileHit> &hits() const { return m_hits; }
    int selected() const { return m_selected; }
    const std::string &status() const;
    /// Alto que pide el contenido, sin pasar de `available`: se muestran menos filas, hasta 3.
    double preferredHeight(double available) const;
    /// Del borde del panel al campo y a la selección: 8 a la vista, más el grosor del borde.
    double edge() const;

    std::function<void(const std::string &path)> onOpenFile;
    std::function<void()> onAddFolder;
    /// El texto elegido en el documento; vacío si no hay o abarca varias líneas.
    std::function<std::string()> onSelectedText;
    /// Los documentos modificados, para buscar en ellos en vez de en el disco.
    std::function<std::vector<editor::UnsavedText>()> onUnsavedTexts;
    std::function<void(const ContentMatch &match, const std::string &query)> onOpenMatch;
    /// El documento abierto con ese archivo, si lo hay.
    std::function<std::optional<PreviewSource>(const std::filesystem::path &path)> onOpenSource;
    /// Pide una carpeta al usuario y la entrega a «done».
    std::function<void(std::function<void(const std::string &)> done)> onChooseDirectory;
    std::function<void()> onRestoreFocus;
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
    /// Deja la paleta lista para otro modo: detiene la búsqueda y quita sus filas y su cabecera.
    void leaveContentMode();
    void scheduleContentSearch(const std::string &query);
    void startContentSearch();
    void showMatches(std::vector<ContentMatch> matches, std::size_t from);
    void acceptContent();
    void optionsChanged();
    void layoutContent();
    void schedulePreview();
    void loadPreview();
    void showPreview(PreviewSource source, const ContentMatch &match);
    void dropPreview();
    std::string placeOf(const ContentMatch &match) const;
    /// Cuántas filas y líneas de vista previa caben: en poco alto se recorta antes la vista previa que la lista.
    std::pair<std::size_t, int> shape(double available) const;
    double fixedContentHeight() const;
    /// Las teclas de la lista, desde cualquiera de los campos.
    bool handleKey(const cutefish::ui::KeyEvent &event);

    std::unique_ptr<ContentControls> m_controls;
    ContentPreview *m_preview = nullptr;
    /// Los filtros que la ventana recuerda.
    ContentOptions m_options;
    double m_available = 1000;
    int m_previewTimer = -1;
    cutefish::base::Job m_previewJob;
    /// El último archivo leído para la vista previa: moverse dentro de él no vuelve a leer.
    std::filesystem::path m_previewPath;
    std::shared_ptr<editor::FilePreview> m_previewFile;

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
    cutefish::ui::Label *m_title = nullptr;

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
    std::string m_lineQuery;
    /// La entrada con que se abrió «Ir a línea»; dejarla igual no mueve nada.
    std::string m_currentLine;
    std::vector<editor::FileHit> m_hits;
    int m_selected = -1;
    std::string m_status;
    Field *m_field = nullptr;
    cutefish::ui::Label *m_statusLabel = nullptr;
    cutefish::ui::ListView *m_list = nullptr;
};
