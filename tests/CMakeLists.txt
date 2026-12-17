# Usa el GoogleTest del sistema; si no hay, descarga una revisión fija en build/.
find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    set(INSTALL_GTEST OFF)
    set(BUILD_GMOCK OFF)
    FetchContent_Declare(googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.14.0
        GIT_SHALLOW ON
    )
    FetchContent_MakeAvailable(googletest)
endif()

add_executable(editor_tests TextBufferTest.cpp)
target_link_libraries(editor_tests PRIVATE editor_core GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(editor_tests)

add_test(NAME VersionTest
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/version-test"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/VersionTest.cmake"
)
