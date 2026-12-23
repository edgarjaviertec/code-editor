#pragma once

#include "CodeCanvas.h"
#include "base/thread_pool.h"
#include "editor/EditorEngine.hpp"

#include <functional>
#include <map>
#include <memory>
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
    void saveAs(editor::DocumentId id, Done done = {});
    void closeDocument(editor::DocumentId id);
    void closeWindow(editor::WindowId id);
    void quit();

private:
    void write(editor::DocumentId id, const std::string &path, bool overwrite, Done done);
    void run(editor::FileRequest request, std::function<void(editor::FileResult)> then);
    bool isBlank(editor::DocumentId id) const;
    bool modified(editor::DocumentId id) const;
    /// Pregunta por un documento con cambios; true si ya se puede cerrar.
    void confirm(editor::DocumentId id, Done done);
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
};
