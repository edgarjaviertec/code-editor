#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace editor {

namespace fs = std::filesystem;

/// Motivos propios para rechazar una operación; los del sistema conservan su categoría.
enum class FileError {
    NotRegularFile = 1,
    Binary,
    InvalidUtf8,
    MixedLineEndings,
    /// El destino cambió, desapareció o ya existe.
    Conflict,
    AlreadyOpen,
    NoPath,
    /// Los bytes no son válidos en la codificación elegida.
    Undecodable,
    /// Algún carácter no existe en la codificación elegida.
    Unencodable,
    /// Recargar descartaría cambios sin guardar.
    Unsaved,
};

std::error_code make_error_code(FileError error);

/// Cómo termina cada línea en el archivo: LF (Unix), CRLF (Windows) o CR (Mac clásico).
/// En memoria el texto siempre usa LF.
enum class LineEnding { Lf, Crlf, Cr };

struct FileData {
    fs::path path;
    /// Sin BOM y con LF como único salto.
    std::string utf8;
    bool bom;
    LineEnding lineEnding;
    /// Con la que se leyó o se escribirá: uno de los identificadores de `TextCodec`.
    std::string encoding = "UTF-8";
};

struct FileStamp {
    fs::file_time_type modified;
    std::uintmax_t size;
    friend bool operator==(const FileStamp &, const FileStamp &) = default;
};

struct FileIO {
    /// Identidad de una ruta: absoluta y sin enlaces. El archivo puede no existir.
    static fs::path key(const fs::path &path, std::error_code &ec);
    /// Vacío sin error si el archivo no existe.
    static std::optional<FileStamp> stamp(const fs::path &path, std::error_code &ec);
    /// Sin «encoding» la deduce de los bytes: marca de orden de bytes, patrón UTF-16, UTF-8 válido y, si no, Windows-1252.
    /// Con «skipBinary» (y sin «encoding») un binario se rechaza por su comienzo, sin leerlo entero.
    static FileData read(const fs::path &path, std::error_code &ec, std::string_view encoding = {},
                         bool skipBinary = false);
    /// «expected» es el sello que debe tener el destino; vacío exige que no exista.
    /// Escribe en un temporal del mismo directorio y reemplaza el destino real.
    static bool write(const FileData &data, std::optional<FileStamp> expected, std::error_code &ec);
};

}

template <>
struct std::is_error_code_enum<editor::FileError> : std::true_type {};
