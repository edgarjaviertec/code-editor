// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/UndoStack.hpp"

#include <utility>

namespace editor {
namespace {

// Una pausa así corta la racha aunque siga la misma palabra.
constexpr std::int64_t mergeInterval = 5000;

bool isBlank(char c)
{
    return c == ' ' || c == '\t';
}

}

bool UndoStack::canMerge(const UndoGroup &next) const
{
    if (m_sealed || m_index == 0 || m_clean == m_index)
        return false;
    const UndoGroup &group = m_groups[m_index - 1];
    if (next.kind == UndoGroup::Kind::Other || group.kind != next.kind
        || next.time - group.time > mergeInterval || group.steps.size() != 1 || next.steps.size() != 1)
        return false;

    const EditStep &last = group.steps.front();
    const EditStep &step = next.steps.front();
    switch (next.kind) {
    case UndoGroup::Kind::Typing:
        if (!step.removed.empty() || last.inserted.empty()
            || TextBuffer::endOf(last.at, last.inserted) != step.at)
            return false;
        // Una palabra nueva abre grupo; los espacios previos quedan en el anterior.
        return !(isBlank(last.inserted.back()) && !isBlank(step.inserted.front()));
    case UndoGroup::Kind::Backspace:
        if (!last.inserted.empty() || step.removed.find('\n') != std::string::npos
            || TextBuffer::endOf(step.at, step.removed) != last.at)
            return false;
        return !(isBlank(step.removed.back()) && !isBlank(last.removed.front()));
    case UndoGroup::Kind::Delete:
        if (!last.inserted.empty() || step.removed.find('\n') != std::string::npos || step.at != last.at)
            return false;
        return !(!isBlank(last.removed.back()) && isBlank(step.removed.front()));
    case UndoGroup::Kind::Other:
        break;
    }
    return false;
}

void UndoStack::push(UndoGroup group)
{
    if (group.steps.empty())
        return;
    const bool merge = canMerge(group);
    m_groups.resize(m_index);
    if (m_clean && *m_clean > m_index)
        m_clean.reset();
    m_sealed = false;

    if (!merge) {
        m_groups.push_back(std::move(group));
        ++m_index;
        return;
    }
    UndoGroup &target = m_groups.back();
    EditStep &last = target.steps.front();
    const EditStep &step = group.steps.front();
    if (group.kind == UndoGroup::Kind::Typing) {
        last.inserted += step.inserted;
    } else if (group.kind == UndoGroup::Kind::Backspace) {
        last.at = step.at;
        last.removed.insert(0, step.removed);
    } else {
        last.removed += step.removed;
    }
    target.after = std::move(group.after);
    target.time = group.time;
}

const UndoGroup *UndoStack::undo()
{
    if (m_index == 0)
        return nullptr;
    m_sealed = true;
    return &m_groups[--m_index];
}

const UndoGroup *UndoStack::redo()
{
    if (m_index == m_groups.size())
        return nullptr;
    m_sealed = true;
    return &m_groups[m_index++];
}

void UndoStack::setClean()
{
    m_clean = m_index;
    m_sealed = true;
}

}
