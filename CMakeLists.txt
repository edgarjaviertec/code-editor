cmake_minimum_required(VERSION 3.22)
project(code_editor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(EDITOR_UI "none" CACHE STRING "Interfaz a compilar")
if(NOT EDITOR_UI STREQUAL "none")
    message(FATAL_ERROR "EDITOR_UI=${EDITOR_UI} todavía no está implementada; usa -DEDITOR_UI=none")
endif()

add_subdirectory(core)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
