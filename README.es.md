# WUP Desktop

🇬🇧 [English version](README.md) · 🇪🇸 Español

Usa el **GamePad de una Wii U como segunda pantalla y como mando del PC**, en Linux (KDE Plasma / Wayland).
Está construido sobre [wup-stream](https://github.com/ravensclawx/wup-stream), que se encarga del protocolo
con el GamePad (vídeo H.264, audio y lectura de sensores).

- **Pantalla:** manda al GamePad un monitor, una ventana o un monitor virtual de 854×480.
- **Mando virtual:** botones, sticks y vibración como mando para juegos y emuladores.
- **Táctil virtual:** la pantalla del GamePad como pantalla táctil del escritorio.
- **Giroscopio y acelerómetro por DSU** (`127.0.0.1:26760`), el protocolo Cemuhook que entiende CEMU.
- **Audio** del PC al GamePad, opcionalmente por una salida virtual «WUP GamePad».
- **Reconexión automática** si el GamePad se cae, sin perder el mando virtual.
- **Controles de escritorio** con el GamePad: volumen, lanzador, multimedia, captura de pantalla.
- **Modo «solo mando»**, sin captura de pantalla (y con la luz de la pantalla apagable).
- **`wup-motion-check.py`**: herramienta que mide cómo sale el movimiento por DSU y calcula los ajustes de ejes.
- **Interfaz en español e inglés**, con un selector arriba a la derecha de la ventana.

> Proyecto no oficial. No está afiliado a Nintendo. «Wii U» y «GamePad» son marcas de Nintendo.
> Este repositorio no contiene código, firmware ni claves de Nintendo. Necesitas tu propia consola con
> homebrew y la app **WUP Stream** de wup-stream instalada en ella (mira su README).

## Requisitos

- Una Wii U con homebrew y la app WUP Stream abierta, en la misma red que el PC.
- Linux con **KDE Plasma sobre Wayland** (desarrollado y probado en Fedora).
- Para compilar: `gcc`, `make`, `git`, `nasm`.
- Para ejecutar: `python3-gobject`, `gstreamer1-plugins-base`, `gstreamer1-plugins-good`,
  `pipewire-gstreamer`, `xdg-desktop-portal-kde`, `kscreen` y `krfb` (este último solo para `--virtual-native`).
- Opcional: `python3-pyside6` para la interfaz gráfica, `pactl` (`pipewire-pulseaudio` / `pulseaudio-utils`)
  para la salida de audio virtual, y `setpriv` (util-linux) para que `krfb` muera siempre con el programa.

```sh
# Fedora
sudo dnf install gcc make git nasm python3-gobject gstreamer1-plugins-base gstreamer1-plugins-good \
     pipewire-gstreamer xdg-desktop-portal-kde kscreen krfb python3-pyside6
```

## Instalación

```sh
git clone https://github.com/simonn22/wup-desktop wup-desktop
cd wup-desktop
sh build.sh
```

`build.sh` descarga y compila `wup-stream` en `../wup-stream` (en la versión con la que se ha probado este
proyecto; para otra: `WUP_STREAM_REF=<commit|etiqueta> sh build.sh`), compila `desktop2pad` y crea una
entrada «WUP Desktop» en el menú de aplicaciones.

Para el mando y el táctil virtuales (una sola vez):

```sh
sudo cp 99-wup-uinput.rules /etc/udev/rules.d/
echo uinput | sudo tee /etc/modules-load.d/uinput.conf
sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger
```

> Si actualizas el código, vuelve a ejecutar `sh build.sh`: el lanzador avisa si el binario es más antiguo
> que las fuentes.

## Uso

Abre WUP Stream en la consola y lanza:

```sh
./wup-desktop-gui.py                 # interfaz gráfica
./wup-desktop.py                     # monitor real (el portal de KDE pregunta cuál)
./wup-desktop.py --virtual           # monitor virtual de KDE
./wup-desktop.py --window            # una ventana concreta
./wup-desktop.py --gamepad-only --image fondo.png   # solo mando, con una imagen fija en el GamePad
./wup-desktop.py --gamepad-only --screen-off        # solo mando, con la pantalla del GamePad apagada
./wup-desktop.py --help              # todas las opciones
```

Combinaciones habituales:

```sh
./wup-desktop.py --virtual --audio                       # con audio (suena también en el PC)
./wup-desktop.py --virtual --audio-sink --audio-sink-default   # el audio va solo al GamePad
./wup-desktop.py --virtual --desktop-controls            # con controles de escritorio
```

La interfaz sigue por defecto el idioma del sistema (español o inglés). Cámbialo con el selector de arriba a la
derecha de la ventana; se aplica la próxima vez que abras la aplicación. Los mensajes del backend y de las
herramientas de línea de comandos (también el panel de registro) están, por ahora, solo en español.

Solo puede haber una instancia a la vez. Si algo quedó colgado tras un cierre brusco: `./wup-desktop.py --cleanup`.

### Controles de escritorio (`--desktop-controls`)

Una tecla del GamePad hace de modificador (**TV** por defecto, que ningún juego usa; `--desktop-key home` para HOME).
Mientras está pulsada, el resto de botones no llegan al mando virtual:

| Pulsación | Acción |
|---|---|
| Modificador solo | Lanzador de aplicaciones |
| + PLUS / MINUS | Volumen +/− (se repite al mantener) |
| + X | Silenciar |
| + A | Reproducir / pausa |
| + izquierda / derecha | Pista anterior / siguiente |
| + R3 | Captura de pantalla |
| + arriba / abajo | Brillo de la pantalla del GamePad |
| + ZL | Apagar / encender la pantalla del GamePad |

Las teclas salen por un teclado virtual («WUP GamePad Escritorio»).

## Movimiento en CEMU (giroscopio por DSU)

En CEMU añade un controlador **DSU** apuntando a `127.0.0.1:26760`. CEMU fusiona acelerómetro y giroscopio, así que
ambos tienen que estar en los mismos ejes y en la convención de un DualShock 4 / Switch Pro. Los ejes del
acelerómetro y del giroscopio del GamePad pueden tener órdenes distintos, por eso tienen mapas independientes
(`--axis-map` para el giro, `--accel-map` para la gravedad, más `--gyro-flip` / `--accel-flip` y `--gyro-scale`).

Para calcularlos, con el programa en marcha y el GamePad conectado:

```sh
./wup-motion-check.py --apply --save-default
```

Te pide tres posturas quietas (se detectan solas) y unos 12 s de giros suaves, y guarda el resultado en tu
configuración (`--save-default` lo guarda también como valor por defecto del proyecto, en `defaults.json`).
Después reinicia `wup-desktop`. Por defecto solo corrige el acelerómetro; añade `--fix-gyro` si el giroscopio
también está desalineado. `--selftest` prueba el algoritmo sin GamePad.

> La convención objetivo sale de servidores DSU que funcionan con CEMU (plano boca arriba = −1 g en Y, borde
> superior al techo = +1 g en Z, borde izquierdo al techo = +1 g en X). El último paso, qué hace CEMU con esos
> datos, no se ha podido verificar leyendo su código: valídalo en un juego y, si algún giro sale invertido,
> ajusta el flip de ese eje en la pestaña **Giroscopio** (**Gyroscope** si la interfaz está en inglés).

## Configuración

- Tus ajustes: `~/.config/wup-desktop/config.json` (los guarda la GUI).
- Valores por defecto de una instalación nueva: `defaults.json`, junto al programa. Tu configuración manda sobre él.

## Pruebas

```sh
sh tests/run.sh
```

Prueban, sin necesidad de GamePad, la lógica de los controles de escritorio, el anillo de audio (con una
simulación de deriva de reloj), el algoritmo de calibración y la traducción de la interfaz (con un Qt
simulado, sin necesitar PySide6). `tests/fake_gamepad.py` simula un GamePad por UDP
con física realista y sirve para probar de punta a punta el backend real y `wup-motion-check.py`.

## Estructura

| Archivo | Qué es |
|---|---|
| `desktop2pad.c` | Backend: habla con el GamePad (libwupstream), reconecta, y publica mando, táctil, DSU y audio |
| `inputs.c`, `padmap.h` | Mando, táctil y teclado virtuales (uinput) y servidor DSU |
| `audiopipe.h` | Anillo de audio con ritmo de 800,8 muestras por frame de vídeo |
| `desktop.h` | Lógica de los controles de escritorio |
| `wup-desktop.py` | Lanzador: captura con el portal de KDE + GStreamer y gestiona el backend |
| `wupclean.py` | Ciclo de vida de `krfb`, de la salida de audio virtual y bloqueo de instancia única |
| `wupcore.py`, `wup-desktop-gui.py` | Configuración y interfaz gráfica (PySide6) |
| `i18n.py` | Idiomas de la interfaz: el español es el idioma de origen y el inglés es un diccionario |
| `wup-motion-check.py` | Calibración del movimiento por DSU |

## Problemas frecuentes

- **«Opción desconocida» al arrancar:** el binario es de una versión anterior. Ejecuta `sh build.sh`.
- **No se crea el mando virtual:** falta la regla udev o el módulo `uinput` (ver Instalación).
- **No encuentra el GamePad:** abre WUP Stream en la consola y comprueba que estáis en la misma red.
- **CEMU cree que el GamePad mira al suelo:** ejecuta `wup-motion-check.py` (ver arriba).

## Créditos y licencia

- Basado en **[wup-stream](https://github.com/ravensclawx/wup-stream)** de ravensclawx (GPL-3.0-or-later).
  La librería `libwupstream` enlaza x264 (GPL-2.0-or-later) con un parche para el GamePad.
- Parte del código se ha escrito con ayuda de asistentes de IA (Gemini y Claude).

Copyright (C) 2026 simonn22. Licencia **GPL-3.0-or-later**: consulta [LICENSE](LICENSE).
Como el programa enlaza `libwupstream` (y con ella x264), cualquier versión modificada que distribuyas también
debe publicarse bajo una licencia GPL compatible, con su código fuente. Por eso este repositorio no incluye
binarios: se compila con `build.sh`.
