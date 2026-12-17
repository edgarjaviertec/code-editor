// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/RegExp.hpp"

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

namespace editor {

struct RegExp::Code {
    pcre2_code *expression = nullptr;
    pcre2_match_data *match = nullptr;

    ~Code()
    {
        pcre2_match_data_free(match);
        pcre2_code_free(expression);
    }
};

RegExp::RegExp(std::string_view pattern) : m_code(std::make_unique<Code>())
{
    int error = 0;
    PCRE2_SIZE offset = 0;
    m_code->expression = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()), pattern.size(),
                                      PCRE2_UTF | PCRE2_UCP, &error, &offset, nullptr);
    if (m_code->expression)
        m_code->match = pcre2_match_data_create_from_pattern(m_code->expression, nullptr);
}

RegExp::~RegExp() = default;

std::optional<std::pair<std::size_t, std::size_t>> RegExp::find(std::string_view text, std::size_t from) const
{
    if (!m_code->match || from > text.size())
        return std::nullopt;
    const auto *subject = reinterpret_cast<PCRE2_SPTR>(text.empty() ? "" : text.data());
    if (pcre2_match(m_code->expression, subject, text.size(), from, PCRE2_NO_UTF_CHECK, m_code->match, nullptr) < 0)
        return std::nullopt;
    const auto *range = pcre2_get_ovector_pointer(m_code->match);
    return std::pair{range[0], range[1]};
}

}
