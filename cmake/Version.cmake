# Calcula la versión desde Git. Se ejecuta en modo script en cada compilación:
#   cmake -DSOURCE_DIR=… -DBINARY_DIR=… -P cmake/Version.cmake
# Solo lee el repositorio; escribe en BINARY_DIR/generated.
cmake_minimum_required(VERSION 3.22)
include("${CMAKE_CURRENT_LIST_DIR}/Product.cmake")

if(NOT DEFINED EDITOR_GIT)
    find_program(EDITOR_GIT git)
endif()

# --no-optional-locks evita que «git status» reescriba el índice.
function(git result)
    execute_process(
        COMMAND "${EDITOR_GIT}" --no-optional-locks -C "${SOURCE_DIR}" ${ARGN}
        RESULT_VARIABLE code
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT code EQUAL 0)
        set(output "GIT-ERROR")
    endif()
    set(${result} "${output}" PARENT_SCOPE)
endfunction()

# Deja en «reason» por qué el historial no sirve, o vacío si sirve.
set(reason "Git no está disponible")
if(EDITOR_GIT)
    git(top rev-parse --show-toplevel)
    file(REAL_PATH "${SOURCE_DIR}" source)
    if(NOT top STREQUAL "GIT-ERROR")
        file(REAL_PATH "${top}" top)
    endif()
    # Exigir la raíz evita tomar la versión de un repositorio que contenga a este.
    if(NOT top STREQUAL source)
        set(reason "las fuentes no son un repositorio Git")
    else()
        git(shallow rev-parse --is-shallow-repository)
        git(commits rev-list --first-parent HEAD)
        if(NOT shallow STREQUAL "false")
            set(reason "el clon es superficial")
        elseif(commits STREQUAL "GIT-ERROR")
            set(reason "no hay commits")
        else()
            set(reason "")
        endif()
    endif()
endif()

set(official FALSE)
if(reason)
    message(WARNING "Versión local: ${reason}.")
    set(numeric "${EDITOR_INITIAL_VERSION}")
    set(display "${numeric}-dev.0+local")
    set(build 1)
else()
    string(REPLACE "\n" ";" commits "${commits}")
    list(LENGTH commits build)

    # Busca la etiqueta vM.m.p más cercana en la cadena de primer padre.
    # %(*objectname) es el commit de una etiqueta anotada.
    git(refs for-each-ref refs/tags "--format=%(refname:strip=2) %(objectname) %(*objectname)")
    string(REPLACE "\n" ";" refs "${refs}")
    set(number "(0|[1-9][0-9]*)")
    set(distance -1)
    set(tags "")
    foreach(ref IN LISTS refs)
        separate_arguments(fields UNIX_COMMAND "${ref}")
        list(GET fields 0 name)
        list(GET fields -1 commit)
        if(NOT name MATCHES "^v${number}\\.${number}\\.${number}$")
            continue()
        endif()
        list(FIND commits "${commit}" index)
        if(index EQUAL -1)
            continue()
        endif()
        if(distance EQUAL -1 OR index LESS distance)
            set(distance ${index})
            set(tags "${name}")
        elseif(index EQUAL distance)
            list(APPEND tags "${name}")
        endif()
    endforeach()

    list(LENGTH tags count)
    if(count GREATER 1)
        message(FATAL_ERROR "Hay varias versiones oficiales en el mismo commit: ${tags}")
    endif()

    if(distance EQUAL -1)
        set(numeric "${EDITOR_INITIAL_VERSION}")
        set(display "${numeric}-dev.${build}")
    else()
        string(SUBSTRING "${tags}" 1 -1 numeric)
        set(display "${numeric}")
        if(distance GREATER 0)
            string(REPLACE "." ";" parts "${numeric}")
            list(GET parts 0 major)
            list(GET parts 1 minor)
            list(GET parts 2 patch)
            math(EXPR patch "${patch} + 1")
            set(numeric "${major}.${minor}.${patch}")
            set(display "${numeric}-dev.${distance}")
        endif()
    endif()

    git(changes status --porcelain)
    if(NOT changes STREQUAL "")
        string(APPEND display "+local")
    elseif(distance EQUAL 0)
        set(official TRUE)
    endif()
endif()

# En Debian «~» ordena la preversión antes que la versión final.
string(REPLACE "-dev." "~dev." debian "${display}")

set(EDITOR_VERSION_DISPLAY "${display}")
set(EDITOR_VERSION_NUMERIC "${numeric}")
set(EDITOR_VERSION_BUILD "${build}")
set(EDITOR_VERSION_DEBIAN "${debian}")

# configure_file y file(CONFIGURE) solo reescriben si cambia el contenido.
configure_file("${CMAKE_CURRENT_LIST_DIR}/Version.hpp.in"
    "${BINARY_DIR}/generated/editor/Version.hpp" @ONLY)
file(CONFIGURE OUTPUT "${BINARY_DIR}/generated/version.cmake" @ONLY CONTENT
[[set(EDITOR_VERSION_DISPLAY "@display@")
set(EDITOR_VERSION_NUMERIC "@numeric@")
set(EDITOR_VERSION_BUILD "@build@")
set(EDITOR_VERSION_DEBIAN "@debian@")
set(EDITOR_VERSION_OFFICIAL @official@)
]])
