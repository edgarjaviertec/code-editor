#pragma once

#include "editor/TextBuffer.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace editor {

using DocumentId = std::uint64_t;

class EditorEngine {
public:
    /// Devuelve 0, que nunca identifica un documento, si el texto no es UTF-8 válido.
    DocumentId newDocument(std::string_view initial);
    bool contains(DocumentId id, int line) const;
    /// Requiere contains(). La vista vence al modificar o destruir el documento.
    std::string_view line(DocumentId id, int line) const;

private:
    std::unordered_map<DocumentId, TextBuffer> m_documents;
    DocumentId m_lastId = 0;
};

}
