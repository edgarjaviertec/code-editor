add_library(editor_c_api STATIC src/editor_c_api.cpp)
target_include_directories(editor_c_api PUBLIC include)
target_link_libraries(editor_c_api PRIVATE editor_core)

if(TARGET editor_remote)
    add_library(editor_remote_c_api STATIC src/editor_remote_c_api.cpp)
    target_include_directories(editor_remote_c_api PUBLIC include)
    target_link_libraries(editor_remote_c_api PRIVATE editor_remote)
endif()
