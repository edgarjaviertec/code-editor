// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace editor {

class TextBuffer;

enum class SyntaxStyle : std::uint32_t {
    Keyword = 1, Type, Constant, String, Escape, Number, Comment, Preprocessor, Function,
};

/// Intervalo en bytes UTF-8 de una línea.
struct SyntaxSpan {
    int start;
    int length;
    std::uint32_t style;
    friend bool operator==(const SyntaxSpan &, const SyntaxSpan &) = default;
};

class Syntax {
public:
    static constexpr std::size_t maxBytes = 4 * 1024 * 1024;
    static constexpr std::size_t maxLineUnits = 20000;

    /// Identificador por extensión. Una cadena vacía representa texto plano.
    static std::string_view languageForExtension(std::string_view extension);
    void setLanguage(std::string_view id);
    /// El identificador del lenguaje actual: "" (texto plano), "c" o "cpp".
    std::string_view language() const;
    /// Número de líneas completas sustituidas desde firstLine, incluida la línea donde se edita.
    void invalidate(int firstLine, int removed, int added);
    void clear();
    std::vector<SyntaxSpan> spans(const TextBuffer &buffer, int line);
    /// La vista prestada vence al consultar otra línea, invalidar la caché o cambiar de lenguaje.
    std::span<const SyntaxSpan> spanView(const TextBuffer &buffer, int line);

private:
    enum class Language { Plain, C, Cpp };
    enum class State : std::uint8_t {
        Normal, BlockComment, DoubleQuote, SingleQuote, LineComment, Unknown,
    };

    struct LineState {
        State incoming = State::Unknown;
        State outgoing = State::Normal;
    };

    struct CachedSpans {
        int line = -1;
        std::uint64_t generation = 0;
        State incoming = State::Unknown;
        std::vector<SyntaxSpan> spans;
    };

    State highlight(std::string_view text, State incoming, std::vector<SyntaxSpan> *spans) const;
    void updateStates(const TextBuffer &buffer, int line);

    Language m_language = Language::Plain;
    // Conservar estados compactos para el prefijo recorrido y colores solo cerca de las vistas.
    std::vector<LineState> m_states;
    std::vector<CachedSpans> m_spans;
    std::uint64_t m_generation = 0;
    int m_firstDirty = 0;
    int m_lastChanged = -1;
};

}
