// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace editor {

/// Línea desde cero y columna en bytes UTF-8.
struct TextPosition {
    int line;
    int column;
    friend bool operator==(const TextPosition &, const TextPosition &) = default;
};

/// Semiabierto. remove() lo acepta en cualquier orientación.
struct TextRange {
    TextPosition start;
    TextPosition end;
};

/// Líneas sin su salto; siempre hay al menos una.
class TextBuffer {
public:
    void setText(std::string_view text);
    int lineCount() const;
    std::size_t byteSize() const { return m_byteSize; }
    const std::string &line(int index) const;
    /// El texto del rango, con LF entre líneas. Acepta cualquier orientación.
    std::string text(const TextRange &range) const;
    /// Dentro del texto y en una frontera de carácter.
    TextPosition clamp(const TextPosition &p) const;
    /// Devuelve dónde termina lo insertado.
    TextPosition insert(const TextPosition &p, std::string_view text);
    void remove(const TextRange &range);
    static TextPosition endOf(const TextPosition &p, std::string_view text);

private:
    std::size_t m_byteSize = 0;
    std::vector<std::string> m_lines = std::vector<std::string>(1);
};

}
