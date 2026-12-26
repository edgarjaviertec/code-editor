# La búsqueda del toolkit queda aquí para que el motor no dependa de él.
find_package(CutefishToolkit REQUIRED)
find_package(PkgConfig REQUIRED)
# La carpeta virtual del arrastre hacia fuera.
pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3)

add_executable(code_editor_linux
    src/main.cpp
    src/FileActions.cpp
    src/RemoteEdits.cpp
    src/RemoteTransfers.cpp
    src/RemoteOperations.cpp
    src/DragOut.cpp
    src/TransferView.cpp
    src/PathBar.cpp
    src/FilePalette.cpp
    src/ContentSearch.cpp
    src/ContentFilters.cpp
    src/ContentPreview.cpp
    src/SurroundField.cpp
    src/ServersDialog.cpp
    src/ServerPalette.cpp
    src/FindBar.cpp
    src/FieldError.cpp
    src/SearchArea.cpp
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
target_link_libraries(code_editor_linux PRIVATE editor_core editor_remote Cutefish::Toolkit PkgConfig::FUSE3)

# Instalación (también la usa CPack, ver cmake/Package.cmake). El nombre del ejecutable, el del
# escritorio y el del icono salen de Product.cmake para que un cambio de nombre no toque nada más.
include(GNUInstallDirs)
# Va detrás de GNUInstallDirs: sin CMAKE_INSTALL_LOCALEDIR los catálogos se instalarían en «/es».
# El dominio es el nombre del ejecutable, el mismo que registra main.cpp. El toolkit busca los
# catálogos en su propio directorio de idiomas, así que sin instalar la app sale en inglés.
cutefish_add_translations(${EDITOR_EXECUTABLE} SOURCES src)
configure_file(packaging/code-editor.desktop.in
    "${CMAKE_CURRENT_BINARY_DIR}/${EDITOR_EXECUTABLE}.desktop" @ONLY)
install(TARGETS code_editor_linux RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${EDITOR_EXECUTABLE}.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
# Los archivos del icono se llaman code-editor.*; se renombran si cambia el producto.
foreach(size 16 24 32 48 64 128 256 512)
    install(FILES "${PROJECT_SOURCE_DIR}/assets/icon/hicolor/${size}x${size}/apps/code-editor.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
        RENAME "${EDITOR_EXECUTABLE}.png")
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/assets/icon/hicolor/scalable/apps/code-editor.svg"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    RENAME "${EDITOR_EXECUTABLE}.svg")
# CMAKE_INSTALL_DOCDIR usaría el nombre del proyecto (code_editor); Debian espera el del paquete.
install(FILES "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/${EDITOR_EXECUTABLE}")
# Debian busca la licencia del paquete en este nombre exacto.
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/${EDITOR_EXECUTABLE}" RENAME copyright)

