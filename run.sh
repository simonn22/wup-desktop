#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Pruebas que NO necesitan GamePad: logica de los controles de escritorio, anillo de audio y
# autoprueba del algoritmo de calibracion de movimiento. Falla (codigo != 0) si algo se rompe.
# Uso:  sh tests/run.sh        (necesita ../wup-stream clonado, o WUP_STREAM=/ruta/a/wup-stream)
set -e
cd "$(dirname "$0")/.."
WUP=${WUP_STREAM:-../wup-stream}
HDR=$(find "$WUP/host" -name wupstream.h | head -n1)
[ -n "$HDR" ] || { echo "No encuentro wupstream.h en $WUP/host (clona wup-stream o usa WUP_STREAM=)"; exit 1; }
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

echo "== controles de escritorio";  cc -Wall -Wextra -I. -I"$(dirname "$HDR")" -o "$TMP/t1" tests/test_desktop.c && "$TMP/t1"
echo; echo "== anillo de audio";       cc -Wall -Wextra -I. -o "$TMP/t2" tests/test_audiopipe.c -lpthread && "$TMP/t2"
echo; echo "== calibracion de movimiento (autoprueba)"; python3 wup-motion-check.py --selftest
echo; echo "== traduccion de la interfaz (sin PySide6)"; python3 tests/test_i18n.py
echo; echo "== sintaxis de los scripts Python"
python3 -m py_compile wup-desktop.py wup-desktop-gui.py wup-motion-check.py wupcore.py wupclean.py i18n.py
find . -name __pycache__ -prune -exec rm -rf {} + 2>/dev/null || true
echo "ok"
