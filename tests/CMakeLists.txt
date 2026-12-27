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

add_executable(editor_tests CountJobTest.cpp DocumentTest.cpp EmmetTest.cpp FileIndexTest.cpp FileIOTest.cpp FileSearchTest.cpp IndentationTest.cpp MultiCursorTest.cpp SearchTest.cpp SyntaxTest.cpp TabModelTest.cpp TextBufferTest.cpp TextCodecTest.cpp WorkspaceTest.cpp)
target_link_libraries(editor_tests PRIVATE editor_core GTest::gtest_main)

# La paridad entre la API C y la C++ solo se prueba con el puente habilitado.
if(TARGET editor_c_api)
    target_sources(editor_tests PRIVATE AcceptanceTest.cpp)
    target_link_libraries(editor_tests PRIVATE editor_c_api)
endif()

include(GoogleTest)
gtest_discover_tests(editor_tests)

add_executable(count_allocation_test CountAllocationTest.cpp)
target_link_libraries(count_allocation_test PRIVATE editor_core GTest::gtest_main)
gtest_discover_tests(count_allocation_test)

add_test(NAME VersionTest
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/version-test"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/VersionTest.cmake"
)

# Mediciones de rendimiento (fase 19). Se ejecutan a mano en Release: performance_test [--out archivo.md].
# CTest solo comprueba con --quick que el programa funciona.
add_executable(performance_test PerformanceTest.cpp)
target_link_libraries(performance_test PRIVATE editor_core)
target_include_directories(performance_test PRIVATE "${PROJECT_BINARY_DIR}/generated")
add_dependencies(performance_test editor_version)
if(TARGET editor_c_api)
    target_link_libraries(performance_test PRIVATE editor_c_api)
    target_compile_definitions(performance_test PRIVATE EDITOR_HAVE_C_API)
endif()
add_test(NAME PerformanceSmoke COMMAND performance_test --quick)

add_test(NAME PackageTest
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/package-test"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/PackageTest.cmake"
)

if(TARGET editor_c_api)
    add_executable(bridge_test BridgeTest.c)
    target_link_libraries(bridge_test PRIVATE editor_c_api)
    # La biblioteca es C++: hace falta su enlazador.
    set_target_properties(bridge_test PROPERTIES LINKER_LANGUAGE CXX)
    add_test(NAME BridgeTest COMMAND bridge_test)
endif()

if(TARGET code_editor_linux)
    # Los objetivos importados solo se ven en el directorio que los busca.
    find_package(CutefishToolkit REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3)
    set(ui_dir "${PROJECT_SOURCE_DIR}/ui-cutefish/src")
    add_executable(cutefish_test CutefishTest.cpp DragOutTest.cpp
        "${ui_dir}/FileActions.cpp" "${ui_dir}/RemoteEdits.cpp" "${ui_dir}/RemoteTransfers.cpp" "${ui_dir}/RemoteOperations.cpp" "${ui_dir}/DragOut.cpp" "${ui_dir}/TransferView.cpp" "${ui_dir}/PathBar.cpp" "${ui_dir}/MainWindow.cpp" "${ui_dir}/CodeCanvas.cpp"
        "${ui_dir}/CodeLayout.cpp" "${ui_dir}/EditorTheme.cpp" "${ui_dir}/LineGutter.cpp" "${ui_dir}/StatusBar.cpp" "${ui_dir}/FindBar.cpp" "${ui_dir}/FieldError.cpp" "${ui_dir}/SearchArea.cpp" "${ui_dir}/FilePalette.cpp" "${ui_dir}/ContentSearch.cpp" "${ui_dir}/ContentFilters.cpp" "${ui_dir}/ContentPreview.cpp" "${ui_dir}/SurroundField.cpp" "${ui_dir}/ServersDialog.cpp" "${ui_dir}/ServerPalette.cpp" "${ui_dir}/ProjectSidebar.cpp")
    target_include_directories(cutefish_test PRIVATE "${ui_dir}")
    target_compile_definitions(cutefish_test PRIVATE
        EDITOR_DISPLAY_NAME="${EDITOR_DISPLAY_NAME}"
        EDITOR_EXECUTABLE="${EDITOR_EXECUTABLE}")
    target_link_libraries(cutefish_test PRIVATE editor_core Cutefish::Toolkit GTest::gtest_main editor_remote PkgConfig::FUSE3)
    gtest_discover_tests(cutefish_test)
endif()

if(TARGET code_editor_mac)
    # Igual que en ui-macos: con hilos, Swift 5.7.2 no compila.
    set(CMAKE_Swift_NUM_THREADS 0)
    enable_language(Swift)
    set(ui_dir "${PROJECT_SOURCE_DIR}/ui-macos/swift")
    add_executable(mac_text_test MacTextTests.swift
        "${ui_dir}/Localized.swift" "${ui_dir}/CodeCanvasView.swift" "${ui_dir}/Engine.swift" "${ui_dir}/TextLayout.swift"
        "${ui_dir}/FindBar.swift" "${ui_dir}/EditorTheme.swift" "${ui_dir}/LineGutter.swift" "${ui_dir}/StatusBar.swift" "${ui_dir}/FilePalette.swift" "${ui_dir}/ContentSearch.swift" "${ui_dir}/ContentFilters.swift" "${ui_dir}/FieldError.swift" "${ui_dir}/Controls.swift" "${ui_dir}/ContentPreview.swift" "${ui_dir}/SurroundField.swift" "${ui_dir}/RowMap.swift" "${ui_dir}/ViewLine.swift" "${ui_dir}/ProjectSidebar.swift" "${ui_dir}/Workspace.swift" "${ui_dir}/Servers.swift" "${ui_dir}/TransferViews.swift")
    target_compile_options(mac_text_test PRIVATE -parse-as-library
        "SHELL:-import-objc-header \"${PROJECT_SOURCE_DIR}/ui-macos/bridge/Bridging-Header.h\"")
    set_target_properties(mac_text_test PROPERTIES Swift_LANGUAGE_VERSION 5)
    target_link_libraries(mac_text_test PRIVATE editor_c_api editor_remote_c_api c++)
    add_test(NAME MacTextTest COMMAND mac_text_test)
endif()

if(TARGET editor_remote)
    add_executable(remote_test RemoteTest.cpp)
    target_include_directories(remote_test PRIVATE "${PROJECT_SOURCE_DIR}/net/src")
    target_link_libraries(remote_test PRIVATE editor_remote GTest::gtest_main)
    gtest_discover_tests(remote_test)
endif()

if(TARGET editor_remote_c_api)
    add_executable(remote_bridge_test RemoteBridgeTest.cpp)
    target_link_libraries(remote_bridge_test PRIVATE editor_remote_c_api GTest::gtest_main)
    gtest_discover_tests(remote_bridge_test)
endif()
