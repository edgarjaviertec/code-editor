#include "editor/TextCodec.hpp"

#include <gtest/gtest.h>

#include <string>

using namespace editor::TextCodec;

namespace {

// «Canción – año €» en cada codificación.
const std::string utf8 = "Canci\xC3\xB3n \xE2\x80\x93 a\xC3\xB1o \xE2\x82\xAC";
const std::string windows1252 = "Canci\xF3n \x96 a\xF1o \x80";
const std::string macRoman = "Canci\x97n \xD0 a\x96o \xDB";

}

TEST(TextCodecTest, ListsTheSevenEncodings)
{
    ASSERT_EQ(encodings().size(), 7u);
    EXPECT_EQ(encodings()[0].id, "UTF-8");
    EXPECT_TRUE(isSupported("windows-1252"));
    EXPECT_TRUE(isSupported("macintosh"));
    EXPECT_FALSE(isSupported("GB18030"));
    EXPECT_TRUE(supportsBom("UTF-16LE"));
    EXPECT_FALSE(supportsBom("WINDOWS-1252"));
    EXPECT_EQ(bomBytes("UTF-16BE"), "\xFE\xFF");
}

TEST(TextCodecTest, RoundTripsEachEncoding)
{
    EXPECT_EQ(fromUtf8(utf8, "WINDOWS-1252"), windows1252);
    EXPECT_EQ(toUtf8(windows1252, "WINDOWS-1252"), utf8);
    EXPECT_EQ(fromUtf8(utf8, "MACINTOSH"), macRoman);
    EXPECT_EQ(toUtf8(macRoman, "MACINTOSH"), utf8);
    EXPECT_EQ(fromUtf8("a\xC3\xB1" "o", "ISO-8859-1"), std::string("a\xF1o"));
    EXPECT_EQ(toUtf8("a\xF1o", "ISO-8859-1"), "a\xC3\xB1" "o");
    EXPECT_EQ(fromUtf8("\xE2\x82\xAC", "ISO-8859-15"), std::string("\xA4"));
    EXPECT_EQ(fromUtf8("a\xC3\xB1", "UTF-16LE"), std::string("a\0\xF1\0", 4));
    EXPECT_EQ(fromUtf8("a\xC3\xB1", "UTF-16BE"), std::string("\0a\0\xF1", 4));
    EXPECT_EQ(toUtf8(std::string("a\0\xF1\0", 4), "UTF-16LE"), "a\xC3\xB1");
    // Un carácter fuera del plano básico usa un par sustituto.
    EXPECT_EQ(toUtf8(fromUtf8("\xF0\x9F\x98\x80", "UTF-16LE").value(), "UTF-16LE"), "\xF0\x9F\x98\x80");
}

TEST(TextCodecTest, RejectsWhatDoesNotFit)
{
    // Latin-1 no tiene euro ni raya.
    EXPECT_FALSE(fromUtf8("\xE2\x82\xAC", "ISO-8859-1"));
    EXPECT_FALSE(fromUtf8("\xE2\x80\x93", "ISO-8859-1"));
    EXPECT_FALSE(fromUtf8("\xF0\x9F\x98\x80", "WINDOWS-1252"));
    EXPECT_FALSE(toUtf8("\xC0\xAF", "UTF-8"));
    // Un sustituto suelto no es UTF-16.
    EXPECT_FALSE(toUtf8(std::string("\x00\xD8", 2), "UTF-16LE"));
    EXPECT_FALSE(toUtf8("a", "GB18030"));
}

TEST(TextCodecTest, DetectsByBomPatternAndContent)
{
    bool bom = false;
    EXPECT_EQ(detect("\xEF\xBB\xBF" "a", &bom), "UTF-8");
    EXPECT_TRUE(bom);
    EXPECT_EQ(detect("\xFF\xFE" "a\0", &bom), "UTF-16LE");
    EXPECT_TRUE(bom);
    EXPECT_EQ(detect("\xFE\xFF\0a", &bom), "UTF-16BE");
    // Sin marca: el patrón de ceros.
    EXPECT_EQ(detect(std::string("h\0o\0l\0a\0", 8), &bom), "UTF-16LE");
    EXPECT_FALSE(bom);
    EXPECT_EQ(detect(std::string("\0h\0o\0l\0a", 8), &bom), "UTF-16BE");
    // Texto normal.
    EXPECT_EQ(detect("hola", &bom), "UTF-8");
    EXPECT_EQ(detect(utf8, &bom), "UTF-8");
    EXPECT_EQ(detect(""), "UTF-8");
    // Bytes que no son UTF-8 válido: Windows-1252, que es lo habitual en español.
    EXPECT_EQ(detect(windows1252, &bom), "WINDOWS-1252");
    EXPECT_FALSE(bom);
}
