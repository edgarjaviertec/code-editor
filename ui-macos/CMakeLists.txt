# Observado con Swift 5.7.2 y CMake 4.5: con «-num-threads» mayor que 0, swiftc falla con
# «if any output files are specified, they all must be». Debe fijarse antes de activar Swift.
set(CMAKE_Swift_NUM_THREADS 0)
# Swift solo se activa para este destino.
enable_language(Swift)

set(bridging_header "${CMAKE_CURRENT_SOURCE_DIR}/bridge/Bridging-Header.h")

add_executable(code_editor_mac MACOSX_BUNDLE
    swift/main.swift
    swift/AppDelegate.swift
    swift/Engine.swift
    swift/FileActions.swift
    swift/FilePalette.swift
    swift/FindBar.swift
    swift/EditorTheme.swift
    swift/LineGutter.swift
    swift/StatusBar.swift
    swift/MainWindow.swift
    swift/ProjectSidebar.swift
    swift/Workspace.swift
    swift/TextLayout.swift
    swift/CodeCanvasView.swift
)
set_target_properties(code_editor_mac PROPERTIES
    OUTPUT_NAME "${EDITOR_DISPLAY_NAME}"
    Swift_MODULE_NAME code_editor_mac
    Swift_LANGUAGE_VERSION 5
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist.in"
)
target_compile_options(code_editor_mac PRIVATE
    "SHELL:-import-objc-header \"${bridging_header}\"")
# c++ es el runtime que necesitan las bibliotecas del motor.
target_link_libraries(code_editor_mac PRIVATE editor_c_api c++)
