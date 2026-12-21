// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include "editor/RegExp.hpp"
#include "editor/UndoStack.hpp"

#include <exception>
#include <optional>
#include <functional>
#include <string_view>

namespace editor {

class SearchCancelled : public std::exception {
public:
    const char *what() const noexcept override { return "Búsqueda cancelada"; }
};

class Searcher {
public:
    struct Options {
        bool caseSensitive = false;
        bool wholeWords = false;
        bool regularExpression = false;
        /// Exigen límite de palabra solo al principio o solo al final.
        bool wordStart = false;
        bool wordEnd = false;
    };

    Searcher(std::string_view pattern, Options options, std::function<bool()> cancelled = {});
    bool valid() const { return m_valid; }
    /// Coincidencias no vacías contenidas en el intervalo de bytes indicado.
    std::vector<TextRange> matchesInLine(const std::string &text, int line, int from = 0, int to = -1) const;
    /// Cuántas devolvería «matchesInLine», sin construir la lista.
    std::size_t countInLine(const std::string &text, int line, int from = 0, int to = -1) const;
    void checkCancelled() const;
    /// El tramo que se recorre: «scope» ajustado al texto y en orden o, sin él, todo.
    static TextRange bounds(const TextBuffer &buffer, std::optional<TextRange> scope);
    /// Coincidencias en ese tramo. 0 si el patrón no vale.
    std::size_t count(const TextBuffer &buffer, std::optional<TextRange> scope) const;

    static std::optional<TextRange> wordAt(const TextBuffer &buffer, TextPosition cursor);
    /// Busca un literal no vacío de una sola línea, como máximo una vuelta.
    static std::optional<TextRange> nextLiteral(const TextBuffer &buffer, std::string_view literal,
                                                TextPosition from, const Selections &occupied);

private:
    /// Recorrido común; si «matches» es nulo solo cuenta.
    std::size_t scanLine(const std::string &text, int line, int from, int to, std::vector<TextRange> *matches) const;

    std::string m_pattern;
    std::optional<RegExp> m_expression;
    std::function<bool()> m_cancelled;
    bool m_valid = false;
};

}
