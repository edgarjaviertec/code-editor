#include "CodeCanvas.h"

#include "CodeLayout.h"
#include "base/event_loop.h"
#include "editor/Document.hpp"
#include "ui/clipboard.h"
#include "ui/editable_text.h"
#include "ui/event.h"
#include "ui/keys.h"
#include "ui/painter.h"
#include "ui/scroll_view.h"
#include "ui/theme.h"
#include "ui/window.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr double insetX = 16;
constexpr double insetY = 8;

bool before(const editor::TextPosition &a, const editor::TextPosition &b)
{
    return a.line != b.line ? a.line < b.line : a.column < b.column;
}

editor::TextPosition startOf(const editor::Selection &s)
{
    return before(s.anchor, s.cursor) ? s.anchor : s.cursor;
}

editor::TextPosition endOf(const editor::Selection &s)
{
    return before(s.anchor, s.cursor) ? s.cursor : s.anchor;
}

/// Grafemas y palabras como los entienden los campos del toolkit.
ui::EditableText segments(const std::string &line)
{
    ui::EditableText text;
    text.setText(line);
    return text;
}

double scaleOf(const ui::View &view)
{
    return view.window() ? view.window()->scale() : 1;
}

}

CodeCanvas::CodeCanvas(editor::EditorEngine &engine, ui::ScrollView &scroll, ScrollPositions &positions)
    : m_engine(engine)
    , m_scroll(scroll)
    , m_positions(positions)
{
    setName("editor:canvas");
    setCursorShape(ui::CursorShape::Text);
}

const editor::Document *CodeCanvas::document() const
{
    return m_engine.document(m_id);
}

editor::Selection CodeCanvas::selection() const
{
    const editor::Document *current = document();
    if (!current)
        return {{0, 0}, {0, 0}};
    return current->selections().items[current->selections().primary];
}

int CodeCanvas::lineCount() const
{
    return document() ? document()->buffer().lineCount() : 1;
}

std::string CodeCanvas::line(int index) const
{
    return m_engine.contains(m_id, index) ? std::string(m_engine.line(m_id, index)) : std::string();
}

std::string CodeCanvas::text() const
{
    return line(0);
}

int CodeCanvas::displayLineCount() const
{
    const editor::Selection s = selection();
    return m_preedit.empty() ? lineCount() : lineCount() - (endOf(s).line - startOf(s).line);
}

std::string CodeCanvas::displayLine(int index) const
{
    if (m_preedit.empty())
        return line(index);
    const editor::Selection s = selection();
    const editor::TextPosition start = startOf(s);
    const editor::TextPosition end = endOf(s);
    if (index < start.line)
        return line(index);
    if (index > start.line)
        return line(index + end.line - start.line);
    return line(start.line).substr(0, start.column) + m_preedit + line(end.line).substr(end.column);
}

editor::TextPosition CodeCanvas::caret() const
{
    if (m_preedit.empty())
        return selection().cursor;
    const editor::TextPosition start = startOf(selection());
    return {start.line, start.column + std::max(0, m_preeditCursor)};
}

ui::RectF CodeCanvas::caretRect(editor::TextPosition position) const
{
    const double scale = scaleOf(*this);
    const double height = CodeLayout::lineHeight(scale);
    const CodeLayout layout(displayLine(position.line), scale);
    return {insetX + layout.cursorToX(position.column), insetY + position.line * height, 1.5, height};
}

editor::TextPosition CodeCanvas::positionAt(ui::PointF point)
{
    const double scale = scaleOf(*this);
    const int row = static_cast<int>(std::floor((point.y - insetY) / CodeLayout::lineHeight(scale)));
    const int index = std::clamp(row, 0, displayLineCount() - 1);
    const CodeLayout layout(displayLine(index), scale);
    return {index, static_cast<int>(layout.xToCursor(point.x - insetX))};
}

ui::SizeF CodeCanvas::sizeHint() const
{
    return {m_widest + 2 * insetX,
            displayLineCount() * CodeLayout::lineHeight(scaleOf(*this)) + 2 * insetY};
}

void CodeCanvas::post(std::function<void()> task)
{
    cutefish::base::EventLoop::current()->post(
        [task = std::move(task), alive = std::weak_ptr<bool>(m_alive)] {
            if (!alive.expired())
                task();
        });
}

void CodeCanvas::setDocument(editor::DocumentId id)
{
    if (id == m_id)
        return;
    if (document())
        m_positions[m_id] = m_scroll.scrollPosition();
    m_id = id;
    m_preedit.clear();
    m_desiredX = -1;
    m_widest = 0;
    // Se recupera cuando el tamaño del nuevo texto ya esté calculado.
    m_restore = true;
    requestLayout();
    requestPaint();
    updateTextInput();
}

void CodeCanvas::layout()
{
    if (!std::exchange(m_restore, false))
        return;
    const auto found = m_positions.find(m_id);
    const ui::PointF position = found == m_positions.end() ? ui::PointF{0, 0} : found->second;
    // Fuera del recorrido de layout; el ScrollView vive lo que la vista.
    post([this, position] { m_scroll.setScrollPosition(position); });
}

void CodeCanvas::paint(ui::Painter &painter)
{
    const ui::Theme &theme = ui::Theme::current();
    painter.fillRect(localRect(), theme.background);
    if (!document())
        return;

    const double scale = painter.scale();
    const double height = CodeLayout::lineHeight(scale);
    const double top = m_scroll.scrollPosition().y;
    const int first = std::max(0, static_cast<int>((top - insetY) / height));
    const int last = std::min(displayLineCount(),
                              static_cast<int>((top + m_scroll.geometry().height - insetY) / height) + 2);
    const editor::Selection s = selection();
    const editor::TextPosition start = startOf(s);
    const editor::TextPosition end = endOf(s);
    bool grew = false;

    for (int i = first; i < last; ++i) {
        CodeLayout layout(displayLine(i), scale);
        const double y = insetY + i * height;
        if (m_preedit.empty() && s.cursor != s.anchor && i >= start.line && i <= end.line) {
            const double from = i == start.line ? layout.cursorToX(start.column) : 0;
            // Un hueco al final marca que el salto de línea entra en la selección.
            const double to = i == end.line ? layout.cursorToX(end.column) : layout.width() + 6;
            painter.fillRect({insetX + from, y, to - from, height}, theme.highlight);
        }
        layout.draw(painter, {insetX, y});
        if (!m_preedit.empty() && i == start.line) {
            const double from = layout.cursorToX(start.column);
            const double to = layout.cursorToX(start.column + m_preedit.size());
            painter.fillRect({insetX + from, y + height - 2, to - from, 1}, theme.text);
        }
        if (layout.width() > m_widest) {
            m_widest = layout.width();
            grew = true;
        }
    }
    if (hasFocus() && (s.cursor == s.anchor || !m_preedit.empty()))
        painter.fillRect(caretRect(caret()), theme.text);
    // El tamaño no se cambia mientras se pinta.
    if (grew) {
        post([this] { requestLayout(); });
    }
}

void CodeCanvas::reveal()
{
    const ui::RectF at = caretRect(caret());
    m_widest = std::max(m_widest, CodeLayout(displayLine(caret().line), scaleOf(*this)).width());
    requestLayout();
    // Después de que el ScrollView conozca el tamaño nuevo.
    post([this, at] {
        m_scroll.ensureVisible({at.x - insetX, at.y - insetY, at.width + 2 * insetX, at.height + 2 * insetY});
    });
}

void CodeCanvas::select(editor::Selection next, bool keepX)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    current->setSelections({{next}, 0});
    if (!keepX)
        m_desiredX = -1;
    requestPaint();
    reveal();
    updateTextInput();
}

void CodeCanvas::moveTo(editor::TextPosition position, bool extend, bool keepX)
{
    select({position, extend ? selection().anchor : position}, keepX);
}

void CodeCanvas::moveVertically(int lines, bool extend)
{
    const double scale = scaleOf(*this);
    const editor::TextPosition cursor = selection().cursor;
    const double x = m_desiredX >= 0 ? m_desiredX
                                     : CodeLayout(line(cursor.line), scale).cursorToX(cursor.column);
    const int index = cursor.line + lines;
    editor::TextPosition target{0, 0};
    if (index >= lineCount())
        target = {lineCount() - 1, static_cast<int>(line(lineCount() - 1).size())};
    else if (index >= 0)
        target = {index, static_cast<int>(CodeLayout(line(index), scale).xToCursor(x))};
    moveTo(target, extend, true);
    m_desiredX = x;
}

editor::TextPosition CodeCanvas::previous(editor::TextPosition position, bool word) const
{
    if (position.column > 0) {
        const ui::EditableText text = segments(line(position.line));
        const auto column = static_cast<std::size_t>(position.column);
        return {position.line,
                static_cast<int>(word ? text.previousWordStart(column) : text.previousGrapheme(column))};
    }
    if (position.line == 0)
        return position;
    return {position.line - 1, static_cast<int>(line(position.line - 1).size())};
}

editor::TextPosition CodeCanvas::next(editor::TextPosition position, bool word) const
{
    const std::string current = line(position.line);
    const auto column = static_cast<std::size_t>(position.column);
    if (column < current.size()) {
        const ui::EditableText text = segments(current);
        return {position.line, static_cast<int>(word ? text.nextWordEnd(column) : text.nextGrapheme(column))};
    }
    if (position.line + 1 >= lineCount())
        return position;
    return {position.line + 1, 0};
}

void CodeCanvas::changed()
{
    m_desiredX = -1;
    requestPaint();
    reveal();
    updateTextInput();
    if (onChange)
        onChange();
}

void CodeCanvas::insert(const std::string &text)
{
    editor::Document *current = m_engine.document(m_id);
    if (current && current->insertText(text))
        changed();
}

void CodeCanvas::erase(bool backward, bool word)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    const editor::Selection s = selection();
    bool done = false;
    // Dentro de una línea se borra el grafema entero; el resto lo hace el motor.
    const bool inside = backward ? s.cursor.column > 0
                                 : static_cast<std::size_t>(s.cursor.column) < line(s.cursor.line).size();
    if (!word && s.cursor == s.anchor && inside)
        done = current->eraseTo(backward ? previous(s.cursor, false) : next(s.cursor, false), backward);
    else
        done = current->erase(backward, word);
    if (done)
        changed();
}

void CodeCanvas::copy()
{
    const editor::Selection s = selection();
    if (document() && s.cursor != s.anchor)
        ui::Clipboard::setText(document()->buffer().text({startOf(s), endOf(s)}));
}

bool CodeCanvas::keyPress(const ui::KeyEvent &event)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return false;
    const bool shift = event.modifiers & ui::ShiftModifier;
    const bool control = event.modifiers & ui::ControlModifier;
    const bool command = event.modifiers & (ui::ControlModifier | ui::AltModifier | ui::SuperModifier);
    const editor::Selection s = selection();
    const int page = std::max(1, static_cast<int>(m_scroll.geometry().height
                                                  / CodeLayout::lineHeight(scaleOf(*this))) - 1);
    const editor::TextPosition last{lineCount() - 1, static_cast<int>(line(lineCount() - 1).size())};

    if (control && !(event.modifiers & (ui::AltModifier | ui::SuperModifier))) {
        switch (event.key) {
        case ui::key::letter('a'):
            select({last, {0, 0}});
            return true;
        case ui::key::letter('c'):
            copy();
            return true;
        case ui::key::letter('x'):
            copy();
            if (s.cursor != s.anchor)
                erase(true, false);
            return true;
        case ui::key::letter('v'):
            // El portapapeles responde más tarde: se pega en el documento de ahora.
            ui::Clipboard::requestText([this, id = m_id, alive = std::weak_ptr<bool>(m_alive)](std::string text) {
                if (!alive.expired() && id == m_id && !text.empty())
                    insert(text);
            });
            return true;
        case ui::key::letter('z'):
            if (shift ? current->redo() : current->undo())
                changed();
            return true;
        case ui::key::letter('y'):
            if (current->redo())
                changed();
            return true;
        default:
            break;
        }
    }

    switch (event.key) {
    case ui::key::Left:
        moveTo(!shift && !control && s.cursor != s.anchor ? startOf(s) : previous(s.cursor, control), shift);
        return true;
    case ui::key::Right:
        moveTo(!shift && !control && s.cursor != s.anchor ? endOf(s) : next(s.cursor, control), shift);
        return true;
    case ui::key::Up:
        moveVertically(-1, shift);
        return true;
    case ui::key::Down:
        moveVertically(1, shift);
        return true;
    case ui::key::PageUp:
        moveVertically(-page, shift);
        return true;
    case ui::key::PageDown:
        moveVertically(page, shift);
        return true;
    case ui::key::Home:
        moveTo(control ? editor::TextPosition{0, 0} : editor::TextPosition{s.cursor.line, 0}, shift);
        return true;
    case ui::key::End:
        moveTo(control ? last
                       : editor::TextPosition{s.cursor.line, static_cast<int>(line(s.cursor.line).size())},
               shift);
        return true;
    case ui::key::BackSpace:
        erase(true, control);
        return true;
    case ui::key::Delete:
        erase(false, control);
        return true;
    case ui::key::Return:
    case ui::key::KeypadEnter:
        insert("\n");
        return true;
    case ui::key::Tab:
        insert("\t");
        return true;
    default:
        break;
    }
    // Lo demás con Ctrl, Alt o Super es un atajo de la ventana.
    if (command || event.text.empty() || static_cast<unsigned char>(event.text[0]) < 0x20
        || event.text[0] == 0x7f)
        return false;
    insert(event.text);
    return true;
}

ui::TextInputState CodeCanvas::textInputState() const
{
    ui::TextInputState state;
    const editor::Selection s = selection();
    const std::string current = line(s.cursor.line);
    // Basta la línea del cursor, recortada alrededor de él por caracteres.
    std::size_t from = s.cursor.column > 1000 ? s.cursor.column - 1000 : 0;
    while (from > 0 && (static_cast<unsigned char>(current[from]) & 0xC0) == 0x80)
        --from;
    std::size_t to = std::min(current.size(), from + 2000);
    while (to < current.size() && to > 0 && (static_cast<unsigned char>(current[to]) & 0xC0) == 0x80)
        --to;
    state.surroundingText = current.substr(from, to - from);
    state.cursor = s.cursor.column - from;
    state.anchor = s.anchor.line == s.cursor.line
        ? std::clamp<std::size_t>(s.anchor.column, from, to) - from
        : state.cursor;
    const ui::RectF at = caretRect(caret());
    const ui::PointF origin = mapToWindow({at.x, at.y});
    state.cursorRectangle = {origin.x, origin.y, 1, at.height};
    return state;
}

void CodeCanvas::textInput(const ui::TextInputEvent &event)
{
    editor::Document *current = m_engine.document(m_id);
    if (!current)
        return;
    m_preedit.clear();
    bool edited = false;
    if (event.deleteBefore || event.deleteAfter) {
        const editor::Selection s = selection();
        const int column = s.cursor.column;
        const editor::TextPosition from{s.cursor.line,
                                        std::max(0, column - static_cast<int>(event.deleteBefore))};
        const editor::TextPosition to{s.cursor.line, column + static_cast<int>(event.deleteAfter)};
        current->setSelections({{{to, from}}, 0});
        edited = current->insertText("");
    }
    if (!event.commit.empty())
        edited = current->insertText(event.commit) || edited;
    m_preedit = event.preedit;
    m_preeditCursor = event.preeditCursorBegin;
    if (edited)
        changed();
    else
        reveal();
    requestPaint();
}

void CodeCanvas::pointerPress(const ui::PointerEvent &event)
{
    setFocus(ui::FocusReason::Mouse);
    if (event.button != ui::MouseButton::Left)
        return;
    m_preedit.clear();
    const editor::TextPosition hit = positionAt(event.position);
    const std::string current = line(hit.line);
    if (event.clickCount == 2) {
        const auto [first, last] = segments(current).wordAt(hit.column);
        select({{hit.line, static_cast<int>(last)}, {hit.line, static_cast<int>(first)}});
    } else if (event.clickCount >= 3) {
        select({next({hit.line, static_cast<int>(current.size())}, false), {hit.line, 0}});
    } else {
        m_dragging = true;
        moveTo(hit, event.modifiers & ui::ShiftModifier);
    }
}

void CodeCanvas::pointerMove(const ui::PointerEvent &event)
{
    if (m_dragging)
        moveTo(positionAt(event.position), true);
}

void CodeCanvas::pointerRelease(const ui::PointerEvent &)
{
    m_dragging = false;
}

void CodeCanvas::focusIn(ui::FocusReason)
{
    requestPaint();
}

void CodeCanvas::focusOut()
{
    m_preedit.clear();
    m_dragging = false;
    requestPaint();
}
