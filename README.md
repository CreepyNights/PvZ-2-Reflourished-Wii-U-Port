# PvZ-2-Reflourished-Wii-U-Port

Recompilador estático de librerías Android ARM64 a Wii U, pensado como base para ejecutar en la
consola el juego de **tu propio APK**. No contiene ni descarga archivos del juego.

**Estado: en desarrollo.** El juego entero se traduce, se compila y se instala como título. En una Wii U real se juega, con
sonido y sin cierres en la última partida anotada, de 17 minutos: los niveles van a entre 20 y 30 imágenes por segundo, y el mapa,
a entre 25 y 45. Se juega tocando la pantalla o con los botones. Lo que queda es sobre todo la velocidad y las esperas al cargar.

## Por qué hace falta

[Reflourished-Darwin](https://github.com/oenderg/Reflourished-Darwin) reempaqueta el código ARM64 del
juego en procesadores ARM64 y lo traduce a x86-64 en PC. La Wii U es PowerPC de 32 bits y big-endian:
cada instrucción se traduce antes, en el PC, y cada acceso a memoria invierte el orden de los bytes.

## Uso

    python -m pip install capstone pyelftools
    python3 recomp/recomp.py apk juego.apk     # analiza tu APK; no lo modifica
    python3 recomp/recomp.py imports juego.apk # lo que el juego pide a Android y aún falta
    python3 recomp/recomp.py translate juego.apk -o out/pvz2
    python3 recomp/shaders.py juego.apk H:/pvz2   # out/shaders.txt: con qué dibuja el juego
    make test                                  # compara nativo y recompilado en PowerPC (QEMU)
    make wiiu                                  # build/a64bench.wuhb, a64libc.wuhb y a64game.wuhb (necesita Docker)

**No subas la carpeta `out/` a ningún sitio:** sale del código del juego, que no es nuestro. El
`.gitignore` ya la excluye.

`make check` hace todas las pruebas. Necesitan clang, lld, qemu-user y gcc-powerpc-linux-gnu.

En la consola (Aroma): copia `a64bench.wuhb` a `sd:/wiiu/apps/`, ábrelo y espera a "done". El
resultado queda también en `a64bench.txt`, en la raíz de la SD. `a64libc.wuhb` funciona igual y prueba
las funciones de texto, archivos, fechas, compresión e hilos; su resultado queda en `a64libc.txt`.

Para el juego, la SD llevará `pvz2/sdcard/Android/obb/com.ea.game.pvz2_rfl/` con el `.obb`. Las partidas
quedan en `pvz2/sdcard/Android/data/`, y lo que ocurre al arrancar, en `pvz2.txt`. Los shaders del juego se compilan en
la consola la primera vez y se guardan en `pvz2/shaders.bin`; si lo borras, se vuelven a hacer.

### Controles

Se puede tocar la pantalla del GamePad o usar sus botones, y cambiar de una cosa a la otra en cualquier momento: el recuadro
que dice qué está elegido se va al tocar, y vuelve al mover la palanca. También sirven el mando Pro y el clásico.
En los minijuegos de juntar tres (Beghouled), mantén A sobre una planta y pulsa una dirección para cambiarla de sitio.

La pantalla de los minijuegos y la presentación de los mundos cerrados piden imágenes que los archivos del mod no traen, y salían
moradas con una X. `runtime/mods.c` pone en su lugar otras que sí están en tu juego (la portada, los botones de los otros menús y el
césped de cada mundo), y abre el minijuego sin esperar a una animación que tampoco está, por lo que los botones no hacían nada.

| | En un nivel | En los menús y los mapas |
|---|---|---|
| Palanca izquierda o cruceta | mueve el cuadro por el tablero | va de un botón, un nivel o un mundo a otro |
| A | pone la planta, o usa lo que esté elegido | pulsa |
| B | la pala | atrás, o cierra |
| L y R | cambian de paquete de semillas | pasan de página |
| X | suelta lo que está elegido | |
| Y | el alimento para plantas | |
| ZL o ZR | recogen todos los soles | |
| + | pausa | empieza el nivel, al elegir las plantas |
| − | más rápido | |
| Palanca derecha | un puntero, para lo que el cuadro no alcance | un puntero |

Los soles y las monedas que caen cerca del cuadro se recogen solos.

Cuando el juego pide un texto sale un teclado en la mitad de abajo: se escribe tocando las letras, o con la palanca y A. B
borra, X cambia a mayúsculas, Y es el espacio y + es OK. Tocar fuera de él lo cierra.

Mientras carga se ve la portada del juego; con − salen en su lugar las líneas de `pvz2.txt`, que también salen si algo va mal.
Pulsar las dos palancas a la vez anota en `pvz2.txt` todo lo que dibuja una imagen y guarda los últimos diez segundos de sonido
en `pvz2.wav`: sirve cuando algo se ve o se oye mal.

En los ajustes del juego, "Enable Performance Overlay" muestra un contador: arriba, las imágenes por segundo; debajo, la memoria
en uso y toda la que hay para el juego.

### Compilar el juego entero

Con [devkitPro](https://devkitpro.org/wiki/Getting_Started) instalado ("Wii U Development") y, en su ventana
MSys2, `pacman -S --needed wiiu-dev ppc-zlib`:

    python recomp/recomp.py translate juego.apk -o out/pvz2
    python recomp/build.py out/pvz2           # out/pvz2/pvz2-reflourished.wuhb

La primera vez, `build.py` descarga [CafeGLSL](https://github.com/Exzap/CafeGLSL) (4 MB) en `build/`, comprobando que es la
versión esperada.

El juego no cabe en un `.wuhb` de Aroma (64 MiB de código), así que se instala como título. Hace falta Java y
la copia de las claves de tu consola que Aroma deja en la SD (no la compartas). Primero una prueba pequeña:

    python recomp/title.py test --otp H:/wiiu/backups/otp.bin
    python recomp/title.py out/pvz2 --otp H:/wiiu/backups/otp.bin

La prueba arranca en una Wii U real con sus 90 MiB de código, y deja 848 MiB de memoria.

El icono es el de tu APK, y la imagen que se ve mientras carga, la portada de tu `.obb`: `title.py` los busca en la carpeta donde
estás y en la SD donde está `otp.bin`, y dice de dónde los ha tomado. Con `--apk` y `--obb` se le indica otro sitio. Si no los
encuentra, pone un dibujo propio.

La compilación se puede parar con Ctrl+C: la misma orden sigue donde estaba. Con `--jobs 2` deja el PC más libre. El
resultado contiene código del juego: es para tu consola, no para compartir.

## Medido

- Los seis kernels dan el mismo resultado que el código nativo en PowerPC big-endian emulado.
- `python3 bench/fuzz.py 100` compara programas aleatorios con bucles y llamadas.
- `python3 bench/realworld.py` recompila librerías reales y compara con las de PC, byte a byte: zstd
  comprime, libwebp decodifica imágenes, y cinco librerías unidas (FreeType, HarfBuzz, libpng y dos de
  Brotli) dibujan 584 letras y abren imágenes PNG buenas y dañadas.
- `python3 bench/libctest.py` ejecuta el mismo programa ARM64 con la libc y los hilos de Linux y con los de
  `runtime/`: las 919 líneas que escribe son iguales.
- `python3 bench/jnitest.py` ejecuta el mismo código nativo en un Java de verdad y sobre `runtime/jni.c`: las
  102 líneas que escribe son iguales. También comprueba que una librería pueda sustituir una función de otra.
- `python3 bench/throwtest.py` lanza y atrapa errores de C++ (excepciones) de todas las formas: por clases, dentro de otros, desde
  la librería, a través de `qsort`, con `setjmp`, desde cuatro hilos a la vez... El mismo programa se compila para Android con las
  librerías de C++ de un NDK antiguo y de uno nuevo (baja 10 MB de Google) y, traducido, escribe lo mismo que en el PC. En Cemu
  también, dentro de un programa de 72 MiB. Mientras no se lanza nada cuestan un 0,04 % de instrucciones; en una muestra de
  OpenCV, un 4,5 % más de código y un 10 % más de compilación. En un programa con 200 000 funciones, el primer error tarda 0,3 s,
  y los demás, alrededor de una milésima.
- `python3 bench/carrytest.py` comprueba que las cuentas de 64 bits aguantan una interrupción detrás de cada instrucción. El
  procesador las hace en dos pasos y, según un registro de la consola, una interrupción entre los dos puede perder lo que
  «se lleva» la suma: una lista no termina nunca y el juego se cierra. `recomp/carry.py` lo evita retocando el ensamblador de
  GCC. Sin él, el mismo ensayo da 8779 resultados malos de 23 616.
- `python3 bench/gametest.py` arranca un juego de mentira, con las cuatro librerías y el orden de Android,
  mediante `runtime/game.c`.
- `python3 bench/scene.py` dibuja en el PC una imagen con 40 pruebas de OpenGL ES 2 (texturas de cada tipo, mezclas,
  profundidad, dibujar sobre texturas, shaders...), y con una captura del juego de mentira compara cuadro a cuadro. En Cemu
  salen iguales los 40, salvo la pérdida prevista en las texturas ETC1, que la consola no conoce y se convierten a BC1.
- `python3 bench/insn.py` compara 1869 formas de instrucción, una a una, con un ARM64 emulado.
- `python3 bench/blind.py` traduce una librería sin nombres ni tablas que digan dónde empieza cada función, con siete
  casos difíciles, como lo están el motor de sonido y los saltos disfrazados del mod. SQLite, Lua, Opus, Vorbis, Box2D
  y game-music-emu, compilados con GCC 4.9 y traducidos así, dan el mismo resultado que en ARM64 con `-O2`, `-O3` y `-Os`.
- En Cemu, un juego de mentira toca una onda por OpenSL ES: en 6 segundos grabados no falta ni sobra una muestra.
- Un programa de 11 librerías del tamaño del juego (OpenCV, FreeType y otras: 454 MiB de C) se compila con
  `build.py` en unos 20 minutos con 4 núcleos. Son 111 MiB de código, en un `.wuhb` de 72 MiB. En Cemu
  arranca y FreeType, al final del todo, dibuja las mismas 584 letras que en el PC, pero solo con
  `--force-interpreter`: con el recompilador de Cemu se cierra. Aún no se ha probado en una consola.
- `make count` cuenta las instrucciones ejecutadas por cada kernel, nativo y recompilado.
- La Wii U admite 224 MiB de código, pero Aroma solo da 64 a los `.wuhb`. Una librería de 27 MiB (OpenCV) se traduce entera en
  96 s; en una muestra de sus archivos, el compilador de Wii U da 4,0 veces el tamaño con `-O2` y 3,6 con
  `-Os`. Compilarla entera serían unos 73 o 44 minutos de CPU.
- El APK de Reflourished 1.5.0 solo trae ARM64: 22,4 MiB de código en `libPVZ2`, 3,9 en `libRFLib` y
  0,6 en `libc++_shared`. Con ese crecimiento serían entre 96 y 108 MiB. Se traduce el 99,96 % de las
  78 285 funciones encontradas en `libPVZ2`.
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

1. Jugar niveles sin que se trabe. `pvz2.txt`, en la SD, dice hasta dónde llega el juego y qué pide por primera vez. Cada 30
   segundos anota además la velocidad, la memoria y las funciones en las que pasa más tiempo. Lo de `carry.py` explica dos de
   los cierres vistos, pero falta confirmarlo en la consola.
2. Que cargue antes: la primera imagen tarda más de 30 segundos.
3. Las instrucciones poco comunes que `recomp.py apk` siga marcando como `missing`: quedan las de cifrado (AES y SHA).
4. Importaciones: están texto, números, fechas, memoria, archivos, zlib, hilos, `setjmp`, sonido (OpenSL ES sobre AX) y
   Java (JNI). La red y los procesos dan error.
5. Ver las excepciones de C++ en la consola: funcionan en el emulador, y en el menú el juego no lanza ninguna. `pvz2.txt`
   anota cada sitio que lanza una y cuántas van.

Límite conocido: los atómicos de 64 bits usan un candado, porque la CPU es de 32; una escritura normal a
la misma dirección no lo respeta.

El programa lleva dentro CafeGLSL, de Exzap (licencia MIT, basado en Mesa), que compila los shaders en la consola. Las
letras de `wiiu/font.h` vienen de [font8x8](https://github.com/dhepper/font8x8), de dominio público.

Si más adelante se reutiliza código del runtime de Reflourished-Darwin, este proyecto deberá
respetar su licencia (GPLv2).
