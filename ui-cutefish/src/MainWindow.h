#pragma once

#include "TransferView.h"
#include "ServerPalette.h"
#include "ServersDialog.h"
#include "CodeCanvas.h"
#include "editor/Workspace.hpp"
#include "ui/about_dialog.h"
#include "ui/dialog_window.h"
#include "ui/file_chooser.h"
#include "ui/window.h"
#include "ui/window_tab_bar.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileActions;
class FilePalette;
struct ContentMatch;
class FindBar;
class PathBar;
class ProjectSidebar;
class StatusBar;

namespace cutefish::ui {
class CheckBox;
class DialogButton;
struct DragEvent;
class DropOffer;
class Label;
class Menu;
}

/// Una ventana lógica: sus pestañas son las que el motor le asigna.
class MainWindow {
public:
    MainWindow(FileActions &files, editor::WindowId id);
    ~MainWindow();

    void show();
    ui::Window &window() { return m_window; }
    editor::WindowId id() const { return m_id; }
    /// Con conexión, cerrar la última pestaña no cierra la ventana.
    bool isConnected() const { return m_remote->connected(); }
    std::shared_ptr<editor::remote::Tree> remoteTree() const { return m_remote->tree(); }
    std::string remoteProfile() const { return m_remote->profile(); }
    std::string remoteName() const { return m_remote->name(); }
    /// Suelta la conexión sin preguntar; quien llama ya resolvió los archivos abiertos.
    void dropConnection();
    /// Se niega mientras queden archivos suyos sin subir.
    /// Abre la lista de servidores, como «Conectar a servidor…».
    void browseServers();
    void disconnect();
    /// La trae al frente.
    void activate() { m_window.activate(); }

    void selectDocument(editor::DocumentId id);
    void requestClose(editor::DocumentId id);
    /// La barra lateral es de la ventana: sus carpetas no viajan con las pestañas.
    void toggleSidebar();
    /// Muestra el nombre, la versión y el icono; si ya está abierto, lo sube al frente.
    void showAbout();
    void toggleLineNumbers();
    /// Pone al día la barra de estado con el documento y el zoom de ahora.
    void updateStatus();
    /// El menú de sangría de Sublime, para la barra de estado y para Visualización.
    void fillIndentationMenu(ui::Menu &menu);
    void checkIndentationMenu(ui::Menu &menu);
    /// Los menús de la barra de estado: lenguaje, fin de línea y codificación. Abren en la posición de su pieza.
    void popUpLanguageMenu(ui::PointF position);
    void popUpLineEndingMenu(ui::PointF position);
    void popUpEncodingMenu(ui::PointF position);
    /// Vuelve a leer el documento actual con esa codificación; avisa si no puede.
    void reopenWithEncoding(const std::string &encoding);
    /// Descarta los cambios del documento y vuelve a leerlo del disco; avisa y devuelve false si no puede.
    bool reloadFromDisk(editor::DocumentId id);
    /// Aplica el cambio de formato más tarde, porque el menú que lo lanza sigue abierto, y refresca la ventana.
    void changeFormat(std::function<void(editor::Document &)> action);
    void chooseFolder();
    void openFind(bool replace = false);
    void findStep(bool backwards);
    void selectAllOccurrences();
    void openPalette();
    void openLinePalette();
    void openContentSearch(const std::string &directory = {}, bool replace = false);
    /// Antes de destruir la ventana: la paleta devuelve el documento de su vista previa.
    void closePalette();
    FilePalette &palette() { return *m_palette; }
    /// La ventana emergente de la paleta; null si está cerrada.
    ui::Window *paletteWindow() { return m_popup.get(); }
    /// El documento cambió desde una vista previa.
    void previewChanged(editor::DocumentId id);
    /// Deja el cursor delante de la coincidencia; si la línea cambió, busca otra vez.
    void showMatch(editor::DocumentId id, const ContentMatch &match, const std::string &query, bool edited = false);
    /// Agrega la carpeta a la barra y la muestra.
    void addFolder(const std::string &path);
    editor::DocumentId currentDocument() const { return m_current; }
    std::string title(editor::DocumentId id) const;
    /// Pone las pestañas como dice el motor.
    void sync();

    /// «answer» recibe el índice del botón, o -1 si se descarta el diálogo. Se
    /// llama después de cerrarlo, así que puede abrir otro.
    void ask(const std::string &title, const std::string &text, std::vector<std::string> buttons,
             std::function<void(int)> answer, const std::string &check = {});
    /// Dentro de «answer»: si la casilla del diálogo quedó marcada.
    bool dialogChecked() const { return m_dialogChecked; }
    /// Cambia el texto del aviso abierto y permite o no confirmar.
    void updateDialog(const std::string &text, bool ready);
    /// Para lo que no puede perderse: se ejecuta ya o al cerrarse el diálogo abierto.
    void whenNoDialog(std::function<void()> task);
    bool hasDialog() const { return m_dialog != nullptr; }
    void report(const std::string &title, const std::string &text);
    /// Vacío si se cancela.
    void chooseSavePath(const std::string &suggested, std::function<void(const std::string &)> answer);
    /// Sin respuesta si se cancela.
    void chooseForUpload(const std::string &title,
                         std::function<void(const std::vector<std::string> &)> answer);
    void askRemoteName(const std::string &title, const std::string &value, std::size_t selected,
                       const std::string &accept, const std::string &error,
                       std::function<void(const std::string &)> done);
    void selectRemote(const std::string &path);
    void dragOut(const std::string &path, cutefish::ui::View &source);
    void chooseFolderForUpload(const std::string &title, std::function<void(const std::string &)> answer);
    void chooseDownloadFolder(const std::string &title, std::function<void(const std::string &)> answer);
    /// Tras una transferencia: vuelve a leer esa carpeta del servidor, o del disco donde esté a la vista.
    void refreshRemoteFolder(const std::string &folder);
    /// El lote en marcha: en la barra lateral o, con ella oculta, en la de estado.
    void setTransfer(const std::optional<TransferProgress> &progress);
    void refreshLocalFolder(const std::string &folder);
    /// También mientras llega un remoto, que aún no es pestaña.
    void updateDocuments();

private:
    class Header;
    class TabRow;
    void updateTitle();
    bool acceptsTab(const cutefish::ui::DropOffer &offer) const;
    uint32_t receiveTab(const cutefish::ui::DragEvent &event, int index);
    class Frame;

    void chooseFiles();
    void resetChooser();
    void buildMenu();
    void moveCurrentTabToNewWindow();
    void updateBackdrop();
    void moveTab(int from, int to);
    void detachTab(int index, ui::PointF position);
    void answerDialog(int choice);
    void post(std::function<void()> task);
    class PaletteHost;
    void addShortcuts(ui::Window &window);
    /// Abre, ajusta o quita la ventana emergente según el estado de la paleta.
    void placePalette();
    void openPaletteWindow(std::unique_ptr<PaletteHost> host, cutefish::ui::SizeF size);
    void reopenPalette();
    void shapePalette();
    void movePaletteWindow(cutefish::ui::SizeF size);
    void dropPalettePopup();

    FileActions &m_files;
    editor::WindowId m_id;
    editor::DocumentId m_current = 0;
    /// Los documentos en el orden de la barra.
    std::string selectedText() const;
    /// Con el cursor en la vista previa, «Guardar» es de su archivo y no de la pestaña.
    void saveFocused(bool as);
    /// La carpeta señalada en la barra lateral, si fue lo último que se usó.
    std::string m_pointedFolder;
    std::vector<editor::DocumentId> m_tabs;
    // Lo que destruya una tarea pendiente la anula.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    // Antes que la ventana: la barra lateral lo lee hasta destruirse.
    editor::Workspace m_workspace;
    ui::Window m_window;
    ui::WindowTabBar *m_tabBar = nullptr;
    CodeCanvas *m_canvas = nullptr;
    StatusBar *m_status = nullptr;
    /// El menú abierto desde la barra de estado, de sangría, lenguaje, fin de línea o codificación.
    std::unique_ptr<ui::Menu> m_indentationMenu;
    FindBar *m_findBar = nullptr;
    FilePalette *m_palette = nullptr;
    /// La paleta mientras está cerrada; abierta, es hija de m_popupHost.
    std::unique_ptr<FilePalette> m_paletteHome;
    PaletteHost *m_popupHost = nullptr;
    Frame *m_frame = nullptr;
    Header *m_header = nullptr;
    TabRow *m_tabRow = nullptr;
    /// «Mostrar barra de pestañas»: la fila también con una sola.
    bool m_showTabs = false;
    ProjectSidebar *m_sidebar = nullptr;
    std::optional<TransferProgress> m_transfer;
    void placeTransfer();
    void updatePath();
    /// La ventana conectada con ese perfil, que puede no ser esta.
    MainWindow *connectedTo(const std::string &profile);
    // Se declaran después de la ventana para destruirse antes que ella.
    ui::FileChooser m_chooser{&m_window};
    std::unique_ptr<ui::Window> m_popup;
    ServersDialog m_servers;
    PathBar *m_path = nullptr;
    std::unique_ptr<ServerPalette> m_remote;
    ui::Menu *m_remoteMenu = nullptr;
    std::size_t m_disconnectItem = 0;
    std::unique_ptr<ui::DialogWindow> m_dialog;
    std::unique_ptr<ui::AboutDialog> m_about;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
    std::function<void(int)> m_answer;
    std::vector<std::function<void()>> m_waiting;
    ui::Label *m_dialogText = nullptr;
    ui::DialogButton *m_dialogAccept = nullptr;
    ui::CheckBox *m_dialogCheck = nullptr;
    bool m_dialogChecked = false;
};
