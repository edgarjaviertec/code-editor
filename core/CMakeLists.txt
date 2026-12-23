add_library(editor_core STATIC
    src/Document.cpp
    src/Emmet.cpp
    src/EditBatch.cpp
    src/EditorEngine.cpp
    src/FileIndex.cpp
    src/FileIO.cpp
    src/FileSearch.cpp
    src/FilePreview.cpp
    src/MatchingPair.cpp
    src/RegExp.cpp
    src/RowMap.cpp
    src/Folding.cpp
    src/Searcher.cpp
    src/Syntax.cpp
    src/TabModel.cpp
    src/TextCodec.cpp
    src/TextBuffer.cpp
    src/UndoStack.cpp
    src/Unicode.cpp
    src/Workspace.cpp
)
target_include_directories(editor_core PUBLIC include)
target_compile_features(editor_core PUBLIC cxx_std_20)
target_include_directories(editor_core PUBLIC "${PROJECT_BINARY_DIR}/generated")
add_dependencies(editor_core editor_version)

find_path(PCRE2_INCLUDE_DIR NAMES pcre2.h REQUIRED)
find_library(PCRE2_LIBRARY NAMES pcre2-8 REQUIRED)
target_include_directories(editor_core PRIVATE "${PCRE2_INCLUDE_DIR}")
target_link_libraries(editor_core PRIVATE "${PCRE2_LIBRARY}")

# macOS trae iconv aparte de libc; en glibc ya está en la biblioteca estándar.
if(APPLE)
    target_link_libraries(editor_core PRIVATE iconv)
endif()
