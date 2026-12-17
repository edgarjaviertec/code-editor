#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <thread>

#include <unistd.h>

namespace fs = std::filesystem;
using editor::EditorEngine;
using editor::FileError;
using editor::FileResult;
using editor::TabModel;
using Tabs = std::vector<editor::DocumentId>;

TEST(TabModelTest, SingleOwner)
{
    TabModel tabs;
    EXPECT_TRUE(tabs.attach(1, 10));
    EXPECT_TRUE(tabs.attach(1, 11));
    EXPECT_FALSE(tabs.attach(2, 10));
    EXPECT_EQ(tabs.owner(10), 1u);
    EXPECT_TRUE(tabs.move(10, 1, 1));
    EXPECT_EQ(tabs.tabs(1), (Tabs{11, 10}));
    EXPECT_TRUE(tabs.move(10, 2, 9));
    EXPECT_EQ(tabs.owner(10), 2u);
    EXPECT_EQ(tabs.tabs(1), (Tabs{11}));
    tabs.remove(10);
    EXPECT_FALSE(tabs.owner(10));
    EXPECT_TRUE(tabs.tabs(2).empty());
}

TEST(TabModelTest, CancelledMove)
{
    TabModel tabs;
    for (const editor::DocumentId id : {1, 2, 3})
        tabs.attach(7, id);
    // Separar y arrepentirse: vuelve a su sitio.
    EXPECT_TRUE(tabs.move(2, 8, 0));
    EXPECT_TRUE(tabs.move(2, 7, 1));
    EXPECT_EQ(tabs.tabs(7), (Tabs{1, 2, 3}));
    EXPECT_TRUE(tabs.tabs(8).empty());
    EXPECT_FALSE(tabs.move(99, 7, 0));
}

TEST(TabModelTest, FileJobs)
{
    const fs::path folder = fs::temp_directory_path() / ("editor-jobs-" + std::to_string(::getpid()));
    fs::create_directories(folder);
    const fs::path file = folder / "a.txt";
    const fs::path alias = folder / "alias.txt";
    std::ofstream(file) << "uno\n";
    fs::create_symlink(file, alias);

    EditorEngine engine;
    std::error_code ec;
    // Dos aperturas del mismo archivo en vuelo, por rutas distintas: un documento.
    const auto first = engine.prepareOpen(file);
    const auto second = engine.prepareOpen(alias);
    FileResult one, two;
    std::thread worker([&] {
        one = EditorEngine::perform(first);
        two = EditorEngine::perform(second);
    });
    worker.join();
    const auto id = engine.finish(std::move(one), ec);
    ASSERT_NE(id, 0u) << ec.message();
    EXPECT_EQ(engine.finish(std::move(two), ec), id);

    // Lo tecleado mientras se guarda sigue sin guardar.
    editor::Document &document = *engine.document(id);
    document.insertText("x");
    const auto save = engine.prepareSave(id, file);
    document.insertText("y");
    EXPECT_EQ(engine.finish(EditorEngine::perform(save), ec), id) << ec.message();
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_FALSE(document.modified());

    // Un resultado que llega tras cerrar el documento se descarta.
    const auto late = engine.prepareSave(id, file);
    const FileResult result = EditorEngine::perform(late);
    EXPECT_TRUE(engine.close(id, true));
    EXPECT_EQ(engine.finish(result, ec), 0u);
    EXPECT_TRUE(ec);

    // «Guardar como» sobre un archivo que otro documento abrió entretanto.
    const auto draft = engine.newDocument("borrador");
    const auto saveAs = engine.prepareSave(draft, folder / "b.txt");
    const FileResult written = EditorEngine::perform(saveAs);
    ASSERT_NE(engine.openFile(folder / "b.txt", ec), 0u);
    EXPECT_EQ(engine.finish(written, ec), 0u);
    EXPECT_EQ(ec, FileError::AlreadyOpen);
    EXPECT_TRUE(engine.document(draft)->file().path.empty());
    fs::remove_all(folder);
}
