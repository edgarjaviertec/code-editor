# Prueba las reglas de nombre y de versión oficial de cmake/Package.cmake sin compilar ni empaquetar
# nada: usa el modo EDITOR_PACKAGE_CHECK_ONLY con versiones inventadas.
#   cmake -DSOURCE_DIR=… -DWORK_DIR=… -P tests/PackageTest.cmake
cmake_minimum_required(VERSION 3.22)

file(REMOVE_RECURSE "${WORK_DIR}")

# Cada caso arma una copia de Package.cmake junto a un Product.cmake propio, porque Package.cmake
# lee el producto de su propia carpeta.
function(run_case case identifier executable version official_version debian official expect_ok)
    set(root "${WORK_DIR}/${case}")
    file(MAKE_DIRECTORY "${root}/cmake" "${root}/build/generated")
    file(COPY "${SOURCE_DIR}/cmake/Package.cmake" DESTINATION "${root}/cmake")
    file(WRITE "${root}/cmake/Product.cmake" "set(EDITOR_DISPLAY_NAME \"Prueba\")
set(EDITOR_EXECUTABLE \"${executable}\")
set(EDITOR_IDENTIFIER \"${identifier}\")
set(EDITOR_INITIAL_VERSION \"0.1.0\")
")
    file(WRITE "${root}/build/generated/version.cmake" "set(EDITOR_VERSION_DISPLAY \"${version}\")
set(EDITOR_VERSION_NUMERIC \"0.1.0\")
set(EDITOR_VERSION_BUILD \"7\")
set(EDITOR_VERSION_DEBIAN \"${debian}\")
set(EDITOR_VERSION_OFFICIAL ${official_version})
")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DBINARY_DIR=${root}/build" -DEDITOR_UI=cutefish
            "-DEDITOR_PACKAGE_OFFICIAL=${official}" "-DEDITOR_PACKAGE_MAINTAINER=Prueba <prueba@example.org>"
            -DEDITOR_PACKAGE_CHECK_ONLY=ON -P "${root}/cmake/Package.cmake"
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(all "${out}${err}")
    set(case_result "${all}" PARENT_SCOPE)
    set(case_code "${code}" PARENT_SCOPE)
    if(expect_ok AND NOT code EQUAL 0)
        message(FATAL_ERROR "${case}: debía funcionar y falló:\n${all}")
    elseif(NOT expect_ok AND code EQUAL 0)
        message(FATAL_ERROR "${case}: debía fallar y funcionó:\n${all}")
    endif()
endfunction()

function(expect_text case text)
    if(NOT case_result MATCHES "${text}")
        message(FATAL_ERROR "${case}: falta «${text}» en:\n${case_result}")
    endif()
endfunction()

# 1. Compilación de desarrollo: queda marcada como local en el nombre y en la versión de Debian.
run_case(desarrollo "com.example.codeeditor" code-editor "0.1.1-dev.3" FALSE "0.1.1~dev.3" OFF TRUE)
expect_text(desarrollo "nombre=code-editor-0\\.1\\.1-dev\\.3\\+local debian=0\\.1\\.1~dev\\.3\\+local")

# 2. Una etiqueta exacta sin pedirla como oficial sigue marcada como local.
run_case(etiqueta-sin-pedir "com.example.codeeditor" code-editor "0.2.0" TRUE "0.2.0" OFF TRUE)
expect_text(etiqueta-sin-pedir "nombre=code-editor-0\\.2\\.0\\+local debian=0\\.2\\.0\\+local")

# 3. Oficial pedido con una versión que no lo es: falla y dice por qué.
run_case(oficial-sin-etiqueta "org.prueba.editor" code-editor "0.1.1-dev.3" FALSE "0.1.1~dev.3" ON FALSE)
expect_text(oficial-sin-etiqueta "no es oficial")

# 4. Oficial con identificador provisional: falla.
run_case(oficial-provisional "com.example.codeeditor" code-editor "0.2.0" TRUE "0.2.0" ON FALSE)
expect_text(oficial-provisional "provisional")

# 5. Oficial completo: sin «+local».
run_case(oficial "org.prueba.editor" code-editor "0.2.0" TRUE "0.2.0" ON TRUE)
expect_text(oficial "nombre=code-editor-0\\.2\\.0 debian=0\\.2\\.0")
if(case_result MATCHES "local")
    message(FATAL_ERROR "oficial: no debía llevar «local»:\n${case_result}")
endif()

# 6. Un producto con otro nombre da otro nombre de paquete, sin tocar nada más.
run_case(otro-nombre "org.prueba.editor" otro-editor "0.2.0" TRUE "0.2.0" ON TRUE)
expect_text(otro-nombre "nombre=otro-editor-0\\.2\\.0 ")

message(STATUS "PackageTest: correcto")
