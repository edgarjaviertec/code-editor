// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include "editor/RegExp.hpp"
#include "editor/UndoStack.hpp"

#include <exception>
#include <chrono>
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

    /// Tiempo máximo para una operación síncrona en el hilo de la interfaz. Los conteos en segundo plano no lo
    /// usan: se cancelan desde fuera.
    static constexpr std::chrono::milliseconds kInteractiveBudget{2000};

    /// «budget» (0 = sin límite) corre desde la primera comprobación: una consulta, una operación. Si se agota,
    /// lanza SearchLimitExceeded; la cancelación pedida tiene prioridad. Solo se mira entre líneas y coincidencias:
    /// una sola llamada de PCRE2 no se interrumpe, la acota su propio límite.
    Searcher(std::string_view pattern, Options options, std::function<bool()> cancelled = {},
             std::chrono::milliseconds budget = {});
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
    /// Con «always» mira el reloj siempre; si no, una de cada 64 llamadas (mirarlo cuesta en recorridos densos).
    void checkLimits(bool always) const;

    std::function<bool()> m_cancelled;
    std::chrono::milliseconds m_budget{};
    mutable std::optional<std::chrono::steady_clock::time_point> m_deadline;
    mutable unsigned m_checks = 0;
    bool m_valid = false;
};

}
