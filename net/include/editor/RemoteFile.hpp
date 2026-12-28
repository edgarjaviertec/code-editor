#pragma once

#include "editor/Remote.hpp"
#include "editor/RemoteTree.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

/// Traer un archivo para editarlo y devolverlo sin poner en riesgo el original. Todo bloquea.
namespace editor::remote {

/// Cómo estaba el archivo al abrirlo o al guardarlo por última vez.
struct FileStamp {
    std::uint64_t size = 0;
    std::optional<std::int64_t> modified;
    std::optional<std::uint32_t> mode;
};

enum class FileState {
    Unchanged,
    /// Cambió el tamaño o la fecha.
    Changed,
    /// El tamaño coincide, pero el servidor no da la fecha.
    Unverifiable,
    Missing,
    /// Es un enlace simbólico: sustituirlo lo convertiría en un archivo normal.
    Link,
};

/// Deja en `local` el contenido de `path`. Si falla, `local` queda como estaba.
Status download(Session &session, const std::string &path, const std::string &local, FileStamp &stamp,
                const CancelFlag &cancel, const Progress &progress = {});

Status inspect(Session &session, const std::string &path, const FileStamp &stamp, FileState &state,
               const CancelFlag &cancel);

/// Sube a un temporal en la misma carpeta, le pone los permisos del original y lo renombra encima: hasta ese
/// último paso el original no se toca. No compara con lo que se abrió; para eso está `inspect`. Se niega con
/// los enlaces (`Error::Unsupported`, detalle «link»). Un fallo de red en el renombrado deja sin saber si se
/// publicó. En `after` queda cómo quedó. Si el original ya no está, el nuevo lleva `missingMode`.
Status upload(Session &session, const std::string &local, const std::string &path, FileStamp &after,
              const CancelFlag &cancel, const Progress &progress = {},
              std::optional<std::uint32_t> missingMode = {});

/// Un archivo remoto abierto: su copia local, con la que trabaja el editor, y lo que falta por subir.
/// `fetch` y `publish` bloquean y van en otro hilo; lo demás, en el de la interfaz. No se solapan entre sí.
class OpenFile {
public:
    OpenFile(std::shared_ptr<Browser> browser, std::string path, std::string local)
        : m_browser(std::move(browser)), m_path(std::move(path)), m_local(std::move(local))
    {
    }

    const std::string &path() const { return m_path; }
    const std::string &local() const { return m_local; }
    /// La conexión de ahora, si se volvió a conectar.
    void attach(std::shared_ptr<Browser> browser) { m_browser = std::move(browser); }

    Status fetch();
    /// Aparta lo guardado, para que un guardado posterior no cambie lo que se está subiendo.
    Status snapshot();
    /// Sube la instantánea. Sin `overwrite`, si el archivo del servidor no es el que se abrió no sube nada y
    /// lo dice en `state`; con `Unchanged` al volver, se publicó. Una fecha que el servidor no da solo se
    /// pregunta hasta el primer `overwrite`.
    Status publish(bool overwrite, FileState &state);

private:
    /// Tras un corte al publicar, mira si el servidor ya tiene lo que se envió. Que la consulta salga bien no
    /// quiere decir que lo tenga: eso lo dice `published`.
    Status settle(Session &session, const CancelFlag &cancel, bool &published);

    std::shared_ptr<Browser> m_browser;
    std::string m_path, m_local;
    FileStamp m_stamp;
    bool m_unverifiedAccepted = false;
    /// La última subida se cortó sin saber si llegó a publicarse; lo enviado está en «.sent».
    bool m_uncertain = false;
};

}
