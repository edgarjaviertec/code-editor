find_package(CURL REQUIRED)
# En Mac se enlazan estáticas desde CMAKE_PREFIX_PATH; en Linux son las del sistema.
if(APPLE)
    set(OPENSSL_USE_STATIC_LIBS ON)
endif()
find_package(OpenSSL REQUIRED)
find_path(LIBSSH2_INCLUDE_DIR NAMES libssh2.h REQUIRED)
find_library(LIBSSH2_LIBRARY NAMES ssh2 REQUIRED)
find_package(Threads REQUIRED)

add_library(editor_remote STATIC
    src/Ftp.cpp
    src/Profiles.cpp
    src/Remote.cpp
    src/RemoteTree.cpp src/RemoteFile.cpp src/RemoteOperation.cpp
    src/RemoteTransfer.cpp
    src/Sftp.cpp
)
target_include_directories(editor_remote PUBLIC include PRIVATE "${LIBSSH2_INCLUDE_DIR}")
target_compile_features(editor_remote PUBLIC cxx_std_20)
target_link_libraries(editor_remote PRIVATE CURL::libcurl "${LIBSSH2_LIBRARY}" OpenSSL::Crypto Threads::Threads)
