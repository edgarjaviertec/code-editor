#include "editor/TextCodec.hpp"
#include "editor/Unicode.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <iconv.h>

namespace editor::TextCodec {
namespace {

constexpr std::array<EncodingInfo, 7> list{{
    {"UTF-8", "Unicode (UTF-8)", "UTF-8"},
    {"UTF-16LE", "Unicode (UTF-16 LE)", "UTF-16 LE"},
    {"UTF-16BE", "Unicode (UTF-16 BE)", "UTF-16 BE"},
    {"WINDOWS-1252", "Western European (Windows-1252)", "Windows-1252"},
    {"ISO-8859-1", "Western European (ISO-8859-1)", "ISO-8859-1"},
    {"ISO-8859-15", "Western European (ISO-8859-15)", "ISO-8859-15"},
    {"MACINTOSH", "Western European (Mac Roman)", "Mac Roman"},
}};

class Converter {
public:
    Converter(const std::string &to, const std::string &from) : m_handle(iconv_open(to.c_str(), from.c_str())) {}
    ~Converter()
    {
        if (valid())
            iconv_close(m_handle);
    }
    Converter(const Converter &) = delete;
    Converter &operator=(const Converter &) = delete;

    bool valid() const { return m_handle != reinterpret_cast<iconv_t>(-1); }

    /// Todo o nada: un byte inválido o un carácter sin equivalente anula la conversión.
    std::optional<std::string> run(std::string_view input)
    {
        std::string output;
        // La entrada no se modifica, pero iconv pide un puntero no constante.
        char *in = const_cast<char *>(input.data());
        std::size_t left = input.size();
        char chunk[8192];
        while (true) {
            char *out = chunk;
            std::size_t room = sizeof chunk;
            const std::size_t result = iconv(m_handle, left ? &in : nullptr, &left, &out, &room);
            output.append(chunk, sizeof chunk - room);
            if (result != static_cast<std::size_t>(-1))
                break;
            // Con la salida llena se vacía el búfer y se sigue; lo demás es un fallo.
            if (errno != E2BIG)
                return std::nullopt;
        }
        return output;
    }

private:
    iconv_t m_handle;
};

std::string upper(std::string_view text)
{
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    });
    return result;
}

const EncodingInfo *find(std::string_view id)
{
    const std::string name = upper(id);
    const auto it = std::find_if(list.begin(), list.end(), [&](const EncodingInfo &info) { return info.id == name; });
    return it == list.end() ? nullptr : &*it;
}

}

std::span<const EncodingInfo> encodings()
{
    return list;
}

bool isSupported(std::string_view id)
{
    return find(id) != nullptr;
}

std::string_view canonical(std::string_view id)
{
    const EncodingInfo *info = find(id);
    return info ? info->id : std::string_view();
}

bool supportsBom(std::string_view id)
{
    const EncodingInfo *info = find(id);
    return info && info->id.starts_with("UTF-");
}

std::string_view bomBytes(std::string_view id)
{
    const EncodingInfo *info = find(id);
    if (!info)
        return {};
    if (info->id == "UTF-8")
        return "\xEF\xBB\xBF";
    if (info->id == "UTF-16LE")
        return "\xFF\xFE";
    if (info->id == "UTF-16BE")
        return "\xFE\xFF";
    return {};
}

std::string detect(std::string_view bytes, bool *bom)
{
    if (bom)
        *bom = false;
    for (const std::string_view id : {"UTF-8", "UTF-16LE", "UTF-16BE"}) {
        if (bytes.starts_with(bomBytes(id))) {
            if (bom)
                *bom = true;
            return std::string(id);
        }
    }

    // UTF-16 de texto occidental: casi todos los caracteres tienen un byte cero en la misma posición.
    std::size_t evenZeros = 0;
    std::size_t oddZeros = 0;
    // Se salta de cero en cero: un texto que no es UTF-16 no suele tener ninguno.
    for (std::size_t i = bytes.find('\0'); i != std::string_view::npos; i = bytes.find('\0', i + 1))
        ++(i % 2 == 0 ? evenZeros : oddZeros);
    const std::size_t pairs = bytes.size() / 2;
    if (bytes.size() % 2 == 0 && pairs >= 1) {
        if (oddZeros * 4 >= pairs && evenZeros == 0)
            return "UTF-16LE";
        if (evenZeros * 4 >= pairs && oddZeros == 0)
            return "UTF-16BE";
    }

    if (Unicode::isValid(bytes))
        return "UTF-8";
    return toUtf8(bytes, "WINDOWS-1252") ? "WINDOWS-1252" : "ISO-8859-1";
}

std::optional<std::string> toUtf8(std::string_view bytes, std::string_view id)
{
    const EncodingInfo *info = find(id);
    if (!info)
        return std::nullopt;
    if (info->id == "UTF-8") {
        if (!Unicode::isValid(bytes))
            return std::nullopt;
        return std::string(bytes);
    }
    Converter converter("UTF-8", std::string(info->id));
    if (!converter.valid())
        return std::nullopt;
    return converter.run(bytes);
}

std::optional<std::string> fromUtf8(std::string_view utf8, std::string_view id)
{
    const EncodingInfo *info = find(id);
    if (!info)
        return std::nullopt;
    if (info->id == "UTF-8")
        return std::string(utf8);
    Converter converter(std::string(info->id), "UTF-8");
    if (!converter.valid())
        return std::nullopt;
    return converter.run(utf8);
}

}
