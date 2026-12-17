#pragma once

#include <cstdint>
#include <memory>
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
    bool contains(DocumentId id, int line) const;
    /// Requiere contains(). La vista vence al modificar o destruir el documento.
    std::string_view line(DocumentId id, int line) const;

private:
    std::unordered_map<DocumentId, std::unique_ptr<Document>> m_documents;
    DocumentId m_lastId = 0;
};

}
