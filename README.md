# PvZ-2-Reflourished-Wii-U-Port

Recompilador estático de librerías Android ARM64 a Wii U, pensado como base para ejecutar en la
consola el juego de **tu propio APK**. No contiene ni descarga archivos del juego.

**Estado: prueba de concepto.** Traduce funciones ARM64 sencillas y produce una app de prueba de
rendimiento. Todavía no carga ningún juego.

## Por qué hace falta

[Reflourished-Darwin](https://github.com/oenderg/Reflourished-Darwin) reempaqueta el código ARM64 del
juego en procesadores ARM64 y lo traduce a x86-64 en PC. La Wii U es PowerPC de 32 bits y big-endian:
cada instrucción se traduce antes, en el PC, y cada acceso a memoria invierte el orden de los bytes.

## Uso

    python -m pip install capstone pyelftools
    python3 recomp/recomp.py apk juego.apk     # analiza tu APK; no lo modifica
    make test                                  # compara nativo y recompilado en PowerPC (QEMU)
    make wiiu                                  # build/a64bench.wuhb (necesita Docker)

`make test` necesita clang, lld, qemu-user y gcc-powerpc-linux-gnu.

En la consola (Aroma): copia `a64bench.wuhb` a `sd:/wiiu/apps/`, ábrelo y espera a "done". El
resultado queda también en `a64bench.txt`, en la raíz de la SD.

## Medido

- Los seis kernels dan el mismo resultado que el código nativo en PowerPC big-endian emulado.
- `python3 bench/fuzz.py 100` compara programas aleatorios con bucles y llamadas.
- `make count` cuenta las instrucciones ejecutadas por cada kernel, nativo y recompilado.
- Una app de Wii U dispone de 224 MiB para código. Crecimiento medido: 3,7 veces (3248 -> 12048 bytes) en los kernels.
- En Cemu 2.6 coincidieron los cinco kernels de la primera versión (sin `k_calls`). Sus tiempos dependen del PC, no de la consola.

En una Wii U real (921 MiB libres en un solo bloque), con los seis resultados correctos:

| Kernel | Nativo (ms) | Recompilado (ms) | Ratio |
|---|---|---|---|
| `k_entities` | 10,8 | 24,0 | 2,23x |
| `k_sprites` | 21,9 | 20,2 | 0,92x |
| `k_unpack` | 20,6 | 27,5 | 1,33x |
| `k_hash64` | 9,4 | 9,9 | 1,05x |
| `k_calls` | 20,7 | 43,3 | 2,10x |
| `k_edges` | 3,1 | 3,2 | 1,02x |

Las llamadas solo guardan argumentos, resultados y `sp`, según el convenio de llamada de ARM64. El
código que no lo respete (ensamblador a mano, fragmentos `OUTLINED_FUNCTION_*`) necesitará trato aparte.

## Falta

1. Traducir NEON (vectores), atómicos y accesos exclusivos.
2. Encontrar las funciones de una librería sin símbolos: hoy solo se traducen las que tienen nombre.
3. Importaciones: libc, libc++, pthread, zlib, JNI.
4. OpenGL ES 2 sobre GX2, con conversión de shaders y texturas.
5. Audio (OpenSL ES sobre AX), entrada del GamePad, archivos en la SD.
6. Los hooks del mod sobre el código recompilado.

Límite conocido: escribir un registro `s` y leerlo después como `d` no borra la mitad superior.

Si más adelante se reutiliza código del runtime de Reflourished-Darwin, este proyecto deberá
respetar su licencia (GPLv2).
