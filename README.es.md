# WUP Desktop (C++20 / Qt 6)

🇬🇧 [English version](README.md) · 🇪🇸 Español

Usa el **GamePad de una Wii U como segunda pantalla y como mando del PC**, en **Linux (Wayland y X11)** y **Windows 10/11**.
Está escrito en **C++20 + Qt 6** sobre `libwupstream` de [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) en un único binario sin dependencias de Python ni pipes intermedios de vídeo/audio.

- **Pantalla:** monitor real, ventana concreta o monitor virtual de 854×480 (Wayland Portal/PipeWire, X11, o DXGI/D3D11 + Virtual Display Driver en Windows).
- **Mando virtual:** botones, sticks y vibración PWM (`/dev/uinput` en Linux, **ViGEmBus** en Windows).
- **Táctil virtual:** pantalla táctil del escritorio (`/dev/uinput` + mapeo automático en Linux; Windows Touch Injection en Windows).
- **Giroscopio y acelerómetro por DSU** (`127.0.0.1:26760`), compatible con CEMU.
- **Audio** del PC al GamePad (PipeWire/PulseAudio con salida virtual en Linux; WASAPI Loopback en Windows).
- **Reconexión automática** y **controles de escritorio** (volumen, lanzador, multimedia, brillo, pantalla, modo ratón).
- **Calibración de movimiento** integrada en la GUI y en CLI (`--motion-check` / `--motion-selftest`).
- **Interfaz en español e inglés** con selector arriba a la derecha.

> Proyecto no oficial. No está afiliado a Nintendo. Necesitas tu propio GamePad de Wii U con [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) (**Stream**).

## Instalación en Windows 10/11 (instalador todo-en-uno)

Descarga `wup-desktop-<versión>-windows-x64-setup.exe` desde [GitHub Releases](https://github.com/simonn22/wup-desktop/releases) y ejecútalo. El instalador incluye y configura automáticamente todo lo necesario (sin instalar dependencias manuales):

- `wup-desktop.exe` + librerías Qt 6 y runtime C++.
- **ViGEmBus** (mando virtual Xbox 360 + vibración) y `ViGEmClient.dll`.
- **Virtual Display Driver** firmado (monitor virtual 854×480 para `--virtual`).
- Regla de **Windows Defender Firewall** para tráfico UDP del GamePad.

### Compilar en Windows desde fuente (MSYS2 UCRT64)

```sh
pacman -S --needed git make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-qt6-base
git clone --depth 1 https://github.com/ravensclawx/wup-homebrew .deps/wup-homebrew
(cd .deps/wup-homebrew/libwupstream && sh build.sh)
cmake --preset windows-mingw-release
cmake --build build-windows
ctest --test-dir build-windows --output-on-failure
```

Para generar el instalador todo-en-uno (requiere Inno Setup 6):

```powershell
.\packaging\windows\bundle-windows.ps1 -Version 2.0.0
```

## Instalación y compilación en Linux

Requisitos para compilar: `g++` (C++20), `cmake`, `ninja` (opcional), `make`, `git`, `nasm`, `qt6-qtbase-devel` / `qt6-base-dev` y GStreamer (`gstreamer1-plugins-base`, `gstreamer1-plugins-good`, `pipewire-gstreamer` + portal de tu escritorio).

```sh
sh build.sh
```

Para el mando y el táctil virtuales (una sola vez):

```sh
sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/
echo uinput | sudo tee /etc/modules-load.d/uinput.conf
sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger
```

## Uso

```sh
./build-linux/wup-desktop                     # abre la interfaz gráfica
./build-linux/wup-desktop --virtual           # monitor virtual desde consola
./build-linux/wup-desktop --gamepad-only      # modo solo mando
./build-linux/wup-desktop --doctor            # diagnóstico del sistema
./build-linux/wup-desktop --motion-check --apply
./build-linux/wup-desktop --help              # todas las opciones
```

## Pruebas

```sh
sh tests/run.sh
```

## Estructura

```text
wup-desktop/
├── CMakeLists.txt, CMakePresets.json
├── src/
│   ├── core/                # Núcleo multiplataforma (sesión, padmap, audiopipe, rumble, DSU, motion_check, config)
│   ├── platform/
│   │   ├── interfaces.h     # Abstracciones IVideoCapture, IAudioCapture, IVirtualInput, IDesktopEnv
│   │   ├── linux/           # uinput, GStreamer appsink, QtDBus (portal/KWin), KDE/GNOME/Sway/Hyprland/X11
│   │   └── windows/         # DXGI/D3D11, WASAPI Loopback, ViGEmBus, Touch Injection, SendInput, VDD
│   ├── cli/                 # Punto de entrada unificado CLI + GUI
│   └── gui/                 # Interfaz gráfica nativa Qt 6 Widgets (ES/EN)
├── packaging/windows/       # Instalador Inno Setup todo-en-uno y scripts de drivers
├── config/                  # defaults.json y regla udev Linux
└── tests/                   # Tests C++ (CTest) + simulador UDP fake_gamepad.py
```

## Licencia

Copyright (C) 2026 simonn22. Licencia **GPL-3.0-or-later** ([LICENSE](LICENSE)).
Enlaza `libwupstream` (GPL-3.0-or-later) y `x264` parcheado (GPL-2.0-or-later); cada release publica el código fuente completo correspondiente en `complete-source.tar.gz`.
