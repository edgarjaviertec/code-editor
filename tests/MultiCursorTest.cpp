#include "editor/Document.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <utility>

using editor::Document;
using editor::Replacement;
using editor::Selection;
using editor::Selections;
using editor::TextPosition;

namespace {

std::string content(const Document &document)
{
    const auto &buffer = document.buffer();
    const int last = buffer.lineCount() - 1;
    return buffer.text({{0, 0}, {last, static_cast<int>(buffer.line(last).size())}});
}

Selection caret(int line, int column)
{
    return {{line, column}, {line, column}};
}

TextPosition position(std::string_view text, std::size_t offset)
{
    TextPosition result{0, 0};
    for (std::size_t i = 0; i < offset; ++i) {
        if (text[i] == '\n') {
            ++result.line;
            result.column = 0;
        } else {
            ++result.column;
        }
    }
    return result;
}

}

TEST(MultiCursorTest, Descending)
{
    Document adjacent("aaaa");
    adjacent.setSelections({{{{0, 4}, {0, 2}}, {{0, 0}, {0, 2}}}, 0});
    EXPECT_EQ(adjacent.selections().primary, 1u);
    ASSERT_TRUE(adjacent.insertText("ñ"));
    EXPECT_EQ(content(adjacent), "ññ");
    EXPECT_EQ(adjacent.selections(), (Selections{{caret(0, 2), caret(0, 4)}, 1}));

    Document sameLine("uno uno");
    sameLine.setSelections({{{{0, 3}, {0, 0}}, {{0, 4}, {0, 7}}}, 0});
    ASSERT_TRUE(sameLine.insertText("X"));
    EXPECT_EQ(content(sameLine), "X X");
    EXPECT_EQ(sameLine.selections(), (Selections{{caret(0, 1), caret(0, 3)}, 0}));

    Document lines("ab");
    lines.setSelections({{caret(0, 0), caret(0, 2)}, 0});
    ASSERT_TRUE(lines.insertNewline(false));
    EXPECT_EQ(content(lines), "\nab\n");
    EXPECT_EQ(lines.selections(), (Selections{{caret(1, 0), caret(2, 0)}, 0}));

    Document emoji("a😀b");
    emoji.setSelections({{caret(0, 5), caret(0, 6)}, 1});
    ASSERT_TRUE(emoji.erase(true, false));
    EXPECT_EQ(content(emoji), "a");
    EXPECT_EQ(emoji.selections(), (Selections{{caret(0, 1)}, 0}));

    Document overlap("ab cd");
    overlap.setSelections({{caret(0, 2), caret(0, 3)}, 1});
    ASSERT_TRUE(overlap.erase(false, true));
    EXPECT_EQ(content(overlap), "ab");
    EXPECT_EQ(overlap.selections(), (Selections{{caret(0, 2)}, 0}));
}

TEST(MultiCursorTest, UndoAll)
{
    constexpr int count = 1000;
    Document document(std::string(count * 4, 'a'));
    Selections input{{}, 317};
    for (int i = 0; i < count; ++i) {
        const int start = i * 4;
        input.items.push_back(i % 2 == 0 ? Selection{{0, start}, {0, start + 2}}
                                         : Selection{{0, start + 2}, {0, start}});
    }
    document.setSelections(input);
    ASSERT_TRUE(document.insertText("😀\nx"));
    EXPECT_EQ(document.revision(), 1u);
    EXPECT_EQ(document.buffer().lineCount(), count + 1);
    EXPECT_EQ(document.buffer().line(0), "😀");
    EXPECT_EQ(document.buffer().line(count), "xaa");
    const auto edited = document.selections();
    ASSERT_EQ(edited.items.size(), count);
    EXPECT_EQ(edited.items[317], caret(318, 1));
    EXPECT_EQ(edited.primary, input.primary);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.selections(), input);
    EXPECT_EQ(content(document), std::string(count * 4, 'a'));
    EXPECT_EQ(document.revision(), 2u);
    EXPECT_FALSE(document.modified());
    EXPECT_FALSE(document.undo());
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.selections(), edited);
    EXPECT_EQ(document.revision(), 3u);
    EXPECT_TRUE(document.modified());
}

TEST(MultiCursorTest, ReferenceModel)
{
    std::mt19937 random(1729);
    constexpr std::string_view original = "abcd\nefgh\nijklmnop\nqrstuvwx\nyz";
    const std::string replacements[] = {"", "ñ", "\n", "😀\na", "XY"};
    for (int sample = 0; sample < 300; ++sample) {
        SCOPED_TRACE(sample);
        Document document(original);
        Selections input{{}, 0};
        std::vector<Replacement> edits;
        std::vector<Selection> destinations;
        std::string expected;
        std::size_t copied = 0;
        for (std::size_t start = 0; start < original.size();) {
            const auto end = std::min(original.size(), start + 1 + random() % 4);
            const auto &text = replacements[random() % std::size(replacements)];
            const auto from = position(original, start);
            const auto to = position(original, end);
            edits.push_back({{from, to}, text, input.items.size()});
            input.items.push_back(random() % 2 ? Selection{from, to} : Selection{to, from});
            expected.append(original.substr(copied, start - copied));
            expected += text;
            const auto cursor = position(expected, expected.size());
            destinations.push_back({cursor, cursor});
            copied = end;
            start = end + random() % 4;
        }
        expected.append(original.substr(copied));
        input.primary = random() % input.items.size();
        Selections expectedSelections{{}, 0};
        for (std::size_t i = 0; i < destinations.size(); ++i) {
            if (expectedSelections.items.empty() || expectedSelections.items.back() != destinations[i])
                expectedSelections.items.push_back(destinations[i]);
            if (i == input.primary)
                expectedSelections.primary = expectedSelections.items.size() - 1;
        }
        std::shuffle(edits.begin(), edits.end(), random);
        document.setSelections(input);
        ASSERT_TRUE(document.applyBatch(std::move(edits)));
        EXPECT_EQ(content(document), expected);
        EXPECT_EQ(document.selections(), expectedSelections);
        ASSERT_TRUE(document.undo());
        EXPECT_EQ(content(document), original);
        EXPECT_EQ(document.selections(), input);
    }
}

TEST(MultiCursorTest, NormalizeAndReject)
{
    Document document("a😀bcd");
    document.setSelections({{caret(0, 3), {{0, 6}, {0, 1}}, {{0, 5}, {0, 7}}, caret(0, 7)}, 2});
    const Selections normalized{{{{0, 1}, {0, 7}}, caret(0, 7)}, 0};
    ASSERT_EQ(document.selections(), normalized);
    // Un reemplazo interior incompatible invalida el lote entero, igual que un byte inválido.
    EXPECT_FALSE(document.applyBatch({{{{0, 1}, {0, 6}}, "x", 0}, {{{0, 5}, {0, 7}}, "y", 1}}));
    EXPECT_FALSE(document.applyBatch({{{{0, 1}, {0, 5}}, "\xFF", 0}}));
    EXPECT_FALSE(document.applyBatch({{{{0, 2}, {0, 5}}, "x", 0}}));
    EXPECT_FALSE(document.applyBatch({{{{0, 1}, {0, 5}}, "x", 2}}));
    EXPECT_EQ(content(document), "a😀bcd");
    EXPECT_EQ(document.selections(), normalized);
    EXPECT_EQ(document.revision(), 0u);

    // Un reemplazo parcial también traslada los puntos que el comando no edita.
    ASSERT_TRUE(document.applyBatch({{{{0, 1}, {0, 7}}, "ñ\n", 0}}));
    EXPECT_EQ(content(document), "añ\nd");
    EXPECT_EQ(document.selections(), (Selections{{caret(1, 0)}, 0}));
}

TEST(MultiCursorTest, NoOpKeepsUntouchedPositionsAndRedo)
{
    Document document("abcd");
    document.setSelections({{caret(0, 0), caret(0, 2), caret(0, 4)}, 1});
    ASSERT_TRUE(document.applyBatch({{{{0, 0}, {0, 3}}, "abc", 0},
                                     {{{0, 4}, {0, 4}}, "!", 2}}));
    EXPECT_EQ(content(document), "abcd!");
    EXPECT_EQ(document.selections(), (Selections{{caret(0, 2), caret(0, 3), caret(0, 5)}, 0}));
    ASSERT_TRUE(document.undo());
    const auto revision = document.revision();
    EXPECT_FALSE(document.applyBatch({{{{0, 0}, {0, 3}}, "abc", 0}}));
    EXPECT_EQ(document.revision(), revision);
    EXPECT_EQ(document.selections(), (Selections{{caret(0, 2), caret(0, 3), caret(0, 4)}, 0}));
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(content(document), "abcd!");
}

TEST(MultiCursorTest, Indentation)
{
    Document lines("  aa\n\tbb\ncc");
    lines.setSelections({{caret(0, 4), caret(1, 3)}, 0});
    ASSERT_TRUE(lines.insertNewline(true));
    EXPECT_EQ(content(lines), "  aa\n  \n\tbb\n\t\ncc");
    EXPECT_EQ(lines.selections(), (Selections{{caret(1, 2), caret(3, 1)}, 0}));
    ASSERT_TRUE(lines.undo());

    const Selections selection{{{{0, 0}, {2, 0}}, caret(2, 2)}, 0};
    lines.setSelections(selection);
    ASSERT_TRUE(lines.indent(false));
    EXPECT_EQ(content(lines), "\t  aa\n\t\tbb\n\tcc");
    EXPECT_EQ(lines.selections(), (Selections{{{{0, 1}, {2, 1}}, caret(2, 3)}, 0}));
    ASSERT_TRUE(lines.undo());
    EXPECT_EQ(lines.selections(), selection);

    lines.setSelections({{{{2, 0}, {0, 0}}}, 0});
    ASSERT_TRUE(lines.indent(true));
    EXPECT_EQ(content(lines), "aa\nbb\ncc");
    EXPECT_EQ(lines.selections(), (Selections{{{{2, 0}, {0, 0}}}, 0}));
}

TEST(MultiCursorTest, SelectNextAndWrap)
{
    Document document("sol sol\nSOL sol");
    document.setSelections({{caret(1, 6)}, 0});
    ASSERT_TRUE(document.selectNextOccurrence());
    EXPECT_EQ(document.selections().items[0], (Selection{{1, 7}, {1, 4}}));
    ASSERT_TRUE(document.selectNextOccurrence());
    ASSERT_TRUE(document.selectNextOccurrence());
    EXPECT_FALSE(document.selectNextOccurrence());
    EXPECT_EQ(document.clipboardText(), "sol\nsol\nsol");
    EXPECT_EQ(document.selections().primary, 1u);
    ASSERT_TRUE(document.insertText("x"));
    EXPECT_EQ(content(document), "x x\nSOL x");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.clipboardText(), "sol\nsol\nsol");
    document.keepPrimary();
    EXPECT_EQ(document.selections(), (Selections{{{{0, 7}, {0, 4}}}, 0}));

    Document literal("a+b a+b A+b");
    literal.setSelections({{{{0, 0}, {0, 3}}}, 0});
    ASSERT_TRUE(literal.selectNextOccurrence());
    EXPECT_EQ(literal.selections().items.back(), (Selection{{0, 4}, {0, 7}}));
    EXPECT_FALSE(literal.selectNextOccurrence());

    Document unicode("año_1 😀");
    unicode.setSelections({{caret(0, 3)}, 0});
    ASSERT_TRUE(unicode.selectNextOccurrence());
    EXPECT_EQ(unicode.clipboardText(), "año_1");
}

TEST(MultiCursorTest, ToggleAndGraphemes)
{
    Document document("a👩‍👩‍👧\nb👩‍👩‍👧");
    const int end = static_cast<int>(document.buffer().line(0).size());
    document.setSelections({{caret(0, end)}, 0});
    EXPECT_FALSE(document.toggleCaret({0, end}));
    ASSERT_TRUE(document.toggleCaret({1, end}));
    EXPECT_EQ(document.selections(), (Selections{{caret(0, end), caret(1, end)}, 1}));
    ASSERT_TRUE(document.toggleCaret({0, end}));
    EXPECT_EQ(document.selections(), (Selections{{caret(1, end)}, 0}));
    ASSERT_TRUE(document.toggleCaret({0, end}));
    ASSERT_TRUE(document.eraseToAll({{0, 1}, {1, 1}}, true));
    EXPECT_EQ(content(document), "a\nb");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.selections(), (Selections{{caret(0, end), caret(1, end)}, 0}));
}

TEST(MultiCursorTest, SmartNewlineInMixedContexts)
{
    Document document("a {}\n  b(\n  c");
    document.setIndentation({true, 2});
    const Selections before{{caret(0, 3), caret(1, 4), caret(2, 3)}, 1};
    document.setSelections(before);
    ASSERT_TRUE(document.insertNewline(true));
    EXPECT_EQ(content(document), "a {\n  \n}\n  b(\n    \n  c\n  ");
    const Selections after{{caret(1, 2), caret(4, 4), caret(6, 2)}, 1};
    EXPECT_EQ(document.selections(), after);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "a {}\n  b(\n  c");
    EXPECT_EQ(document.selections(), before);
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.selections(), after);
}

TEST(MultiCursorTest, ClosingBraceWithSharedIndentation)
{
    // Dos cursores en la sangría de la primera línea y otro detrás de código.
    Document document("      \n  x");
    document.setIndentation({true, 4});
    const Selections before{{caret(0, 4), caret(0, 6), caret(1, 3)}, 2};
    document.setSelections(before);
    ASSERT_TRUE(document.typeClosingBrace());
    EXPECT_EQ(content(document), "}}\n  x}");
    EXPECT_EQ(document.selections(), (Selections{{caret(0, 1), caret(0, 2), caret(1, 4)}, 2}));
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "      \n  x");
    EXPECT_EQ(document.selections(), before);
}
