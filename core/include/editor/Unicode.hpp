#pragma once

#include <cstddef>
#include <string_view>

namespace editor::Unicode {

// UTF-8 estricto: rechaza formas sobrelargas, sustitutos y valores sobre U+10FFFF.
bool isValid(std::string_view text);

// Las dos funciones siguientes esperan UTF-8 válido.
std::size_t utf16Length(std::string_view text);
// Byte donde empieza la unidad UTF-16 pedida. Dentro de un par sustituto
// devuelve el inicio del carácter; más allá del final, el tamaño del texto.
std::size_t byteFromUtf16(std::string_view text, std::size_t units);

}
