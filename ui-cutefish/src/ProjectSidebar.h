#pragma once

#include "RemoteOperations.h"

#include "TransferView.h"
#include "base/thread_pool.h"
#include "RemoteEdits.h"
#include "editor/RemoteTree.hpp"
#include "editor/TabModel.hpp"
#include "editor/Workspace.hpp"
#include "ui/view.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cutefish::ui {
class DropOffer;
class ListView;
class Menu;
struct DragEvent;
}

/// Una pestaña de la ventana, tal como la lista la barra.
struct OpenDocument {
    editor::DocumentId id = 0;
    std::string title;
    bool modified = false;
    /// El de la pestaña que se está viendo.
    bool active = false;
    /// Vacío si aún no se ha guardado.
    std::string path;
    UploadState upload = UploadState::Local;
    /// Un remoto que aún se está trayendo: ocupa su fila, sin pestaña detrás.
    bool loading = false;
    bool operator==(const OpenDocument &) const = default;
};

/// Archivos abiertos, carpetas y árbol remoto de una ventana. Lee cada carpeta en segundo plano.
class ProjectSidebar final : public cutefish::ui::View {
public:
    explicit ProjectSidebar(editor::Workspace &workspace);
    ~ProjectSidebar() override;

    void activate(editor::NodeId id);
    /// Lo que hace un clic en la fila: solo seleccionar. El doble clic abre, con `activate`.
    void choose(editor::NodeId id);
    /// El árbol de la conexión de la ventana; sin él, no hay sección remota.
    void setRemote(std::shared_ptr<editor::remote::Tree> tree, const std::string &name);
    void retryRemote(const std::string &folder);
    void refreshRemote(const std::string &folder);
    /// La carpeta local con esa ruta, si está a la vista.
    void refreshPath(const std::string &path);
    /// Si el árbol marca ese nodo: el pulsado o, sin él, el archivo activo.
    bool isMarked(editor::NodeId id) const;
    void refreshRows();
    void addRoot(const std::string &path);
    void refreshFolder(editor::NodeId id);
    void removeRoot(editor::NodeId id);
    void setDocuments(std::vector<OpenDocument> documents);

    std::function<void(editor::DocumentId id)> onSelectDocument;
    std::function<void(editor::DocumentId id)> onCloseDocument;
    std::function<void(const std::string &path)> onOpenFile;
    std::function<void(const std::string &path)> onSearchFolder;
    /// La carpeta pulsada, o la del archivo pulsado.
    std::function<void(const std::string &path)> onPointFolder;
    std::function<void(const std::string &message)> onError;
    std::function<void()> onDisconnect;
    /// El lote en marcha, al pie y fuera de lo que se desplaza.
    void setTransfer(const std::optional<TransferProgress> &progress);
    std::function<void()> onCancelTransfer;
    std::function<void(const std::string &folder)> onUpload;
    std::function<void(const std::string &folder)> onUploadFolder;
    /// Con la carpeta en «nuevo», y la fila en lo demás.
    std::function<void(RemoteAction action, const std::string &path)> onOperation;
    /// Queda marcada en cuanto el árbol la enseñe.
    void selectRemote(const std::string &path);
    /// Una fila remota que se empieza a arrastrar; «source» es la vista que sostiene el botón.
    std::function<void(const std::string &path, cutefish::ui::View &source)> onDragOut;
    /// Las rutas que no se aceptan al soltar: las de la carpeta virtual de arrastre.
    std::function<bool(const std::string &path)> isDragCopy;
    std::function<void(const std::string &path)> onDownload;
    std::function<void(const std::string &path)> onOpenRemote;
    std::function<void(const std::string &folder, const editor::remote::Status &status)> onRemoteFailure;
    /// Archivos soltados sobre una carpeta remota.
    std::function<void(const std::vector<std::string> &paths, const std::string &folder)> onUploadDropped;
    /// Archivos soltados en la barra fuera de «Remoto».
    std::function<void(const std::vector<std::string> &paths)> onOpenDropped;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    /// Solo con conexión: sin ella, lo soltado lo recibe la ventana.
    bool canDrop(const cutefish::ui::DropOffer &offer) const override;
    void dragEnter(const cutefish::ui::DragEvent &event) override;
    uint32_t dragUpdate(const cutefish::ui::DragEvent &event) override;
    void dragLeave() override;
    uint32_t drop(const cutefish::ui::DragEvent &event) override;

private:
    class Row;
    struct Entry {
        enum class Kind { Section, Document, Node, Server, Remote, Connecting, Empty } kind;
        std::size_t index = 0;
        const char *title = "";
        /// Solo en `Empty`: `index` es la fila de la carpeta local; las remotas van como `Remote`.
        bool local = false;
    };
    struct Load {
        cutefish::base::Job job;
        std::shared_ptr<std::atomic_bool> cancel;
    };

    const editor::TreeRow *row(editor::NodeId id) const;
    void expand(editor::NodeId id);
    /// Abandona las lecturas que ya no tienen dónde entregarse.
    void cancelLoad(editor::NodeId id);
    void showMenu(editor::NodeId id, cutefish::ui::View &source, cutefish::ui::PointF position);
    /// «download» vacío: no es un archivo.
    /// Sin «row», el menú es del servidor o de una carpeta vacía; «upload» es la carpeta que recibe.
    void popupMenu(cutefish::ui::View &source, cutefish::ui::PointF position);
    void showRemoteMenu(const std::string &refresh, const std::string &upload, const std::string &row, bool file,
                        bool server, cutefish::ui::View &source, cutefish::ui::PointF position);
    void toggleRemote(const std::string &path);
    void loadRemote(const std::string &folder);
    /// La carpeta remota que recibiría lo soltado en ese punto; vacía fuera de «Remoto».
    std::string uploadFolder(cutefish::ui::PointF position) const;
    void setDropFolder(const std::string &folder);
    void deliverDrop(const std::vector<std::string> &paths, const std::string &folder);

    editor::Workspace &m_workspace;
    /// Lo pulsado en un árbol; sin ello, el árbol local marca el archivo activo.
    editor::NodeId m_markedNode = 0;
    std::string m_markedPath;
    std::shared_ptr<editor::remote::Tree> m_remote;
    std::string m_remoteName;
    std::vector<editor::remote::TreeRow> m_remoteRows;
    std::map<std::string, cutefish::base::Job> m_remoteLoads;
    std::vector<OpenDocument> m_documents;
    std::vector<Entry> m_entries;
    cutefish::ui::ListView *m_list;
    std::map<editor::NodeId, Load> m_loads;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
    /// Sobre qué fila actúa el menú abierto.
    std::optional<editor::NodeId> m_menuNode;
    std::optional<std::string> m_menuRemote;
    TransferView *m_footer = nullptr;
    /// La carpeta resaltada mientras se arrastra.
    std::string m_dropFolder;
    /// Lo arrastrado, una vez leído.
    std::optional<std::vector<std::string>> m_dragPaths;
    /// Cada arrastre descarta las lecturas de los anteriores. Con un punto de soltado, la lectura lo entrega.
    std::shared_ptr<std::optional<cutefish::ui::PointF>> m_drag;
};
