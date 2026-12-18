# La búsqueda del toolkit queda aquí para que el motor no dependa de él.
find_package(CutefishToolkit REQUIRED)

add_executable(code_editor_linux
    src/main.cpp
    src/FileActions.cpp
    src/FilePalette.cpp
    src/FindBar.cpp
    src/LineGutter.cpp
    src/StatusBar.cpp
    src/MainWindow.cpp
    src/ProjectSidebar.cpp
    src/CodeCanvas.cpp
    src/CodeLayout.cpp
    src/EditorTheme.cpp
)
set_target_properties(code_editor_linux PROPERTIES OUTPUT_NAME "${EDITOR_EXECUTABLE}")
target_compile_definitions(code_editor_linux PRIVATE
    EDITOR_DISPLAY_NAME="${EDITOR_DISPLAY_NAME}"
    EDITOR_EXECUTABLE="${EDITOR_EXECUTABLE}"
)
target_link_libraries(code_editor_linux PRIVATE editor_core Cutefish::Toolkit)
