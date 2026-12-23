// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include <memory>
#include <stdexcept>
#include <optional>
#include <string_view>
#include <utility>

namespace editor {

/// Una búsqueda superó su límite de trabajo: el de PCRE2 en una línea o el tiempo de la operación. Es un
/// runtime_error para que quien ya capturaba ese tipo siga funcionando.
class SearchLimitExceeded : public std::runtime_error {
public:
    SearchLimitExceeded() : std::runtime_error("La búsqueda supera el límite de trabajo") {}
};

class RegExp {
public:
    explicit RegExp(std::string_view pattern, bool caseSensitive = true);
    ~RegExp();
    RegExp(RegExp &&) noexcept;
    bool valid() const;

    /// Intervalo semiabierto en bytes. Requiere UTF-8 válido y un inicio en frontera de carácter.
    std::optional<std::pair<std::size_t, std::size_t>> find(std::string_view text, std::size_t from,
                                                            bool nonEmpty = false) const;

private:
    struct Code;
    std::unique_ptr<Code> m_code;
};

}
