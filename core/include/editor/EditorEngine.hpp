#pragma once

#include "editor/FileIO.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace editor {

class Document;

using DocumentId = std::uint64_t;

class EditorEngine {
public:
    EditorEngine();
    ~EditorEngine();

    /// Devuelve 0, que nunca identifica un documento, si el texto no es UTF-8 válido.
    DocumentId newDocument(std::string_view initial);
    /// nullptr si no existe. El puntero vale mientras viva el documento.
    Document *document(DocumentId id);
    const Document *document(DocumentId id) const;
    /// El documento que ya tiene ese archivo, aunque se llegue por otra ruta.
    std::optional<DocumentId> findOpen(const fs::path &path) const;
    /// Devuelve el ya abierto si lo hay; 0 y «ec» si no se puede leer.
    DocumentId openFile(const fs::path &path, std::error_code &ec);
    /// Sin «overwrite» no pisa un archivo ajeno ni uno cambiado desde que se leyó.
    bool saveAs(DocumentId id, const fs::path &path, std::error_code &ec, bool overwrite = false);
    /// Devuelve false si no existe, o si tiene cambios y no se pide descartarlos.
    bool close(DocumentId id, bool discard);
    bool contains(DocumentId id, int line) const;
    /// Requiere contains(). La vista vence al modificar o destruir el documento.
    std::string_view line(DocumentId id, int line) const;

private:
    std::unordered_map<DocumentId, std::unique_ptr<Document>> m_documents;
    DocumentId m_lastId = 0;
};

}
