# Prueba cmake/Version.cmake con repositorios temporales dentro de WORK_DIR.
#   cmake -DSOURCE_DIR=… -DWORK_DIR=… -DGENERATOR=… -P tests/VersionTest.cmake
cmake_minimum_required(VERSION 3.22)
find_program(GIT git REQUIRED)

# La configuración del usuario (firmas, hooks) no debe afectar a la prueba.
set(ENV{GIT_CONFIG_GLOBAL} /dev/null)
set(ENV{GIT_CONFIG_NOSYSTEM} 1)
foreach(role AUTHOR COMMITTER)
    set(ENV{GIT_${role}_NAME} test)
    set(ENV{GIT_${role}_EMAIL} test@example.invalid)
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
set(repo "${WORK_DIR}/repo")
set(out "${WORK_DIR}/out")
file(MAKE_DIRECTORY "${repo}")

function(run)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${repo}"
        RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Falló ${ARGN}:\n${output}")
    endif()
endfunction()

# Sin un mensaje distinto, dos commits vacíos del mismo segundo serían el mismo.
function(commit)
    string(RANDOM LENGTH 12 message)
    run("${GIT}" commit -q --allow-empty -m "${message}")
endfunction()

# Argumentos opcionales: fuentes y definiciones extra para el script.
function(version source)
    file(REMOVE_RECURSE "${out}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${source}" "-DBINARY_DIR=${out}" ${ARGN}
                -P "${SOURCE_DIR}/cmake/Version.cmake"
        RESULT_VARIABLE code OUTPUT_QUIET ERROR_VARIABLE error)
    set(code ${code} PARENT_SCOPE)
    set(error "${error}" PARENT_SCOPE)
    if(code EQUAL 0)
        include("${out}/generated/version.cmake")
        foreach(name DISPLAY NUMERIC BUILD DEBIAN OFFICIAL)
            set(${name} "${EDITOR_VERSION_${name}}" PARENT_SCOPE)
        endforeach()
    endif()
endfunction()

function(expect label)
    set(actual "${DISPLAY} ${NUMERIC} ${BUILD} ${DEBIAN} ${OFFICIAL}")
    string(JOIN " " wanted ${ARGN})
    if(NOT code EQUAL 0 OR NOT actual STREQUAL wanted)
        message(FATAL_ERROR "${label}: se esperaba «${wanted}» y salió «${actual}»\n${error}")
    endif()
    message(STATUS "${label}: ${actual}")
endfunction()

set(fallback 0.1.0-dev.0+local 0.1.0 1 0.1.0~dev.0+local FALSE)

run("${GIT}" init -q -b main)
version("${repo}")
expect("sin commits" ${fallback})

commit()
commit()
version("${repo}")
expect("sin etiquetas" 0.1.0-dev.2 0.1.0 2 0.1.0~dev.2 FALSE)

version("${repo}" "-DEDITOR_GIT=")
expect("Git ausente" ${fallback})

file(MAKE_DIRECTORY "${repo}/copia")
version("${repo}/copia")
expect("carpeta que no es la raíz" ${fallback})

run("${GIT}" tag v0.1.0)
version("${repo}")
expect("etiqueta exacta" 0.1.0 0.1.0 2 0.1.0 TRUE)

commit()
commit()
version("${repo}")
expect("dos commits después" 0.1.1-dev.2 0.1.1 4 0.1.1~dev.2 FALSE)

run("${GIT}" tag v9.0.0-rc1)
run("${GIT}" tag v9.0)
run("${GIT}" tag v09.0.0)
version("${repo}")
expect("etiquetas inválidas" 0.1.1-dev.2 0.1.1 4 0.1.1~dev.2 FALSE)

# La etiqueta de una rama fusionada no está en la cadena de primer padre.
run("${GIT}" checkout -q -b rama)
commit()
run("${GIT}" tag v5.0.0)
run("${GIT}" checkout -q main)
commit()
run("${GIT}" merge -q --no-ff rama -m fusion)
version("${repo}")
expect("rama fusionada" 0.1.1-dev.4 0.1.1 6 0.1.1~dev.4 FALSE)

run("${GIT}" tag -a v0.2.0 -m anotada)
version("${repo}")
expect("etiqueta anotada" 0.2.0 0.2.0 6 0.2.0 TRUE)
version("${repo}")
expect("mismo commit, misma versión" 0.2.0 0.2.0 6 0.2.0 TRUE)

file(WRITE "${repo}/cambio.txt" x)
version("${repo}")
expect("cambios locales" 0.2.0+local 0.2.0 6 0.2.0+local FALSE)
file(REMOVE "${repo}/cambio.txt")

run("${GIT}" clone -q --depth 1 "file://${repo}" "${WORK_DIR}/superficial")
version("${WORK_DIR}/superficial")
expect("clon superficial" ${fallback})

run("${GIT}" tag v0.3.0)
version("${repo}")
if(code EQUAL 0 OR NOT error MATCHES "varias versiones")
    message(FATAL_ERROR "Dos etiquetas en un commit deben fallar:\n${error}")
endif()
message(STATUS "dos etiquetas en un commit: error esperado")

# Etiquetar sin volver a configurar debe cambiar la siguiente compilación.
set(repo "${WORK_DIR}/proyecto")
file(MAKE_DIRECTORY "${repo}")
file(COPY "${SOURCE_DIR}/CMakeLists.txt" "${SOURCE_DIR}/cmake" "${SOURCE_DIR}/core"
    DESTINATION "${repo}")
file(APPEND "${repo}/CMakeLists.txt" [[
add_executable(show show.cpp)
target_link_libraries(show PRIVATE editor_core)
]])
file(WRITE "${repo}/show.cpp" [[
#include "editor/Version.hpp"
#include <cstdio>
int main() { std::puts(editor::version::display()); }
]])
file(WRITE "${repo}/.gitignore" "/build/\n")
run("${GIT}" init -q -b main)
run("${GIT}" add -A)
commit()

function(built expected)
    run("${CMAKE_COMMAND}" --build build --target show)
    execute_process(COMMAND "${repo}/build/show" OUTPUT_VARIABLE output
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT output STREQUAL expected)
        message(FATAL_ERROR "La aplicación muestra «${output}», no «${expected}»")
    endif()
    message(STATUS "compilación: ${output}")
endfunction()

run("${CMAKE_COMMAND}" -S . -B build -G "${GENERATOR}" -DBUILD_TESTING=OFF -DEDITOR_UI=none)
built(0.1.0-dev.1)
run("${GIT}" tag v1.0.0)
built(1.0.0)
