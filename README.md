# Code Editor

Editor de código con motor C++20 común e interfaces nativas (AppKit y Cutefish). El nombre es
provisional.

Es un proyecto personal. Está probado en macOS Monterey (Intel) y en Devuan 6 con Cutefish. En otras
distribuciones con Cutefish, como Debian o Ubuntu, no está probado. Si lo usas en alguna, abre un
*issue* y cuenta cómo te fue.

*macOS (AppKit).*

![Code Editor en macOS](docs/images/macos.png)

*Cutefish (Cutefish Toolkit; probado en Devuan).*

![Code Editor en Cutefish](docs/images/cutefish.png)

## Idioma

La interfaz sigue el idioma del sistema: español o inglés, con inglés cuando no hay traducción. No
hay ajuste dentro de la app. Los mensajes que redacta el sistema operativo quedan como él los da.
En Linux las traducciones se leen de `/usr/share/locale`: compilada sin instalar, la app sale en inglés.

## Sangría inteligente

Con un cursor sin selección, y con la sangría de cada documento (espacios o tabuladores):

- Enter tras `{`, `(` o `[` añade un nivel. Entre una pareja (`{|}`) abre el bloque y deja el cursor en medio.
- En HTML y PHP hace lo mismo tras una etiqueta de apertura y en `<div>|</div>`, también con la etiqueta
  repartida en varias líneas. `<br>`, `<img>`, `<input>` y las etiquetas autocerradas no añaden nivel.
- Teclear `}` en una línea que solo tiene sangría quita un nivel. Pegarla la conserva como llega.

No se aplica en los comentarios y cadenas que reconoce el resaltado. En texto plano y en archivos o líneas
demasiado grandes para resaltarlos no hay ese filtro, y las reglas de etiquetas no actúan. Enter solo mira el
carácter pegado al cursor: en `{ |}` se comporta como un salto normal.

## Buscar y reemplazar

| Función | macOS | Cutefish |
| --- | --- | --- |
| Buscar en el archivo | ⌘F | Ctrl+F |
| Reemplazar en el archivo | ⌘R | Ctrl+R |
| Coincidencia siguiente y anterior | ⌘G y ⇧⌘G | F3 y Shift+F3 |
| Seleccionar todas las coincidencias | ⌃⌘G | Ctrl+Alt+Shift+J |
| Buscar en archivos | ⇧⌘F | Ctrl+Shift+F |
| Conectar a un servidor | ⌘K | Ctrl+K |
| Reemplazar en archivos | ⇧⌘R | Ctrl+Shift+R |
| Guardar todo | ⌥⌘S | Ctrl+Alt+S |

- Lo seleccionado, también de varias líneas, rellena el campo de búsqueda.
- Buscar en archivos mira en todas las carpetas abiertas o en una sola, admite una máscara de nombres
  (`*.php,!*.min.js`) y enseña cada coincidencia en una vista previa.
- Reemplazar en archivos deja los archivos cambiados en pestañas, sin guardar: se revisan y se guardan con
  Guardar todo.
- El texto de reemplazo es literal: no admite grupos de la expresión regular.

## Navegación y lectura

| Función | macOS | Cutefish |
| --- | --- | --- |
| Ir a línea y columna (`línea:columna`), con vista previa | Control+G | Ctrl+G |
| Saltar al delimitador o a la etiqueta correspondiente | Control+M | Ctrl+M |
| Envolver la selección con una etiqueta o con Emmet | ⌥⌘J | Ctrl+Alt+J |
| Plegar y desplegar el bloque | ⌥⌘[ y ⌥⌘] | Ctrl+Alt+[ y Ctrl+Alt+] |
| Ajuste de línea, por pestaña | Menú Visualización | Menú Visualización |

Además:

- Se resaltan la línea del cursor y la pareja del delimitador o de la etiqueta en la que está.
- Teclear `>` en un cierre solo en su línea y más sangrado que su apertura lo alinea con ella.
- En HTML y PHP, teclear `>` al final de una etiqueta de apertura añade su cierre. No actúa al pegar, ni en
  elementos vacíos o autocerrados.
- Los bloques también se pliegan con la flecha que aparece al pasar el puntero por el margen. Ir a línea y
  Buscar abren lo que haga falta.

Con el teclado «Español ISO», macOS muestra los atajos de plegado como ⌥⌘Ñ y ⌥⌘´.

Límites:

- Los bloques de más de 5 000 líneas no se pueden plegar, y más allá de esa distancia el cierre automático
  puede añadir una etiqueta de más.
- Componer un acento en una fila con un bloque plegado lo abre, y deshacer un borrado que incluía un pliegue
  recupera el texto desplegado.
- La columna cuenta cada punto de código: un emoji compuesto ocupa varias.
- En Cutefish, un `>` que llega por un método de entrada no añade el cierre.

## Compilar y probar el motor

Requiere CMake 3.22+, Ninja, un compilador C++20 y las cabeceras y la biblioteca de PCRE2
de 8 bits. Si compilas PCRE2 tú mismo, añade `--enable-jit`: sin él las búsquedas funcionan,
pero más despacio. Si PCRE2 está en un prefijo propio, indícalo en la variable de entorno
`CMAKE_PREFIX_PATH` para que también lo encuentren las compilaciones de prueba. Si no hay
GoogleTest instalado, la primera configuración lo descarga (necesita Git y red).

```sh
cmake -S . -B build/core -G Ninja -DEDITOR_UI=none -DBUILD_TESTING=ON
cmake --build build/core --parallel
ctest --test-dir build/core --output-on-failure --no-tests=error
```

## Edición remota

Desde Archivo → FTP/SFTP se conecta una ventana a un servidor. El árbol remoto aparece en la barra
lateral y los archivos se editan en pestañas; al guardar se suben a un archivo temporal que después
reemplaza al original, y antes se comprueba que no haya cambiado en el servidor.

- Menú del árbol: crear, renombrar, duplicar, eliminar, copiar la ruta, subir archivos y descargar, también
  carpetas completas.
- Arrastrar archivos o carpetas locales al árbol los sube; arrastrar del árbol al escritorio o a una
  carpeta los copia. En Cutefish esto último usa FUSE (`fuse3`).
- Al desconectar o cerrar con cambios sin publicar o copias en curso, pregunta antes.

Si la clave de un servidor SFTP deja de ser la que aceptaste, no se envía la contraseña: la app enseña la
huella anterior y la nueva, y solo sigue si aceptas la nueva.

Límites: no se entienden los listados FTP de servidores Windows y FTPS no se ha probado contra un proveedor
real.

## Transporte SFTP, FTPS y FTP

Las aplicaciones incluyen el módulo de `net/`, así que compilarlas requiere libcurl, libssh2 1.11 y OpenSSL (en Devuan: `libcurl4-openssl-dev`,
`libssh2-1-dev` y `libssl-dev`). En Mac se usa la libcurl del sistema, que no trae SFTP, y se enlazan
estáticas libssh2 y OpenSSL desde un prefijo propio indicado en `CMAKE_PREFIX_PATH`. libssh2 1.11.1
tiene fallos de seguridad corregidos después de publicarse: usa una copia con esos parches, como la de
Debian. La ventana de servidores está en Archivo → FTP/SFTP en las dos aplicaciones;
las contraseñas que se piden recordar se guardan cifradas, con una clave ligada al equipo. Eso protege
copias y respaldos del archivo, no frente a un programa que corra con tu usuario.

Para compilar y probar solo el transporte:

```sh
cmake -S . -B build/net -G Ninja -DEDITOR_UI=none -DEDITOR_BUILD_REMOTE=ON -DBUILD_TESTING=ON
cmake --build build/net --parallel
ctest --test-dir build/net --output-on-failure --no-tests=error
```

Las pruebas contra un servidor se omiten sin él. `tests/remote_server.py` levanta unos desechables en
`127.0.0.1` y ejecuta las pruebas (requiere los paquetes de Python `pyftpdlib`, `pyopenssl`,
`cryptography` y `asyncssh`):

```sh
python3 tests/remote_server.py -- build/net/tests/remote_test
# La API C remota, donde se construye el puente
python3 tests/remote_server.py -- build/mac/tests/remote_bridge_test
```

## Aceptación y rendimiento

`tests/AcceptanceTest.cpp` ejecuta el mismo guion por la API C y por la C++ y compara el estado tras
cada orden (solo con el puente habilitado). `tests/Acceptance.md` es el guion manual de la interfaz
y recoge las mediciones. El rendimiento del motor se mide con una compilación Release:

```sh
cmake --build build/mac --target performance_test
./build/mac/tests/performance_test --out rendimiento.md
```

## Licencia

BSD de 3 cláusulas, ver `LICENSE`. Las partes adaptadas o enlazadas de terceros conservan la suya;
están en `THIRD_PARTY_NOTICES.md`.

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

## Aplicación de Cutefish

Requiere Cutefish Toolkit instalado (probado con la revisión `f1fefb9`), `libfuse3-dev` para compilar y una sesión Cutefish sobre Devuan. No funciona en otros escritorios, como KDE o GNOME.

```sh
cmake -S . -B build/linux -G Ninja -DEDITOR_UI=cutefish -DBUILD_TESTING=ON
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure --no-tests=error
./build/linux/ui-cutefish/code-editor
```

## Parejas

Al teclear `(`, `[`, `{`, `"` o `'` se escribe también el cierre si detrás hay un espacio, otro cierre o el final de
la línea; la comilla invertida, solo en JavaScript. Teclear el cierre que ya sigue lo salta, Retroceso borra una
pareja vacía y, con texto seleccionado, la pareja lo envuelve. Lo pegado no se empareja.

Sin nada seleccionado, cortar y copiar toman la línea entera, y al pegarla entra encima de la línea del cursor.

## Emmet

Subconjunto propio de [Emmet](https://emmet.io) (sintaxis de las abreviaturas; el código es propio) para HTML,
CSS y las zonas HTML de PHP. Pulsa Tab con una abreviatura válida antes del cursor, o usa Edición ›
Expandir abreviatura (Ctrl+Alt+E, o ⌃⌥E en macOS). Si no se reconoce, Tab sangra como siempre.

- HTML: etiquetas, `#id`, `.clase`, `[atributos]`, `{texto}`, `>`, `+`, `^`, `*n`, `$`, `$$`, `$@n`, grupos `( )`
  y `!` (documento base). Una palabra suelta solo se expande si es una etiqueta conocida.
- CSS: propiedades frecuentes con sus unidades (`m10`, `df`, `bd1-s#f.5`, `w100p`, `lh1.5`, `m10-20`, `!`).
- Dentro de `<style>` se lee como CSS; dentro de `<script>` y de `<?php … ?>` no expande, salvo en los heredoc y
  nowdoc marcados `HTML` (`<<<HTML`, `<<<'HTML'`), donde las variables (`$nombre`, `{$nombre}`) se conservan.
- Con varios cursores se expanden todos en un solo paso del historial.

## Empaquetado

```sh
cmake --build build/mac --target editor_package     # macOS: build/mac/package/code-editor-<versión>-macos.zip
cmake --build build/linux --target editor_package   # Linux (Cutefish): build/linux/package/code-editor_<versión>_amd64.deb
```

La versión se lee al empaquetar, no al configurar. Un paquete lleva `+local` en la versión salvo
que se pida como oficial con `-DEDITOR_PACKAGE_OFFICIAL=ON`, que exige etiqueta `vM.m.p` exacta en
`HEAD`, árbol limpio, historial completo, un identificador propio en `cmake/Product.cmake` (no
`com.example.…`) y, en Linux, `-DEDITOR_PACKAGE_MAINTAINER="Nombre <correo>"`.

- **macOS:** `Code Editor.app` comprimida con `ditto`. El `Info.plist` definitivo se completa al
  empaquetar (versión y número de compilación) y se comprueba con `otool -L` que el ejecutable solo
  enlaza bibliotecas del sistema (PCRE2 va estático). El paquete **no está firmado ni notarizado**:
  eso, y su publicación, se hacen a mano con credenciales que este repositorio no usa.
- **Linux (Cutefish):** `.deb` con el ejecutable, la entrada de escritorio (`MimeType=` con los tipos que
  reconoce el motor, para «Abrir con»), el icono en `hicolor`, la licencia (`copyright`) y los avisos de terceros. Las
  dependencias las calcula `dpkg-shlibdeps` sobre el ejecutable compilado; `cutefish-toolkit` sale
  del fichero `shlibs` del propio toolkit (repositorio `download.cutefish.org/debian`).
- **Icono:** diseño propio en `assets/icon/` (fuentes de FigCraft en `assets/icon/source/`).
  `AppIcon.icns` para macOS; PNG de 16 a 512 px y SVG para Linux.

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
