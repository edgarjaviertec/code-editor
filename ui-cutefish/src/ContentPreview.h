#pragma once

#include "ContentSearch.h"
#include "editor/Syntax.hpp"
#include "ui/view.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cutefish::ui {
class Label;
}

/// Las líneas de un archivo, vengan de un documento abierto o del disco.
struct PreviewSource {
    int lineCount = 0;
    std::function<std::string(int)> line;
    std::function<std::vector<editor::SyntaxSpan>(int)> spans;
};

/// Vista de solo lectura alrededor de la coincidencia elegida.
class ContentPreview final : public cutefish::ui::View {
public:
    static constexpr double kHeader = 20;
    using Marks = std::map<int, std::vector<std::pair<int, int>>>;

    ContentPreview();

    void show(PreviewSource source, const ContentMatch &match, const std::string &title, Marks marks);
    void clear();
    const std::string &shownTitle() const { return m_title; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    bool scroll(const cutefish::ui::ScrollEvent &event) override;

private:
    PreviewSource m_source;
    int m_line = 0;
    int m_column = 0;
    /// Líneas desplazadas con la rueda respecto a la activa.
    int m_offset = 0;
    Marks m_marks;
    std::string m_title;
    cutefish::ui::Label *m_label;
};
