# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
desktop: abstracción del entorno de escritorio y servidor gráfico en Linux.

Soporta:
  - Wayland con xdg-desktop-portal + PipeWire:
      * KDE Plasma / KWin (kscreen-doctor, D-Bus KWin InputDevice, krfb-virtualmonitor)
      * GNOME / Mutter (D-Bus DisplayConfig, GSettings touchscreen, portal VIRTUAL)
      * Hyprland (hyprctl monitors/devices/output headless)
      * Sway (swaymsg outputs/inputs/create_output)
      * Otros compositores wlroots / COSMIC (wlr-randr, cosmic-randr)
  - X11 (cualquier escritorio: GNOME X11, KDE X11, XFCE, Cinnamon, MATE, i3...):
      * Captura via GStreamer ximagesrc, salidas via xrandr, táctil via xinput,
        selección de ventana via xdotool / xwininfo.

Solo usa la biblioteca estándar de Python; PyGObject (Gio/GLib) se importa bajo demanda.

GPL-3.0-or-later
"""
from dataclasses import dataclass
import atexit
import json
import os
import re
import secrets
import shutil
import subprocess
import time

from wup_desktop import clean as wupclean

TOUCH_DEVICE_NAME = "Wii U GamePad Touch (wup-stream)"
TOUCH_VENDOR_ID = 0x057E
TOUCH_PRODUCT_ID = 0x0300
TOUCH_USB_ID = f"{TOUCH_VENDOR_ID:04x}:{TOUCH_PRODUCT_ID:04x}"
GNOME_TOUCH_SCHEMA = "org.gnome.desktop.peripherals.touchscreen"
GNOME_TOUCH_PATH = f"/org/gnome/desktop/peripherals/touchscreens/{TOUCH_USB_ID}/"
VIRTUAL_NAME = wupclean.KRFB_NAME


@dataclass(frozen=True)
class DesktopEnv:
    session_type: str      # "wayland", "x11", "unknown"
    desktop: str           # "kde", "gnome", "hyprland", "sway", "cosmic", "wlroots", "xfce", "cinnamon", "mate", "i3", "generic"
    raw_desktop: str       # valor original de XDG_CURRENT_DESKTOP / DESKTOP_SESSION
    label: str             # nombre legible para diagnóstico y mensajes
    portal_backend: str    # paquete xdg-desktop-portal-* recomendado


@dataclass(frozen=True)
class OutputInfo:
    name: str
    x: int | None = None
    y: int | None = None
    width: int | None = None
    height: int | None = None
    primary: bool = False
    vendor: str = ""
    product: str = ""
    serial: str = ""


# ------------------------------------------------------- detección de entorno

_DESKTOP_LABELS = {
    "kde": "KDE Plasma",
    "gnome": "GNOME",
    "hyprland": "Hyprland",
    "sway": "Sway",
    "cosmic": "COSMIC",
    "wlroots": "wlroots",
    "xfce": "XFCE",
    "cinnamon": "Cinnamon",
    "mate": "MATE",
    "i3": "i3",
    "generic": "Linux",
}

_PORTAL_HINTS = {
    "kde": "xdg-desktop-portal-kde",
    "gnome": "xdg-desktop-portal-gnome",
    "hyprland": "xdg-desktop-portal-hyprland",
    "sway": "xdg-desktop-portal-wlr",
    "wlroots": "xdg-desktop-portal-wlr",
    "cosmic": "xdg-desktop-portal-cosmic",
}


def detect_environment(environ=None):
    """Detecta servidor gráfico (Wayland / X11) y escritorio/compositor."""
    env = os.environ if environ is None else environ
    stype = (env.get("XDG_SESSION_TYPE") or "").strip().lower()
    if stype not in ("wayland", "x11"):
        if env.get("WAYLAND_DISPLAY"):
            stype = "wayland"
        elif env.get("DISPLAY"):
            stype = "x11"
        else:
            stype = "unknown"

    raw = (env.get("XDG_CURRENT_DESKTOP") or env.get("DESKTOP_SESSION") or "").strip()
    tokens = [t.strip().lower() for t in re.split(r"[:;/,\s]+", raw) if t.strip()]

    desktop = "generic"
    if "hyprland" in tokens or env.get("HYPRLAND_INSTANCE_SIGNATURE"):
        desktop = "hyprland"
    elif "sway" in tokens or env.get("SWAYSOCK"):
        desktop = "sway"
    elif any(t in ("kde", "plasma", "plasmawayland", "plasmax11") for t in tokens) or env.get("KDE_FULL_SESSION"):
        desktop = "kde"
    elif any(t in ("gnome", "ubuntu", "pop", "zorin", "budgie", "gnome-classic", "gnome-flashback") for t in tokens) \
            or env.get("GNOME_DESKTOP_SESSION_ID"):
        desktop = "gnome"
    elif "cosmic" in tokens:
        desktop = "cosmic"
    elif any(t in ("river", "niri", "labwc", "wayfire", "wlroots", "cage") for t in tokens):
        desktop = "wlroots"
    elif any(t in ("xfce", "xfce4", "xubuntu") for t in tokens):
        desktop = "xfce"
    elif any(t in ("cinnamon", "x-cinnamon") for t in tokens):
        desktop = "cinnamon"
    elif "mate" in tokens:
        desktop = "mate"
    elif "i3" in tokens:
        desktop = "i3"

    de_name = _DESKTOP_LABELS.get(desktop, raw or "Linux")
    if desktop == "generic" and raw:
        de_name = raw
    if stype == "wayland":
        label = f"Wayland ({de_name})" if de_name != "Linux" else "Wayland"
    elif stype == "x11":
        label = f"X11 ({de_name})" if de_name != "Linux" else "X11"
    else:
        label = de_name

    portal = _PORTAL_HINTS.get(desktop, "xdg-desktop-portal-gtk")
    return DesktopEnv(
        session_type=stype,
        desktop=desktop,
        raw_desktop=raw,
        label=label,
        portal_backend=portal,
    )


def _run(cmd, timeout=4):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                              env=dict(os.environ, LC_ALL="C"))
    except (OSError, subprocess.SubprocessError):
        return None


# ------------------------------------------------------- parsers de salidas

def parse_kscreen_output_infos(text):
    """Parsea 'kscreen-doctor -o' -> lista de OutputInfo (solo salidas habilitadas si consta)."""
    clean = re.sub(r"\x1b\[[0-9;]*m", "", text or "")
    outputs = []
    seen = set()
    cur = None

    def flush():
        if cur is None or cur["disabled"] or cur["name"] in seen:
            return
        seen.add(cur["name"])
        outputs.append(OutputInfo(
            name=cur["name"],
            x=cur["x"], y=cur["y"],
            width=cur["w"], height=cur["h"],
            primary=cur["primary"],
        ))

    for line in clean.splitlines():
        m = re.match(r"^Output:\s+\d+\s+(\S+)(.*)", line)
        if m:
            flush()
            tail = m.group(2).lower()
            cur = {
                "name": m.group(1),
                "x": None, "y": None, "w": None, "h": None,
                "primary": False,
                "disabled": "disabled" in tail.split(),
            }
            continue
        if cur is None:
            continue
        s = line.strip()
        if s == "disabled":
            cur["disabled"] = True
        elif s == "priority 1" or s.startswith("priority 1 "):
            cur["primary"] = True
        else:
            gm = re.match(r"^Geometry:\s*(-?\d+),(-?\d+)\s+(\d+)x(\d+)", s)
            if gm:
                cur["x"] = int(gm.group(1))
                cur["y"] = int(gm.group(2))
                cur["w"] = int(gm.group(3))
                cur["h"] = int(gm.group(4))
    flush()
    return outputs


def parse_mutter_display_state(state):
    """Parsea el retorno desempaquetado de org.gnome.Mutter.DisplayConfig.GetCurrentState().

    Formato D-Bus: (serial, monitors, logical_monitors, properties)
      - monitors: [((connector, vendor, product, serial), modes, props), ...]
      - logical_monitors: [(x, y, scale, transform, primary, [(connector, vendor, product, serial), ...], props), ...]
    """
    if not state or len(state) < 3:
        return []
    monitors = state[1] or []
    logical_monitors = state[2] or []

    phys = {}
    for mon in monitors:
        if len(mon) < 2:
            continue
        spec, modes = mon[0], mon[1]
        if len(spec) < 4:
            continue
        conn, vendor, product, serial = (str(spec[0]), str(spec[1]), str(spec[2]), str(spec[3]))
        cur_w = cur_h = None
        for mode in (modes or []):
            # (id, width, height, refresh, preferred_scale, supported_scales, props)
            if len(mode) >= 7 and isinstance(mode[6], dict) and mode[6].get("is-current"):
                cur_w, cur_h = int(mode[1]), int(mode[2])
                break
        phys[conn] = (vendor, product, serial, cur_w, cur_h)

    outputs = []
    seen = set()
    for lm in logical_monitors:
        if len(lm) < 6:
            continue
        x, y, scale, transform, primary, specs = (
            int(lm[0]), int(lm[1]), float(lm[2] or 1.0), int(lm[3] or 0), bool(lm[4]), lm[5] or []
        )
        for spec in specs:
            if not spec:
                continue
            conn = str(spec[0])
            if conn in seen:
                continue
            seen.add(conn)
            vendor, product, serial, pw, ph = phys.get(
                conn,
                (str(spec[1]) if len(spec) > 1 else "",
                 str(spec[2]) if len(spec) > 2 else "",
                 str(spec[3]) if len(spec) > 3 else "", None, None),
            )
            w, h = pw, ph
            if w is not None and h is not None:
                if transform in (1, 3, 5, 7):   # rotado 90/270 grados
                    w, h = h, w
                if scale > 0 and abs(scale - 1.0) > 0.01:
                    w = int(round(w / scale))
                    h = int(round(h / scale))
            outputs.append(OutputInfo(
                name=conn, x=x, y=y, width=w, height=h, primary=primary,
                vendor=vendor, product=product, serial=serial,
            ))

    # Si hubo monitores fisicos sin logical_monitor asociado (raro), no los perdemos
    for conn, (vendor, product, serial, pw, ph) in phys.items():
        if conn not in seen and pw is not None:
            outputs.append(OutputInfo(
                name=conn, width=pw, height=ph, vendor=vendor, product=product, serial=serial,
            ))
    return outputs


def parse_hyprctl_monitors(text):
    """Parsea JSON de 'hyprctl monitors -j' -> lista de OutputInfo."""
    try:
        data = json.loads(text or "[]")
    except ValueError:
        return []
    if not isinstance(data, list):
        return []
    outputs = []
    for m in data:
        if not isinstance(m, dict) or m.get("disabled"):
            continue
        name = m.get("name")
        if not name:
            continue
        outputs.append(OutputInfo(
            name=str(name),
            x=int(m["x"]) if "x" in m else None,
            y=int(m["y"]) if "y" in m else None,
            width=int(m["width"]) if "width" in m else None,
            height=int(m["height"]) if "height" in m else None,
            primary=bool(m.get("focused") or m.get("id") == 0),
        ))
    return outputs


def parse_sway_outputs(text):
    """Parsea JSON de 'swaymsg -t get_outputs' -> lista de OutputInfo."""
    try:
        data = json.loads(text or "[]")
    except ValueError:
        return []
    if not isinstance(data, list):
        return []
    outputs = []
    for o in data:
        if not isinstance(o, dict) or not o.get("active", True):
            continue
        name = o.get("name")
        if not name:
            continue
        rect = o.get("rect") or {}
        outputs.append(OutputInfo(
            name=str(name),
            x=int(rect["x"]) if "x" in rect else None,
            y=int(rect["y"]) if "y" in rect else None,
            width=int(rect["width"]) if "width" in rect else None,
            height=int(rect["height"]) if "height" in rect else None,
            primary=bool(o.get("focused")),
        ))
    return outputs


def parse_wlr_randr(text):
    """Parsea 'wlr-randr --json' o la salida en texto plano de 'wlr-randr'."""
    raw = (text or "").strip()
    if not raw:
        return []
    if raw.startswith("["):
        try:
            data = json.loads(raw)
        except ValueError:
            data = []
        outputs = []
        for o in data:
            if not isinstance(o, dict) or not o.get("enabled", True):
                continue
            name = o.get("name")
            if not name:
                continue
            pos = o.get("position") or {}
            w = h = None
            for mode in (o.get("modes") or []):
                if isinstance(mode, dict) and mode.get("current"):
                    w = int(mode.get("width", 0)) or None
                    h = int(mode.get("height", 0)) or None
                    break
            outputs.append(OutputInfo(
                name=str(name),
                x=int(pos["x"]) if "x" in pos else None,
                y=int(pos["y"]) if "y" in pos else None,
                width=w, height=h,
            ))
        return outputs

    # Texto plano de wlr-randr
    outputs = []
    cur = None

    def flush():
        if cur is not None and cur["enabled"]:
            outputs.append(OutputInfo(
                name=cur["name"], x=cur["x"], y=cur["y"], width=cur["w"], height=cur["h"],
            ))

    for line in raw.splitlines():
        if line and not line[0].isspace():
            flush()
            name = line.split()[0]
            cur = {"name": name, "enabled": True, "x": None, "y": None, "w": None, "h": None}
            continue
        if cur is None:
            continue
        s = line.strip()
        if s.startswith("Enabled:"):
            cur["enabled"] = s.split(":", 1)[1].strip().lower() == "yes"
        elif s.startswith("Position:"):
            pm = re.search(r"(-?\d+),(-?\d+)", s)
            if pm:
                cur["x"], cur["y"] = int(pm.group(1)), int(pm.group(2))
        elif "current" in s:
            mm = re.match(r"(\d+)x(\d+)\s+px", s)
            if mm:
                cur["w"], cur["h"] = int(mm.group(1)), int(mm.group(2))
    flush()
    return outputs


def parse_xrandr_outputs(text):
    """Parsea 'xrandr --query' -> lista de OutputInfo para salidas conectadas activas."""
    outputs = []
    seen = set()
    pattern = re.compile(r"^(\S+)\s+connected\s+(primary\s+)?(\d+)x(\d+)\+(-?\d+)\+(-?\d+)")
    for line in (text or "").splitlines():
        m = pattern.match(line)
        if not m:
            continue
        name = m.group(1)
        if name in seen:
            continue
        seen.add(name)
        outputs.append(OutputInfo(
            name=name,
            x=int(m.group(5)),
            y=int(m.group(6)),
            width=int(m.group(3)),
            height=int(m.group(4)),
            primary=bool(m.group(2)),
        ))
    return outputs


def parse_gdctl_show(text):
    """Respaldo ligero para 'gdctl show' (GNOME 48+): extrae nombres de conectores."""
    outputs = []
    seen = set()
    for line in (text or "").splitlines():
        m = re.search(r"\bMonitor\s+([A-Za-z0-9._-]+)\b", line)
        if m:
            name = m.group(1)
            if name not in seen:
                seen.add(name)
                outputs.append(OutputInfo(name=name))
    return outputs


# ------------------------------------------------------- enumeración en vivo

def _get_session_bus(bus=None):
    if bus is not None:
        return bus
    try:
        from gi.repository import Gio
        return Gio.bus_get_sync(Gio.BusType.SESSION, None)
    except Exception:
        return None


def _list_mutter_outputs(bus=None):
    b = _get_session_bus(bus)
    if b is not None:
        try:
            from gi.repository import Gio
            res = b.call_sync(
                "org.gnome.Mutter.DisplayConfig",
                "/org/gnome/Mutter/DisplayConfig",
                "org.gnome.Mutter.DisplayConfig",
                "GetCurrentState",
                None, None, Gio.DBusCallFlags.NONE, 2000, None,
            )
            parsed = parse_mutter_display_state(res.unpack())
            if parsed:
                return parsed
        except Exception:
            pass
    if shutil.which("gdctl"):
        r = _run(["gdctl", "show"])
        if r is not None and r.returncode == 0:
            parsed = parse_gdctl_show(r.stdout)
            if parsed:
                return parsed
    return []


def _list_kscreen_outputs():
    if not shutil.which("kscreen-doctor"):
        return []
    r = _run(["kscreen-doctor", "-o"], timeout=5)
    if r is None or r.returncode != 0:
        return []
    return parse_kscreen_output_infos(r.stdout)


def _list_hyprland_outputs():
    if not shutil.which("hyprctl"):
        return []
    r = _run(["hyprctl", "monitors", "-j"])
    if r is None or r.returncode != 0:
        return []
    return parse_hyprctl_monitors(r.stdout)


def _list_sway_outputs():
    if not shutil.which("swaymsg"):
        return []
    r = _run(["swaymsg", "-t", "get_outputs"])
    if r is None or r.returncode != 0:
        return []
    return parse_sway_outputs(r.stdout)


def _list_wlr_outputs():
    if not shutil.which("wlr-randr"):
        return []
    r = _run(["wlr-randr", "--json"])
    if r is not None and r.returncode == 0 and r.stdout.strip().startswith("["):
        parsed = parse_wlr_randr(r.stdout)
        if parsed:
            return parsed
    r = _run(["wlr-randr"])
    if r is not None and r.returncode == 0:
        return parse_wlr_randr(r.stdout)
    return []


def _list_xrandr_outputs():
    if not shutil.which("xrandr"):
        return []
    r = _run(["xrandr", "--query"])
    if r is None or r.returncode != 0:
        return []
    return parse_xrandr_outputs(r.stdout)


def list_output_infos(env=None, bus=None):
    """Lista ordenada de OutputInfo del escritorio actual (con respaldos automáticos)."""
    env = env or detect_environment()
    if env.session_type == "x11":
        return _list_xrandr_outputs()

    order = []
    if env.desktop == "kde":
        order = [_list_kscreen_outputs, _list_wlr_outputs, _list_xrandr_outputs]
    elif env.desktop == "gnome":
        order = [lambda: _list_mutter_outputs(bus), _list_xrandr_outputs]
    elif env.desktop == "hyprland":
        order = [_list_hyprland_outputs, _list_wlr_outputs, _list_xrandr_outputs]
    elif env.desktop == "sway":
        order = [_list_sway_outputs, _list_wlr_outputs, _list_xrandr_outputs]
    else:
        order = [
            _list_wlr_outputs,
            lambda: _list_mutter_outputs(bus),
            _list_kscreen_outputs,
            _list_hyprland_outputs,
            _list_sway_outputs,
            _list_xrandr_outputs,
        ]
    for fn in order:
        outs = fn()
        if outs:
            return outs
    return []


def list_outputs(env=None, bus=None):
    """Nombres de las salidas activas del escritorio actual."""
    return [o.name for o in list_output_infos(env=env, bus=bus)]


def match_output_by_geometry(outputs, position=None, size=None):
    """Empareja un stream del portal (position, size) con una salida concreta cuando es unívoco."""
    if not outputs:
        return None
    if position is not None and size is not None:
        px, py = int(position[0]), int(position[1])
        sw, sh = int(size[0]), int(size[1])
        exact = [o for o in outputs if o.x == px and o.y == py and o.width == sw and o.height == sh]
        if len(exact) == 1:
            return exact[0].name
    if position is not None:
        px, py = int(position[0]), int(position[1])
        by_pos = [o for o in outputs if o.x == px and o.y == py]
        if len(by_pos) == 1:
            return by_pos[0].name
    if size is not None:
        sw, sh = int(size[0]), int(size[1])
        by_size = [o for o in outputs if o.width == sw and o.height == sh]
        if len(by_size) == 1:
            return by_size[0].name
    if len(outputs) == 1:
        return outputs[0].name
    return None


# ------------------------------------------------------- asignación de táctil

def parse_sway_touch_identifier(text):
    """Extrae el identificador Sway del táctil virtual de WUP desde 'swaymsg -t get_inputs'."""
    try:
        data = json.loads(text or "[]")
    except ValueError:
        return None
    if not isinstance(data, list):
        return None
    for inp in data:
        if not isinstance(inp, dict):
            continue
        name = inp.get("name") or ""
        if name == TOUCH_DEVICE_NAME:
            return inp.get("identifier")
        if inp.get("vendor") == TOUCH_VENDOR_ID and inp.get("product") == TOUCH_PRODUCT_ID \
                and inp.get("type") == "touch":
            return inp.get("identifier")
    return None


def parse_hyprctl_touch_device(text):
    """Extrae el nombre normalizado del táctil virtual de WUP desde 'hyprctl devices -j'."""
    try:
        data = json.loads(text or "{}")
    except ValueError:
        return None
    if not isinstance(data, dict):
        return None
    for section in ("touch", "tablets", "mice"):
        for dev in (data.get(section) or []):
            if not isinstance(dev, dict):
                continue
            name = str(dev.get("name") or "")
            low = name.lower()
            if "wii-u-gamepad-touch" in low or "wii u gamepad touch" in low:
                return name
    return None


def parse_xinput_list(text):
    """Parsea 'xinput list --short' -> lista de (id_str, nombre) para dispositivos puntero/táctil."""
    found = []
    for line in (text or "").splitlines():
        m = re.search(r"↳\s+(.+?)\s+id=(\d+)\s+\[", line)
        if m:
            found.append((m.group(2), m.group(1).strip()))
    return found


def _find_xinput_touch_id(touch_event):
    if not shutil.which("xinput"):
        return None
    r = _run(["xinput", "list", "--short"])
    if r is None or r.returncode != 0:
        return None
    devices = parse_xinput_list(r.stdout)
    target_node = f"/dev/input/{touch_event}" if touch_event else None
    fallback = None
    for dev_id, name in devices:
        if name == TOUCH_DEVICE_NAME:
            if target_node is None:
                return dev_id
            fallback = fallback or dev_id
            pr = _run(["xinput", "list-props", dev_id])
            if pr is not None and pr.returncode == 0 and target_node in pr.stdout:
                return dev_id
    return fallback


def _map_touch_kde(output_name, touch_event, bus=None):
    b = _get_session_bus(bus)
    if b is None or not touch_event:
        return False, "No hay D-Bus / evento del táctil disponible para KWin.", None
    try:
        from gi.repository import Gio, GLib
        b.call_sync(
            "org.kde.KWin", f"/org/kde/KWin/InputDevice/{touch_event}",
            "org.freedesktop.DBus.Properties", "Set",
            GLib.Variant("(ssv)", ("org.kde.KWin.InputDevice", "outputName",
                                   GLib.Variant("s", output_name))),
            None, Gio.DBusCallFlags.NONE, 2000, None,
        )
        return True, f"Táctil asignado a la salida {output_name} (KWin).", None
    except Exception as e:
        return False, str(e), None


def _map_touch_gnome(output_name, bus=None):
    outputs = _list_mutter_outputs(bus)
    target = next((o for o in outputs if o.name == output_name), None)
    if target is None or not (target.vendor or target.product or target.serial):
        return False, f"Salida {output_name} no encontrada en Mutter DisplayConfig.", None
    desired = [target.vendor, target.product, target.serial]

    # Preferir Gio.Settings (sin subproceso)
    try:
        from gi.repository import Gio
        src = Gio.SettingsSchemaSource.get_default()
        if src is not None and src.lookup(GNOME_TOUCH_SCHEMA, True) is not None:
            gs = Gio.Settings.new_with_path(GNOME_TOUCH_SCHEMA, GNOME_TOUCH_PATH)
            prev = list(gs.get_strv("output"))
            gs.set_strv("output", desired)
            Gio.Settings.sync()

            def undo():
                try:
                    gs.set_strv("output", prev)
                    Gio.Settings.sync()
                except Exception:
                    pass

            return True, f"Táctil asignado a la salida {output_name} (GNOME).", undo
    except Exception:
        pass

    # Respaldo con gsettings CLI
    if shutil.which("gsettings"):
        schema_arg = f"{GNOME_TOUCH_SCHEMA}:{GNOME_TOUCH_PATH}"
        prev_r = _run(["gsettings", "get", schema_arg, "output"])
        prev_raw = prev_r.stdout.strip() if (prev_r and prev_r.returncode == 0) else None
        val_str = "[" + ", ".join(repr(s) for s in desired) + "]"
        r = _run(["gsettings", "set", schema_arg, "output", val_str])
        if r is not None and r.returncode == 0:
            def undo_cli():
                if prev_raw:
                    _run(["gsettings", "set", schema_arg, "output", prev_raw])
                else:
                    _run(["gsettings", "reset", schema_arg, "output"])
            return True, f"Táctil asignado a la salida {output_name} (GNOME).", undo_cli
    return False, "No pude actualizar GSettings para asignar el táctil en GNOME.", None


def _map_touch_sway(output_name):
    if not shutil.which("swaymsg"):
        return False, "swaymsg no disponible.", None
    r = _run(["swaymsg", "-t", "get_inputs"])
    if r is None or r.returncode != 0:
        return False, "swaymsg get_inputs falló.", None
    ident = parse_sway_touch_identifier(r.stdout)
    if not ident:
        return False, "El dispositivo táctil virtual aún no aparece en Sway.", None
    m = _run(["swaymsg", "input", ident, "map_to_output", output_name])
    if m is not None and m.returncode == 0:
        return True, f"Táctil asignado a la salida {output_name} (Sway).", None
    return False, f"swaymsg map_to_output falló ({m.stderr.strip() if m else 'error'}).", None


def _map_touch_hyprland(output_name):
    if not shutil.which("hyprctl"):
        return False, "hyprctl no disponible.", None
    r = _run(["hyprctl", "devices", "-j"])
    if r is None or r.returncode != 0:
        return False, "hyprctl devices falló.", None
    dev = parse_hyprctl_touch_device(r.stdout)
    if not dev:
        return False, "El dispositivo táctil virtual aún no aparece en Hyprland.", None
    m = _run(["hyprctl", "keyword", f"device[{dev}]:output", output_name])
    if m is not None and m.returncode == 0:
        return True, f"Táctil asignado a la salida {output_name} (Hyprland).", None
    return False, f"hyprctl keyword falló ({m.stderr.strip() if m else 'error'}).", None


def _map_touch_x11(output_name, touch_event):
    if not shutil.which("xinput"):
        return False, "xinput no instalado.", None
    dev_id = _find_xinput_touch_id(touch_event)
    if not dev_id:
        return False, "El dispositivo táctil virtual aún no aparece en xinput.", None
    r = _run(["xinput", "map-to-output", dev_id, output_name])
    if r is not None and r.returncode == 0:
        return True, f"Táctil asignado a la salida {output_name} (X11 / xinput).", None
    return False, f"xinput map-to-output falló ({r.stderr.strip() if r else 'error'}).", None


def map_touch_to_output(output_name, touch_event, env=None, bus=None):
    """Asigna el táctil virtual al monitor `output_name`.

    Devuelve (ok: bool, mensaje: str, undo_fn: callable | None).
    """
    env = env or detect_environment()
    if env.session_type == "x11":
        return _map_touch_x11(output_name, touch_event)
    if env.desktop == "kde":
        return _map_touch_kde(output_name, touch_event, bus=bus)
    if env.desktop == "gnome":
        return _map_touch_gnome(output_name, bus=bus)
    if env.desktop == "sway":
        return _map_touch_sway(output_name)
    if env.desktop == "hyprland":
        return _map_touch_hyprland(output_name)
    return False, f"Asignación automática del táctil no soportada en {env.label}.", None


def manual_touch_hint(env=None):
    """Indicación breve adaptada al escritorio cuando no se puede asignar el táctil automáticamente."""
    env = env or detect_environment()
    if env.session_type == "x11":
        return (f"Táctil: asígnalo manualmente con: "
                f"xinput map-to-output '{TOUCH_DEVICE_NAME}' <SALIDA> (o usa --touch-output NOMBRE).")
    if env.desktop == "kde":
        return ("Táctil: asígnalo a tu monitor en Ajustes del sistema -> Dispositivos de entrada -> "
                "Pantalla táctil (o usa --touch-output NOMBRE).")
    if env.desktop == "gnome":
        return ("Táctil: usa --touch-output NOMBRE (p. ej. DP-1) o configúralo en "
                "gsettings org.gnome.desktop.peripherals.touchscreen.")
    if env.desktop == "sway":
        return "Táctil: usa --touch-output NOMBRE o 'swaymsg input type:touch map_to_output <SALIDA>'."
    if env.desktop == "hyprland":
        return "Táctil: usa --touch-output NOMBRE o 'hyprctl keyword input:touchdevice:output <SALIDA>'."
    return "Táctil: configura la salida de tu compositor o pasa --touch-output NOMBRE."


# ------------------------------------------------------- monitor virtual nativo

class VirtualMonitor:
    """Gestiona un monitor virtual auxiliar (krfb en KDE, headless en Sway / Hyprland)."""

    def __init__(self, backend, output_name=None, proc=None):
        self.backend = backend          # "krfb", "sway", "hyprland"
        self.output_name = output_name
        self.proc = proc
        self._destroyed = False

    def destroy(self):
        if self._destroyed:
            return
        self._destroyed = True
        if self.backend == "krfb" and self.proc is not None:
            wupclean.stop_process(self.proc, 2.0)
        elif self.backend == "sway" and self.output_name and shutil.which("swaymsg"):
            _run(["swaymsg", "output", self.output_name, "unplug"])
        elif self.backend == "hyprland" and self.output_name and shutil.which("hyprctl"):
            _run(["hyprctl", "output", "remove", self.output_name])


def create_native_virtual_monitor(env=None, width=854, height=480):
    """Crea un monitor virtual de `width`x`height` si el escritorio usa salida headless/krfb.

    Devuelve VirtualMonitor. Lanza RuntimeError si falta la herramienta o falla la creación.
    En GNOME no hace falta salida auxiliar: el propio portal soporta VIRTUAL con negociación PipeWire.
    """
    env = env or detect_environment()
    if env.desktop == "kde":
        before = set(list_outputs(env))
        password = secrets.token_hex(8)
        try:
            proc = wupclean.spawn_krfb(width, height, password, wupclean.free_port())
        except FileNotFoundError:
            raise RuntimeError("Falta krfb-virtualmonitor (paquete krfb).")
        vm = VirtualMonitor("krfb", output_name=VIRTUAL_NAME, proc=proc)
        atexit.register(vm.destroy)
        deadline = time.time() + 8.0
        while True:
            time.sleep(0.5 if before else 2.5)
            if proc.poll() is not None:
                raise RuntimeError(
                    f"krfb-virtualmonitor terminó (código {proc.returncode}): "
                    "no pude crear el monitor virtual."
                )
            diff = set(list_outputs(env)) - before if before else set()
            if diff:
                vm.output_name = sorted(diff)[0]
                break
            if not before or time.time() > deadline:
                break
        return vm

    if env.desktop == "sway":
        if not shutil.which("swaymsg"):
            raise RuntimeError("Falta swaymsg para crear un monitor virtual en Sway.")
        before = set(list_outputs(env))
        r = _run(["swaymsg", "create_output"])
        if r is None or r.returncode != 0:
            raise RuntimeError(f"swaymsg create_output falló: {(r.stderr if r else '').strip()}")
        out_name = None
        deadline = time.time() + 4.0
        while time.time() < deadline:
            diff = set(list_outputs(env)) - before
            if diff:
                out_name = sorted(diff)[0]
                break
            time.sleep(0.1)
        if not out_name:
            raise RuntimeError("Sway creó la salida headless pero no apareció en get_outputs.")
        _run(["swaymsg", "output", out_name, "resolution", f"{width}x{height}"])
        vm = VirtualMonitor("sway", output_name=out_name)
        atexit.register(vm.destroy)
        return vm

    if env.desktop == "hyprland":
        if not shutil.which("hyprctl"):
            raise RuntimeError("Falta hyprctl para crear un monitor virtual en Hyprland.")
        # Limpia uno viejo si quedó colgado
        _run(["hyprctl", "output", "remove", VIRTUAL_NAME])
        r = _run(["hyprctl", "output", "create", "headless", VIRTUAL_NAME])
        if r is None or r.returncode != 0:
            raise RuntimeError(f"hyprctl output create headless falló: {(r.stderr if r else '').strip()}")
        _run(["hyprctl", "keyword", "monitor", f"{VIRTUAL_NAME},{width}x{height}@60,auto,1"])
        vm = VirtualMonitor("hyprland", output_name=VIRTUAL_NAME)
        atexit.register(vm.destroy)
        time.sleep(0.3)
        return vm

    raise RuntimeError(
        f"Monitor virtual nativo externo no soportado en {env.label}. "
        "Prueba --virtual (portal) o el modo monitor real."
    )


# ------------------------------------------------------- utilidades X11

def parse_xwininfo_id(text):
    """Extrae el XID entero de la salida de 'xwininfo' ('Window id: 0x...')."""
    m = re.search(r"Window id:\s+(0x[0-9a-fA-F]+|\d+)", text or "")
    if not m:
        return None
    try:
        return int(m.group(1), 0)
    except ValueError:
        return None


def pick_x11_window():
    """Pide al usuario hacer clic en una ventana X11 y devuelve su XID (int)."""
    if shutil.which("xdotool"):
        r = _run(["xdotool", "selectwindow"], timeout=60)
        if r is not None and r.returncode == 0 and r.stdout.strip().isdigit():
            return int(r.stdout.strip())
        raise RuntimeError("Selección de ventana cancelada (xdotool).")
    if shutil.which("xwininfo"):
        r = _run(["xwininfo"], timeout=60)
        if r is not None and r.returncode == 0:
            xid = parse_xwininfo_id(r.stdout)
            if xid is not None:
                return xid
        raise RuntimeError("Selección de ventana cancelada (xwininfo).")
    raise RuntimeError("En X11 hace falta 'xdotool' o 'xwininfo' para elegir una ventana (--window).")


def select_x11_output(outputs, preferred_name=""):
    """Elige el OutputInfo a capturar en X11: el pedido, el primario o el primero disponible."""
    if not outputs:
        return None
    if preferred_name:
        for o in outputs:
            if o.name == preferred_name:
                return o
    for o in outputs:
        if o.primary:
            return o
    return outputs[0]
