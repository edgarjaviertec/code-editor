#pragma once

#include "base/thread_pool.h"
#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/Searcher.hpp"
#include "editor/TextBuffer.hpp"
#include "ui/view.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

namespace cutefish::ui {
class Button;
class Label;
class Menu;
}

class CodeCanvas;
class GlyphButton;
class OptionToggle;
class SearchArea;

class FindBar final : public cutefish::ui::View {
public:
    FindBar(editor::EditorEngine &engine, CodeCanvas &canvas);
    void setDocument(editor::DocumentId document);
    /// Con «replace» muestra además la fila de reemplazo. Se rellena con lo seleccionado y deja el foco en la
    /// búsqueda.
    void open(bool replace = false);
    /// Siguiente o anterior: muestra la barra y salta sin sacar el cursor del código; sin nada que buscar, la abre.
    void step(bool backwards);
    /// Con la barra cerrada manda lo seleccionado; sin nada que buscar, la abre.
    void selectAllOccurrences();
    /// El lienzo avisa de cualquier cambio de estado. Si el texto cambió desde el último recuento, se recuenta
    /// tras una pausa corta, para no hacerlo en cada tecla de una ráfaga.
    void documentMayHaveChanged();
    void close();
    /// El globo de error es una ventana hija: se quita antes de destruir la de la barra.
    void hideErrors();
    ~FindBar() override;
    cutefish::ui::SizeF sizeHint() const override;
    /// Una fila, o dos con «Reemplazar»; los campos crecen hasta tres líneas.
    double heightForWidth(double width) const override;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    bool keyPress(const cutefish::ui::KeyEvent &event) override;

private:
    editor::Searcher::Options options() const;
    /// «detail» es la explicación que sale al pasar el ratón; vacío, ninguna.
    void showPatternError();
    void setStatus(const std::string &text, const std::string &detail = {});
    std::string patternError() const;
    void updateCount();
    /// Invalida el conteo en marcha: su resultado ya no se publicará.
    void cancelCount();
    void finishCount(const editor::CountResult &result);
    void showCount(std::size_t count, std::size_t position);
    void clearCount();
    /// Lo seleccionado pasa a ser lo que se busca; dice si cambió el campo.
    bool fillFromSelection();
    /// Muestra la barra sin tocar el foco; dice si estaba cerrada.
    bool reveal();
    bool fieldKey(SearchArea &field, const cutefish::ui::KeyEvent &event);
    void selectNext();
    void showMore();
    void run(bool backwards, bool all);
    void replace(bool all);

    editor::EditorEngine &m_engine;
    CodeCanvas &m_canvas;
    editor::DocumentId m_document = 0;
    SearchArea *m_query = nullptr;
    OptionToggle *m_matchCase = nullptr;
    OptionToggle *m_words = nullptr;
    OptionToggle *m_regex = nullptr;
    GlyphButton *m_previous = nullptr;
    GlyphButton *m_next = nullptr;
    GlyphButton *m_more = nullptr;
    GlyphButton *m_close = nullptr;
    cutefish::ui::Label *m_status = nullptr;
    SearchArea *m_replaceField = nullptr;
    cutefish::ui::Button *m_replaceOne = nullptr;
    cutefish::ui::Button *m_replaceAll = nullptr;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
    bool m_replaceMode = false;
    cutefish::base::Job m_countJob;
    /// Revisión y selección sobre las que se pidió el último recuento; 0 si no hay ninguno vigente.
    std::uint64_t m_countedRevision = 0;
    editor::Selections m_countedSelection;
    /// Cuál de las coincidencias es la elegida; 0 si ninguna.
    std::size_t m_position = 0;
    int m_recountTimer = -1;
    std::shared_ptr<std::atomic_bool> m_countCancel;
    /// Número de la petición vigente; 0 si no hay ninguna.
    std::uint64_t m_countNumber = 0;
};
