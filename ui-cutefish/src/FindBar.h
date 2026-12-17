#pragma once

#include "editor/EditorEngine.hpp"
#include "editor/TextBuffer.hpp"
#include "ui/layout.h"

#include <cstdint>
#include <optional>

namespace cutefish::ui {
class CheckBox;
class Label;
class TextField;
}

class CodeCanvas;

class FindBar final : public cutefish::ui::Column {
public:
    FindBar(editor::EditorEngine &engine, CodeCanvas &canvas);
    void setDocument(editor::DocumentId document);
    void open();
    void findAll();
    void close();

protected:
    bool keyPress(const cutefish::ui::KeyEvent &event) override;

private:
    void run(bool backwards, bool all);

    editor::EditorEngine &m_engine;
    CodeCanvas &m_canvas;
    editor::DocumentId m_document = 0;
    cutefish::ui::TextField *m_query = nullptr;
    cutefish::ui::CheckBox *m_matchCase = nullptr;
    cutefish::ui::CheckBox *m_wholeWords = nullptr;
    cutefish::ui::CheckBox *m_regex = nullptr;
    cutefish::ui::CheckBox *m_inSelection = nullptr;
    cutefish::ui::Label *m_status = nullptr;
    std::optional<editor::TextRange> m_scope;
    std::uint64_t m_scopeRevision = 0;
};
