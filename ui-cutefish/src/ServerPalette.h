#pragma once

#include "ui/dialog_window.h"
#include "base/thread_pool.h"
#include "editor/Connections.hpp"
#include "editor/Profiles.hpp"
#include "editor/RemoteTree.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace cutefish::ui {
class ConfirmDialog;
class View;
class Window;
}

/// Explorar un servidor desde una ventana: la lista, la contraseña que falta y la espera, en un panel como el
/// de «Ir a línea». Guarda la conexión de esa ventana.
/// La causa de un fallo, para un aviso. Con «connected», el acceso sirvió y falló la carpeta.
std::string remoteCause(editor::remote::Error error, const std::string &detail, bool connected);
/// El aviso de una clave SFTP que ya no es la aceptada en «profile»; aceptar es su «onAccepted».
std::unique_ptr<cutefish::ui::ConfirmDialog> askChangedKey(cutefish::ui::Window *over,
                                                           const editor::remote::Profile &profile,
                                                           const std::string &offered);
/// Muestra el aviso de modo que Intro cancele.
void showKeepingByDefault(cutefish::ui::ConfirmDialog &question);

class ServerPalette {
public:
    ServerPalette(cutefish::ui::Window &parent, editor::remote::Connections::Window window);
    /// Suelta la conexión.
    ~ServerPalette();

    void browse();
    void disconnect();
    bool connected() const { return m_tree != nullptr; }
    /// El árbol de la conexión y el nombre del perfil; sin conexión, nada.
    std::shared_ptr<editor::remote::Tree> tree() const { return m_tree; }
    const std::string &name() const { return m_name; }
    /// El identificador del perfil conectado; vacío sin conexión.
    std::string profile() const { return m_tree ? m_profile : std::string(); }
    /// Como el de la contraseña, para nombrar un archivo o una carpeta. «selected» son los bytes seleccionados
    /// al abrir.
    void askName(const std::string &title, const std::string &value, std::size_t selected, const std::string &accept,
                 const std::string &error, std::function<void(const std::string &)> done);
    /// Cierra la lista o el diálogo de la contraseña; la espera no se cierra.
    void dismiss();
    bool isOpen() const { return m_popup != nullptr; }

    std::function<void()> onManage;
    /// Antes de conectar a otro servidor: desconectar y, si se completó, seguir.
    std::function<void(std::function<void()> then)> onSwitch;
    std::function<void(const std::string &title, const std::string &text)> onReport;
    /// Cambió la conexión: el menú ofrece o no «Desconectar».
    std::function<void()> onChanged;

private:
    class Panel;
    class List;
    class Password;
    class Name;
    class Connecting;

    void open(std::unique_ptr<Panel> panel, bool modal = false);
    void close();
    void pick(const editor::remote::Profile &profile);
    void askPassword(const editor::remote::Profile &profile, const std::string &error = {});
    void connect(const editor::remote::Profile &profile, const std::string &password, std::optional<bool> remember);
    void finish(const editor::remote::TestResult &result, editor::remote::Profile profile,
                const std::string &password, std::optional<bool> remember);
    void later(std::function<void()> task);

    cutefish::ui::Window &m_parent;
    editor::remote::Connections::Window m_window;
    std::shared_ptr<cutefish::ui::Window> m_popup;
    std::shared_ptr<editor::remote::Tree> m_tree;
    std::string m_name;
    std::string m_profile;
    std::shared_ptr<editor::remote::CancelFlag> m_stop;
    cutefish::base::Job m_job;
    std::unique_ptr<cutefish::ui::ConfirmDialog> m_question;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};
