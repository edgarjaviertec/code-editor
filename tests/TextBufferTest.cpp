#include "editor/TextBuffer.hpp"
#include "editor/Unicode.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using editor::TextBuffer;
using editor::TextPosition;
namespace Unicode = editor::Unicode;

TEST(TextBufferTest, EmptyAndEdits)
{
    TextBuffer buffer;
    ASSERT_EQ(buffer.lineCount(), 1);
    EXPECT_EQ(buffer.line(0), "");

    EXPECT_EQ(buffer.insert({0, 0}, "hello\nworld"), (TextPosition{1, 5}));
    EXPECT_EQ(buffer.insert({0, 5}, ",\nbig"), (TextPosition{1, 3}));
    ASSERT_EQ(buffer.lineCount(), 3);
    EXPECT_EQ(buffer.line(0), "hello,");
    EXPECT_EQ(buffer.line(1), "big");
    EXPECT_EQ(buffer.line(2), "world");

    buffer.remove({{2, 0}, {0, 5}});
    ASSERT_EQ(buffer.lineCount(), 1);
    EXPECT_EQ(buffer.line(0), "helloworld");

    buffer.setText("a\nb\n");
    ASSERT_EQ(buffer.lineCount(), 3);
    EXPECT_EQ(buffer.line(2), "");
    EXPECT_EQ(buffer.clamp({-1, 4}), (TextPosition{0, 0}));
    EXPECT_EQ(buffer.clamp({9, 9}), (TextPosition{2, 0}));
    EXPECT_EQ(TextBuffer::endOf({1, 2}, "x\nyz"), (TextPosition{2, 2}));

    buffer.setText("ab");
    buffer.insert({0, 1}, buffer.line(0));
    EXPECT_EQ(buffer.line(0), "aabb");
    buffer.remove({{0, 0}, {0, 4}});
    EXPECT_EQ(buffer.lineCount(), 1);
    EXPECT_EQ(buffer.line(0), "");
}

TEST(TextBufferTest, UnicodeRoundTrip)
{
    const std::string text = "a😀ñ";
    TextBuffer buffer;
    buffer.setText(text);
    EXPECT_EQ(buffer.line(0), text);
    ASSERT_EQ(text.size(), 7u);

    std::vector<int> boundaries;
    for (int column = 0; column <= 7; ++column) {
        if (buffer.clamp({0, column}).column == column)
            boundaries.push_back(column);
    }
    EXPECT_EQ(boundaries, (std::vector<int>{0, 1, 5, 7}));

    std::vector<std::size_t> units;
    for (const int column : boundaries) {
        const std::size_t count = Unicode::utf16Length(std::string_view(text).substr(0, column));
        units.push_back(count);
        EXPECT_EQ(Unicode::byteFromUtf16(text, count), static_cast<std::size_t>(column));
    }
    EXPECT_EQ(units, (std::vector<std::size_t>{0, 1, 3, 4}));
    EXPECT_EQ(Unicode::byteFromUtf16(text, 2), 1u);
    EXPECT_EQ(Unicode::byteFromUtf16(text, 99), 7u);

    EXPECT_TRUE(Unicode::isValid(text));
    EXPECT_TRUE(Unicode::isValid(std::string_view("a\0b", 3)));
    for (const char *bad : {"\x80", "\xC0\xAF", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF0\x9F\x98"})
        EXPECT_FALSE(Unicode::isValid(bad));
}
