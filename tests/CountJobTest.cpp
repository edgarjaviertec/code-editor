// Conteo en tres fases. Las fases se llaman a mano, así el orden de entrega no depende de tiempos.
#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <string>
#include <thread>

using editor::CountResult;
using editor::DocumentId;
using editor::EditorEngine;
using Status = editor::CountResult::Status;

TEST(CountJobTest, CountsLikeTheSynchronousCall)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument("main mainly\nmain");
    const editor::TextRange scope{{1, 4}, {0, 5}};
    for (const bool scoped : {false, true}) {
        const std::optional<editor::TextRange> range = scoped ? std::optional(scope) : std::nullopt;
        const CountResult result = EditorEngine::perform(engine.prepareCount(id, "main", {}, range));
        EXPECT_EQ(result.status, Status::Done);
        EXPECT_EQ(result.count, engine.document(id)->countMatches(editor::Searcher("main", {}), range));
        EXPECT_TRUE(engine.accepts(result));
    }
}

TEST(CountJobTest, ANewRequestCancelsAndOutdatesThePreviousOne)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument("aaa");
    const auto first = engine.prepareCount(id, "a", {}, std::nullopt);
    const CountResult early = EditorEngine::perform(first);
    const auto second = engine.prepareCount(id, "aa", {}, std::nullopt);
    EXPECT_TRUE(first.cancelled->load());
    EXPECT_EQ(first.text, second.text) << "sin cambios, la copia se reutiliza";
    EXPECT_EQ(EditorEngine::perform(first).status, Status::Cancelled);
    EXPECT_TRUE(engine.accepts(EditorEngine::perform(second)));
    EXPECT_FALSE(engine.accepts(early)) << "llega después de pedirse otro";
}

TEST(CountJobTest, EditingOutdatesTheResultWithoutTouchingTheCopy)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument("aaa");
    const auto request = engine.prepareCount(id, "a", {}, std::nullopt);
    ASSERT_TRUE(engine.document(id)->insertText("a"));
    const CountResult result = EditorEngine::perform(request);
    EXPECT_EQ(result.count, 3u);
    EXPECT_FALSE(engine.accepts(result));
    const auto next = engine.prepareCount(id, "a", {}, std::nullopt);
    EXPECT_NE(next.text, request.text);
    EXPECT_EQ(EditorEngine::perform(next).count, 4u);
}

TEST(CountJobTest, ClosingTheDocumentCancels)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument("aaa");
    const auto request = engine.prepareCount(id, "a", {}, std::nullopt);
    ASSERT_TRUE(engine.close(id, true));
    EXPECT_TRUE(request.cancelled->load());
    const CountResult result = EditorEngine::perform(request);
    EXPECT_EQ(result.status, Status::Cancelled);
    EXPECT_FALSE(engine.accepts(result));
    EXPECT_EQ(EditorEngine::perform(engine.prepareCount(id, "a", {}, std::nullopt)).status, Status::Failed);
}

TEST(CountJobTest, ReportsInvalidPatternsAndTheLimit)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument(std::string(40, 'a') + "b");
    const editor::Searcher::Options regex{.regularExpression = true};
    EXPECT_EQ(EditorEngine::perform(engine.prepareCount(id, "(", regex, std::nullopt)).status, Status::InvalidPattern);
    EXPECT_EQ(EditorEngine::perform(engine.prepareCount(id, "(a+)+$", regex, std::nullopt)).status,
              Status::LimitExceeded);
}

TEST(CountJobTest, RunsOnAnotherThreadWhileTheTextChanges)
{
    EditorEngine engine;
    std::string text;
    for (int i = 0; i < 2000; ++i)
        text += "needle\n";
    const DocumentId id = engine.newDocument(text);
    const auto request = engine.prepareCount(id, "needle", {}, std::nullopt);
    CountResult result;
    std::thread worker([&] { result = EditorEngine::perform(request); });
    for (int i = 0; i < 100; ++i)
        engine.document(id)->insertText("x");
    worker.join();
    EXPECT_EQ(result.count, 2000u);
}
