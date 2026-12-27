#include "ContentPreview.h"

#include "CodeLayout.h"
#include "editor/Document.hpp"
#include "ui/color_provider.h"
#include "ui/label.h"
#include "ui/painter.h"
#include "ui/scroll_view.h"
#include "ui/window.h"

#include <algorithm>

namespace ui = cutefish::ui;

ContentPreview::ContentPreview()
{
    setName("editor:findPreview");
    m_label = addChild<ui::Label>("");
    m_label->setElide(ui::Label::Elide::Middle);
}

void ContentPreview::attach(editor::EditorEngine &engine, WrapStates &wraps)
{
    m_engine = &engine;
    m_scroll = addChild<ui::ScrollView>();
    m_scroll->setScrollDirections(true, true);
    m_canvas = m_scroll->setContent<CodeCanvas>(engine, *m_scroll, m_positions, wraps);
    m_canvas->setLayoutHints({.fillWidth = true, .fillHeight = true});
    m_canvas->setName("editor:findPreviewCanvas");
    m_canvas->setSearchPreview();
    m_canvas->onEscape = [this] {
        if (onEscape)
            onEscape();
    };
    m_canvas->onChange = [this] {
        m_edited.insert(m_path);
        if (onEdited)
            onEdited(m_document);
    };
    m_scroll->setVisible(false);
}

void ContentPreview::show(editor::DocumentId document, const ContentMatch &match, const std::string &title,
                          const std::vector<ContentMatch> &matches, double zoom)
{
    if (!m_engine || !m_engine->document(document)) {
        clear();
        return;
    }
    if (document != m_document) {
        clear();
        const editor::Document *opened = m_engine->document(document);
        m_saved = opened->selections();
        m_savedRevision = opened->revision();
        m_document = document;
        m_path = match.path;
        m_canvas->setDocument(document);
        m_canvas->setZoom(zoom);
        m_scroll->setVisible(true);
    }
    m_shownTitle = title;
    m_label->setText(title);
    std::map<int, std::vector<CodeCanvas::Mark>> marks;
    for (const ContentMatch &other : matches) {
        if (other.path != match.path)
            continue;
        const bool chosen = other.row.line == match.row.line && other.row.snippetStart == match.row.snippetStart;
        for (const auto &[from, to] : other.row.ranges) {
            const int start = from - other.row.snippetStart;
            if (start >= 0 && to - other.row.snippetStart <= static_cast<int>(other.row.snippet.size()))
                marks[other.row.line].push_back({from, to, other.row.snippet.substr(start, to - from), chosen});
        }
    }
    m_canvas->setMatchMarks(std::move(marks));
    // La misma fila otra vez, al repetirse la búsqueda, no deshace lo que se haya movido.
    const std::pair<int, int> at{match.row.line, match.column()};
    if (at == m_shown)
        return;
    m_shown = at;
    m_target = editor::TextPosition{match.row.line, match.column()};
    requestLayout();
    requestPaint();
}

void ContentPreview::clear()
{
    m_shownTitle.clear();
    m_label->setText("");
    m_target.reset();
    m_shown = {-1, -1};
    requestPaint();
    if (m_document == 0)
        return;
    const editor::DocumentId document = std::exchange(m_document, 0);
    if (editor::Document *current = m_engine->document(document);
        current && m_saved && current->revision() == m_savedRevision)
        current->setSelections(*m_saved);
    m_saved.reset();
    m_path.clear();
    m_canvas->setDocument(0);
    m_scroll->setVisible(false);
    if (onRelease)
        onRelease(document);
}

void ContentPreview::reset()
{
    clear();
    m_edited.clear();
}

void ContentPreview::layout()
{
    const double width = geometry().width;
    const double label = m_label->sizeHint().height;
    m_label->setGeometry({14, (kHeader - label) / 2, std::max(0.0, width - 28), label});
    if (!m_scroll)
        return;
    const double height = std::max(0.0, geometry().height - kHeader);
    m_scroll->setGeometry({0, kHeader, width, height});
    const editor::Document *current = m_document ? m_engine->document(m_document) : nullptr;
    if (!current || height <= 0)
        return;
    // Con «más allá del final» siempre habría barra: solo se pone si el archivo no cabe.
    const ui::TextLayoutMode mode = window() ? window()->textLayoutMode() : ui::TextLayoutMode{};
    const double line = CodeLayout::lineHeight(mode, m_canvas->zoom());
    m_scroll->setVerticalBarPolicy(current->buffer().lineCount() * line > height
                                       ? ui::ScrollView::BarPolicy::AlwaysOn
                                       : ui::ScrollView::BarPolicy::AlwaysOff);
    if (m_target) {
        m_canvas->jumpTo(m_canvas->clamped(*m_target));
        m_target.reset();
    }
}

void ContentPreview::paint(ui::Painter &painter)
{
    painter.drawHorizontalLine(0, 0, geometry().width, ui::color(ui::ColorId::HeaderSeparator));
}
