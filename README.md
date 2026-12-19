# Code Editor

Editor de código con motor C++20 común e interfaces nativas (AppKit y Cutefish). El nombre es
provisional.

## Compilar y probar el motor

Requiere CMake 3.22+, Ninja, un compilador C++20 y las cabeceras y la biblioteca de PCRE2
de 8 bits. Si PCRE2 está en un prefijo propio, indícalo en la variable de entorno
`CMAKE_PREFIX_PATH` para que también lo encuentren las compilaciones de prueba. Si no hay
GoogleTest instalado, la primera configuración lo descarga (necesita Git y red).

```sh
cmake -S . -B build/core -G Ninja -DEDITOR_UI=none -DBUILD_TESTING=ON
cmake --build build/core --parallel
ctest --test-dir build/core --output-on-failure --no-tests=error
```

## Aplicación de macOS

Requiere además el compilador de Swift 5.7 (Command Line Tools o Xcode).

```sh
cmake -S . -B build/mac -G Ninja -DEDITOR_UI=appkit -DBUILD_TESTING=ON
cmake --build build/mac --parallel
ctest --test-dir build/mac --output-on-failure --no-tests=error
open "build/mac/ui-macos/Code Editor.app"
```

Para probar el puente en C sin interfaz (también en Devuan), añade `-DEDITOR_BUILD_BRIDGE=ON` a la
configuración del motor.

## Aplicación de Devuan

Requiere Cutefish Toolkit instalado (probado con la revisión `f1fefb9`) y una sesión Cutefish.

```sh
cmake -S . -B build/linux -G Ninja -DEDITOR_UI=cutefish -DBUILD_TESTING=ON
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure --no-tests=error
./build/linux/ui-cutefish/code-editor
```

## Emmet

Subconjunto propio de [Emmet](https://emmet.io) (sintaxis de las abreviaturas; el código es propio) para HTML,
CSS y las zonas HTML de PHP. Pulsa Tab con una abreviatura válida antes del cursor, o usa Edición ›
Expandir abreviatura (Ctrl+Alt+E, o ⌃⌥E en macOS). Si no se reconoce, Tab sangra como siempre.

- HTML: etiquetas, `#id`, `.clase`, `[atributos]`, `{texto}`, `>`, `+`, `^`, `*n`, `$`, `$$`, `$@n`, grupos `( )`
  y `!` (documento base). Una palabra suelta solo se expande si es una etiqueta conocida.
- CSS: propiedades frecuentes con sus unidades (`m10`, `df`, `bd1-s#f.5`, `w100p`, `lh1.5`, `m10-20`, `!`).
- Dentro de `<style>` se lee como CSS; dentro de `<script>` y de `<?php … ?>` no expande.
- Con varios cursores se expanden todos en un solo paso del historial.

## Versión

Sale del historial de Git en cada compilación y queda en `build/<config>/generated/`. Solo cuentan
las etiquetas `vM.m.p` de la cadena de primer padre; las creas tú, la compilación no etiqueta.

| Estado | Versión visible |
| --- | --- |
| Sin etiquetas, N commits | `0.1.0-dev.N` |
| Etiqueta `v0.1.0` | `0.1.0` |
| N commits después | `0.1.1-dev.N` |
| Con cambios sin confirmar | añade `+local` |
| Sin Git, sin commits o clon superficial | `0.1.0-dev.0+local` |

## Referencias

Clones de solo lectura en `references/`, fuera de Git. La compilación no los necesita.

| Carpeta | URL | Revisión | Licencia |
| --- | --- | --- | --- |
| `text-editor` | https://github.com/cutefishos/text-editor | `485a6155599311c865f474e9c916c3dee718fc61` | BSD-3-Clause |
| `cutefish-toolkit` | https://github.com/cutefishos/cutefish-toolkit | `f1fefb9454c60481e312708382d3dbea0372b46f` | BSD-3-Clause |
| `filemanager` | https://github.com/cutefishos/filemanager | `cbbbbb950f3590953ec73111683d59b9047f0e78` | BSD-3-Clause |
| `cutefish-framework` | https://github.com/cutefishos/cutefish-framework | `a05d32d732013d46c87b9b2d92e9b72f220b248d` | BSD-3-Clause |
