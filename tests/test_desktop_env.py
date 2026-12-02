#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""Pruebas unitarias de wup_desktop.desktop (deteccion, parsers y mapeo multi-escritorio)."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)

from wup_desktop import desktop, doctor  # noqa: E402

fails = 0


def check(name, ok, detail=""):
    global fails
    print(("OK   " if ok else "FALLA"), name, ("-> " + detail) if (detail and not ok) else "")
    fails += 0 if ok else 1


# ------------------------------------------------------------ detect_environment
e_gnome = desktop.detect_environment({"XDG_SESSION_TYPE": "wayland", "XDG_CURRENT_DESKTOP": "ubuntu:GNOME"})
check("detecta Ubuntu/GNOME Wayland",
      e_gnome.session_type == "wayland" and e_gnome.desktop == "gnome"
      and e_gnome.portal_backend == "xdg-desktop-portal-gnome" and "GNOME" in e_gnome.label,
      repr(e_gnome))

e_kde = desktop.detect_environment({"WAYLAND_DISPLAY": "wayland-0", "XDG_CURRENT_DESKTOP": "KDE"})
check("detecta KDE Plasma Wayland",
      e_kde.session_type == "wayland" and e_kde.desktop == "kde"
      and e_kde.portal_backend == "xdg-desktop-portal-kde", repr(e_kde))

e_hypr = desktop.detect_environment({"WAYLAND_DISPLAY": "wayland-1", "HYPRLAND_INSTANCE_SIGNATURE": "abc"})
check("detecta Hyprland por HYPRLAND_INSTANCE_SIGNATURE",
      e_hypr.session_type == "wayland" and e_hypr.desktop == "hyprland"
      and e_hypr.portal_backend == "xdg-desktop-portal-hyprland", repr(e_hypr))

e_sway = desktop.detect_environment({"XDG_SESSION_TYPE": "wayland", "SWAYSOCK": "/run/user/1000/sway.sock"})
check("detecta Sway por SWAYSOCK",
      e_sway.session_type == "wayland" and e_sway.desktop == "sway"
      and e_sway.portal_backend == "xdg-desktop-portal-wlr", repr(e_sway))

e_cosmic = desktop.detect_environment({"XDG_SESSION_TYPE": "wayland", "XDG_CURRENT_DESKTOP": "COSMIC"})
check("detecta COSMIC Wayland",
      e_cosmic.session_type == "wayland" and e_cosmic.desktop == "cosmic"
      and e_cosmic.portal_backend == "xdg-desktop-portal-cosmic", repr(e_cosmic))

e_xfce = desktop.detect_environment({"DISPLAY": ":0", "XDG_CURRENT_DESKTOP": "XFCE"})
check("detecta XFCE X11",
      e_xfce.session_type == "x11" and e_xfce.desktop == "xfce" and "X11" in e_xfce.label, repr(e_xfce))

e_unk = desktop.detect_environment({})
check("sin variables -> unknown/generic",
      e_unk.session_type == "unknown" and e_unk.desktop == "generic", repr(e_unk))

# ------------------------------------------------------------ output parsers
kscreen_raw = (
    "\x1b[01;32mOutput: \x1b[0;0m1 DP-1 enabled\n"
    "\tpriority 1\n"
    "\tGeometry: 0,0 2560x1440\n"
    "Output: 2 HDMI-A-1 disabled\n"
    "\tGeometry: 2560,0 1920x1080\n"
    "Output: 3 Virtual-1 enabled\n"
    "\tGeometry: 2560,0 854x480\n"
)
ks = desktop.parse_kscreen_output_infos(kscreen_raw)
check("parse_kscreen_output_infos extrae geometria, primary y omite disabled",
      len(ks) == 2 and ks[0].name == "DP-1" and ks[0].primary and ks[0].width == 2560
      and ks[1].name == "Virtual-1" and ks[1].x == 2560 and ks[1].height == 480, repr(ks))

mutter_state = (
    1,
    [
        (
            ("DP-1", "DEL", "DELL U2720Q", "ABC123"),
            [("3840x2160@60", 3840, 2160, 60.0, 2.0, [1.0, 2.0], {"is-current": True})],
            {},
        ),
        (
            ("Meta-0", "MetaVendor", "MetaMonitor", "0x01"),
            [("854x480@60", 854, 480, 60.0, 1.0, [1.0], {"is-current": True})],
            {},
        ),
    ],
    [
        (0, 0, 2.0, 0, True, [("DP-1", "DEL", "DELL U2720Q", "ABC123")], {}),
        (1920, 0, 1.0, 0, False, [("Meta-0", "MetaVendor", "MetaMonitor", "0x01")], {}),
    ],
    {},
)
mt = desktop.parse_mutter_display_state(mutter_state)
check("parse_mutter_display_state calcula escala logica y extrae vendor/product/serial",
      len(mt) == 2
      and mt[0].name == "DP-1" and mt[0].primary and mt[0].width == 1920 and mt[0].height == 1080
      and mt[0].vendor == "DEL" and mt[0].serial == "ABC123"
      and mt[1].name == "Meta-0" and mt[1].x == 1920 and mt[1].width == 854 and mt[1].vendor == "MetaVendor",
      repr(mt))

hypr_raw = json.dumps([
    {"id": 0, "name": "DP-1", "width": 1920, "height": 1080, "x": 0, "y": 0, "focused": True, "disabled": False},
    {"id": 1, "name": "wup-pad", "width": 854, "height": 480, "x": 1920, "y": 0, "focused": False},
    {"id": 2, "name": "OFF-1", "width": 800, "height": 600, "x": 0, "y": 0, "disabled": True},
])
hy = desktop.parse_hyprctl_monitors(hypr_raw)
check("parse_hyprctl_monitors extrae activos y omite disabled",
      len(hy) == 2 and hy[0].name == "DP-1" and hy[0].primary and hy[1].name == "wup-pad" and hy[1].x == 1920,
      repr(hy))

sway_raw = json.dumps([
    {"name": "eDP-1", "active": True, "focused": True, "rect": {"x": 0, "y": 0, "width": 1920, "height": 1200}},
    {"name": "HEADLESS-1", "active": True, "focused": False, "rect": {"x": 1920, "y": 0, "width": 854, "height": 480}},
    {"name": "HDMI-A-1", "active": False, "rect": {"x": 0, "y": 0, "width": 0, "height": 0}},
])
sw = desktop.parse_sway_outputs(sway_raw)
check("parse_sway_outputs extrae salidas activas",
      len(sw) == 2 and sw[0].name == "eDP-1" and sw[1].name == "HEADLESS-1" and sw[1].width == 854, repr(sw))

wlr_json = json.dumps([
    {"name": "DP-2", "enabled": True, "position": {"x": 0, "y": 0},
     "modes": [{"width": 1920, "height": 1080, "current": True}]},
    {"name": "DP-3", "enabled": False, "position": {"x": 0, "y": 0}, "modes": []},
])
check("parse_wlr_randr JSON",
      len(desktop.parse_wlr_randr(wlr_json)) == 1 and desktop.parse_wlr_randr(wlr_json)[0].name == "DP-2")

wlr_txt = (
    "DP-1 \"Monitor\"\n"
    "  Enabled: yes\n"
    "  Modes:\n"
    "    2560x1440 px, 144.000000 Hz (preferred, current)\n"
    "  Position: 100,200\n"
)
wt = desktop.parse_wlr_randr(wlr_txt)
check("parse_wlr_randr texto plano",
      len(wt) == 1 and wt[0].name == "DP-1" and wt[0].x == 100 and wt[0].y == 200 and wt[0].width == 2560, repr(wt))

xrandr_raw = (
    "Screen 0: minimum 320 x 200, current 3840 x 1080, maximum 16384 x 16384\n"
    "DP-1 connected primary 1920x1080+0+0 (normal left inverted right x axis y axis) 527mm x 296mm\n"
    "   1920x1080     60.00*+\n"
    "HDMI-1 connected 1920x1080+1920+0 (normal left) 476mm x 268mm\n"
    "VGA-1 disconnected (normal)\n"
    "DP-2 connected (normal)\n"
)
xr = desktop.parse_xrandr_outputs(xrandr_raw)
check("parse_xrandr_outputs extrae conectados activos con geometria y primary",
      len(xr) == 2 and xr[0].name == "DP-1" and xr[0].primary and xr[0].x == 0
      and xr[1].name == "HDMI-1" and xr[1].x == 1920 and xr[1].width == 1920, repr(xr))

check("select_x11_output elige primario por defecto",
      desktop.select_x11_output(xr).name == "DP-1")
check("select_x11_output respeta salida preferida",
      desktop.select_x11_output(xr, "HDMI-1").name == "HDMI-1")

# ------------------------------------------------------------ geometry match
check("match_output_by_geometry empareja por (pos, size)",
      desktop.match_output_by_geometry(xr, position=(1920, 0), size=(1920, 1080)) == "HDMI-1")
check("match_output_by_geometry no adivina si dos monitores tienen mismo tamaño sin pos",
      desktop.match_output_by_geometry(xr, position=None, size=(1920, 1080)) is None)
check("match_output_by_geometry empareja si tamaño es unico",
      desktop.match_output_by_geometry(mt, position=None, size=(854, 480)) == "Meta-0")
check("match_output_by_geometry devuelve unica salida si solo hay una",
      desktop.match_output_by_geometry([xr[0]], position=None, size=None) == "DP-1")

# ------------------------------------------------------------ touch device parsers
sway_inputs = json.dumps([
    {"identifier": "1:1:AT_Translated_Keyboard", "name": "AT Keyboard", "type": "keyboard"},
    {"identifier": "1406:768:Wii_U_GamePad_Touch_(wup-stream)",
     "name": "Wii U GamePad Touch (wup-stream)", "type": "touch", "vendor": 0x057E, "product": 0x0300},
])
check("parse_sway_touch_identifier encuentra tactil WUP",
      desktop.parse_sway_touch_identifier(sway_inputs) == "1406:768:Wii_U_GamePad_Touch_(wup-stream)")

hypr_devs = json.dumps({
    "mice": [{"name": "logitech-mouse"}],
    "touch": [{"name": "wii-u-gamepad-touch-(wup-stream)"}],
})
check("parse_hyprctl_touch_device encuentra tactil WUP",
      desktop.parse_hyprctl_touch_device(hypr_devs) == "wii-u-gamepad-touch-(wup-stream)")

xinput_raw = (
    "⎡ Virtual core pointer                    \tid=2\t[master pointer  (3)]\n"
    "⎜   ↳ Virtual core XTEST pointer              \tid=4\t[slave  pointer  (2)]\n"
    "⎜   ↳ Wii U GamePad Touch (wup-stream)        \tid=17\t[slave  pointer  (2)]\n"
)
xi = desktop.parse_xinput_list(xinput_raw)
check("parse_xinput_list extrae id y nombre exacto",
      ("17", "Wii U GamePad Touch (wup-stream)") in xi, repr(xi))

xwin_raw = 'xwininfo: Window id: 0x3a00007 "Firefox"\n'
check("parse_xwininfo_id extrae XID hex", desktop.parse_xwininfo_id(xwin_raw) == 0x3A00007)

# ------------------------------------------------------------ doctor helper
check("doctor.format_source_types decodifica bitmask completo",
      doctor.format_source_types(7) == "Monitor, Ventana, Virtual"
      and doctor.format_source_types(1) == "Monitor"
      and doctor.format_source_types(0) == "ninguno")

print("\ntodo correcto" if not fails else f"\n{fails} FALLOS")
sys.exit(1 if fails else 0)
