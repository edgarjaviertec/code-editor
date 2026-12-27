#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/acl.h>
#else
#include <cstdint>
#endif

namespace fs = std::filesystem;
using editor::EditorEngine;
using editor::FileError;
using editor::FileIO;

namespace {

/// Carpeta propia de cada prueba dentro de TMPDIR.
class Folder {
public:
    Folder()
    {
        std::string pattern = (fs::temp_directory_path() / "editor-test-XXXXXX").string();
        if (::mkdtemp(pattern.data()))
            path = fs::canonical(pattern);
    }
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    fs::path path;
};

void put(const fs::path &path, const std::string &bytes)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}

std::string get(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

#ifdef __APPLE__
constexpr const char *attributeName = "com.apple.metadata:_kMDItemUserTags";

bool setAttribute(const fs::path &path, const std::string &value)
{
    return ::setxattr(path.c_str(), attributeName, value.data(), value.size(), 0, 0) == 0;
}

std::string attribute(const fs::path &path, const char *name = attributeName)
{
    char value[256];
    const ssize_t size = ::getxattr(path.c_str(), name, value, sizeof value, 0, 0);
    return size < 0 ? std::string() : std::string(value, static_cast<std::size_t>(size));
}

bool addAcl(const fs::path &path)
{
    const std::string command = "/bin/chmod +a 'everyone allow read' '" + path.string() + "'";
    return std::system(command.c_str()) == 0;
}

std::string acl(const fs::path &path)
{
    acl_t list = ::acl_get_file(path.c_str(), ACL_TYPE_EXTENDED);
    if (!list)
        return {};
    char *text = ::acl_to_text(list, nullptr);
    std::string result = text ? text : "";
    ::acl_free(text);
    ::acl_free(list);
    return result;
}
#else
constexpr const char *attributeName = "user.editor.etiqueta";
constexpr const char *aclName = "system.posix_acl_access";

bool setAttribute(const fs::path &path, const std::string &value)
{
    return ::setxattr(path.c_str(), attributeName, value.data(), value.size(), 0) == 0;
}

std::string attribute(const fs::path &path, const char *name = attributeName)
{
    char value[256];
    const ssize_t size = ::getxattr(path.c_str(), name, value, sizeof value);
    return size < 0 ? std::string() : std::string(value, static_cast<std::size_t>(size));
}

bool addAcl(const fs::path &path)
{
    // Formato del núcleo, versión 2: dueño, un usuario más, grupo, máscara y otros.
    struct Entry {
        std::uint16_t tag, permissions;
        std::uint32_t id;
    };
    const struct {
        std::uint32_t version = 2;
        Entry entries[5] = {{0x01, 6, ~0u}, {0x02, 4, 65534}, {0x04, 4, ~0u},
                            {0x10, 4, ~0u}, {0x20, 0, ~0u}};
    } value;
    return ::setxattr(path.c_str(), aclName, &value, sizeof value, 0) == 0;
}

std::string acl(const fs::path &path)
{
    return attribute(path, aclName);
}
#endif

int entries(const fs::path &folder)
{
    int count = 0;
    for ([[maybe_unused]] const auto &entry : fs::directory_iterator(folder))
        ++count;
    return count;
}

}

TEST(FileIOTest, AliasesBothWays)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    fs::create_directories(folder.path / "a");
    fs::create_directories(folder.path / "b");
    const fs::path real = folder.path / "a" / "main.cpp";
    const fs::path link = folder.path / "enlace.cpp";
    const fs::path other = folder.path / "b" / "main.cpp";
    put(real, "uno\n");
    put(other, "dos\n");
    fs::create_symlink(real, link);

    for (const auto &[first, second] : {std::pair{real, link}, std::pair{link, real}}) {
        EditorEngine engine;
        std::error_code ec;
        const auto id = engine.openFile(first, ec);
        ASSERT_FALSE(ec) << ec.message();
        EXPECT_EQ(engine.openFile(second, ec), id);
        EXPECT_EQ(engine.openFile(folder.path / "b" / ".." / "a" / "main.cpp", ec), id);
        EXPECT_EQ(engine.openFile(fs::relative(real), ec), id);
        EXPECT_NE(engine.openFile(other, ec), id);
    }

    // En volúmenes sin distinción de mayúsculas, la otra grafía es el mismo archivo.
    const fs::path upper = folder.path / "a" / "MAIN.cpp";
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(real, ec);
    EXPECT_EQ(engine.findOpen(upper).has_value(), fs::exists(upper));
    EXPECT_EQ(engine.findOpen(folder.path / "nuevo"), std::nullopt);

    // Guardar a través del enlace conserva el enlace.
    EditorEngine linked;
    const auto viaLink = linked.openFile(link, ec);
    ASSERT_TRUE(linked.document(viaLink)->insertText("x"));
    ASSERT_TRUE(linked.saveAs(viaLink, link, ec)) << ec.message();
    EXPECT_TRUE(fs::is_symlink(link));
    EXPECT_EQ(get(real), "xuno\n");

    // Y un enlace duro sigue compartiendo contenido.
    const fs::path hard = folder.path / "duro.cpp";
    fs::create_hard_link(real, hard);
    ASSERT_TRUE(linked.document(viaLink)->insertText("y"));
    ASSERT_TRUE(linked.saveAs(viaLink, link, ec)) << ec.message();
    EXPECT_EQ(get(hard), "xyuno\n");
    EXPECT_EQ(fs::hard_link_count(real), 2u);
    EXPECT_NE(id, 0u);
}

TEST(FileIOTest, SaveConflict)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "nota.txt";
    put(file, "original\n");

    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    editor::Document &document = *engine.document(id);
    ASSERT_TRUE(document.insertText("mío "));

    put(file, "cambio de fuera\n");
    EXPECT_FALSE(engine.saveAs(id, file, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    EXPECT_TRUE(document.modified());
    EXPECT_EQ(get(file), "cambio de fuera\n");
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(get(file), "mío original\n");

    fs::remove(file);
    EXPECT_FALSE(engine.saveAs(id, file, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    EXPECT_FALSE(fs::exists(file));
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();

    // «Guardar como» no pisa un archivo ajeno ni otro documento abierto.
    const fs::path other = folder.path / "otra.txt";
    put(other, "ajeno\n");
    EXPECT_FALSE(engine.saveAs(id, other, ec));
    EXPECT_EQ(ec, FileError::Conflict);
    const auto second = engine.openFile(other, ec);
    EXPECT_FALSE(engine.saveAs(id, other, ec, true));
    EXPECT_EQ(ec, FileError::AlreadyOpen);
    EXPECT_EQ(get(other), "ajeno\n");
    EXPECT_TRUE(engine.close(second, false));

    ASSERT_TRUE(document.insertText("z"));
    EXPECT_FALSE(engine.close(id, false));
    // Como root los permisos no impiden nada.
    if (::geteuid() != 0) {
        ASSERT_EQ(::chmod(file.c_str(), 0400), 0);
        EXPECT_FALSE(engine.saveAs(id, file, ec));
        EXPECT_EQ(ec, std::errc::permission_denied);
        ASSERT_EQ(::chmod(file.c_str(), 0640), 0);

        ASSERT_EQ(::chmod(folder.path.c_str(), 0500), 0);
        EXPECT_FALSE(engine.saveAs(id, file, ec));
        EXPECT_EQ(ec, std::errc::permission_denied);
        ASSERT_EQ(::chmod(folder.path.c_str(), 0700), 0);
        EXPECT_TRUE(document.modified());
    }
    EXPECT_FALSE(engine.saveAs(id, folder.path / "no" / "hay.txt", ec));
    EXPECT_TRUE(ec);
    EXPECT_FALSE(engine.saveAs(id, folder.path, ec, true));
    EXPECT_EQ(ec, FileError::NotRegularFile);
    EXPECT_TRUE(engine.close(id, true));
    // No quedan temporales.
    EXPECT_EQ(entries(folder.path), 2);
}

TEST(FileIOTest, RoundTrip)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const std::string bom = "\xEF\xBB\xBF";
    const std::vector<std::string> samples = {
        "",           "a\nb\n",          "a\nb",           "a\r\nb\r\n",
        "a\r\nñ😀",   bom + "a\n",       bom + "a\r\nb",   "\n\n",
        "solo\rcr",   "a\r\nb\rc\r\n",
    };
    for (const std::string &sample : samples) {
        const fs::path in = folder.path / "entrada";
        const fs::path out = folder.path / "salida";
        put(in, sample);
        fs::remove(out);
        EditorEngine engine;
        std::error_code ec;
        const auto id = engine.openFile(in, ec);
        ASSERT_FALSE(ec) << ec.message();
        ASSERT_TRUE(engine.saveAs(id, out, ec)) << ec.message();
        EXPECT_EQ(get(out), sample);
    }

    const std::vector<std::pair<std::string, FileError>> rejected = {
        {std::string("a\0b", 3), FileError::Binary},
        {"a\r\nb\n", FileError::MixedLineEndings},
    };
    for (const auto &[bytes, reason] : rejected) {
        put(folder.path / "mala", bytes);
        std::error_code ec;
        FileIO::read(folder.path / "mala", ec);
        EXPECT_EQ(ec, reason);
    }
    // Bytes que no son UTF-8: sin elegir se abren como Windows-1252; pidiendo UTF-8 se rechazan.
    put(folder.path / "mala", "\xC0\xAF");
    std::error_code invalid;
    EXPECT_EQ(FileIO::read(folder.path / "mala", invalid, "UTF-8").utf8, "");
    EXPECT_EQ(invalid, FileError::InvalidUtf8);
    const editor::FileData legacy = FileIO::read(folder.path / "mala", invalid);
    EXPECT_FALSE(invalid);
    EXPECT_EQ(legacy.encoding, "WINDOWS-1252");
    EXPECT_EQ(legacy.utf8, "\xC3\x80\xC2\xAF");
    std::error_code ec;
    FileIO::read(folder.path, ec);
    EXPECT_EQ(ec, FileError::NotRegularFile);

    // Los permisos sobreviven al reemplazo.
    const fs::path script = folder.path / "script.sh";
    put(script, "echo\n");
    ASSERT_EQ(::chmod(script.c_str(), 0751), 0);
    EditorEngine engine;
    const auto id = engine.openFile(script, ec);
    ASSERT_TRUE(engine.document(id)->insertText("#"));
    ASSERT_TRUE(engine.saveAs(id, script, ec)) << ec.message();
    struct stat info {};
    ASSERT_EQ(::stat(script.c_str(), &info), 0);
    EXPECT_EQ(info.st_mode & 07777, 0751u);
}

TEST(FileIOTest, ChosenFormatIsSavedAndMarksModified)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "formato.c";
    put(file, "a\nb\n");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_FALSE(ec) << ec.message();
    editor::Document &document = *engine.document(id);
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(document.language(), "c");

    // Elegir el fin de línea y el BOM deja el documento modificado sin tocar el texto.
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Crlf));
    EXPECT_FALSE(document.setLineEnding(editor::LineEnding::Crlf));
    EXPECT_TRUE(document.modified());
    // Volver al valor guardado lo deja limpio otra vez.
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Lf));
    EXPECT_FALSE(document.modified());

    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Crlf));
    ASSERT_TRUE(document.setBom(true));
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();
    EXPECT_EQ(get(file), "\xEF\xBB\xBF" "a\r\nb\r\n");
    EXPECT_FALSE(document.modified());

    // El lenguaje elegido no es una modificación y cambia el resaltado.
    ASSERT_TRUE(document.setLanguage("cpp"));
    EXPECT_FALSE(document.setLanguage("cpp"));
    EXPECT_EQ(document.language(), "cpp");
    EXPECT_FALSE(document.modified());
    ASSERT_TRUE(document.setLanguage("desconocido"));
    EXPECT_EQ(document.language(), "");
}

TEST(FileIOTest, ReadsAndWritesEachEncoding)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    // «Canción – año €» tal como la guarda cada codificación.
    const std::string utf8 = "Canci\xC3\xB3n \xE2\x80\x93 a\xC3\xB1o \xE2\x82\xAC\n";
    const std::vector<std::pair<std::string, std::string>> samples = {
        {"WINDOWS-1252", "Canci\xF3n \x96 a\xF1o \x80\n"},
        {"MACINTOSH", "Canci\x97n \xD0 a\x96o \xDB\n"},
        {"UTF-16LE", std::string("\xFF\xFE", 2) + std::string("C\0a\0n\0c\0i\0\xF3\0n\0 \0\x13\x20 \0a\0\xF1\0o\0 \0\xAC\x20\n\0", 32)},
        {"UTF-16BE", std::string("\xFE\xFF", 2) + std::string("\0C\0a\0n\0c\0i\0\xF3\0n\0 \x20\x13\0 \0a\0\xF1\0o\0 \x20\xAC\0\n", 32)},
        {"UTF-8", utf8},
    };
    for (const auto &[encoding, bytes] : samples) {
        const fs::path in = folder.path / "entrada";
        const fs::path out = folder.path / "salida";
        put(in, bytes);
        fs::remove(out);
        EditorEngine engine;
        std::error_code ec;
        const auto id = engine.openFile(in, ec);
        ASSERT_FALSE(ec) << encoding << ": " << ec.message();
        if (encoding == "MACINTOSH") {
            // Sus bytes también son Windows-1252 válido: no se distinguen solos y se elige con «reabrir».
            EXPECT_EQ(engine.document(id)->file().encoding, "WINDOWS-1252");
            ASSERT_TRUE(engine.reopen(id, encoding, ec)) << ec.message();
        }
        EXPECT_EQ(engine.document(id)->file().encoding, encoding);
        EXPECT_EQ(engine.document(id)->buffer().text({{0, 0}, {1, 0}}), utf8) << encoding;
        EXPECT_FALSE(engine.document(id)->modified());
        ASSERT_TRUE(engine.saveAs(id, out, ec)) << encoding << ": " << ec.message();
        EXPECT_EQ(get(out), bytes) << encoding;
    }
}

TEST(FileIOTest, SaveWithAnotherEncodingAndUnencodable)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "texto.txt";
    put(file, "a\xC3\xB1o \xE2\x82\xAC\n");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_FALSE(ec);
    editor::Document &document = *engine.document(id);

    // Latin-1 no tiene euro: no se escribe nada y el archivo queda como estaba.
    ASSERT_TRUE(document.setEncoding("ISO-8859-1"));
    EXPECT_TRUE(document.modified());
    EXPECT_FALSE(engine.saveAs(id, file, ec, true));
    EXPECT_EQ(ec, FileError::Unencodable);
    EXPECT_EQ(get(file), "a\xC3\xB1o \xE2\x82\xAC\n");

    // Windows-1252 sí: se guarda y el documento queda limpio.
    ASSERT_TRUE(document.setEncoding("windows-1252"));
    ASSERT_TRUE(engine.saveAs(id, file, ec, true)) << ec.message();
    EXPECT_EQ(get(file), "a\xF1o \x80\n");
    EXPECT_FALSE(document.modified());

    // Pasar a UTF-16 pone la marca; a una codificación sin ella, la quita.
    ASSERT_TRUE(document.setEncoding("UTF-16LE"));
    EXPECT_TRUE(document.file().bom);
    ASSERT_TRUE(document.setEncoding("ISO-8859-15"));
    EXPECT_FALSE(document.file().bom);
    EXPECT_FALSE(document.setBom(true));
    EXPECT_FALSE(document.setEncoding("GB18030"));
}

TEST(FileIOTest, ReopenWithEncoding)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "viejo.txt";
    // Windows-1252 que además es UTF-8 válido: se abre mal como UTF-8 y se corrige reabriendo.
    put(file, "\xC3\xB1");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_FALSE(ec);
    editor::Document &document = *engine.document(id);
    EXPECT_EQ(document.buffer().line(0), "\xC3\xB1");

    ASSERT_TRUE(engine.reopen(id, "WINDOWS-1252", ec)) << ec.message();
    EXPECT_EQ(document.buffer().line(0), "\xC3\x83\xC2\xB1");
    EXPECT_EQ(document.file().encoding, "WINDOWS-1252");
    EXPECT_FALSE(document.modified());

    // Con cambios sin guardar no se recarga; un documento sin ruta, tampoco.
    ASSERT_TRUE(document.insertText("x"));
    EXPECT_FALSE(engine.reopen(id, "UTF-8", ec));
    EXPECT_EQ(ec, FileError::Unsaved);
    EXPECT_FALSE(engine.reopen(engine.newDocument(""), "UTF-8", ec));
    EXPECT_EQ(ec, FileError::NoPath);
    ASSERT_TRUE(document.undo());
    EXPECT_FALSE(engine.reopen(id, "GB18030", ec));
    EXPECT_EQ(ec, FileError::Undecodable);
    ASSERT_TRUE(engine.reopen(id, "UTF-8", ec)) << ec.message();
    EXPECT_EQ(document.buffer().line(0), "\xC3\xB1");
}

TEST(FileIOTest, ClassicMacLineEndings)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "clasico.txt";
    const fs::path out = folder.path / "salida.txt";
    // Solo CR y ningún LF: son los saltos del Mac clásico; en memoria, LF.
    put(file, "uno\rdos\rtres\r");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_FALSE(ec) << ec.message();
    editor::Document &document = *engine.document(id);
    EXPECT_EQ(document.file().lineEnding, editor::LineEnding::Cr);
    EXPECT_EQ(document.buffer().lineCount(), 4);
    EXPECT_EQ(document.buffer().line(1), "dos");
    EXPECT_FALSE(document.modified());
    ASSERT_TRUE(engine.saveAs(id, out, ec)) << ec.message();
    EXPECT_EQ(get(out), "uno\rdos\rtres\r");

    // Elegir otro fin de línea convierte al guardar y deja el documento modificado.
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Lf));
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(engine.saveAs(id, out, ec, true)) << ec.message();
    EXPECT_EQ(get(out), "uno\ndos\ntres\n");
    ASSERT_TRUE(document.setLineEnding(editor::LineEnding::Cr));
    ASSERT_TRUE(engine.saveAs(id, out, ec, true)) << ec.message();
    EXPECT_EQ(get(out), "uno\rdos\rtres\r");

    // Con un LF en el archivo, un CR suelto sigue siendo contenido.
    put(file, "a\rb\nc\n");
    EditorEngine other;
    const auto mixed = other.openFile(file, ec);
    ASSERT_FALSE(ec) << ec.message();
    EXPECT_EQ(other.document(mixed)->file().lineEnding, editor::LineEnding::Lf);
    EXPECT_EQ(other.document(mixed)->buffer().line(0), "a\rb");
}

TEST(FileIOTest, KeepsAttributesAndAcl)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "nota.txt";
    put(file, "uno\n");
    ASSERT_TRUE(setAttribute(file, "roja"));
    ASSERT_TRUE(addAcl(file));
    const std::string before = acl(file);
    ASSERT_FALSE(before.empty());

    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_TRUE(engine.document(id)->insertText("x"));
    ASSERT_TRUE(engine.saveAs(id, file, ec)) << ec.message();
    EXPECT_EQ(get(file), "xuno\n");
    EXPECT_EQ(attribute(file), "roja");
    EXPECT_EQ(acl(file), before);
    EXPECT_EQ(entries(folder.path), 1);

#ifdef __APPLE__
    // Un archivo que prohíbe borrarse no se puede reemplazar: se avisa y queda intacto.
    const std::string deny = "/bin/chmod +a 'everyone deny delete' '" + file.string() + "'";
    ASSERT_EQ(std::system(deny.c_str()), 0);
    ASSERT_TRUE(engine.document(id)->insertText("y"));
    EXPECT_FALSE(engine.saveAs(id, file, ec));
    EXPECT_TRUE(ec);
    EXPECT_EQ(get(file), "xuno\n");
    EXPECT_EQ(entries(folder.path), 1);
    const std::string clear = "/bin/chmod -N '" + file.string() + "'";
    EXPECT_EQ(std::system(clear.c_str()), 0);
#endif
}

TEST(FileIOTest, ReloadDiscardsChangesAndKeepsEncoding)
{
    const Folder folder;
    ASSERT_FALSE(folder.path.empty());
    const fs::path file = folder.path / "cambia.txt";
    put(file, "uno\n");
    EditorEngine engine;
    std::error_code ec;
    const auto id = engine.openFile(file, ec);
    ASSERT_FALSE(ec);
    editor::Document &document = *engine.document(id);
    ASSERT_TRUE(document.insertText("mío "));
    EXPECT_TRUE(document.modified());

    // Otro programa reescribe el archivo.
    put(file, "dos\ntres\n");
    ASSERT_TRUE(engine.reload(id, ec)) << ec.message();
    EXPECT_EQ(document.buffer().line(0), "dos");
    EXPECT_EQ(document.buffer().line(1), "tres");
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(document.file().encoding, "UTF-8");
    EXPECT_FALSE(document.undo());
    // Ya está al día: un guardado no avisa de conflicto.
    ASSERT_TRUE(document.insertText("x"));
    EXPECT_FALSE(engine.reload(engine.newDocument(""), ec));
    EXPECT_EQ(ec, FileError::NoPath);
}

// La carga avanza por bloques: un byte no ASCII puede caer en cualquier posición y un CR suelto no es un salto.
TEST(FileIOTest, ReadsInBlocksWithoutMissingBytes)
{
    Folder folder;
    const fs::path path = folder.path / "bloques.txt";
    for (std::size_t at = 0; at < 20; ++at) {
        std::string bytes(24, 'a');
        bytes.insert(at, "\xF1");
        put(path, bytes);
        std::error_code ec;
        EXPECT_EQ(FileIO::read(path, ec).encoding, "WINDOWS-1252") << at;
        bytes.replace(at, 1, "ñ");
        put(path, bytes);
        EXPECT_EQ(FileIO::read(path, ec).utf8, bytes) << at;
    }
    std::error_code ec;
    put(path, "\ra\r\nb\rc\r\n\r");
    EXPECT_EQ(FileIO::read(path, ec).utf8, "\ra\nb\rc\n\r");
    put(path, "a\rb\r");
    EXPECT_EQ(FileIO::read(path, ec).utf8, "a\nb\n");
}
