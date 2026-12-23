#include "editor/FilePreview.hpp"

#include "editor/FileIO.hpp"

#include <algorithm>

namespace editor {

std::unique_ptr<FilePreview> FilePreview::load(const std::filesystem::path &path, int line)
{
    std::error_code ec;
    const FileData data = FileIO::read(path, ec);
    if (ec)
        return nullptr;
    auto preview = std::make_unique<FilePreview>();
    preview->m_buffer.setText(data.utf8);
    preview->m_syntax.setLanguage(Syntax::languageForExtension(path.extension().string()));
    if (line >= 0 && line < preview->lineCount())
        preview->spans(line);
    return preview;
}

}
