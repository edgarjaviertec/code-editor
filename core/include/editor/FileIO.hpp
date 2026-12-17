#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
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
};

std::error_code make_error_code(FileError error);

struct FileData {
    fs::path path;
    /// Sin BOM y con LF como único salto.
    std::string utf8;
    bool bom;
    bool crlf;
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
    static FileData read(const fs::path &path, std::error_code &ec);
    /// «expected» es el sello que debe tener el destino; vacío exige que no exista.
    /// Escribe en un temporal del mismo directorio y reemplaza el destino real.
    static bool write(const FileData &data, std::optional<FileStamp> expected, std::error_code &ec);
};

}

template <>
struct std::is_error_code_enum<editor::FileError> : std::true_type {};
