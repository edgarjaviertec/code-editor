# Observado con Swift 5.7.2 y CMake 4.5: con «-num-threads» mayor que 0, swiftc falla con
# «if any output files are specified, they all must be». Debe fijarse antes de activar Swift.
set(CMAKE_Swift_NUM_THREADS 0)
# Swift solo se activa para este destino.
enable_language(Swift)

set(bridging_header "${CMAKE_CURRENT_SOURCE_DIR}/bridge/Bridging-Header.h")

# Recursos del paquete: el icono (assets/icon), la licencia propia y los avisos de terceros, entre ellos el de PCRE2,
# que va enlazado estáticamente.
set(icon_file "${PROJECT_SOURCE_DIR}/assets/icon/AppIcon.icns")
set(notices_file "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md")
set(license_file "${PROJECT_SOURCE_DIR}/LICENSE")

add_executable(code_editor_mac MACOSX_BUNDLE
    swift/main.swift
    swift/Localized.swift
    swift/AppDelegate.swift
    swift/Engine.swift
    swift/FileActions.swift
    swift/FilePalette.swift
    swift/ServerPalette.swift
    swift/RemoteSessions.swift
    swift/ContentSearch.swift
    swift/ContentFilters.swift
    swift/FieldError.swift
    swift/Controls.swift
    swift/ContentPreview.swift
    swift/SurroundField.swift
    swift/Servers.swift
    swift/ServersWindow.swift
    swift/RowMap.swift
    swift/ViewLine.swift
    swift/FindBar.swift
    swift/EditorTheme.swift
    swift/LineGutter.swift
    swift/StatusBar.swift
    swift/MainWindow.swift
    swift/ProjectSidebar.swift
    swift/RemoteEdits.swift
    swift/RemoteTransfers.swift
    swift/RemoteOperations.swift
    swift/TransferViews.swift
    swift/PathBar.swift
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
# Observado con CMake 4.5 y Ninja: en un destino Swift, MACOSX_PACKAGE_LOCATION no copia nada.
add_custom_command(TARGET code_editor_mac POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:code_editor_mac>/Resources"
    COMMAND "${CMAKE_COMMAND}" -E copy "${icon_file}" "${notices_file}" "${license_file}"
        "$<TARGET_BUNDLE_CONTENT_DIR:code_editor_mac>/Resources"
    VERBATIM
)
set(languages en es)
foreach(language ${languages})
    set(lproj "${CMAKE_CURRENT_SOURCE_DIR}/resources/${language}.lproj")
    add_custom_command(TARGET code_editor_mac POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${lproj}"
            "$<TARGET_BUNDLE_CONTENT_DIR:code_editor_mac>/Resources/${language}.lproj"
        VERBATIM
    )
    # La copia va detrás del enlazado: sin esta dependencia, cambiar solo un texto no la repite.
    set_property(TARGET code_editor_mac APPEND PROPERTY LINK_DEPENDS
        "${lproj}/Localizable.strings" "${lproj}/InfoPlist.strings")
endforeach()
target_compile_options(code_editor_mac PRIVATE
    "SHELL:-import-objc-header \"${bridging_header}\"")
# c++ es el runtime que necesitan las bibliotecas del motor.
target_link_libraries(code_editor_mac PRIVATE editor_c_api editor_remote_c_api c++)
