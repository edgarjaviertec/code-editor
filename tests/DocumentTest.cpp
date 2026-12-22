#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <string>

using editor::Document;
using editor::Selections;
using editor::TextPosition;

namespace {

std::string content(const Document &document)
{
    std::string result;
    for (int i = 0; i < document.buffer().lineCount(); ++i)
        result += (i ? "\n" : "") + document.buffer().line(i);
    return result;
}

TextPosition cursor(const Document &document)
{
    return document.selections().items[document.selections().primary].cursor;
}

void select(Document &document, TextPosition caret, TextPosition anchor)
{
    document.setSelections({{{caret, anchor}}, 0});
}

void type(Document &document, const std::string &text)
{
    for (const char c : text)
        document.insertText(std::string(1, c));
}

}

TEST(DocumentTest, UndoRedo)
{
    Document document("");
    EXPECT_FALSE(document.undo());
    EXPECT_FALSE(document.erase(true, false));
    EXPECT_FALSE(document.erase(false, false));
    EXPECT_FALSE(document.insertText(""));
    EXPECT_EQ(document.revision(), 0u);

    // La escritura se agrupa por palabras.
    type(document, "hola mundo");
    EXPECT_EQ(document.revision(), 10u);
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola ");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "");
    // Un intento sin efecto no borra la rama de rehacer.
    EXPECT_FALSE(document.erase(true, false));
    ASSERT_TRUE(document.redo());
    ASSERT_TRUE(document.redo());
    EXPECT_EQ(content(document), "hola mundo");
    EXPECT_FALSE(document.redo());

    // Mover el cursor corta el grupo.
    select(document, {0, 0}, {0, 0});
    select(document, {0, 10}, {0, 10});
    type(document, "s");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola mundo");

    // Deshacer devuelve la selección, con su orientación.
    select(document, {0, 0}, {0, 4});
    ASSERT_TRUE(document.insertText("adiós\r\nal\r"));
    EXPECT_EQ(content(document), "adiós\nal\n mundo");
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "hola mundo");
    EXPECT_EQ(document.selections(), (Selections{{{{0, 0}, {0, 4}}}, 0}));

    // Sustituir por lo mismo no es una edición.
    const auto revision = document.revision();
    EXPECT_FALSE(document.insertText("hola"));
    EXPECT_EQ(document.revision(), revision);
    EXPECT_EQ(cursor(document), (TextPosition{0, 4}));
}

TEST(DocumentTest, CleanPoint)
{
    Document document("base");
    EXPECT_FALSE(document.modified());
    select(document, {0, 4}, {0, 4});
    EXPECT_FALSE(document.modified());

    type(document, "ab");
    document.markClean();
    // Guardar corta el grupo: deshacer vuelve justo a lo guardado.
    type(document, "cd");
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(content(document), "baseab");
    EXPECT_FALSE(document.modified());
    ASSERT_TRUE(document.undo());
    EXPECT_TRUE(document.modified());
    // Al editar desde aquí, lo guardado deja de ser alcanzable.
    type(document, "z");
    ASSERT_TRUE(document.undo());
    EXPECT_TRUE(document.modified());
    ASSERT_TRUE(document.redo());
    EXPECT_TRUE(document.modified());
}

TEST(DocumentTest, Utf8Boundary)
{
    Document document("a😀ñ");
    select(document, {0, 3}, {0, 3});
    EXPECT_EQ(cursor(document), (TextPosition{0, 1}));
    ASSERT_TRUE(document.erase(false, false));
    EXPECT_EQ(content(document), "añ");
    ASSERT_TRUE(document.undo());
    select(document, {0, 5}, {0, 5});
    ASSERT_TRUE(document.erase(true, false));
    EXPECT_EQ(content(document), "añ");

    // Principio, final, líneas vacías y último salto.
    Document lines("uno\n\n");
    EXPECT_FALSE(lines.erase(true, false));
    select(lines, {2, 0}, {2, 0});
    EXPECT_FALSE(lines.erase(false, false));
    ASSERT_TRUE(lines.erase(true, false));
    EXPECT_EQ(content(lines), "uno\n");
    ASSERT_TRUE(lines.erase(true, false));
    EXPECT_EQ(content(lines), "uno");
    select(lines, {0, 0}, {0, 0});
    ASSERT_TRUE(lines.insertText("\n"));
    EXPECT_EQ(content(lines), "\nuno");
    ASSERT_TRUE(lines.undo());
    ASSERT_TRUE(lines.undo());
    ASSERT_TRUE(lines.undo());
    EXPECT_EQ(content(lines), "uno\n\n");

    // Por palabras, sin partir caracteres.
    Document words("año, café 😀");
    select(words, {0, static_cast<int>(words.buffer().line(0).size())},
           {0, static_cast<int>(words.buffer().line(0).size())});
    ASSERT_TRUE(words.erase(true, true));
    EXPECT_EQ(content(words), "año, café ");
    ASSERT_TRUE(words.erase(true, true));
    EXPECT_EQ(content(words), "año, ");
    select(words, {0, 0}, {0, 0});
    ASSERT_TRUE(words.erase(false, true));
    EXPECT_EQ(content(words), ", ");
}

TEST(DocumentTest, EngineAccess)
{
    editor::EditorEngine engine;
    EXPECT_EQ(engine.document(1), nullptr);
    const auto id = engine.newDocument("x");
    ASSERT_NE(engine.document(id), nullptr);
    ASSERT_TRUE(engine.document(id)->insertText("y"));
    EXPECT_EQ(engine.line(id, 0), "yx");
}

TEST(DocumentTest, LineTarget)
{
    using Status = editor::LineTarget::Status;
    // La segunda línea: tabulación, ñ, un emoji de cuatro bytes y una «e» con acento combinado.
    editor::Document document("uno\n\tñ😀e\xCC\x81z\ntres");
    document.setIndentation({false, 4});
    const auto selections = document.selections();
    const auto column = [&](const char *query) {
        const auto target = document.lineTarget(query);
        EXPECT_EQ(target.status, Status::Ok) << query;
        return target.position.column;
    };
    EXPECT_EQ(document.lineTarget(":2").position, (editor::TextPosition{1, 0}));
    EXPECT_EQ(column(":2:1"), 0);
    EXPECT_EQ(column("2:5"), 1) << "sin el «:» delante";
    EXPECT_EQ(column(":2:3"), 0) << "dentro de la tabulación queda antes de ella";
    EXPECT_EQ(column(":2:5"), 1);
    EXPECT_EQ(column(":2:6"), 3);
    EXPECT_EQ(column(":2:7"), 7);
    EXPECT_EQ(column(":2:999"), 11) << "más allá, el final de la línea";
    for (const char *query : {"", ":", ":2:", "2:"})
        EXPECT_EQ(document.lineTarget(query).status, Status::Incomplete) << query;
    for (const char *query : {"::2", ":0", ":abc", ":-1", ":2:0", ":2:x", ":2:3:4", ": 2", ":9999999999"})
        EXPECT_EQ(document.lineTarget(query).status, Status::BadFormat) << query;
    EXPECT_EQ(document.lineTarget(":4").status, Status::NoSuchLine);
    EXPECT_EQ(document.lineTarget(":4:").status, Status::NoSuchLine);
    EXPECT_EQ(document.selections(), selections) << "preguntar no mueve el cursor";
}
