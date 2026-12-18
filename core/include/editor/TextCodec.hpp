#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace editor::TextCodec {

/// Una codificación que el editor sabe leer y escribir. El identificador es también el nombre que entiende `iconv`.
struct EncodingInfo {
    std::string_view id;
    /// Como se ve en los menús.
    std::string_view label;
    /// Como se ve en la barra de estado.
    std::string_view shortName;
};

/// UTF-8, UTF-16 LE y BE, y las codificaciones occidentales de Windows, Unix y el Mac clásico, en orden de menú.
std::span<const EncodingInfo> encodings();
bool isSupported(std::string_view id);
/// El identificador con el que se guarda, en mayúsculas; vacío si no se conoce.
std::string_view canonical(std::string_view id);
/// Solo UTF-8 y UTF-16 admiten marca de orden de bytes.
bool supportsBom(std::string_view id);
/// Los bytes de la marca de esa codificación; vacío si no la admite.
std::string_view bomBytes(std::string_view id);

/// Deduce la codificación de unos bytes: por la marca de orden de bytes, por el patrón de los ceros de UTF-16,
/// UTF-8 si es válido y, si no, Windows-1252. `bom` indica si empiezan con la marca de su codificación.
std::string detect(std::string_view bytes, bool *bom = nullptr);

/// Convierte a UTF-8 los bytes, sin su marca de orden de bytes. Nada si no son válidos en esa codificación.
std::optional<std::string> toUtf8(std::string_view bytes, std::string_view id);
/// Convierte de UTF-8, sin añadir la marca. Nada si algún carácter no existe en esa codificación.
std::optional<std::string> fromUtf8(std::string_view utf8, std::string_view id);

}
