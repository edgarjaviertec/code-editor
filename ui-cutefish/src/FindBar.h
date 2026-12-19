#pragma once

#include "editor/EditorEngine.hpp"
#include "editor/Searcher.hpp"
#include "editor/TextBuffer.hpp"
#include "ui/view.h"

#include <cstdint>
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
    void close();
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
    void setStatus(const std::string &text);
    void updateCount();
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
};
