# Empaquetado. Tiene dos usos:
#  - incluido desde CMakeLists.txt: define el objetivo `editor_package` y la configuración de CPack;
#  - en modo script, lo que ejecuta ese objetivo en cada llamada:
#      cmake -DSOURCE_DIR=… -DBINARY_DIR=… -DEDITOR_UI=appkit|cutefish … -P cmake/Package.cmake
#    La versión se lee aquí, de generated/version.cmake, y no al configurar: Git puede haber
#    cambiado desde entonces.
#
# Entrega local: no firma, no notariza ni publica nada, y no necesita credenciales. Un paquete que
# no se pidió como oficial lleva «+local» en la versión.
if(NOT CMAKE_SCRIPT_MODE_FILE)
    # ---- Configuración ----
    set(EDITOR_PACKAGE_OFFICIAL OFF CACHE BOOL
        "Exigir los requisitos de una versión oficial: etiqueta exacta, árbol limpio e identificador propio")
    # Se rechaza el valor por omisión en un paquete oficial. No se toma de Git para no copiar a un
    # archivo distribuible los datos personales de quien lo compila.
    set(EDITOR_PACKAGE_MAINTAINER "Code Editor <sin-contacto@invalid>" CACHE STRING
        "Campo Maintainer del paquete DEB")

    if(ui STREQUAL "cutefish")
        set(CPACK_GENERATOR DEB)
        set(CPACK_PACKAGE_NAME "${EDITOR_EXECUTABLE}")
        set(CPACK_PACKAGE_VERSION "${EDITOR_INITIAL_VERSION}") # se sustituye al empaquetar
        set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Code editor with a shared C++ engine")
        set(CPACK_PACKAGE_CONTACT "${EDITOR_PACKAGE_MAINTAINER}")
        set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
        set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${EDITOR_PACKAGE_MAINTAINER}")
        set(CPACK_DEBIAN_PACKAGE_SECTION editors)
        set(CPACK_DEBIAN_PACKAGE_PRIORITY optional)
        set(CPACK_STRIP_FILES ON)
        # Sin esto, las carpetas heredan el umask de quien compila (775 con umask 002).
        set(CPACK_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
            OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
        # Las dependencias se calculan al empaquetar con dpkg-shlibdeps (ver más abajo) y no con
        # CPACK_DEBIAN_PACKAGE_SHLIBDEPS, que exige la utilidad «file», ausente en Devuan.
        set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
        include(CPack)
    endif()

    set(package_inputs
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DBINARY_DIR=${PROJECT_BINARY_DIR}"
        "-DEDITOR_UI=${ui}"
        "-DEDITOR_PACKAGE_OFFICIAL=${EDITOR_PACKAGE_OFFICIAL}"
        "-DEDITOR_PACKAGE_MAINTAINER=${EDITOR_PACKAGE_MAINTAINER}")
    if(ui STREQUAL "appkit")
        set(app_target code_editor_mac)
        list(APPEND package_inputs "-DEDITOR_APP=$<TARGET_BUNDLE_DIR:code_editor_mac>")
    else()
        set(app_target code_editor_linux)
    endif()
    if(ui STREQUAL "appkit" OR ui STREQUAL "cutefish")
        add_custom_target(editor_package
            COMMAND "${CMAKE_COMMAND}" ${package_inputs} -P "${CMAKE_CURRENT_LIST_FILE}"
            COMMENT "Empaquetando ${EDITOR_DISPLAY_NAME}"
            VERBATIM
        )
        add_dependencies(editor_package editor_version ${app_target})
    endif()
    return()
endif()

# ---- Ejecución ----
# Aquí y no arriba: incluido desde CMakeLists.txt, restablecería las políticas del proyecto.
cmake_minimum_required(VERSION 3.22)
include("${CMAKE_CURRENT_LIST_DIR}/Product.cmake")
include("${BINARY_DIR}/generated/version.cmake")

# Una versión oficial exige todo lo que sigue. Se reúnen todos los motivos para decirlos juntos.
set(official_package FALSE)
if(EDITOR_PACKAGE_OFFICIAL)
    set(problems "")
    if(NOT EDITOR_VERSION_OFFICIAL)
        list(APPEND problems
            "la versión «${EDITOR_VERSION_DISPLAY}» no es oficial: hace falta una etiqueta vM.m.p exacta en HEAD, árbol limpio e historial completo")
    endif()
    if(EDITOR_IDENTIFIER MATCHES "^com\\.example\\.")
        list(APPEND problems "el identificador «${EDITOR_IDENTIFIER}» es provisional")
    endif()
    if(EDITOR_UI STREQUAL "cutefish" AND EDITOR_PACKAGE_MAINTAINER MATCHES "@invalid>")
        list(APPEND problems "falta EDITOR_PACKAGE_MAINTAINER")
    endif()
    if(problems)
        list(JOIN problems "\n  - " listed)
        message(FATAL_ERROR "No se puede empaquetar como oficial:\n  - ${listed}")
    endif()
    set(official_package TRUE)
endif()

# Lo que no se pidió como oficial queda marcado, aunque la compilación salga de una etiqueta.
set(display "${EDITOR_VERSION_DISPLAY}")
set(debian "${EDITOR_VERSION_DEBIAN}")
if(NOT official_package)
    if(NOT display MATCHES "\\+local$")
        string(APPEND display "+local")
    endif()
    if(NOT debian MATCHES "\\+local$")
        string(APPEND debian "+local")
    endif()
endif()
set(base_name "${EDITOR_EXECUTABLE}-${display}")
message(STATUS "Paquete ${base_name}, oficial: ${official_package}")
if(EDITOR_PACKAGE_CHECK_ONLY)
    # Lo usa tests/PackageTest.cmake para probar estas reglas sin compilar nada.
    message(STATUS "nombre=${base_name} debian=${debian}")
    return()
endif()

set(output_dir "${BINARY_DIR}/package")
file(MAKE_DIRECTORY "${output_dir}")

if(EDITOR_UI STREQUAL "appkit")
    if(NOT EDITOR_APP OR NOT IS_DIRECTORY "${EDITOR_APP}")
        message(FATAL_ERROR "No existe la aplicación compilada: «${EDITOR_APP}»")
    endif()
    set(stage "${output_dir}/stage")
    file(REMOVE_RECURSE "${stage}")
    file(MAKE_DIRECTORY "${stage}")
    # ditto conserva atributos y enlaces del paquete; file(COPY) no.
    get_filename_component(app_name "${EDITOR_APP}" NAME)
    execute_process(COMMAND ditto "${EDITOR_APP}" "${stage}/${app_name}" RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "ditto no pudo copiar la aplicación (código ${code})")
    endif()

    # El plist definitivo se completa aquí, con la versión de este momento. Debe quedar listo antes
    # de firmar: cualquier cambio posterior invalidaría la firma.
    set(plist "${stage}/${app_name}/Contents/Info.plist")
    function(set_plist key value)
        execute_process(COMMAND plutil -replace "${key}" -string "${value}" "${plist}"
            RESULT_VARIABLE code ERROR_VARIABLE error)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "plutil no pudo escribir ${key}: ${error}")
        endif()
    endfunction()
    set_plist(CFBundleShortVersionString "${EDITOR_VERSION_NUMERIC}")
    set_plist(CFBundleVersion "${EDITOR_VERSION_BUILD}")

    # Una app que enlaza una biblioteca fuera del sistema no arranca en otro Mac.
    file(GLOB executables "${stage}/${app_name}/Contents/MacOS/*")
    foreach(executable IN LISTS executables)
        execute_process(COMMAND otool -L "${executable}" OUTPUT_VARIABLE linked RESULT_VARIABLE code)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "otool -L falló sobre ${executable}")
        endif()
        string(REPLACE "\n" ";" lines "${linked}")
        list(POP_FRONT lines)
        foreach(line IN LISTS lines)
            string(STRIP "${line}" line)
            if(NOT line)
                continue()
            endif()
            string(REGEX REPLACE " \\(.*$" "" path "${line}")
            if(NOT path MATCHES "^(/usr/lib/|/System/Library/)")
                message(FATAL_ERROR "${executable} enlaza ${path}, que no es del sistema")
            endif()
        endforeach()
    endforeach()

    set(archive "${output_dir}/${base_name}-macos.zip")
    file(REMOVE "${archive}")
    execute_process(COMMAND ditto -c -k --sequesterRsrc --keepParent "${stage}/${app_name}" "${archive}"
        RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "ditto no pudo crear ${archive} (código ${code})")
    endif()
    file(REMOVE_RECURSE "${stage}")
    message(STATUS "Creado ${archive}")
else()
    find_program(cpack cpack REQUIRED)
    # Los DEB antiguos se quitan para que «package/» solo tenga el de ahora.
    file(GLOB old "${output_dir}/${EDITOR_EXECUTABLE}_*.deb")
    if(old)
        file(REMOVE ${old})
    endif()

    # Dependencias: las bibliotecas que enlaza el ejecutable, con el paquete que las provee en este
    # sistema. cutefish-toolkit sale de su fichero shlibs, no de un nombre escrito a mano. Sin
    # dpkg-shlibdeps se prefiere fallar a publicar un paquete sin dependencias.
    find_program(shlibdeps dpkg-shlibdeps)
    if(NOT shlibdeps)
        message(FATAL_ERROR "Falta dpkg-shlibdeps (paquete dpkg-dev): sin él no se pueden calcular las dependencias")
    endif()
    set(scratch "${output_dir}/shlibdeps")
    file(REMOVE_RECURSE "${scratch}")
    file(MAKE_DIRECTORY "${scratch}/debian")
    # Basta una ficha mínima: dpkg-shlibdeps solo exige que exista debian/control.
    file(WRITE "${scratch}/debian/control" "Source: ${EDITOR_EXECUTABLE}\n\nPackage: ${EDITOR_EXECUTABLE}\nArchitecture: any\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=C "${shlibdeps}" -O
            "-e${BINARY_DIR}/ui-cutefish/${EDITOR_EXECUTABLE}"
        WORKING_DIRECTORY "${scratch}"
        OUTPUT_VARIABLE deps RESULT_VARIABLE code ERROR_VARIABLE error)
    file(REMOVE_RECURSE "${scratch}")
    if(NOT code EQUAL 0 OR NOT deps MATCHES "^shlibs:Depends=([^\n]+)")
        message(FATAL_ERROR "dpkg-shlibdeps no dio dependencias (código ${code}): ${error}")
    endif()
    set(depends "${CMAKE_MATCH_1}")
    # «fusermount3», que dpkg-shlibdeps no ve porque se ejecuta y no se enlaza.
    string(APPEND depends ", fuse3")
    message(STATUS "Depends: ${depends}")

    execute_process(
        COMMAND "${cpack}" -G DEB --config "${BINARY_DIR}/CPackConfig.cmake" -B "${output_dir}"
            -D "CPACK_PACKAGE_VERSION=${debian}"
            -D "CPACK_DEBIAN_PACKAGE_DEPENDS=${depends}"
        RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "cpack falló (código ${code})")
    endif()
    file(GLOB made "${output_dir}/${EDITOR_EXECUTABLE}_*.deb")
    message(STATUS "Creado ${made}")
endif()
