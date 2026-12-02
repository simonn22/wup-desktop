#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Uso: sh build.sh [--desktop-entry]   (desde la carpeta wup-desktop)
#      --desktop-entry solo crea el lanzador del menu sin compilar (util con releases precompiladas).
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

if [ "${1:-}" != "--desktop-entry" ]; then
    # Repositorio wup-homebrew (incluye libwupstream/).
    # Busca ../wup-homebrew o ../wup-homebrew-main; si no existe ninguno, lo clona en ../wup-homebrew.
    # Se puede personalizar con WUP_HOMEBREW=/ruta/a/wup-homebrew y/o WUP_HOMEBREW_REF=<commit|etiqueta|rama>.
    WUP_HOMEBREW_URL=${WUP_HOMEBREW_URL:-https://github.com/ravensclawx/wup-homebrew}
    WUP_HOMEBREW_REF=${WUP_HOMEBREW_REF:-}
    if [ -z "$WUP_HOMEBREW" ]; then
        if [ -d ../wup-homebrew ]; then
            WUP_HOMEBREW=../wup-homebrew
        elif [ -d ../wup-homebrew-main ]; then
            WUP_HOMEBREW=../wup-homebrew-main
        else
            WUP_HOMEBREW=../wup-homebrew
        fi
    fi
    if [ ! -d "$WUP_HOMEBREW" ]; then
        if [ -n "$WUP_HOMEBREW_REF" ]; then
            git clone "$WUP_HOMEBREW_URL" "$WUP_HOMEBREW"
            git -C "$WUP_HOMEBREW" checkout -q "$WUP_HOMEBREW_REF"
        else
            git clone --depth 1 "$WUP_HOMEBREW_URL" "$WUP_HOMEBREW"
        fi
    fi

    WUP_LIB="$WUP_HOMEBREW/libwupstream"
    [ -f "$WUP_LIB/wupstream.h" ] || { echo "No encuentro wupstream.h en $WUP_LIB"; exit 1; }
    [ -f "$WUP_LIB/build/libwupstream.a" ] || (cd "$WUP_LIB" && sh build.sh)

    mkdir -p build
    CFLAGS=${CFLAGS:--O3 -flto -Wall -Wextra}
    gcc $CFLAGS -o build/desktop2pad backend/desktop2pad.c backend/inputs.c \
        -Ibackend -I"$WUP_LIB" \
        -L"$WUP_LIB/build" -lwupstream -lpthread -lm -ldl
elif [ ! -x build/desktop2pad ]; then
    echo "No encuentro build/desktop2pad. Ejecuta primero: sh build.sh"
    exit 1
fi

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
