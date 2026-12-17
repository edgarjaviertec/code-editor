cmake_minimum_required(VERSION 3.22)
project(code_editor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(EDITOR_UI "none" CACHE STRING "Interfaz a compilar")
if(NOT EDITOR_UI STREQUAL "none")
    message(FATAL_ERROR "EDITOR_UI=${EDITOR_UI} todavía no está implementada; usa -DEDITOR_UI=none")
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

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
