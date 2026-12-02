#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Uso: sh build.sh   (desde la carpeta wup-desktop)
set -e
cd "$(dirname "$0")"
HERE=$(pwd)

# Dependencias:
#   Fedora:
#     sudo dnf install gcc make git nasm python3-gobject gstreamer1-plugins-base \
#          gstreamer1-plugins-good pipewire-gstreamer python3-pyside6
#     # Portal Wayland segun tu escritorio: xdg-desktop-portal-gnome | xdg-desktop-portal-kde
#     #   | xdg-desktop-portal-hyprland | xdg-desktop-portal-wlr
#     # Opcionales KDE: kscreen krfb  |  Opcionales X11: xrandr xinput xdotool
#   Ubuntu / Debian:
#     sudo apt install gcc make git nasm python3-gi gir1.2-gstreamer-1.0 \
#          gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-pipewire \
#          python3-pyside6.qtwidgets
#   Arch Linux:
#     sudo pacman -S gcc make git nasm python-gobject gst-plugins-base gst-plugins-good \
#          gst-plugin-pipewire pyside6

# Version de wup-stream con la que se ha desarrollado y probado este proyecto
# (commit "WUP Stream 1.0.2"). Para otra:  WUP_STREAM_REF=<commit|etiqueta|rama> sh build.sh
WUP_STREAM_URL=${WUP_STREAM_URL:-https://github.com/ravensclawx/wup-stream}
WUP_STREAM_REF=${WUP_STREAM_REF:-790aef47a28146f01a535ab1afdc7990ddcb2dfb}
if [ ! -d ../wup-stream ]; then
    git clone "$WUP_STREAM_URL" ../wup-stream
    git -C ../wup-stream checkout -q "$WUP_STREAM_REF"
fi
[ -f ../wup-stream/build/host/libwupstream.a ] || (cd ../wup-stream && sh host/build.sh)

HDR=$(find ../wup-stream/host -name wupstream.h | head -n1)
[ -n "$HDR" ] || { echo "No encuentro wupstream.h en ../wup-stream/host"; exit 1; }

mkdir -p build
CFLAGS=${CFLAGS:--O3 -flto -Wall -Wextra}
gcc $CFLAGS -o build/desktop2pad backend/desktop2pad.c backend/inputs.c \
    -Ibackend -I"$(dirname "$HDR")" \
    -L../wup-stream/build/host -lwupstream -lpthread -lm

chmod +x bin/wup-desktop bin/wup-desktop-gui bin/wup-motion-check

# Entrada en el menu de aplicaciones para abrir la GUI
APPS="$HOME/.local/share/applications"
mkdir -p "$APPS"
cat > "$APPS/wup-desktop.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=WUP Desktop
Comment=Escritorio y mando para el GamePad de Wii U
Exec=python3 $HERE/bin/wup-desktop-gui
Icon=input-gaming
Terminal=false
Categories=Utility;Game;
DESK

echo "Listo."
echo "  Interfaz grafica:  ./bin/wup-desktop-gui   (o 'WUP Desktop' en el menu de aplicaciones)"
echo "  Terminal:          ./bin/wup-desktop [--virtual | --gamepad-only]"
echo
echo "Para el mando y el tactil virtuales (una sola vez):"
echo "  sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/"
echo "  echo uinput | sudo tee /etc/modules-load.d/uinput.conf"
echo "  sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger"
