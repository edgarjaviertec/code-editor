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
}

class CodeCanvas;

class FindBar final : public cutefish::ui::View {
public:
    FindBar(editor::EditorEngine &engine, CodeCanvas &canvas);
    void setDocument(editor::DocumentId document);
    void open();
    void findAll();
    void close();
    cutefish::ui::SizeF sizeHint() const override;
    /// En una fila si cabe; si no, en dos.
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
    std::optional<editor::TextRange> m_scope;
    std::uint64_t m_scopeRevision = 0;
};
