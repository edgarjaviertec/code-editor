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
| SHA / versión | | |
| Arquitectura y compilador | | |
| Equipo y escala | | |
| 1. Raíces y paleta | | |
| 2. Alias y pestañas | | |
| 3. Cursores y deshacer | | |
| 4. Guardar y conflicto | | |
| 5. Cierres repetidos | | |
| 6. Paquetes y bytes guardados | | |
| 7. Ampliaciones | | |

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

