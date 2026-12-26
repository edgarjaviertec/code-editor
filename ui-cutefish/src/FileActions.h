#pragma once

#include "CodeCanvas.h"
#include "ContentSearch.h"
#include "RemoteEdits.h"
#include "DragOut.h"
#include "RemoteOperations.h"
#include "RemoteTransfers.h"
#include "base/thread_pool.h"
#include "editor/EditorEngine.hpp"
#include "editor/Searcher.hpp"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

class MainWindow;

/// Las causas propias del motor, en el idioma del sistema; las demás, como las redacta el sistema.
std::string errorText(const std::error_code &ec);

/// Las ventanas del proceso y lo que se hace con sus documentos. El disco va en
/// segundo plano; el motor se toca siempre en el hilo de la interfaz.
class FileActions {
public:
    using Done = std::function<void(bool)>;

    explicit FileActions(editor::EditorEngine &engine);
    ~FileActions();

    editor::EditorEngine &engine() { return m_engine; }
    RemoteEdits &edits() { return m_edits; }
    RemoteTransfers &transfers() { return m_transfers; }
    RemoteOperations &operations() { return m_operations; }
    DragOut &dragOut() { return m_dragOut; }
    /// Como «askDuringTransfer», para lo que se esté copiando de un arrastre hacia fuera.
    void askDuringDrag(editor::WindowId window, const std::string &proceed, const std::string &stay,
                       std::function<void()> then);
    /// Como «DragOut::add», y además sigue el avance en esa ventana.
    std::optional<std::string> startDrag(std::unique_ptr<editor::remote::Session> session, const std::string &path,
                                         const editor::remote::Entry &entry, editor::WindowId window);
    /// El indicador de esa ventana: su lote o, si no hay, lo que se copia de un arrastre hacia fuera.
    void publishTransfer(editor::WindowId window);
    void cancelTransfer(editor::WindowId window);
    /// Con un lote en marcha: esperar a que termine y seguir, o dejarlo todo como está.
    void askDuringTransfer(editor::WindowId window, const std::string &proceed, const std::string &stay, Done done);
    /// Hay algo que se perdería al cerrar: cambios sin guardar o sin publicar.
    bool isDirty(editor::DocumentId id) const { return modified(id) || m_edits.isUnsent(id); }
    ScrollPositions &scrollPositions() { return m_scrollPositions; }
    WrapStates &wrapStates() { return m_wrapStates; }

    /// Una ventana con una pestaña vacía.
    MainWindow &newWindow();
    /// Una ventana sin pestañas, para recibir una que se separa.
    MainWindow &newEmptyWindow();
    MainWindow *window(editor::WindowId id) const;
    MainWindow *windowOf(editor::DocumentId id) const;
    std::vector<MainWindow *> windows() const;
    /// La ventana se destruye al terminar el evento en curso.
    void removeWindow(editor::WindowId id);

    void newTab(MainWindow &window);
    /// `then` recibe cada documento una vez a la vista.
    void open(const std::vector<std::string> &paths, MainWindow &target,
              std::function<void(editor::DocumentId)> then = {});
    /// «done» recibe true solo si el texto quedó en disco.
    /// Carga para la vista previa de «Buscar en archivos»: sin pestaña. Si al terminar «current» es false,
    /// no carga nada; 0 si no pudo.
    void loadPreview(const std::filesystem::path &path, std::function<bool()> current,
                     std::function<void(editor::DocumentId)> done);
    /// La vista previa lo deja: se cierra si no llegó a tener pestaña.
    void releasePreview(editor::DocumentId id);
    /// Se escribió en la vista previa: el documento pasa a estar entre los abiertos, sin cambiar de pestaña.
    void previewEdited(editor::DocumentId id, MainWindow &host);
    void save(editor::DocumentId id, Done done = {});
    /// Las pestañas con cambios de «window», una tras otra; se para en la primera que no quede guardada.
    void saveAll(const MainWindow &window);

    struct Replacement {
        std::vector<std::filesystem::path> files;
        std::string query;
        std::string text;
        editor::Searcher::Options options;
        /// Solo esta coincidencia, si sigue donde se encontró; sin ella, todas.
        std::optional<ContentMatch> only;
        /// Documento que la vista previa está enseñando: no se cierra aunque no cambie.
        editor::DocumentId previewed = 0;
    };
    using Replaced = std::function<void(std::size_t count, std::vector<std::filesystem::path> failed)>;
    /// Cada archivo queda cambiado y sin guardar, en una pestaña de «host».
    void replaceInFiles(Replacement replacement, editor::WindowId host, Replaced done);
    void saveAs(editor::DocumentId id, Done done = {});
    void closeDocument(editor::DocumentId id);
    void closeWindow(editor::WindowId id);
    /// Si algo arrastrado hacia fuera se está copiando, salir lo cortaría: pregunta y, si se acepta, sigue.
    bool confirmDragCopy(editor::WindowId id, std::function<void()> then);
    /// Pregunta por cada archivo sin publicar y solo con todo resuelto cierra las pestañas remotas y la conexión.
    void disconnect(editor::WindowId id, std::function<void()> then = {});
    void quit();

private:
    void savePending(std::vector<editor::DocumentId> pending);
    struct Replacing;
    void replaceNext(std::shared_ptr<Replacing> state);
    void write(editor::DocumentId id, const std::string &path, bool overwrite, Done done);
    void run(editor::FileRequest request, std::function<void(editor::FileResult)> then);
    bool isBlank(editor::DocumentId id) const;
    bool modified(editor::DocumentId id) const;
    /// Pregunta por un documento con cambios; true si ya se puede cerrar.
    void confirm(editor::DocumentId id, Done done);
    void askWhileUploading(editor::DocumentId id, Done done);
    void confirmAll(std::vector<editor::DocumentId> pending, Done done);
    void discard(editor::DocumentId id);

    editor::EditorEngine &m_engine;
    std::map<editor::WindowId, std::unique_ptr<MainWindow>> m_windows;
    editor::WindowId m_lastWindow = 0;
    std::map<std::uint64_t, cutefish::base::Job> m_jobs;
    std::uint64_t m_lastJob = 0;
    std::set<editor::DocumentId> m_saving;
    ScrollPositions m_scrollPositions;
    WrapStates m_wrapStates;
    RemoteEdits m_edits{*this};
    RemoteTransfers m_transfers{*this};
    RemoteOperations m_operations{*this};
    cutefish::base::Timer m_dragTicker;
    std::set<editor::WindowId> m_dragWindows;
    /// Lo que espera a que una ventana termine de copiar.
    std::map<editor::WindowId, std::function<void()>> m_dragWaiting;
    DragOut m_dragOut;
    /// Ya se aceptó salir con una copia a medias.
    bool m_abandonDrag = false;
};
