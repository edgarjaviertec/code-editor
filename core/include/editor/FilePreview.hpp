#pragma once

#include "editor/Syntax.hpp"
#include "editor/TextBuffer.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace editor {

/// Un archivo leído del disco para enseñarlo sin abrirlo, con su resaltado. Se puede cargar en un hilo y usar
/// después en otro, pero no desde dos a la vez.
class FilePreview {
public:
    /// nullptr si no se puede leer. Deja resaltado hasta «line», que es lo que cuesta en un archivo largo.
    static std::unique_ptr<FilePreview> load(const std::filesystem::path &path, int line);

    int lineCount() const { return m_buffer.lineCount(); }
    /// «line» debe existir.
    const std::string &line(int line) const { return m_buffer.line(line); }
    std::vector<SyntaxSpan> spans(int line) { return m_syntax.spans(m_buffer, line); }

private:
    TextBuffer m_buffer;
    Syntax m_syntax;
};

}
