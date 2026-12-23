// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Adaptado de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/RegExp.hpp"

#include <new>
#include <stdexcept>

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

RegExp::RegExp(std::string_view pattern, bool caseSensitive) : m_code(std::make_unique<Code>())
{
    int error = 0;
    PCRE2_SIZE offset = 0;
    uint32_t flags = PCRE2_UTF | PCRE2_UCP | PCRE2_NEVER_BACKSLASH_C;
    if (!caseSensitive)
        flags |= PCRE2_CASELESS;
    m_code->expression = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()), pattern.size(),
                                      flags, &error, &offset, nullptr);
    if (error == PCRE2_ERROR_HEAP_FAILED || error == PCRE2_ERROR_NOMEMORY)
        throw std::bad_alloc();
    if (m_code->expression) {
        // Es opcional: sin soporte de JIT en la biblioteca o el sistema, PCRE2 sigue interpretando.
        (void)pcre2_jit_compile(m_code->expression, PCRE2_JIT_COMPLETE);
        m_code->match = pcre2_match_data_create_from_pattern(m_code->expression, nullptr);
        if (!m_code->match)
            throw std::bad_alloc();
    }
}

RegExp::~RegExp() = default;
RegExp::RegExp(RegExp &&) noexcept = default;

bool RegExp::valid() const
{
    return m_code->expression != nullptr;
}

std::optional<std::pair<std::size_t, std::size_t>> RegExp::find(std::string_view text, std::size_t from, bool nonEmpty) const
{
    if (!m_code->match || from > text.size())
        return std::nullopt;
    const auto *subject = reinterpret_cast<PCRE2_SPTR>(text.empty() ? "" : text.data());
    const uint32_t flags = PCRE2_NO_UTF_CHECK | (nonEmpty ? PCRE2_NOTEMPTY : 0);
    int result = pcre2_match(m_code->expression, subject, text.size(), from, flags, m_code->match, nullptr);
    // La pila de JIT es pequeña: patrones válidos como «(a|b)*c» la agotan en líneas largas.
    if (result == PCRE2_ERROR_JIT_STACKLIMIT)
        result = pcre2_match(m_code->expression, subject, text.size(), from, flags | PCRE2_NO_JIT, m_code->match, nullptr);
    if (result == PCRE2_ERROR_NOMATCH)
        return std::nullopt;
    if (result == PCRE2_ERROR_NOMEMORY)
        throw std::bad_alloc();
    if (result == PCRE2_ERROR_MATCHLIMIT || result == PCRE2_ERROR_DEPTHLIMIT || result == PCRE2_ERROR_HEAPLIMIT
        || result == PCRE2_ERROR_JIT_STACKLIMIT)
        throw SearchLimitExceeded();
    if (result < 0)
        throw std::runtime_error("PCRE2 no pudo completar la búsqueda");
    const auto *range = pcre2_get_ovector_pointer(m_code->match);
    return std::pair{range[0], range[1]};
}

}
