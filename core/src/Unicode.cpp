// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: BSD-3-Clause
// Longitudes UTF-16 adaptadas de cutefishos/text-editor (ver THIRD_PARTY_NOTICES.md).
#include "editor/Unicode.hpp"

#include <cstdint>
#include <cstring>

namespace editor::Unicode {
namespace {

std::size_t sequenceLength(unsigned char lead)
{
    return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
}

}

bool isValid(std::string_view text)
{
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80) {
            // El ASCII, de ocho en ocho: es casi todo el código y la búsqueda en archivos pasa por aquí.
            std::uint64_t block = 0;
            while (text.size() - i >= sizeof block) {
                std::memcpy(&block, text.data() + i, sizeof block);
                if (block & 0x8080808080808080u)
                    break;
                i += sizeof block;
            }
            while (i < text.size() && static_cast<unsigned char>(text[i]) < 0x80)
                ++i;
            continue;
        }
        if (lead < 0xC2 || lead > 0xF4)
            return false;
        const std::size_t length = sequenceLength(lead);
        if (text.size() - i < length)
            return false;
        // El segundo byte tiene un rango más estrecho tras algunos iniciales.
        const unsigned char low = lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80;
        const unsigned char high = lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
        const auto second = static_cast<unsigned char>(text[i + 1]);
        if (second < low || second > high)
            return false;
        for (std::size_t k = 2; k < length; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80)
                return false;
        }
        i += length;
    }
    return true;
}

std::size_t utf16Length(std::string_view text)
{
    std::size_t units = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) != 0x80)
            ++units;
        if (byte >= 0xF0)
            ++units;
    }
    return units;
}

std::size_t byteFromUtf16(std::string_view text, std::size_t units)
{
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t length = sequenceLength(static_cast<unsigned char>(text[i]));
        const std::size_t width = length == 4 ? 2 : 1;
        if (units < width)
            return i;
        units -= width;
        i += length;
    }
    return text.size();
}

}
