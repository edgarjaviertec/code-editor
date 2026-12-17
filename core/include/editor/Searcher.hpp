// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include "editor/UndoStack.hpp"

#include <optional>
#include <string_view>

namespace editor {

class Searcher {
public:
    static std::optional<TextRange> wordAt(const TextBuffer &buffer, TextPosition cursor);
    /// Busca un literal no vacío de una sola línea, como máximo una vuelta.
    static std::optional<TextRange> nextLiteral(const TextBuffer &buffer, std::string_view literal,
                                                TextPosition from, const Selections &occupied);
};

}
