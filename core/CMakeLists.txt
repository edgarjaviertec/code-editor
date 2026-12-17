add_library(editor_core STATIC
    src/Document.cpp
    src/EditBatch.cpp
    src/EditorEngine.cpp
    src/FileIO.cpp
    src/TabModel.cpp
    src/TextBuffer.cpp
    src/UndoStack.cpp
    src/Unicode.cpp
)
target_include_directories(editor_core PUBLIC include)
target_compile_features(editor_core PUBLIC cxx_std_20)
target_include_directories(editor_core PUBLIC "${PROJECT_BINARY_DIR}/generated")
add_dependencies(editor_core editor_version)
