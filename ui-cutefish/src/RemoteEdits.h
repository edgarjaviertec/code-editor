#pragma once

#include "base/thread_pool.h"
#include "editor/RemoteFile.hpp"
#include "editor/TabModel.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class FileActions;
class MainWindow;
struct OpenDocument;

/// De un archivo remoto: publicado, con algo por subir o subiendo. `Local`: no es remoto.
enum class UploadState { Local, Clean, Pending, Uploading };

/// Los archivos remotos abiertos: se traen a una copia privada, el motor trabaja con ella y cada guardado sube
/// una instantánea. Todo se llama desde el hilo de la interfaz.
class RemoteEdits {
public:
    explicit RemoteEdits(FileActions &files);
    ~RemoteEdits();

    void open(const std::string &path, MainWindow &window);
    /// Las filas que «Archivos abiertos» enseña mientras llegan, en el orden en que se pidieron.
    std::vector<OpenDocument> loading(editor::WindowId window) const;
    /// Con la copia ya guardada. «done» recibe true solo si quedó publicada.
    void upload(editor::DocumentId id, std::function<void(bool)> done);
    /// Se cerró o se guardó con otro nombre: deja de ser el remoto.
    void forget(editor::DocumentId id);

    bool isRemote(editor::DocumentId id) const { return m_edits.count(id) != 0; }
    /// Vacío si no es remoto.
    std::string server(editor::DocumentId id) const;
    std::string profile(editor::DocumentId id) const;
    std::string local(editor::DocumentId id) const;
    /// La ruta en el servidor.
    std::string path(editor::DocumentId id) const;
    /// Falta subir algo, aunque el texto ya esté guardado en la copia.
    bool isUnsent(editor::DocumentId id) const;
    bool isUploading() const;
    bool isUploading(editor::DocumentId id) const;
    /// El documento de alguna subida en marcha.
    std::optional<editor::DocumentId> uploadingDocument() const;
    /// «done» recibe true si quedó publicado. Si ya no está subiendo, se llama enseguida.
    void whenUploaded(editor::DocumentId id, std::function<void(bool)> done);
    /// Se llama una vez, cuando no queda ninguna subida en marcha. Un fallo o un conflicto la descartan.
    std::function<void()> whenIdle;
    UploadState state(editor::DocumentId id, bool modified) const;
    std::vector<editor::DocumentId> documents(const std::string &profile) const;
    /// Hay un documento abierto, o llegando, en esa ruta o dentro de ella.
    bool uses(const std::string &path, const std::string &profile) const;

private:
    struct Edit {
        std::string profile;
        std::string server;
        std::shared_ptr<editor::remote::OpenFile> file;
        cutefish::base::Job job;
        /// Guardado en la copia y todavía no publicado.
        bool unsent = false;
        bool uploading = false;
        /// Se guardó de nuevo durante la subida.
        bool outdated = false;
        std::vector<std::function<void(bool)>> waiting;
    };

    struct Fetch {
        editor::WindowId window;
        std::string name;
        std::uint64_t number;
        cutefish::base::Job job;
    };

    void start(editor::DocumentId id, bool overwrite);
    void finished(editor::DocumentId id, const editor::remote::Status &status, editor::remote::FileState state);
    void resolve(editor::DocumentId id, bool published);
    void failed(editor::DocumentId id, const std::string &reason, bool network = false);
    void conflict(editor::DocumentId id, editor::remote::FileState state);
    void saveCopy(editor::DocumentId id);
    void notifyIdle();
    void refresh(editor::DocumentId id);

    FileActions &m_files;
    std::map<editor::DocumentId, Edit> m_edits;
    std::map<std::string, Fetch> m_fetching;
    /// Perfiles cuyo aviso de conexión perdida ya salió: un solo aviso aunque fallen varias subidas.
    std::set<std::string> m_lost;
    std::filesystem::path m_folder;
    std::uint64_t m_copies = 0;
};
