# Aceptación manual

Guion de la fase 19 que se ejecuta a mano en cada sistema (macOS Monterey 12.7.6 y Devuan Excalibur).
Lo automático (la misma orden por la API C y por la C++ da el mismo estado) está en
`tests/AcceptanceTest.cpp`; esto cubre lo que solo se ve en la interfaz.

Antes de empezar, anotar en la tabla de resultados el SHA, la versión (`--version` o «Acerca de»),
la arquitectura, el compilador, el equipo y la escala de pantalla. Trabajar con datos temporales y
sin la carpeta `references/`.

## Datos de prueba

Crear dos carpetas temporales:

```
A/src/main.cpp      contenido: int main() { return 0; }
A/lib/util.h
B/lib/main.cpp      contenido: // otro main
B/docs/notas.txt
```

## Pasos

1. **Raíces.** Abrir las carpetas A y B. Desde el panel lateral abrir `A/src/main.cpp` y modificarlo.
   Con la paleta (⌘P / Ctrl+P) escribir `main` y localizar `B/lib/main.cpp` sin desplegar B.
   *Esperado:* la paleta distingue los dos `main.cpp` por su ruta relativa y B sigue plegada.
2. **Alias y pestañas.** Crear un enlace simbólico a `A/src/main.cpp` y abrirlo. *Esperado:* una sola
   pestaña (misma identidad que el archivo original). Desprender esa pestaña a otra ventana, volver a
   trasladarla y cancelar un arrastre con Escape. *Esperado:* el historial se conserva (deshacer
   sigue funcionando) y no queda ninguna ventana vacía.
3. **Cursores.** Añadir varios cursores, insertar un emoji, deshacer, seleccionar coincidencias con
   ⌘D / Ctrl+D y repetir con Buscar todo. Escribir una vez y deshacer una vez. *Esperado:* un solo
   deshacer restaura texto **y** selecciones.
4. **Guardar y conflicto.** Guardar. Modificar el archivo desde otro programa e intentar guardar de
   nuevo. *Esperado:* aviso de que el archivo cambió, sin pisarlo, y recuperación al elegir
   sobrescribir o recargar. Retirar la carpeta A del panel sin cerrar sus documentos. *Esperado:* los
   documentos siguen abiertos y editables.
5. **Cierres repetidos.** Iniciar una lectura (abrir una carpeta grande) y una búsqueda, cerrar la
   ventana y repetir 20 veces. *Esperado:* sin resultados tardíos en otra ventana, sin cierres
   inesperados y con la memoria del proceso estable (comparar al inicio y al final).
6. **Paquetes.** Instalar el paquete de prueba (`.zip` en Mac, `.deb` en Devuan), repetir apertura,
   edición y guardado, y comparar con `cmp` los bytes guardados por ambas aplicaciones a partir del
   mismo archivo y las mismas teclas.
7. **Ampliaciones.**
   - Números de línea alineados al editar y al cambiar el zoom.
   - Resaltado de un `.html` y de un `.css`.
   - Emmet: `ul>li*3` + Tab se expande y un solo deshacer lo revierte.
   - Reemplazar (⌘R / Ctrl+R): una coincidencia y «Todas»; «Todas» se revierte con un solo deshacer.

## Resultados

Una tabla por sistema. Marcar solo lo observado; lo que no se pudo probar se deja en blanco con el motivo.

| | macOS | Devuan |
| --- | --- | --- |
| SHA / versión | `c361372` / `0.1.0-dev.41+local` | `c361372` (copia sin `.git`, el título dice `0.1.0-dev.0+local`) |
| Arquitectura y compilador | x86_64, Apple clang 14, Swift 5.7.2, Release | x86_64, GCC 14.2, Cutefish Toolkit 1.0~git20261217, Release |
| Equipo y escala | Intel i5-5250U, Monterey 12.7.6, 1600×900 a 1× | HP EliteBook 840 G3 (i7-6600U), Excalibur, 1536×864 a 1× |
| 1. Raíces y paleta | Correcto | Correcto |
| 2. Alias y pestañas | Correcto (fusionar por menú; Escape cancela el arrastre) | Correcto, pero **la app se cerró sola** 2 de 9 veces al fusionar arrastrando una pestaña; con gdb y con volcado habilitado no se repitió |
| 3. Cursores y deshacer | Correcto (⌘D y «Todas») | Correcto (Ctrl+D y «Todas») |
| 4. Guardar y conflicto | Aviso, Cancelar no pisa, Sobrescribir guarda, quitar la raíz deja los documentos editables. **Sin «Recargar»** | Igual. **Sin «Recargar»** |
| 5. Cierres repetidos | 20 vueltas, 20 000 archivos; RSS 70,3 → 78,9 MB (el salto fue en la primera), sin cierres | 20 vueltas, 20 000 archivos; RSS 117 → 126 MB, entre 111 y 126 sin tendencia, sin cierres |
| 6. Paquetes y bytes guardados | zip `0.1.0-dev.41+local` extraído y abierto; SHA-1 `b31815e3…` | `.deb` ya instalado (`0.1.0~dev.0+local`, anterior al commit); SHA-1 idéntico. Sin instalación limpia del `.deb` actual |
| 7. Ampliaciones | Números de línea, zoom, HTML/CSS y Emmet correctos. **Reemplazar no existe** (⌘R no hace nada) | Igual. **Reemplazar no existe** (Ctrl+R no hace nada) |

Seguimiento (2026-12-19, tras el guion): los fallos de arriba se corrigieron y se comprobaron en las dos apps.
- Reemplazar: `Document::replaceMatches` / `ce_replace`, fila de reemplazo y ⌘R / Ctrl+R. En el Mac y en Devuan, «Reemplazar todas» se revierte con un solo deshacer; «Reemplazar» selecciona la primera coincidencia y las siguientes pulsaciones reemplazan y avanzan.
- «Recargar» en el aviso de «cambió en el disco» (`ce_reload_from_disk`): el documento muestra lo del disco y queda sin modificar, en las dos apps.
- Cierre inesperado de Cutefish al fusionar pestañas: era una fila reciclable de la barra lateral (`ProjectSidebar::Row::place`) que leía un índice de `m_documents` ya inexistente. Fallaba 10 de 10 veces con procesos nuevos (volcados con la traza); tras corregirlo, 0 de 10, y una prueba nueva (`SidebarSurvivesMovingATabToAnotherWindow`) fallaba con SEGFAULT antes y pasa ahora.
- Barra de estado: la posición se acorta con «…» cuando no cabe, sin pisar a los selectores (comprobado a 500 px en las dos apps).
- Tema oscuro del Mac: visto en C++, PHP con HTML/CSS/JS incrustados y CSS; legible. En Cutefish solo lo cubre la prueba automática `SyntaxInDarkTheme`; no se observó en pantalla.

Medido el 2026-12-19. Observaciones sin criterio: a 640 px la barra de estado solapa «Lín., col.» con «Ancho de
tabulación» en las dos apps; en el Mac la etiqueta de la pestaña de `p.css` desapareció un momento.

## Idioma del sistema (0.2.0)

Probado el 2026-12-21, en macOS con `-AppleLanguages` para forzar otro idioma y en Cutefish con
`LANGUAGE`. Salvo la primera fila, con compilaciones de prueba y no con los paquetes.

| | macOS | Cutefish |
| --- | --- | --- |
| Paquete instalado, inicio normal | Inglés | Español |
| Menús, barra de estado, barra lateral, búsqueda, paleta, diálogo de cambios y «Acerca de» | Inglés y español | Inglés y español |
| Archivo binario | Inglés y español | Inglés y español |
| Conflicto al guardar, UTF-8 no válido y expresión costosa | Inglés y español | Sin ver en pantalla |
| Idioma sin traducción (francés) | Inglés | Sin probar |
| Selector de archivos | Sigue el idioma de la app | Sigue el de la sesión (es otro proceso) |

Sin ver: nombre del tipo de documento en Finder y descripción en el lanzador de Cutefish.

## Navegación y lectura (0.4.0)

Probado el 2026-12-22 con compilaciones de prueba (sin instalar), con ratón y teclado, en macOS 12.7.6
y en Cutefish sobre Devuan.

| Caso | macOS | Cutefish |
| --- | :---: | :---: |
| `Ctrl+G` funciona sin proyecto, previsualiza y Esc restaura la vista | ✔ | ✔ |
| Línea y columna coinciden con la barra tras tabuladores y emoji | ✔ | ✔ |
| El resaltado distingue parejas anidadas y omite comentarios y cadenas | ✔ | ✔ |
| `Ctrl+M` permite ir y volver en código y etiquetas | ✔ | ✔ |
| `>` crea el cierre y Enter abre el bloque en HTML y en plantillas PHP | ✔ | ✔ |
| Etiquetas vacías, PHP, pegado y Emmet se conservan sin cierres extra | ✔ | ✔ |
| Las dos opciones de Envolver conservan el texto. Esc cancela y Deshacer revierte | ✔ | ✔ |
| El campo de Emmet sigue a la selección con ajuste de línea, zoom y plegado | ✔ | ✔ |
| Solo A usa el ajuste de línea, incluso al mover A a otra ventana | ✔ | ✔ |
| Clic, selección y navegación coinciden después de ajustar o cambiar el zoom | ✔ | ✔ |
| Flecha, `…` y plegado anidado funcionan con y sin ajuste de línea | ✔ | ✔ |
| Buscar e ir a línea revelan destinos ocultos. Cancelar restaura los pliegues | ✔ | ✔ |
| Copiar, pegar, guardar, deshacer y rehacer preservan el contenido esperado | ✔ | ✔ |
| Menús en inglés y español, atajos y foco correctos | ✔ | ✔ |
| La sangría inteligente de 0.3.0 sigue funcionando | ✔ | ✔ |

En Cutefish, el caso 14 se completó con el paquete 0.4.0 instalado: menús Edición y Visualización en
español y «Acerca de» con la versión 0.4.0.

En el primer recorrido se corrigieron en macOS un cierre inesperado (la vista se redibujaba con su
documento ya cerrado) y cuatro textos de Envolver sin traducir; ambos tienen ahora prueba automática.

## Rendimiento

`performance_test` mide el trabajo del motor con los escenarios del plan. Se ejecuta a mano con una
compilación Release (con una de depuración lo avisa y los números no valen):

```sh
cmake --build build/<config> --target performance_test
./build/<config>/tests/performance_test --out rendimiento.md
```

CTest solo ejecuta `PerformanceSmoke` (`--quick`, tamaños mínimos) para comprobar que funciona. Los
umbrales del plan son objetivos para decidir dónde optimizar, no criterios de aprobación. **No mide
el dibujo ni la presentación**: eso depende del cliente y se observa en las apps.

Medido el 2026-12-19 con el commit `fac49a0` más la fase 19 (versión `0.1.0-dev.40+local`), con 10
muestras de calentamiento y 100 medidas por operación repetible. Mac: Monterey 12.7.6, Intel
i5-5250U, Apple clang 14. Devuan: Excalibur, kernel 6.12, Intel i7-6600U, GCC 14.2.

| Escenario y operación | Objetivo | Mac p95 ms | Devuan p95 ms |
| --- | --- | ---: | ---: |
| 100 000 líneas, 1 000 cursores: cuadro con caché caliente | ≤ 16,7 | 0,002 | 0,002 |
| … cuadro con caché fría (lejos de lo resaltado, una muestra) | ≤ 16,7 | **38,8** | **29,1** |
| … escribir un carácter en los 1 000 cursores | | 0,91 | 0,98 |
| … deshacer esa escritura | | 0,14 | 0,05 |
| 1 000 inserciones en una línea (cada una) | | 0,002 | 0,002 |
| 1 000 saltos de línea en medio (cada uno) | | 0,16 | 0,19 |
| … deshacer los 1 000 saltos de una vez (una muestra) | | **114** | **218** |
| Línea de 200 000 bytes: longitud UTF-16 y conversión | | 0,45 | 0,58 |
| … insertar en medio | | 0,015 | 0,004 |
| … contar coincidencias / seleccionar todas | | **40** / **26** | **23** / **20** |
| 50 000 rutas: buscar con el índice caliente | ≤ 100 | 10,0 | 11,4 |
| … primer lote en frío / recorrer todo (una muestra) | | 9,0 / 672 | 5,3 / 568 |
| Búsqueda densa (200 000 coincidencias, 2,5 MiB): literal | | **76** | **49** |
| … palabra entera | | **96** | **74** |
| … expresión catastrófica `(a+)+$`, una sola línea (una muestra) | | **373** | **353** |
| Puente: 60 líneas con resaltado, línea a línea / en lote | | 0,003 / 0,013 | 0,006 / 0,003 |

Las filas de «una muestra» varían bastante entre ejecuciones (en Mac, el cuadro en frío dio 56 y 39 ms
y deshacer los saltos 200 y 114 ms en dos pasadas seguidas): tómense como orden de magnitud.

Memoria: insertar 1 000 saltos en un documento de 100 000 líneas añade 0,2 MiB en Mac y no mide
diferencia en Devuan. Los informes completos no se publican.

### Desviaciones y qué hacer con ellas

En negrita arriba. Ninguna se corrige en esta fase: cada optimización posterior debe apoyarse en
estas cifras.

- **Cuadro en frío (39 y 29 ms):** saltar al final de un archivo de 100 000 líneas obliga a
  calcular el estado de resaltado de todas las anteriores. Pasa una vez por salto, no al
  desplazarse. Candidato: calcular por tramos o guardar puntos de control.
- **Deshacer 1 000 saltos (114-218 ms):** cada paso desplaza el resto del vector de líneas. Es un solo
  bloqueo; solo se nota con un historial largo de saltos. Candidato: agrupar los cambios contiguos.
- **Búsqueda en el hilo principal (hasta 96 ms; 40 ms en una sola línea larga):** supera un
  cuadro. Candidato: tramos cancelables, que el motor ya admite entre líneas.
- **Expresión catastrófica (353-373 ms en una línea):** el motor no fija límites propios; termina
  cuando PCRE2 agota su límite de coincidencias por omisión y lanza un error. La cancelación se
  comprueba entre líneas, así que no corta una línea ya empezada. Candidato: límite de coincidencias
  y de profundidad más bajo en `RegExp`, o un callout de PCRE2.
- **Cruce del puente:** 61 o 120 llamadas por cuadro cuestan unas milésimas de milisegundo y 1,4 KB;
  no hay nada que optimizar en esa frontera con estos datos. El coste real está en el cliente
  (crear cadenas y componer glifos) y se mide en cada app.


## Edición remota (FTP, FTPS y SFTP)

Usar un servidor de ensayo y una carpeta desechable. `tests/remote_server.py` levanta uno local. Repetir en
los dos sistemas.

| Gesto | Esperado |
| --- | --- |
| Soltar un archivo local sobre una carpeta del árbol remoto | Se sube a esa carpeta |
| Soltarlo sobre un archivo remoto | Se sube a su carpeta; el archivo bajo el puntero no cambia |
| Soltarlo en el espacio libre de «Remoto» | Se sube a la raíz visible |
| Soltarlo en el editor o en las carpetas locales | Se abre como antes, sin subir |
| Arrastrar del árbol remoto al escritorio o a una carpeta | Llega una copia; el original sigue en el servidor |

1. **Carpetas.** Subir y descargar una carpeta con varios niveles, un archivo oculto, una carpeta vacía y un
   enlace simbólico; repetir sobre el mismo destino. *Esperado:* bytes iguales (`cmp`), el enlace omitido
   con aviso y nada borrado en el destino.
2. **Conflictos.** Subir varios archivos que ya existen. *Esperado:* Cancelar, Reemplazar, Omitir y «aplicar
   a todos»; un destino abierto con cambios no se sobrescribe.
3. **Indicador.** Copiar un archivo grande en cada sentido, con la barra lateral visible y oculta, y
   cancelar con «×». *Esperado:* anillo en la barra lateral o en la de estado, nunca en las dos; no queda
   ningún archivo a medias y en una carpeta se avisa de lo no copiado.
4. **Operaciones.** Nuevo archivo y carpeta, renombrar, duplicar, copiar ruta y eliminar, con `.htaccess` y
   nombres con espacios y acentos. *Esperado:* nunca sobrescribe; lo abierto exige cerrar su pestaña.
5. **Cerrar y desconectar.** Con cambios sin publicar, y con una copia en curso, desconectar, cerrar la
   ventana y salir. *Esperado:* pregunta antes; cancelar conserva la sesión y el texto.
6. **Corte de red.** Cortar la conexión al guardar, seguir editando, recuperar la red y reconectar.
   *Esperado:* un aviso, nada se publica solo y al guardar se comprueba el servidor.
