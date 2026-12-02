# WUP Desktop

🇬🇧 English · 🇪🇸 [Versión en español](README.es.md)

> [!WARNING]
> **Experimental and untested branch (`universal-linux`):** the added support for GNOME, Hyprland, Sway,
> wlroots/COSMIC and X11 **has not yet been tested on real machines** outside KDE Plasma / Wayland (unit-tested
> only). Expect rough edges; if you hit an issue, please include the output of `./bin/wup-desktop --doctor`.

Use a **Wii U GamePad as a second screen and as a PC controller** on Linux (**Wayland** and **X11**: KDE Plasma, GNOME, Hyprland, Sway, wlroots, XFCE, Cinnamon, etc.).
It is built on `libwupstream` from [wup-homebrew](https://github.com/ravensclawx/wup-homebrew), which handles the GamePad
protocol (H.264 video, audio and sensor reading).

### Changes applied in this branch (`universal-linux`, experimental)

- **Desktop environment abstraction (`wup_desktop/desktop.py`):** automatic detection of Wayland / X11 and desktop/compositor (KDE Plasma, GNOME/Ubuntu/Pop, Hyprland, Sway, COSMIC, wlroots, XFCE, Cinnamon, MATE, i3).
- **Universal Wayland ScreenCast portal (`wup_desktop/cli.py`):** checks portal `version` (only sends `persist_mode`/`restore_token` on `>= 4`), negotiates `AvailableCursorModes`, and reports the recommended `xdg-desktop-portal-*` backend on D-Bus errors.
- **GNOME (Wayland) support:** output enumeration via `org.gnome.Mutter.DisplayConfig` (with `gdctl` fallback), automatic touch mapping via GSettings (`org.gnome.desktop.peripherals.touchscreen`, restored on exit), and virtual monitors via the portal `VIRTUAL` source (with 854×480 caps negotiation in `--virtual-native`).
- **Sway and Hyprland (Wayland) support:** output enumeration (`swaymsg` / `hyprctl`), automatic touch mapping, and automatic 854×480 headless virtual output creation/teardown (including automatic fallback when the portal does not expose `VIRTUAL`).
- **Automatic touch mapping on real monitors:** matches portal stream `position`/`size` against compositor outputs.
- **X11 support:** direct capture via GStreamer `ximagesrc`, monitor selection via `xrandr` (`--output NAME`), window picking via `xdotool`/`xwininfo`, and touch mapping via `xinput`.
- **Audio fallback on PulseAudio-only systems:** falls back to `pulsesrc` using the default sink `.monitor` via `pactl` when `pipewiresrc` is unavailable.
- **Diagnostics (`--doctor`), GUI and cleanup (`--cleanup`):** desktop-aware system checks, updated English/Spanish labels, `desktopFileName` for proper Wayland/GNOME window icons, and stale Hyprland headless output cleanup.
- **Unit tests (`tests/test_desktop_env.py`):** covers environment detection, output/touch parsers, and geometry matching.

- **Screen:** send a monitor, a window or an 854×480 virtual monitor to the GamePad.
- **Virtual gamepad:** buttons, sticks and rumble as a controller for games and emulators.
- **Virtual touch:** the GamePad screen as a touch screen for the desktop.
- **Gyroscope and accelerometer over DSU** (`127.0.0.1:26760`), the Cemuhook protocol that Cemu understands.
- **Audio** from the PC to the GamePad, optionally through a virtual "WUP GamePad" output.
- **Automatic reconnection** if the GamePad drops, without losing the virtual gamepad.
- **Desktop controls** from the GamePad: volume, launcher, media keys, screenshot.
- **"Gamepad only" mode**, with no screen capture (and with the GamePad screen backlight switchable off).
- **`bin/wup-motion-check`**: a tool that measures how motion comes out over DSU and works out the axis settings.
- **Interface in English and Spanish**, chosen from the selector at the top right of the window.

> Unofficial project, not affiliated with Nintendo. "Wii U" and "GamePad" are Nintendo trademarks.
> This repository contains no Nintendo code, firmware or keys. You need your own Wii U GamePad with
> [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) installed (its Homebrew Menu includes **Stream**; see its README).

## Requirements

- A Wii U GamePad running wup-homebrew with **Stream** open (press **-** in the Homebrew Menu), on the same network as the PC.
- **Linux with Wayland or X11**:
  - **Wayland** (KDE Plasma, GNOME, Hyprland, Sway, COSMIC, wlroots): capture via `xdg-desktop-portal` + PipeWire (`pipewire-gstreamer`).
    - Virtual monitor (`--virtual` / `--virtual-native`): KDE or GNOME portal, `krfb` on KDE, or headless outputs on Sway and Hyprland.
    - Automatic touch-to-monitor mapping: KWin D-Bus (KDE), Mutter + GSettings (GNOME), `swaymsg` (Sway) and `hyprctl` (Hyprland).
  - **X11** (GNOME X11, KDE X11, XFCE, Cinnamon, MATE, i3…): direct capture via `ximagesrc`, monitor selection via `xrandr`, touch mapping via `xinput` and window picking via `xdotool`/`xwininfo` (no virtual monitor).
- To build: `gcc`, `make`, `git`, `nasm`.
- To run: `python3-gobject`, `gstreamer1-plugins-base`, `gstreamer1-plugins-good`, `pipewire-gstreamer` (Wayland) and your desktop's portal backend (`xdg-desktop-portal-gnome`, `xdg-desktop-portal-kde`, `xdg-desktop-portal-hyprland` or `xdg-desktop-portal-wlr`).
- Optional: `python3-pyside6` for the graphical interface, `pactl` (`pipewire-pulseaudio` / `pulseaudio-utils`) for the virtual audio output, `kscreen` + `krfb` + `setpriv` (KDE `--virtual-native`), `xrandr`/`xinput`/`xdotool` (X11).

```sh
# Fedora (Wayland: install your desktop's portal, e.g. xdg-desktop-portal-gnome or xdg-desktop-portal-kde)
sudo dnf install gcc make git nasm python3-gobject gstreamer1-plugins-base gstreamer1-plugins-good \
     pipewire-gstreamer xdg-desktop-portal-gnome python3-pyside6

# Ubuntu / Debian
sudo apt install gcc make git nasm python3-gi gir1.2-gstreamer-1.0 gstreamer1.0-plugins-base \
     gstreamer1.0-plugins-good gstreamer1.0-pipewire xdg-desktop-portal-gnome pulseaudio-utils

# Arch Linux
sudo pacman -S gcc make git nasm python-gobject gst-plugins-base gst-plugins-good \
     gst-plugin-pipewire pyside6
```

Run `./bin/wup-desktop --doctor` at any time to check what is available on your desktop.

## Installation

```sh
git clone https://github.com/simonn22/wup-desktop
cd wup-desktop
sh build.sh
```

`build.sh` uses a local `../wup-homebrew` or `../wup-homebrew-main` checkout (or clones `wup-homebrew` into
`../wup-homebrew`; you can override with `WUP_HOMEBREW=/path/to/wup-homebrew` and/or
`WUP_HOMEBREW_REF=<commit|tag|branch> sh build.sh`), builds `libwupstream`, compiles `desktop2pad` and creates a
"WUP Desktop" entry in the application menu.

For the virtual gamepad and touch screen (once only):

```sh
sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/
echo uinput | sudo tee /etc/modules-load.d/uinput.conf
sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger
```

> If you update the code, run `sh build.sh` again: the launcher warns you when the binary is older than the
> sources.

## Usage

Open **Stream** on the GamePad (press **-** in the Homebrew Menu) and run:

```sh
./bin/wup-desktop-gui                 # graphical interface
./bin/wup-desktop                     # real monitor (portal on Wayland; primary or --output on X11)
./bin/wup-desktop --virtual           # virtual monitor (KDE, GNOME, Sway, Hyprland)
./bin/wup-desktop --window            # a specific window
./bin/wup-desktop --gamepad-only --image background.png   # gamepad only, with a still image on the GamePad
./bin/wup-desktop --gamepad-only --screen-off             # gamepad only, GamePad screen turned off
./bin/wup-desktop --help              # all options
```

Common combinations:

```sh
./bin/wup-desktop --virtual --audio                             # with audio (also plays on the PC)
./bin/wup-desktop --virtual --audio-sink --audio-sink-default   # audio goes to the GamePad only
./bin/wup-desktop --gamepad-only --screen-off --audio-sink --audio-sink-default  # controller + GamePad headphones
./bin/wup-desktop --virtual --desktop-controls                  # with desktop controls
./bin/wup-desktop --virtual --hw-scale                          # GPU scaling (VA-API) with CPU fallback
./bin/wup-desktop --doctor                                      # system diagnostics (uinput, GStreamer, firewall...)
./bin/wup-desktop --profile cemu                                # load a built-in preset (cemu, steam, second_screen) or saved profile
```

The interface follows your system language (Spanish or English) by default. Change it with the selector at the
top right of the window; it applies the next time you open the application. Messages printed by the backend and
by the command-line tools (including the log panel) are currently in Spanish only.

Only one instance can run at a time. If something was left behind after an abrupt shutdown:
`./bin/wup-desktop --cleanup`.

### Desktop controls (`--desktop-controls`)

One GamePad key acts as a modifier (**TV** by default, which no game uses; `--desktop-key home` for HOME).
While it is held, the other buttons do not reach the virtual gamepad:

| Press | Action |
|---|---|
| Modifier alone | Application launcher |
| + PLUS / MINUS | Volume up / down (repeats while held) |
| + X | Mute |
| + A | Play / pause |
| + left / right | Previous / next track |
| + R3 | Screenshot |
| + up / down | GamePad screen brightness |
| + ZL | Turn the GamePad screen off / on |
| + L3 | Toggle mouse mode (left stick: cursor, right: scroll, A/ZR: left click, B/ZL: right click, X: middle, L/R: back/forward) |

The keys are sent through a virtual keyboard ("WUP GamePad Escritorio").

## Motion in Cemu (gyroscope over DSU)

In Cemu, add a **DSU** controller pointing at `127.0.0.1:26760`. Cemu fuses the accelerometer and the
gyroscope, so both must use the same axes and follow the convention of a DualShock 4 / Switch Pro. The
GamePad's accelerometer and gyroscope can have different axis orders, which is why they have independent maps
(`--axis-map` for the gyro, `--accel-map` for gravity, plus `--gyro-flip` / `--accel-flip` and `--gyro-scale`).

To work them out, with the program running and the GamePad connected:

```sh
./bin/wup-motion-check --apply --save-default
```

It asks you for three still poses (detected automatically) and about 12 s of gentle rotations, and saves the
result in your configuration (`--save-default` also stores it as the project default, in `config/defaults.json`).
Then restart `wup-desktop`. By default it only corrects the accelerometer; add `--fix-gyro` if the gyroscope is
misaligned too. `--selftest` exercises the algorithm without a GamePad.

> The target convention comes from DSU servers that are known to work with Cemu (lying flat face up = −1 g on
> Y, top edge up = +1 g on Z, left edge up = +1 g on X). What Cemu does with that data could not be verified
> by reading its code: check it in a game and, if some rotation comes out inverted, adjust that axis' flip in
> the **Gyroscope** tab.

## Configuration

- Your settings: `~/.config/wup-desktop/config.json` (saved by the GUI).
- Defaults for a fresh install: `config/defaults.json`. Your configuration takes precedence.

## Tests

```sh
sh tests/run.sh
```

Without needing a GamePad, they test the desktop-controls logic, the audio ring buffer (with a simulated
clock drift), the calibration algorithm and the interface translation (with a simulated Qt, so PySide6 is not
needed). `tests/fake_gamepad.py` simulates a GamePad over UDP with realistic
physics and is used to test the real backend and `bin/wup-motion-check` end to end.

## Layout

```text
wup-desktop/
├── backend/                  # C backend (built into build/desktop2pad)
│   ├── desktop2pad.c         # GamePad protocol (libwupstream), video, audio & reconnect
│   ├── inputs.c, inputs.h    # Virtual gamepad, touch & keyboard (uinput) + DSU server
│   ├── padmap.h              # Stick, touch and sensor normalization
│   ├── audiopipe.h           # Audio ring buffer paced at 800.8 samples/frame
│   ├── desktop.h             # Desktop-controls logic
│   ├── rumble.h              # Software PWM modulation for rumble
│   └── ctrl.h                # Live Unix-socket control channel (apply settings without restart)
├── wup_desktop/              # Python package
│   ├── cli.py                # Launcher: Wayland portal / X11 capture + GStreamer & backend management
│   ├── desktop.py            # Desktop detection, outputs, touch mapping & virtual monitors (KDE/GNOME/Sway/Hyprland/X11)
│   ├── gui.py                # Graphical interface (PySide6)
│   ├── i18n.py               # Interface languages: Spanish source, English dictionary
│   ├── core.py               # Configuration, argument builder & telemetry parser
│   ├── clean.py              # Virtual monitor / audio sink lifecycle & single-instance lock
│   ├── doctor.py             # System diagnostics (--doctor) & audio/output discovery
│   └── motion_check.py       # Motion calibration over DSU
├── bin/                      # Executable entrypoints (wup-desktop, wup-desktop-gui, wup-motion-check)
├── config/                   # defaults.json and udev rule (99-wup-uinput.rules)
├── tests/                    # Automated tests and UDP GamePad simulator (fake_gamepad.py)
└── build.sh                  # Builds build/desktop2pad and installs the desktop menu entry
```

## Troubleshooting

- **"Opcion desconocida" (unknown option) at startup:** the binary is from an older version. Run `sh build.sh`.
- **The virtual gamepad is not created:** the udev rule or the `uinput` module is missing (see Installation).
- **The GamePad is not found:** open **Stream** on the GamePad (press **-** in the Homebrew Menu) and check that both are on the same network.
- **Cemu thinks the GamePad is looking at the floor:** run `./bin/wup-motion-check` (see above).

## Credits and license

- Based on `libwupstream` from **[wup-homebrew](https://github.com/ravensclawx/wup-homebrew)** by ravensclawx (GPL-3.0-or-later).
  `libwupstream` links x264 (GPL-2.0-or-later) with a GamePad patch.
- Part of the code was written with the help of AI assistants (Gemini and Claude).

Copyright (C) 2026 simonn22. Licensed under **GPL-3.0-or-later**: see [LICENSE](LICENSE).
Because the program links `libwupstream` (and with it x264), any modified version you distribute must also be
published under a compatible GPL license, with its source code. That is why this repository ships no binaries:
build it with `build.sh`.
