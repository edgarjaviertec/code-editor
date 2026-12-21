#pragma once

#include "base/thread_pool.h"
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
class NavigationButtons;
class RowComboBox;
class SearchField;
class TextField;
}

class CodeCanvas;

class FindBar final : public cutefish::ui::View {
public:
    FindBar(editor::EditorEngine &engine, CodeCanvas &canvas);
    void setDocument(editor::DocumentId document);
    /// Con «replace» muestra también la fila de reemplazo.
    void open(bool replace = false);
    void findAll();
    /// El lienzo avisa de cualquier cambio de estado. Si el texto cambió desde el último recuento, se recuenta
    /// tras una pausa corta, para no hacerlo en cada tecla de una ráfaga.
    void documentMayHaveChanged();
    void close();
    ~FindBar() override;
    cutefish::ui::SizeF sizeHint() const override;
    /// En una fila si cabe; si no, en dos; con reemplazo, una más.
    double heightForWidth(double width) const override;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    bool keyPress(const cutefish::ui::KeyEvent &event) override;

private:
    class Toggle;

    editor::Searcher::Options options() const;
    std::optional<editor::TextRange> scope() const;
    /// «detail» es la explicación que sale al pasar el ratón; vacío, ninguna.
    void setStatus(const std::string &text, const std::string &detail = {});
    void updateCount();
    /// Invalida el conteo en marcha: su resultado ya no se publicará.
    void cancelCount();
    void finishCount(const editor::CountResult &result);
    void run(bool backwards, bool all);
    void replace(bool all);
    int rowCount(double width) const;

    editor::EditorEngine &m_engine;
    CodeCanvas &m_canvas;
    editor::DocumentId m_document = 0;
    cutefish::ui::SearchField *m_query = nullptr;
    cutefish::ui::Label *m_status = nullptr;
    cutefish::ui::RowComboBox *m_mode = nullptr;
    Toggle *m_matchCase = nullptr;
    Toggle *m_inSelection = nullptr;
    cutefish::ui::NavigationButtons *m_arrows = nullptr;
    cutefish::ui::Button *m_all = nullptr;
    cutefish::ui::Button *m_done = nullptr;
    cutefish::ui::TextField *m_replaceField = nullptr;
    cutefish::ui::Button *m_replaceOne = nullptr;
    cutefish::ui::Button *m_replaceAll = nullptr;
    bool m_replaceMode = false;
    std::optional<editor::TextRange> m_scope;
    std::uint64_t m_scopeRevision = 0;
    cutefish::base::Job m_countJob;
    /// Revisión sobre la que se pidió el último recuento; 0 si no hay ninguno vigente.
    std::uint64_t m_countedRevision = 0;
    int m_recountTimer = -1;
    std::shared_ptr<std::atomic_bool> m_countCancel;
    /// Número de la petición vigente; 0 si no hay ninguna.
    std::uint64_t m_countNumber = 0;
};
