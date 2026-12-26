#pragma once

#include "editor/Remote.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <set>

/// El árbol de carpetas de una conexión, igual para las dos interfaces.
namespace editor::remote {

/// La sesión compartida con los hilos que listan. Sus operaciones se hacen de una en una.
class Browser {
public:
    explicit Browser(std::shared_ptr<Session> session)
        : m_session(std::move(session))
    {
    }

    /// Bloquea. Un enlace a una carpeta se entrega como carpeta. Si el servidor cerró la conexión por
    /// inactividad, vuelve a conectar una vez.
    Status list(const std::string &directory, std::vector<Entry> &entries);
    /// Bloquea hasta que la sesión quede libre y ejecuta «work» con ella.
    Status run(const std::function<Status(Session &, const CancelFlag &)> &work);
    /// Otra conexión con el mismo servidor, para no ocupar esta.
    std::unique_ptr<Session> another() const { return m_session->another(); }
    /// Desde cualquier hilo: lo pendiente termina como cancelado.
    void stop() { m_cancel = true; }

private:
    std::shared_ptr<Session> m_session;
    std::mutex m_mutex;
    CancelFlag m_cancel = false;
};

/// Carpetas primero y por nombre, sin distinguir mayúsculas.
void sortEntries(std::vector<Entry> &entries);

struct TreeRow {
    /// `Loading` es la espera, bajo la carpeta que se está leyendo, y `Empty` avisa de que no tiene nada. Las dos
    /// llevan la ruta de su carpeta.
    enum class Kind { File, Directory, Loading, Empty };
    Kind kind = Kind::File;
    std::string path;
    std::string name;
    int depth = 0;
    bool expanded = false;
};

/// Lo desplegado y lo leído. Se usa desde el hilo de la interfaz; las lecturas van aparte, con `TreeLoad`.
class Tree {
public:
    /// `entries` es el contenido de la raíz, ya leído al conectar.
    Tree(std::shared_ptr<Browser> browser, std::string root, std::vector<Entry> entries);
    ~Tree();

    /// Otro árbol de la misma conexión con raíz en «folder», para verla sin tocar lo desplegado en este. Si la
    /// carpeta ya se leyó, la trae; si no, quien llama crea un `TreeLoad` con ella.
    std::unique_ptr<Tree> branch(const std::string &folder) const;
    bool listed(const std::string &path) const { return m_listed.count(path) != 0; }
    /// Lo leído de esa ruta, o nulo si su carpeta no se ha leído.
    const Entry *entry(const std::string &path) const;

    const std::shared_ptr<Browser> &browser() const { return m_browser; }
    const std::string &root() const { return m_root; }
    /// La primera fila es la carpeta raíz, con su nombre; lo demás va un nivel dentro.
    std::vector<TreeRow> rows() const;
    bool expanded(const std::string &path) const
    {
        return path == m_root ? m_rootExpanded : m_expanded.count(path) != 0;
    }
    /// Despliega o pliega. True si hace falta leer la carpeta: quien llama crea un `TreeLoad` con ella.
    bool toggle(const std::string &path);
    /// Se está actualizando todo: en lugar del árbol va un indicador.
    bool refreshing() const { return m_loading.count(m_root) != 0; }

private:
    friend class TreeLoad;
    Tree(std::shared_ptr<Browser> browser, std::string root);

    std::shared_ptr<Browser> m_browser;
    std::string m_root;
    std::map<std::string, std::vector<Entry>> m_listed;
    std::set<std::string> m_expanded;
    std::set<std::string> m_loading;
    bool m_rootExpanded = true;
    /// Una rama comparte la conexión y no la corta al destruirse.
    bool m_owner = true;
};

/// Lee una carpeta y las desplegadas dentro de ella. Se crea y se aplica en el hilo de la interfaz;
/// `run` va en otro y no toca el árbol.
class TreeLoad {
public:
    /// Con la raíz, actualiza todo el árbol.
    TreeLoad(Tree &tree, std::string folder);

    Status run();
    /// Si falló, el árbol queda como estaba y la carpeta sin desplegar si aún no se había leído.
    void apply(Tree &tree);

    const std::string &folder() const { return m_folders.front(); }
    const Status &status() const { return m_status; }

private:
    std::shared_ptr<Browser> m_browser;
    std::vector<std::string> m_folders;
    std::map<std::string, std::vector<Entry>> m_listed;
    Status m_status;
};

}
