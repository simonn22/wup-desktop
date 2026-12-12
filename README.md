# WUP Desktop (C++20 / Qt 6)

🇪🇸 [Versión en español](README.es.md) · 🇬🇧 English

Use a **Wii U GamePad as a second screen and PC controller** on **Linux (Wayland & X11)** and **Windows 10/11**.
Built in **C++20 + Qt 6** on top of `libwupstream` from [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) as a single native binary with zero Python dependencies and in-memory video/audio delivery.

- **Display:** real monitor, specific window, or 854×480 virtual monitor (Wayland Portal/PipeWire, X11, or DXGI/D3D11 + Virtual Display Driver on Windows).
- **Virtual gamepad:** buttons, sticks, and software PWM rumble (`/dev/uinput` on Linux, **ViGEmBus** on Windows).
- **Virtual touchscreen:** desktop touch input (`/dev/uinput` + automatic display mapping on Linux; Windows Touch Injection on Windows).
- **Gyroscope & accelerometer over DSU** (`127.0.0.1:26760`), compatible with Cemu.
- **Audio** from PC to GamePad (PipeWire/PulseAudio with optional virtual sink on Linux; WASAPI Loopback on Windows).
- **Auto-reconnect**, **desktop controls** (volume, launcher, media, brightness, screen toggle, mouse mode), and **motion calibration** (`--motion-check`).
- **Bilingual GUI (Spanish / English)**.

> Unofficial project, not affiliated with Nintendo. Requires your own Wii U GamePad running [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) (**Stream**).

## Windows 10/11 Installation (all-in-one installer)

Download and run `wup-desktop-<version>-windows-x64-setup.exe` from [GitHub Releases](https://github.com/simonn22/wup-desktop/releases). Everything is bundled and installed automatically (no manual dependencies required):

- `wup-desktop.exe` + Qt 6 and C++ runtime DLLs.
- **ViGEmBus** virtual Xbox 360 gamepad driver + `ViGEmClient.dll`.
- Signed **Virtual Display Driver** (854×480 virtual monitor for `--virtual`).
- **Windows Defender Firewall** UDP rule for Wii U GamePad traffic.

### Building on Windows from source (MSYS2 UCRT64)

```sh
pacman -S --needed git make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-qt6-base
git clone --depth 1 https://github.com/ravensclawx/wup-homebrew .deps/wup-homebrew
(cd .deps/wup-homebrew/libwupstream && sh build.sh)
cmake --preset windows-mingw-release
cmake --build build-windows
ctest --test-dir build-windows --output-on-failure
```

Build the all-in-one installer (requires Inno Setup 6):

```powershell
.\packaging\windows\bundle-windows.ps1 -Version 2.0.0
```

## Building on Linux

```sh
sh build.sh
```

One-time `uinput` setup for virtual gamepad & touch:

```sh
sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/
echo uinput | sudo tee /etc/modules-load.d/uinput.conf
sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger
```

## Usage & Tests

```sh
./build-linux/wup-desktop               # launch GUI
./build-linux/wup-desktop --virtual     # CLI virtual monitor mode
./build-linux/wup-desktop --doctor      # system diagnostics
./build-linux/wup-desktop --help        # all options
sh tests/run.sh                         # C++ unit test suite (CTest)
```

## License

Copyright (C) 2026 simonn22. **GPL-3.0-or-later** ([LICENSE](LICENSE)).
Links `libwupstream` (GPL-3.0-or-later) and patched `x264` (GPL-2.0-or-later); every release ships `complete-source.tar.gz` with full corresponding source code.
