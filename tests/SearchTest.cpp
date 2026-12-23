#include "editor/Document.hpp"
#include "editor/Searcher.hpp"

#include <gtest/gtest.h>

#include <chrono>

using editor::Document;
using editor::Searcher;
using editor::Selection;
using editor::Selections;
using editor::TextPosition;
using editor::TextRange;

namespace {

TextPosition cursor(const Document &document)
{
    const auto &state = document.selections();
    return state.items[state.primary].cursor;
}

}

TEST(SearchTest, AllMatches)
{
    Document document("apple banana apple\ncherry apple");
    const Selection backward{{0, 13}, {0, 18}};
    document.setSelections({{backward}, 0});
    const Searcher query("apple", {});
    ASSERT_EQ(document.selectAllMatches(query, std::nullopt), 3u);
    EXPECT_EQ(document.revision(), 0u);
    EXPECT_FALSE(document.modified());
    // La de partida va de derecha a izquierda, y las demás quedan igual.
    const Selections matches{{{{0, 0}, {0, 5}}, backward, {{1, 7}, {1, 12}}}, 1};
    ASSERT_EQ(document.selections(), matches);
    ASSERT_TRUE(document.insertText("X"));
    EXPECT_EQ(document.buffer().line(0), "X banana X");
    EXPECT_EQ(document.buffer().line(1), "cherry X");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.buffer().line(0), "apple banana apple");
    EXPECT_EQ(document.buffer().line(1), "cherry apple");
    EXPECT_EQ(document.selections(), matches);
}

TEST(SearchTest, InvalidRegex)
{
    Document document("a\ná a");
    document.setSelections({{{{1, 2}, {1, 0}}}, 0});
    const auto original = document.selections();
    const Searcher invalid("(", {.regularExpression = true});
    EXPECT_FALSE(invalid.valid());
    EXPECT_FALSE(document.findNext(invalid, false));
    EXPECT_EQ(document.selectAllMatches(invalid, std::nullopt), 0u);

    const Searcher zero("(?=a)", {.regularExpression = true});
    EXPECT_EQ(document.selectAllMatches(zero, std::nullopt), 0u);
    const Searcher mixed("(?=á)|a", {.regularExpression = true});
    EXPECT_EQ(mixed.matchesInLine("á a", 0).size(), 1u);
    const Searcher alternatives("(?=a)|a", {.regularExpression = true});
    EXPECT_EQ(alternatives.matchesInLine("a", 0).size(), 1u);
    const Searcher none("sin resultados", {});
    EXPECT_EQ(document.selectAllMatches(none, std::nullopt), 0u);
    EXPECT_EQ(document.selections(), original);
    EXPECT_FALSE(document.undo());
}

TEST(SearchTest, NoWrapLoop)
{
    Document document("a a\nb\na\na");
    const Searcher query("a", {});
    const TextRange scope{{0, 2}, {2, 1}};
    ASSERT_TRUE(document.findNext(query, false, scope));
    EXPECT_EQ(cursor(document), (TextPosition{0, 3}));
    ASSERT_TRUE(document.findNext(query, false, scope));
    EXPECT_EQ(cursor(document), (TextPosition{2, 1}));
    ASSERT_TRUE(document.findNext(query, false, scope));
    EXPECT_EQ(cursor(document), (TextPosition{0, 3}));
    ASSERT_TRUE(document.findNext(query, true, scope));
    EXPECT_EQ(cursor(document), (TextPosition{2, 1}));
    EXPECT_EQ(document.selectAllMatches(query, scope), 2u);
    const auto matches = document.selections();
    EXPECT_EQ(document.selectAllMatches(query, TextRange{{0, 0}, {0, 0}}), 0u);
    EXPECT_EQ(document.selections(), matches);
}

TEST(SearchTest, OptionsAndBoundaries)
{
    Document document("Ñ ñ ño a+b A+B\nñ");
    const Searcher words("ñ", {.wholeWords = true});
    EXPECT_EQ(document.selectAllMatches(words, std::nullopt), 3u);
    const Searcher exact("ñ", {.caseSensitive = true, .wholeWords = true});
    EXPECT_EQ(document.selectAllMatches(exact, std::nullopt), 2u);
    const Searcher literal("a+b", {});
    EXPECT_EQ(document.selectAllMatches(literal, std::nullopt), 2u);
    const Searcher regular(R"(a\+b)", {.regularExpression = true});
    EXPECT_EQ(document.selectAllMatches(regular, TextRange{{0, 0}, {0, 14}}), 1u);
    const Searcher multiline("B\\nñ", {.regularExpression = true});
    EXPECT_EQ(document.selectAllMatches(multiline, std::nullopt), 0u);
}

TEST(SearchTest, WordStartAndEndCountWithoutSelecting)
{
    Document document("main remain mainly domain");
    const auto before = document.selections();
    EXPECT_EQ(document.countMatches(Searcher("main", {}), std::nullopt), 4u);
    EXPECT_EQ(document.countMatches(Searcher("main", {.wordStart = true}), std::nullopt), 2u);
    EXPECT_EQ(document.countMatches(Searcher("main", {.wordEnd = true}), std::nullopt), 3u);
    EXPECT_EQ(document.countMatches(Searcher("main", {.wholeWords = true}), std::nullopt), 1u);
    EXPECT_EQ(document.countMatches(Searcher("main", {}), TextRange{{0, 5}, {0, 11}}), 1u);
    EXPECT_EQ(document.selections(), before);
}

TEST(SearchTest, CountingAgreesWithTheListedRanges)
{
    const std::string line = "ñandú main mainmain 😀 aaaa";
    const std::vector<std::pair<std::string, Searcher::Options>> queries{
        {"main", {}}, {"aa", {.caseSensitive = true}}, {"ú", {.wordEnd = true}},
        {"a*", {.regularExpression = true}}, {"zzz", {}}, {"", {}}, {"(", {.regularExpression = true}}};
    const int size = static_cast<int>(line.size());
    for (const auto &[pattern, options] : queries) {
        const Searcher query(pattern, options);
        for (int from = 0; from <= size; ++from) {
            for (int to = -1; to <= size; ++to)
                ASSERT_EQ(query.countInLine(line, 0, from, to), query.matchesInLine(line, 0, from, to).size());
        }
    }
}

TEST(SearchTest, LongLinesDoNotDependOnTheJitStack)
{
    Document document(std::string(200000, 'a') + "c");
    EXPECT_EQ(document.countMatches(Searcher("(a|b)*c", {.regularExpression = true}), std::nullopt), 1u);
}

TEST(SearchTest, ReplaceAllChangesNothingWhenALineExceedsTheLimit)
{
    const std::string costly = std::string(40, 'a') + "b";
    Document document("aaa\n" + costly);
    const Searcher query("(a+)+$", {.regularExpression = true});
    EXPECT_THROW(document.replaceMatches(query, "x", true, std::nullopt), std::runtime_error);
    EXPECT_EQ(document.buffer().line(0), "aaa");
    EXPECT_EQ(document.buffer().line(1), costly);
    EXPECT_FALSE(document.modified());
}

TEST(SearchTest, TheMatchLimitIsReportedAsALimitAndStaysARuntimeError)
{
    Document document("aaa\n" + std::string(40, 'a') + "b");
    const Searcher query("(a+)+$", {.regularExpression = true});
    EXPECT_THROW(document.selectAllMatches(query, std::nullopt), editor::SearchLimitExceeded);
    // Quien ya capturaba runtime_error sigue funcionando.
    EXPECT_THROW(document.selectAllMatches(query, std::nullopt), std::runtime_error);
}

TEST(SearchTest, ATimeBudgetStopsAnExpensiveOperationWithoutPartialChanges)
{
    std::string text;
    for (int i = 0; i < 30; ++i)
        text += std::string(22, 'a') + "b\n";
    Document document(text);
    const auto original = document.selections();
    const Searcher query("(a+)+$", {.regularExpression = true}, {}, std::chrono::milliseconds(5));
    EXPECT_THROW(document.selectAllMatches(query, std::nullopt), editor::SearchLimitExceeded);
    EXPECT_EQ(document.selections(), original);
    EXPECT_THROW(document.replaceMatches(query, "x", true, std::nullopt), editor::SearchLimitExceeded);
    EXPECT_FALSE(document.modified());
    EXPECT_EQ(document.revision(), 0u);
}

TEST(SearchTest, ABudgetDoesNotAffectAnOrdinarySearchAndCancellationComesFirst)
{
    Document document("apple apple\napple");
    const Searcher generous("apple", {}, {}, std::chrono::milliseconds(2000));
    EXPECT_EQ(document.selectAllMatches(generous, std::nullopt), 3u);
    // Con una cancelación pedida y el presupuesto agotado, gana la cancelación.
    const Searcher both("apple", {}, [] { return true; }, std::chrono::milliseconds(1));
    EXPECT_THROW(document.selectAllMatches(both, std::nullopt), editor::SearchCancelled);
}

TEST(SearchTest, CancellationPreservesSelections)
{
    Document document("apple apple");
    const auto original = document.selections();
    int checks = 0;
    const Searcher query("apple", {}, [&] { return ++checks == 3; });
    EXPECT_THROW(document.selectAllMatches(query, std::nullopt), editor::SearchCancelled);
    EXPECT_EQ(document.selections(), original);
    EXPECT_EQ(document.revision(), 0u);
}

TEST(SearchTest, MoreThanOneHundredThousand)
{
    Document document(std::string(100001, 'a'));
    const Searcher query("a", {.caseSensitive = true});
    ASSERT_EQ(document.selectAllMatches(query, std::nullopt), 100001u);
    EXPECT_EQ(document.selections().items.back().cursor.column, 100001);
    EXPECT_EQ(document.revision(), 0u);
}

TEST(SearchTest, ReplaceAllIsOneUndoStep)
{
    Document document("apple banana apple\ncherry apple");
    const Searcher query("apple", {});
    ASSERT_EQ(document.replaceMatches(query, "kiwi", true, std::nullopt), 3u);
    EXPECT_EQ(document.buffer().line(0), "kiwi banana kiwi");
    EXPECT_EQ(document.buffer().line(1), "cherry kiwi");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.buffer().line(0), "apple banana apple");
    EXPECT_EQ(document.buffer().line(1), "cherry apple");
    EXPECT_FALSE(document.undo());
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.buffer().line(0), "kiwi banana kiwi");
}

TEST(SearchTest, ReplaceOneSelectsNextAndDoesNotMergeWithTyping)
{
    Document document("a a a");
    const Searcher query("a", {});
    ASSERT_TRUE(document.insertText("x"));
    document.setSelections({{{{0, 0}, {0, 0}}}, 0});
    // Sin coincidencia seleccionada: solo selecciona la siguiente.
    EXPECT_EQ(document.replaceMatches(query, "b", false, std::nullopt), 0u);
    EXPECT_EQ(document.buffer().line(0), "xa a a");
    EXPECT_EQ(document.replaceMatches(query, "b", false, std::nullopt), 1u);
    EXPECT_EQ(document.buffer().line(0), "xb a a");
    EXPECT_EQ(document.primaryRange().start.column, 3);
    EXPECT_EQ(document.replaceMatches(query, "b", false, std::nullopt), 1u);
    EXPECT_EQ(document.buffer().line(0), "xb b a");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.buffer().line(0), "xb a a");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.buffer().line(0), "xa a a");
}

TEST(SearchTest, ReplaceOneDoesNotChangeASelectionOutsideTheScope)
{
    const Searcher query("foo", {});
    // Alcance: los dos primeros «foo»; la tercera coincidencia queda fuera. También con el alcance invertido.
    for (const editor::TextRange scope : {editor::TextRange{{0, 0}, {0, 7}}, editor::TextRange{{0, 7}, {0, 0}}}) {
        Document document("foo foo foo");
        document.setSelections({{{{0, 11}, {0, 8}}}, 0});
        const auto revision = document.revision();
        EXPECT_EQ(document.replaceMatches(query, "bar", false, scope), 0u);
        EXPECT_EQ(document.buffer().line(0), "foo foo foo");
        EXPECT_EQ(document.revision(), revision);
        EXPECT_FALSE(document.modified());
        // En cambio navega a una coincidencia que sí está dentro.
        EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 0}));
    }
}

TEST(SearchTest, ReplaceOneRejectsASelectionPartlyOutsideTheScope)
{
    Document document("foo foo");
    // La coincidencia 4–7 empieza dentro del alcance 0–6 y termina fuera.
    document.setSelections({{{{0, 7}, {0, 4}}}, 0});
    EXPECT_EQ(document.replaceMatches(Searcher("foo", {}), "bar", false, editor::TextRange{{0, 0}, {0, 6}}), 0u);
    EXPECT_EQ(document.buffer().line(0), "foo foo");
}

TEST(SearchTest, ReplaceOneInsideTheScopeStillReplacesWithUnicode)
{
    Document document("ñoño ñoño ñoño");
    // «ñoño» ocupa 6 bytes; el alcance cubre las dos primeras (bytes 0 a 13).
    const editor::TextRange scope{{0, 0}, {0, 13}};
    document.setSelections({{{{0, 13}, {0, 7}}}, 0});
    EXPECT_EQ(document.replaceMatches(Searcher("ñoño", {}), "x", false, scope), 1u);
    EXPECT_EQ(document.buffer().line(0), "ñoño x ñoño");
}

TEST(SearchTest, ReplaceOneKeepsTheEditWhenLookingForTheNextMatchFails)
{
    const std::string costly = std::string(40, 'a') + "b";
    Document document("aaa\n" + costly);
    document.setSelections({{{{0, 3}, {0, 0}}}, 0});
    const Searcher query("(a+)+$", {.regularExpression = true});
    // La edición ya se hizo: se informa un reemplazo y el fallo al avanzar no la oculta.
    std::size_t replaced = 0;
    EXPECT_NO_THROW(replaced = document.replaceMatches(query, "x", false, std::nullopt));
    EXPECT_EQ(replaced, 1u);
    EXPECT_EQ(document.buffer().line(0), "x");
    EXPECT_EQ(document.buffer().line(1), costly);
    EXPECT_TRUE(document.modified());
    // Una sola orden de deshacer restaura el texto.
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.buffer().line(0), "aaa");
    EXPECT_FALSE(document.undo());
}

TEST(SearchTest, ReplaceIsLiteralAndRespectsScopeAndInvalidPatterns)
{
    Document document("ab ab\nab");
    const Searcher regex("(a)b", {.regularExpression = true});
    ASSERT_EQ(document.replaceMatches(regex, "$1-\\1", true, TextRange{{0, 0}, {0, 5}}), 2u);
    EXPECT_EQ(document.buffer().line(0), "$1-\\1 $1-\\1");
    EXPECT_EQ(document.buffer().line(1), "ab");
    const Searcher invalid("(", {.regularExpression = true});
    EXPECT_EQ(document.replaceMatches(invalid, "x", true, std::nullopt), 0u);
    const Searcher none("zzz", {});
    EXPECT_EQ(document.replaceMatches(none, "x", true, std::nullopt), 0u);
}

TEST(Searcher, GivesThePositionOfAMatchInTheScope)
{
    Document document("ab ab\nxx ab");
    const Searcher query("ab", {});
    const editor::TextBuffer &text = document.buffer();
    EXPECT_EQ(query.position(text, std::nullopt, {{0, 0}, {0, 2}}), 1u);
    EXPECT_EQ(query.position(text, std::nullopt, {{0, 3}, {0, 5}}), 2u);
    EXPECT_EQ(query.position(text, std::nullopt, {{1, 3}, {1, 5}}), 3u);
    EXPECT_EQ(query.position(text, TextRange{{0, 3}, {1, 5}}, {{0, 3}, {0, 5}}), 1u);
    EXPECT_EQ(query.position(text, std::nullopt, {{0, 0}, {0, 5}}), 0u);
    EXPECT_EQ(query.position(text, std::nullopt, {{0, 1}, {0, 2}}), 0u);
}

TEST(Searcher, FindsAPatternOfSeveralLines)
{
    Document document("x ab\nCD\nef ab\ncd\nef");
    const editor::TextBuffer &text = document.buffer();
    const Searcher query("ab\ncd\nef", {});
    ASSERT_TRUE(query.valid());
    EXPECT_TRUE(query.multiline());
    // La segunda empieza en la línea donde termina la primera.
    const auto matches = query.matchesAcross(text, std::nullopt);
    ASSERT_EQ(matches.size(), 2u);
    EXPECT_EQ(matches[0].start, (editor::TextPosition{0, 2}));
    EXPECT_EQ(matches[0].end, (editor::TextPosition{2, 2}));
    EXPECT_EQ(matches[1].start, (editor::TextPosition{2, 3}));
    EXPECT_EQ(query.count(text, std::nullopt), 2u);
    EXPECT_EQ(query.position(text, std::nullopt, matches[1]), 2u);
    EXPECT_EQ(query.count(text, TextRange{{0, 3}, {4, 2}}), 1u);
    EXPECT_EQ(query.count(text, TextRange{{0, 0}, {4, 1}}), 1u);
    EXPECT_EQ(Searcher("ab\ncd", {.caseSensitive = true}).count(text, std::nullopt), 1u);
    EXPECT_FALSE(Searcher("ab\ncd", {.regularExpression = true}).valid());

    ASSERT_TRUE(document.findNext(query, false, std::nullopt));
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 2}));
    ASSERT_TRUE(document.findNext(query, false, std::nullopt));
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{2, 3}));
    ASSERT_TRUE(document.findNext(query, true, std::nullopt));
    EXPECT_EQ(document.primaryRange().start, (editor::TextPosition{0, 2}));
    ASSERT_EQ(document.replaceMatches(query, "uno\ndos", true, std::nullopt), 2u);
    EXPECT_EQ(document.buffer().line(0), "x uno");
    EXPECT_EQ(document.buffer().line(1), "dos uno");
    EXPECT_EQ(document.buffer().line(2), "dos");
}

TEST(Searcher, SelectingAllKeepsTheSideOfTheCursor)
{
    Document document("ab ab");
    // Seleccionada de derecha a izquierda: el cursor está al principio.
    document.setSelections({{{{0, 3}, {0, 5}}}, 0});
    ASSERT_EQ(document.selectAllMatches(Searcher("ab", {}), std::nullopt), 2u);
    for (const auto &item : document.selections().items)
        EXPECT_LT(item.cursor.column, item.anchor.column);
}
