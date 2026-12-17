add_library(editor_core STATIC
    src/TextBuffer.cpp
    src/Unicode.cpp
)
target_include_directories(editor_core PUBLIC include)
target_compile_features(editor_core PUBLIC cxx_std_20)
