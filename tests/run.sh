#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Pruebas que NO necesitan GamePad: logica de los controles de escritorio, anillo de audio y
# autoprueba del algoritmo de calibracion de movimiento. Falla (codigo != 0) si algo se rompe.
# Uso:  sh tests/run.sh        (necesita ../wup-homebrew, ../wup-homebrew-main o WUP_HOMEBREW=/ruta/a/wup-homebrew)
set -e
cd "$(dirname "$0")/.."
if [ -z "$WUP_HOMEBREW" ]; then
    if [ -d ../wup-homebrew ]; then
        WUP_HOMEBREW=../wup-homebrew
    elif [ -d ../wup-homebrew-main ]; then
        WUP_HOMEBREW=../wup-homebrew-main
    else
        WUP_HOMEBREW=../wup-homebrew
    fi
fi
WUP_LIB="$WUP_HOMEBREW/libwupstream"
[ -f "$WUP_LIB/wupstream.h" ] || { echo "No encuentro wupstream.h en $WUP_LIB (clona wup-homebrew o usa WUP_HOMEBREW=)"; exit 1; }
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

echo "== controles de escritorio";  cc -Wall -Wextra -Ibackend -I"$WUP_LIB" -o "$TMP/t1" tests/test_desktop.c && "$TMP/t1"
echo; echo "== anillo de audio";       cc -Wall -Wextra -Ibackend -o "$TMP/t2" tests/test_audiopipe.c -lpthread && "$TMP/t2"
echo; echo "== vibracion PWM";          cc -Wall -Wextra -Ibackend -o "$TMP/t3" tests/test_rumble.c && "$TMP/t3"
echo; echo "== control en vivo";        cc -Wall -Wextra -Ibackend -o "$TMP/t4" tests/test_ctrl.c && "$TMP/t4"
echo; echo "== calibracion de movimiento (autoprueba)"; python3 bin/wup-motion-check --selftest
echo; echo "== logica core y diagnostico"; python3 tests/test_core.py
echo; echo "== soporte multi-escritorio (Wayland/GNOME/KDE/Sway/Hyprland/X11)"; python3 tests/test_desktop_env.py
echo; echo "== traduccion de la interfaz (sin PySide6)"; python3 tests/test_i18n.py
echo; echo "== sintaxis de los scripts Python"
python3 -m py_compile bin/wup-desktop bin/wup-desktop-gui bin/wup-motion-check wup_desktop/*.py
find . -name __pycache__ -prune -exec rm -rf {} + 2>/dev/null || true
echo "ok"
