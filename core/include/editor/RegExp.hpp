// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#pragma once

#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace editor {

class RegExp {
public:
    explicit RegExp(std::string_view pattern, bool caseSensitive = true);
    ~RegExp();
    bool valid() const;

    /// Intervalo semiabierto en bytes. Requiere UTF-8 válido y un inicio en frontera de carácter.
    std::optional<std::pair<std::size_t, std::size_t>> find(std::string_view text, std::size_t from,
                                                            bool nonEmpty = false) const;

private:
    struct Code;
    std::unique_ptr<Code> m_code;
};

}
