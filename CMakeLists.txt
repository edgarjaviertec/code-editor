cmake_minimum_required(VERSION 3.22)
# Debe fijarse antes de project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "macOS mínimo")
project(code_editor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(EDITOR_UI "auto" CACHE STRING "Interfaz: auto, none, appkit o cutefish")
option(EDITOR_BUILD_BRIDGE "Compilar la API C aunque la interfaz no la use" OFF)
option(EDITOR_BUILD_REMOTE "Compilar el transporte SFTP, FTPS y FTP" OFF)
set(ui "${EDITOR_UI}")
if(ui STREQUAL "auto")
    if(APPLE)
        set(ui appkit)
    else()
        set(ui cutefish)
    endif()
endif()
if(NOT ui MATCHES "^(none|appkit|cutefish)$")
    message(FATAL_ERROR "EDITOR_UI=${EDITOR_UI} no es válido")
elseif(ui STREQUAL "appkit" AND NOT APPLE)
    message(FATAL_ERROR "La interfaz AppKit solo se compila en macOS")
endif()

# Las interfaces llevan el transporte; la opción queda para compilarlo sin ellas.
if(NOT ui STREQUAL "none")
    set(EDITOR_BUILD_REMOTE ON)
endif()

include(cmake/Product.cmake)

# Sin salida declarada, se ejecuta en cada compilación.
add_custom_target(editor_version ALL
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DBINARY_DIR=${PROJECT_BINARY_DIR}"
        -P "${PROJECT_SOURCE_DIR}/cmake/Version.cmake"
    BYPRODUCTS
        "${PROJECT_BINARY_DIR}/generated/editor/Version.hpp"
        "${PROJECT_BINARY_DIR}/generated/version.cmake"
    VERBATIM
)

add_subdirectory(core)
if(EDITOR_BUILD_REMOTE)
    add_subdirectory(net)
endif()
if(EDITOR_BUILD_BRIDGE OR ui STREQUAL "appkit")
    enable_language(C)
    add_subdirectory(bridge)
endif()
if(ui STREQUAL "appkit")
    add_subdirectory(ui-macos)
elseif(ui STREQUAL "cutefish")
    add_subdirectory(ui-cutefish)
endif()

include(cmake/Package.cmake)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
