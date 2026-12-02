# WUP Desktop

🇬🇧 [English version](README.md) · 🇪🇸 Español

> [!WARNING]
> **Rama experimental y no comprobada (`universal-linux`):** el soporte añadido para GNOME, Hyprland, Sway,
> wlroots/COSMIC y X11 **todavía no se ha probado en equipos reales** fuera de KDE Plasma / Wayland (solo ha pasado
> pruebas unitarias). Puede contener errores; si encuentras alguno, compártelo junto a la salida de
> `./bin/wup-desktop --doctor`.

Usa el **GamePad de una Wii U como segunda pantalla y como mando del PC**, en Linux (**Wayland** y **X11**: KDE Plasma, GNOME, Hyprland, Sway, wlroots, XFCE, Cinnamon, etc.).
Está construido sobre `libwupstream` de [wup-homebrew](https://github.com/ravensclawx/wup-homebrew), que se encarga del protocolo
con el GamePad (vídeo H.264, audio y lectura de sensores).

### Cambios aplicados en esta rama (`universal-linux`, experimental)

- **Abstracción de entorno gráfico (`wup_desktop/desktop.py`):** detección automática de Wayland / X11 y del escritorio/compositor (KDE Plasma, GNOME/Ubuntu/Pop, Hyprland, Sway, COSMIC, wlroots, XFCE, Cinnamon, MATE, i3).
- **Portal ScreenCast Wayland universal (`wup_desktop/cli.py`):** negociación de `version` (solo envía `persist_mode`/`restore_token` si `>= 4`), `AvailableCursorModes` y mensajes claros con el paquete `xdg-desktop-portal-*` recomendado para cada escritorio.
- **Soporte GNOME (Wayland):** enumeración de salidas por `org.gnome.Mutter.DisplayConfig` (con respaldo `gdctl`), asignación automática del táctil vía GSettings (`org.gnome.desktop.peripherals.touchscreen`, restaurando el valor anterior al salir) y soporte de monitor virtual vía portal `VIRTUAL` (con negociación de 854×480 en `--virtual-native`).
- **Soporte Sway y Hyprland (Wayland):** enumeración de salidas (`swaymsg` / `hyprctl`), asignación automática del táctil y creación/limpieza automática de monitores virtuales headless 854×480 (también cuando el portal no anuncia `VIRTUAL`).
- **Emparejamiento automático de táctil en monitores reales:** usa la geometría (`position`/`size`) del stream del portal para detectar qué monitor se eligió.
- **Soporte X11:** captura directa con GStreamer `ximagesrc`, selección de monitor con `xrandr` (`--output NOMBRE`), selección de ventana con `xdotool`/`xwininfo` y asignación del táctil con `xinput`.
- **Audio en sistemas sin PipeWire:** respaldo automático a `pulsesrc` usando el `.monitor` de la salida predeterminada vía `pactl`.
- **Diagnóstico (`--doctor`), GUI y limpieza (`--cleanup`):** comprobaciones adaptadas al escritorio detectado, etiquetas multi-escritorio en español/inglés, `desktopFileName` para el icono en Wayland/GNOME y limpieza de salidas headless huérfanas de Hyprland.
- **Pruebas unitarias (`tests/test_desktop_env.py`):** cobertura de detección de entornos, parsers de salidas/táctil y emparejamiento de geometría.

- **Pantalla:** manda al GamePad un monitor, una ventana o un monitor virtual de 854×480.
- **Mando virtual:** botones, sticks y vibración como mando para juegos y emuladores.
- **Táctil virtual:** la pantalla del GamePad como pantalla táctil del escritorio.
- **Giroscopio y acelerómetro por DSU** (`127.0.0.1:26760`), el protocolo Cemuhook que entiende CEMU.
- **Audio** del PC al GamePad, opcionalmente por una salida virtual «WUP GamePad».
- **Reconexión automática** si el GamePad se cae, sin perder el mando virtual.
- **Controles de escritorio** con el GamePad: volumen, lanzador, multimedia, captura de pantalla.
- **Modo «solo mando»**, sin captura de pantalla (y con la luz de la pantalla apagable).
- **`bin/wup-motion-check`**: herramienta que mide cómo sale el movimiento por DSU y calcula los ajustes de ejes.
- **Interfaz en español e inglés**, con un selector arriba a la derecha de la ventana.

> Proyecto no oficial. No está afiliado a Nintendo. «Wii U» y «GamePad» son marcas de Nintendo.
> Este repositorio no contiene código, firmware ni claves de Nintendo. Necesitas tu propio GamePad de Wii U con
> [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) instalado (su Homebrew Menu incluye **Stream**; mira su README).

## Requisitos

- Un GamePad de Wii U con wup-homebrew y **Stream** abierto (pulsa **-** en el Homebrew Menu), en la misma red que el PC.
- **Linux con Wayland o X11**:
  - **Wayland** (KDE Plasma, GNOME, Hyprland, Sway, COSMIC, wlroots): captura por `xdg-desktop-portal` + PipeWire (`pipewire-gstreamer`).
    - Monitor virtual (`--virtual` / `--virtual-native`): portal de KDE o GNOME, `krfb` en KDE, o salida headless en Sway y Hyprland.
    - Táctil automático al monitor: KWin D-Bus (KDE), Mutter + GSettings (GNOME), `swaymsg` (Sway) y `hyprctl` (Hyprland).
  - **X11** (GNOME X11, KDE X11, XFCE, Cinnamon, MATE, i3…): captura directa con `ximagesrc`, selección de monitor con `xrandr`, táctil con `xinput` y ventana con `xdotool`/`xwininfo` (sin monitor virtual).
- Para compilar: `gcc`, `make`, `git`, `nasm`.
- Para ejecutar: `python3-gobject`, `gstreamer1-plugins-base`, `gstreamer1-plugins-good`, `pipewire-gstreamer` (Wayland) y el portal de tu escritorio (`xdg-desktop-portal-gnome`, `xdg-desktop-portal-kde`, `xdg-desktop-portal-hyprland` o `xdg-desktop-portal-wlr`).
- Opcional: `python3-pyside6` para la interfaz gráfica, `pactl` (`pipewire-pulseaudio` / `pulseaudio-utils`) para la salida de audio virtual, `kscreen` + `krfb` + `setpriv` (KDE `--virtual-native`), `xrandr`/`xinput`/`xdotool` (X11).

```sh
# Fedora (Wayland: añade el portal de tu escritorio, p. ej. xdg-desktop-portal-gnome o xdg-desktop-portal-kde)
sudo dnf install gcc make git nasm python3-gobject gstreamer1-plugins-base gstreamer1-plugins-good \
     pipewire-gstreamer xdg-desktop-portal-gnome python3-pyside6

# Ubuntu / Debian
sudo apt install gcc make git nasm python3-gi gir1.2-gstreamer-1.0 gstreamer1.0-plugins-base \
     gstreamer1.0-plugins-good gstreamer1.0-pipewire xdg-desktop-portal-gnome pulseaudio-utils

# Arch Linux
sudo pacman -S gcc make git nasm python-gobject gst-plugins-base gst-plugins-good \
     gst-plugin-pipewire pyside6
```

Puedes comprobar qué está disponible en tu escritorio en cualquier momento con `./bin/wup-desktop --doctor`.

## Instalación

```sh
git clone https://github.com/simonn22/wup-desktop wup-desktop
cd wup-desktop
sh build.sh
```

`build.sh` usa una copia local en `../wup-homebrew` o `../wup-homebrew-main` (o clona `wup-homebrew` en
`../wup-homebrew`; puedes personalizarlo con `WUP_HOMEBREW=/ruta/a/wup-homebrew` y/o
`WUP_HOMEBREW_REF=<commit|etiqueta|rama> sh build.sh`), compila `libwupstream`, compila `desktop2pad` y crea una
entrada «WUP Desktop» en el menú de aplicaciones.

Para el mando y el táctil virtuales (una sola vez):

```sh
sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/
echo uinput | sudo tee /etc/modules-load.d/uinput.conf
sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger
```

> Si actualizas el código, vuelve a ejecutar `sh build.sh`: el lanzador avisa si el binario es más antiguo
> que las fuentes.

## Uso

Abre **Stream** en el GamePad (pulsa **-** en el Homebrew Menu) y lanza:

```sh
./bin/wup-desktop-gui                 # interfaz gráfica
./bin/wup-desktop                     # monitor real (portal en Wayland; monitor primario o --output en X11)
./bin/wup-desktop --virtual           # monitor virtual (KDE, GNOME, Sway, Hyprland)
./bin/wup-desktop --window            # una ventana concreta
./bin/wup-desktop --gamepad-only --image fondo.png   # solo mando, con una imagen fija en el GamePad
./bin/wup-desktop --gamepad-only --screen-off        # solo mando, con la pantalla del GamePad apagada
./bin/wup-desktop --help              # todas las opciones
```

Combinaciones habituales:

```sh
./bin/wup-desktop --virtual --audio                       # con audio (suena también en el PC)
./bin/wup-desktop --virtual --audio-sink --audio-sink-default   # el audio va solo al GamePad
./bin/wup-desktop --gamepad-only --screen-off --audio-sink --audio-sink-default  # mando + auriculares en el pad
./bin/wup-desktop --virtual --desktop-controls            # con controles de escritorio
./bin/wup-desktop --virtual --hw-scale                    # escalado por GPU (VA-API) con respaldo a CPU
./bin/wup-desktop --doctor                                # diagnóstico del sistema (uinput, GStreamer, firewall...)
./bin/wup-desktop --profile cemu                          # cargar preset integrado (cemu, steam, second_screen) o perfil guardado
```

La interfaz sigue por defecto el idioma del sistema (español o inglés). Cámbialo con el selector de arriba a la
derecha de la ventana; se aplica la próxima vez que abras la aplicación. Los mensajes del backend y de las
herramientas de línea de comandos (también el panel de registro) están, por ahora, solo en español.

Solo puede haber una instancia a la vez. Si algo quedó colgado tras un cierre brusco: `./bin/wup-desktop --cleanup`.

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
| + L3 | Activar / desactivar modo ratón (stick izq.: cursor, der.: rueda, A/ZR: izq., B/ZL: der, X: medio, L/R: atrás/adelante) |

Las teclas salen por un teclado virtual («WUP GamePad Escritorio»).

## Movimiento en CEMU (giroscopio por DSU)

En CEMU añade un controlador **DSU** apuntando a `127.0.0.1:26760`. CEMU fusiona acelerómetro y giroscopio, así que
ambos tienen que estar en los mismos ejes y en la convención de un DualShock 4 / Switch Pro. Los ejes del
acelerómetro y del giroscopio del GamePad pueden tener órdenes distintos, por eso tienen mapas independientes
(`--axis-map` para el giro, `--accel-map` para la gravedad, más `--gyro-flip` / `--accel-flip` y `--gyro-scale`).

Para calcularlos, con el programa en marcha y el GamePad conectado:

```sh
./bin/wup-motion-check --apply --save-default
```

Te pide tres posturas quietas (se detectan solas) y unos 12 s de giros suaves, y guarda el resultado en tu
configuración (`--save-default` lo guarda también como valor por defecto del proyecto, en `config/defaults.json`).
Después reinicia `wup-desktop`. Por defecto solo corrige el acelerómetro; añade `--fix-gyro` si el giroscopio
también está desalineado. `--selftest` prueba el algoritmo sin GamePad.

> La convención objetivo sale de servidores DSU que funcionan con CEMU (plano boca arriba = −1 g en Y, borde
> superior al techo = +1 g en Z, borde izquierdo al techo = +1 g en X). El último paso, qué hace CEMU con esos
> datos, no se ha podido verificar leyendo su código: valídalo en un juego y, si algún giro sale invertido,
> ajusta el flip de ese eje en la pestaña **Giroscopio** (**Gyroscope** si la interfaz está en inglés).

## Configuración

- Tus ajustes: `~/.config/wup-desktop/config.json` (los guarda la GUI).
- Valores por defecto de una instalación nueva: `config/defaults.json`. Tu configuración manda sobre él.

## Pruebas

```sh
sh tests/run.sh
```

Prueban, sin necesidad de GamePad, la lógica de los controles de escritorio, el anillo de audio (con una
simulación de deriva de reloj), el algoritmo de calibración y la traducción de la interfaz (con un Qt
simulado, sin necesitar PySide6). `tests/fake_gamepad.py` simula un GamePad por UDP
con física realista y sirve para probar de punta a punta el backend real y `bin/wup-motion-check`.

## Estructura

```text
wup-desktop/
├── backend/                  # Backend en C (compilado -> build/desktop2pad)
│   ├── desktop2pad.c         # Protocolo GamePad (libwupstream), vídeo, audio y reconexión
│   ├── inputs.c, inputs.h    # Mando, táctil y teclado virtuales (uinput) + servidor DSU
│   ├── padmap.h              # Normalización de sticks, táctil y sensores
│   ├── audiopipe.h           # Anillo de audio con ritmo de 800,8 muestras/frame
│   ├── desktop.h             # Lógica de los controles de escritorio
│   ├── rumble.h              # Modulación PWM por software para la vibración
│   └── ctrl.h                # Canal de control en vivo por socket Unix (ajustes sin reiniciar)
├── wup_desktop/              # Paquete Python
│   ├── cli.py                # Lanzador: portal Wayland / X11 + GStreamer y gestión del backend
│   ├── desktop.py            # Detección de escritorio, salidas, táctil y monitor virtual (KDE/GNOME/Sway/Hyprland/X11)
│   ├── gui.py                # Interfaz gráfica (PySide6)
│   ├── i18n.py               # Idiomas de la interfaz (español de origen, inglés en diccionario)
│   ├── core.py               # Configuración, argumentos y parser de telemetría
│   ├── clean.py              # Limpieza de monitores virtuales, salida de audio virtual y bloqueo único
│   ├── doctor.py             # Diagnóstico del sistema (--doctor) y enumeración de audio/salidas
│   └── motion_check.py       # Calibración del movimiento por DSU
├── bin/                      # Comandos ejecutables (wup-desktop, wup-desktop-gui, wup-motion-check)
├── config/                   # defaults.json y regla udev (99-wup-uinput.rules)
├── tests/                    # Pruebas automatizadas y simulador UDP (fake_gamepad.py)
└── build.sh                  # Compila build/desktop2pad y crea la entrada en el menú
```

## Problemas frecuentes

- **«Opción desconocida» al arrancar:** el binario es de una versión anterior. Ejecuta `sh build.sh`.
- **No se crea el mando virtual:** falta la regla udev o el módulo `uinput` (ver Instalación).
- **No encuentra el GamePad:** abre **Stream** en el GamePad (pulsa **-** en el Homebrew Menu) y comprueba que estáis en la misma red.
- **CEMU cree que el GamePad mira al suelo:** ejecuta `./bin/wup-motion-check` (ver arriba).

## Créditos y licencia

- Basado en `libwupstream` de **[wup-homebrew](https://github.com/ravensclawx/wup-homebrew)** de ravensclawx (GPL-3.0-or-later).
  La librería `libwupstream` enlaza x264 (GPL-2.0-or-later) con un parche para el GamePad.
- Parte del código se ha escrito con ayuda de asistentes de IA (Gemini y Claude).

Copyright (C) 2026 simonn22. Licencia **GPL-3.0-or-later**: consulta [LICENSE](LICENSE).
Como el programa enlaza `libwupstream` (y con ella x264), cualquier versión modificada que distribuyas también
debe publicarse bajo una licencia GPL compatible, con su código fuente. Por eso este repositorio no incluye
binarios: se compila con `build.sh`.
