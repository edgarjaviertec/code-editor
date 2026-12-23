#pragma once

#include "CodeCanvas.h"
#include "ContentSearch.h"
#include "ui/view.h"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace cutefish::ui {
class Label;
}

/// El archivo de la coincidencia elegida, en el mismo editor que las pestañas: se puede escribir en él.
class ContentPreview final : public cutefish::ui::View {
public:
    static constexpr double kHeader = 30;

    ContentPreview();

    /// Sin esto no hay editor y la vista se queda vacía.
    void attach(editor::EditorEngine &engine, WrapStates &wraps);
    void show(editor::DocumentId document, const ContentMatch &match, const std::string &title,
              const std::vector<ContentMatch> &matches, double zoom);
    /// Deja el documento: devuelve sus selecciones si no se escribió y avisa con «onRelease».
    void clear();
    /// Como «clear», y olvida en qué archivos se escribió.
    void reset();

    const std::string &shownTitle() const { return m_shownTitle; }
    const std::filesystem::path &path() const { return m_path; }
    editor::DocumentId document() const { return m_document; }
    CodeCanvas *canvas() const { return m_canvas; }
    /// Si se escribió en ese archivo desde que se abrió la búsqueda.
    bool edited(const std::filesystem::path &path) const { return m_edited.count(path) != 0; }

    std::function<void(editor::DocumentId)> onEdited;
    std::function<void(editor::DocumentId)> onRelease;
    std::function<void()> onEscape;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;

private:
    editor::EditorEngine *m_engine = nullptr;
    cutefish::ui::Label *m_label;
    cutefish::ui::ScrollView *m_scroll = nullptr;
    CodeCanvas *m_canvas = nullptr;
    ScrollPositions m_positions;
    editor::DocumentId m_document = 0;
    std::filesystem::path m_path;
    std::string m_shownTitle;
    std::set<std::filesystem::path> m_edited;
    /// Las selecciones que tenía el documento: son las de su pestaña, que no deben moverse solo por mirar.
    std::optional<editor::Selections> m_saved;
    std::uint64_t m_savedRevision = 0;
    /// Dónde dejar el cursor en cuanto la vista tenga tamaño.
    std::optional<editor::TextPosition> m_target;
    std::pair<int, int> m_shown{-1, -1};
};
