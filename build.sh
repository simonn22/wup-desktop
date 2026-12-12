#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Uso: sh build.sh [--desktop-entry]   (desde la carpeta wup-desktop)
set -e
cd "$(dirname "$0")"
HERE=$(pwd)

if [ "${1:-}" != "--desktop-entry" ]; then
    WUP_HOMEBREW_URL=${WUP_HOMEBREW_URL:-https://github.com/ravensclawx/wup-homebrew}
    WUP_HOMEBREW_REF=${WUP_HOMEBREW_REF:-}
    if [ -z "$WUP_HOMEBREW" ]; then
        if [ -d .deps/wup-homebrew ]; then
            WUP_HOMEBREW=.deps/wup-homebrew
        elif [ -d ../wup-homebrew ]; then
            WUP_HOMEBREW=../wup-homebrew
        elif [ -d ../wup-homebrew-main ]; then
            WUP_HOMEBREW=../wup-homebrew-main
        else
            WUP_HOMEBREW=.deps/wup-homebrew
        fi
    fi
    if [ ! -d "$WUP_HOMEBREW" ]; then
        mkdir -p "$(dirname "$WUP_HOMEBREW")"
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

    GEN=""
    command -v ninja >/dev/null 2>&1 && GEN="-G Ninja"
    cmake -S . -B build-linux $GEN -DCMAKE_BUILD_TYPE=Release \
        -DWUP_HOMEBREW_DIR="$WUP_HOMEBREW" \
        -DWUP_BUILD_PLATFORM=ON -DWUP_BUILD_GUI=ON -DWUP_BUILD_TESTS=ON
    cmake --build build-linux
elif [ ! -x build-linux/wup-desktop ]; then
    echo "No encuentro build-linux/wup-desktop. Ejecuta primero: sh build.sh"
    exit 1
fi

# Entrada en el menu de aplicaciones para abrir la GUI
APPS="$HOME/.local/share/applications"
mkdir -p "$APPS"
cat > "$APPS/wup-desktop.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=WUP Desktop
Comment=Escritorio y mando para el GamePad de Wii U
Exec=$HERE/build-linux/wup-desktop --gui
Icon=input-gaming
Terminal=false
Categories=Utility;Game;
DESK

echo "Listo."
echo "  Interfaz grafica:  ./build-linux/wup-desktop          (o 'WUP Desktop' en el menu de aplicaciones)"
echo "  Terminal:          ./build-linux/wup-desktop --virtual | --gamepad-only | --doctor"
echo
echo "Para el mando y el tactil virtuales en Linux (una sola vez):"
echo "  sudo cp config/99-wup-uinput.rules /etc/udev/rules.d/"
echo "  echo uinput | sudo tee /etc/modules-load.d/uinput.conf"
echo "  sudo modprobe uinput && sudo udevadm control --reload && sudo udevadm trigger"
