# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
doctor: enumeracion de salidas/fuentes y diagnostico del sistema (--doctor).

Comprueba binario, /dev/uinput, sesion grafica (Wayland o X11), portal xdg-desktop-portal,
plugins GStreamer, pactl, herramientas del escritorio (KDE, GNOME, Hyprland, Sway, wlroots, X11),
firewall (puertos UDP 50000-50001 para el GamePad) y puerto DSU 26760. Solo biblioteca estandar
(PyGObject/Gst es opcional).

GPL-3.0-or-later
"""
from dataclasses import dataclass
import os
import re
import shutil
import socket
import subprocess

from wup_desktop import ROOT, desktop as wupdesktop
from wup_desktop.clean import SINK_NAME

BACKEND_SOURCES = (
    "desktop2pad.c",
    "inputs.c",
    "inputs.h",
    "padmap.h",
    "audiopipe.h",
    "desktop.h",
    "rumble.h",
    "ctrl.h",
)

GAMEPAD_UDP_PORTS = (50000, 50001)
DSU_PORT = 26760


@dataclass(frozen=True)
class Check:
    status: str     # "ok", "warn", "fail"
    name: str
    detail: str


# ------------------------------------------------ salidas y fuentes de audio

def parse_kscreen_outputs(text):
    """Extrae los nombres de salida de KWin a partir de la salida de 'kscreen-doctor -o'."""
    clean = re.sub(r"\x1b\[[0-9;]*m", "", text or "")
    seen = []
    for name in re.findall(r"^Output:\s+\d+\s+(\S+)", clean, re.M):
        if name not in seen:
            seen.append(name)
    return seen


def list_outputs():
    """Lista ordenada de nombres de salida del escritorio actual (Wayland o X11)."""
    return wupdesktop.list_outputs()


def format_source_types(mask):
    """Formatea la mascara AvailableSourceTypes del portal ScreenCast."""
    names = []
    if mask & 1:
        names.append("Monitor")
    if mask & 2:
        names.append("Ventana")
    if mask & 4:
        names.append("Virtual")
    return ", ".join(names) if names else "ninguno"


def parse_pactl_sources(text):
    """Parsea 'pactl list sources' (LC_ALL=C) -> lista de (nombre, descripcion).

    Excluye la salida virtual propia (wup_gamepad.monitor) y coloca primero los monitores."""
    sources = []
    cur_name = None
    cur_desc = None

    def flush():
        if cur_name and cur_name != f"{SINK_NAME}.monitor":
            sources.append((cur_name, cur_desc or cur_name))

    for line in (text or "").splitlines():
        if line.startswith("Source #"):
            flush()
            cur_name = None
            cur_desc = None
            continue
        stripped = line.strip()
        if stripped.startswith("Name:"):
            cur_name = stripped.split(":", 1)[1].strip()
        elif stripped.startswith("Description:"):
            cur_desc = stripped.split(":", 1)[1].strip()
    flush()
    # Monitores de salida primero (lo mas habitual para enviar audio del PC al GamePad)
    sources.sort(key=lambda item: (0 if item[0].endswith(".monitor") else 1, item[1].lower()))
    return sources


def parse_pactl_short_sources(text):
    """Respaldo: parsea 'pactl list short sources' -> lista de (nombre, nombre)."""
    sources = []
    for line in (text or "").splitlines():
        parts = line.split("\t")
        if len(parts) >= 2:
            name = parts[1].strip()
            if name and name != f"{SINK_NAME}.monitor":
                sources.append((name, name))
    sources.sort(key=lambda item: (0 if item[0].endswith(".monitor") else 1, item[0].lower()))
    return sources


def list_audio_sources():
    """Devuelve [(name, description), ...] con las fuentes de audio disponibles via pactl."""
    if not shutil.which("pactl"):
        return []
    env = dict(os.environ, LC_ALL="C")
    try:
        res = subprocess.run(["pactl", "list", "sources"], capture_output=True,
                             text=True, timeout=3, env=env)
        if res.returncode == 0 and res.stdout.strip():
            parsed = parse_pactl_sources(res.stdout)
            if parsed:
                return parsed
    except (OSError, subprocess.SubprocessError):
        pass
    try:
        res = subprocess.run(["pactl", "list", "short", "sources"], capture_output=True,
                             text=True, timeout=3, env=env)
        if res.returncode == 0:
            return parse_pactl_short_sources(res.stdout)
    except (OSError, subprocess.SubprocessError):
        pass
    return []


# ----------------------------------------------------------- firewall parser

def firewalld_ports_cover(ports_text, needed=GAMEPAD_UDP_PORTS):
    """Comprueba si la salida de 'firewall-cmd --list-ports' cubre los puertos UDP indicados."""
    covered = set()
    for tok in (ports_text or "").split():
        m = re.fullmatch(r"(\d+)(?:-(\d+))?/udp", tok.strip().lower())
        if not m:
            continue
        lo = int(m.group(1))
        hi = int(m.group(2)) if m.group(2) is not None else lo
        if hi < lo:
            lo, hi = hi, lo
        for p in needed:
            if lo <= p <= hi:
                covered.add(p)
    missing = [p for p in needed if p not in covered]
    return not missing, missing


# --------------------------------------------------------------- diagnostico

def _run(cmd, timeout=3):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                              env=dict(os.environ, LC_ALL="C"))
    except (OSError, subprocess.SubprocessError):
        return None


def _check_binary(bin_path):
    if not os.path.exists(bin_path):
        return Check("fail", "Binario desktop2pad",
                     f"No existe {bin_path}. Compila con: sh build.sh")
    sources = [os.path.join(ROOT, "backend", n) for n in BACKEND_SOURCES]
    newest = max((os.path.getmtime(p) for p in sources if os.path.exists(p)), default=0)
    if newest > os.path.getmtime(bin_path):
        return Check("fail", "Binario desktop2pad",
                     "Es más antiguo que las fuentes de backend/. Recompila con: sh build.sh")
    return Check("ok", "Binario desktop2pad", f"Actualizado ({bin_path})")


def _check_uinput():
    if not os.path.exists("/dev/uinput"):
        return Check("fail", "/dev/uinput",
                     "No existe /dev/uinput. Carga el módulo: sudo modprobe uinput")
    if not os.access("/dev/uinput", os.R_OK | os.W_OK):
        return Check("fail", "/dev/uinput",
                     "Sin permisos de lectura/escritura. Instala config/99-wup-uinput.rules "
                     "y recarga udev.")
    return Check("ok", "/dev/uinput", "Disponible con permisos de lectura y escritura")


def _check_session(env):
    if env.session_type == "wayland":
        return Check("ok", "Sesión gráfica", env.label)
    if env.session_type == "x11":
        return Check("ok", "Sesión gráfica",
                     f"{env.label} (captura vía ximagesrc; sin monitor virtual)")
    stype = os.environ.get("XDG_SESSION_TYPE", "")
    return Check("warn", "Sesión gráfica",
                 f"No se detecta Wayland ni X11 (XDG_SESSION_TYPE={stype or 'desconocido'}). "
                 "El modo --gamepad-only sí funcionará.")


def _check_gstreamer(env):
    try:
        import gi
        gi.require_version("Gst", "1.0")
        from gi.repository import Gst
        Gst.init(None)
    except Exception as e:
        return [Check("fail", "GStreamer (PyGObject)",
                      f"No disponible ({e}). Instala python3-gobject, gstreamer1-plugins-base y "
                      "gstreamer1-plugins-good / pipewire-gstreamer.")]

    checks = []
    missing_req = []
    if env.session_type == "x11":
        src_name = "ximagesrc"
        if Gst.ElementFactory.find("ximagesrc") is None:
            missing_req.append("ximagesrc (gstreamer1-plugins-good)")
    else:
        src_name = "pipewiresrc"
        if Gst.ElementFactory.find("pipewiresrc") is None:
            missing_req.append("pipewiresrc (pipewire-gstreamer)")
    if Gst.ElementFactory.find("videoconvertscale") is None and (
        Gst.ElementFactory.find("videoscale") is None or Gst.ElementFactory.find("videoconvert") is None
    ):
        missing_req.append("videoscale/videoconvert")
    if missing_req:
        checks.append(Check("fail", "Plugins GStreamer vídeo",
                            "Faltan: " + ", ".join(missing_req)))
    else:
        opt = []
        if Gst.ElementFactory.find("videorate") is not None:
            opt.append("videorate")
        if Gst.ElementFactory.find("videoconvertscale") is not None:
            opt.append("videoconvertscale")
        checks.append(Check("ok", "Plugins GStreamer vídeo",
                            src_name + (", " + ", ".join(opt) if opt else "")))

    if Gst.ElementFactory.find("vapostproc") is not None:
        checks.append(Check("ok", "Escalado GPU (VA-API)", "vapostproc disponible (--hw-scale)"))
    else:
        checks.append(Check("warn", "Escalado GPU (VA-API)",
                            "Falta vapostproc (opcional; el escalado en CPU funcionará igual)"))

    if Gst.ElementFactory.find("pulsesrc") is not None:
        checks.append(Check("ok", "Plugin GStreamer audio", "pulsesrc disponible"))
    else:
        checks.append(Check("warn", "Plugin GStreamer audio",
                            "Falta pulsesrc (necesario para --audio-sink y --audio-device)"))
    return checks


def _check_audio():
    if not shutil.which("pactl"):
        return Check("warn", "Audio (pactl)",
                     "pactl no instalado (opcional; necesario para la salida virtual «WUP GamePad»).")
    r = _run(["pactl", "info"])
    if r is None or r.returncode != 0:
        return Check("warn", "Audio (pactl)",
                     "pactl no pudo conectar con PipeWire/PulseAudio.")
    n = len(list_audio_sources())
    return Check("ok", "Audio (pactl)", f"Servidor activo ({n} fuente(s) detectadas)")


def _check_portal(env):
    try:
        from gi.repository import Gio, GLib
        bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        res = bus.call_sync(
            "org.freedesktop.portal.Desktop",
            "/org/freedesktop/portal/desktop",
            "org.freedesktop.DBus.Properties", "Get",
            GLib.Variant("(ss)", ("org.freedesktop.portal.ScreenCast", "AvailableSourceTypes")),
            GLib.VariantType("(v)"), Gio.DBusCallFlags.NONE, 2000, None,
        )
        mask = int(res.unpack()[0])
        if mask > 0:
            return Check("ok", "Portal ScreenCast (Wayland)",
                         f"Disponible (fuentes: {format_source_types(mask)})")
        return Check("warn", "Portal ScreenCast (Wayland)",
                     f"Responde en D-Bus pero no anuncia fuentes. Comprueba {env.portal_backend}.")
    except Exception as e:
        return Check("fail", "Portal ScreenCast (Wayland)",
                     f"No disponible ({e}). Instala xdg-desktop-portal y {env.portal_backend}.")


def _check_desktop_tools(env):
    checks = []
    if env.session_type == "x11":
        if shutil.which("xrandr"):
            outs = wupdesktop.list_outputs(env)
            detail = ", ".join(outs) if outs else "sin salidas detectadas"
            checks.append(Check("ok", "Salidas X11 (xrandr)", detail))
        else:
            checks.append(Check("warn", "Salidas X11 (xrandr)",
                                "xrandr no instalado (se capturará la pantalla completa)."))
        if shutil.which("xinput"):
            checks.append(Check("ok", "Táctil X11 (xinput)", "xinput disponible"))
        else:
            checks.append(Check("warn", "Táctil X11 (xinput)",
                                "xinput no instalado (opcional; necesario para asignar el táctil a un monitor)."))
        if shutil.which("xdotool") or shutil.which("xwininfo"):
            tool = "xdotool" if shutil.which("xdotool") else "xwininfo"
            checks.append(Check("ok", "Selector de ventana X11", f"{tool} disponible (--window)"))
        else:
            checks.append(Check("warn", "Selector de ventana X11",
                                "Falta xdotool o xwininfo (opcional; necesario para --window en X11)."))
        return checks

    if env.session_type == "wayland":
        checks.append(_check_portal(env))

    if env.desktop == "kde":
        if shutil.which("kscreen-doctor"):
            outs = wupdesktop.list_outputs(env)
            detail = ", ".join(outs) if outs else "sin salidas detectadas"
            checks.append(Check("ok", "Salidas KDE (kscreen-doctor)", detail))
        else:
            checks.append(Check("warn", "Salidas KDE (kscreen-doctor)",
                                "No instalado (no se podrá asignar automáticamente el táctil al monitor)."))
        has_krfb = shutil.which("krfb-virtualmonitor") is not None
        has_setpriv = shutil.which("setpriv") is not None
        if has_krfb:
            note = "con setpriv" if has_setpriv else "sin setpriv (recomendado util-linux)"
            checks.append(Check("ok", "Monitor nativo KDE (krfb)", f"krfb-virtualmonitor disponible ({note})"))
        else:
            checks.append(Check("warn", "Monitor nativo KDE (krfb)",
                                "krfb-virtualmonitor no instalado (opcional; solo para --virtual-native en KDE)."))
    elif env.desktop == "gnome":
        outs = wupdesktop.list_outputs(env)
        if outs:
            checks.append(Check("ok", "Salidas GNOME (Mutter DisplayConfig)", ", ".join(outs)))
        else:
            checks.append(Check("warn", "Salidas GNOME (Mutter DisplayConfig)",
                                "No se pudieron consultar salidas de Mutter (táctil automático limitado)."))
        has_gs = shutil.which("gsettings") is not None
        try:
            from gi.repository import Gio
            src = Gio.SettingsSchemaSource.get_default()
            has_schema = src is not None and src.lookup(wupdesktop.GNOME_TOUCH_SCHEMA, True) is not None
        except Exception:
            has_schema = False
        if has_schema or has_gs:
            checks.append(Check("ok", "Táctil GNOME (GSettings)", "Esquema touchscreen disponible"))
        else:
            checks.append(Check("warn", "Táctil GNOME (GSettings)",
                                "Falta gsettings / gsettings-desktop-schemas (opcional; para asignar el táctil)."))
    elif env.desktop == "hyprland":
        if shutil.which("hyprctl"):
            outs = wupdesktop.list_outputs(env)
            detail = ", ".join(outs) if outs else "sin salidas detectadas"
            checks.append(Check("ok", "Hyprland (hyprctl)", f"Disponible ({detail})"))
        else:
            checks.append(Check("warn", "Hyprland (hyprctl)",
                                "hyprctl no disponible (necesario para monitor virtual y táctil automático)."))
    elif env.desktop == "sway":
        if shutil.which("swaymsg"):
            outs = wupdesktop.list_outputs(env)
            detail = ", ".join(outs) if outs else "sin salidas detectadas"
            checks.append(Check("ok", "Sway (swaymsg)", f"Disponible ({detail})"))
        else:
            checks.append(Check("warn", "Sway (swaymsg)",
                                "swaymsg no disponible (necesario para monitor virtual y táctil automático)."))
    else:
        outs = wupdesktop.list_outputs(env)
        if outs:
            checks.append(Check("ok", "Salidas detectadas", ", ".join(outs)))
        else:
            checks.append(Check("warn", "Salidas de pantalla",
                                "No se detectó wlr-randr/xrandr (opcional; solo para listar salidas y táctil)."))
    return checks


def _check_firewall():
    if shutil.which("firewall-cmd"):
        st = _run(["firewall-cmd", "--state"])
        if st is not None and st.returncode == 0 and st.stdout.strip() == "running":
            lp = _run(["firewall-cmd", "--list-ports"])
            if lp is None or lp.returncode != 0:
                return Check("warn", "Firewall (firewalld)",
                             "firewalld está activo pero no se pudieron consultar los puertos sin permisos. "
                             "Asegúrate de tener UDP 50000-50001 abiertos si no encuentra el GamePad.")
            ok, missing = firewalld_ports_cover(lp.stdout)
            if ok:
                return Check("ok", "Firewall (firewalld)", "Puertos UDP 50000-50001 abiertos")
            miss_s = ", ".join(str(p) for p in missing)
            return Check("warn", "Firewall (firewalld)",
                         f"firewalld activo y faltan puertos UDP ({miss_s}). Si no detecta el GamePad:\n"
                         "    sudo firewall-cmd --add-port=50000-50001/udp --permanent && sudo firewall-cmd --reload")
        msg = ((st.stdout or "") + " " + (st.stderr or "")).lower() if st is not None else ""
        if "not running" in msg:
            return Check("ok", "Firewall (firewalld)", "firewalld no está activo")
        return Check("warn", "Firewall (firewalld)",
                     "No se pudo consultar el estado de firewalld. Si no detecta el GamePad, comprueba "
                     "que UDP 50000-50001 están abiertos.")

    if shutil.which("ufw"):
        st = _run(["ufw", "status"])
        if st is not None and st.returncode == 0 and "Status: active" in st.stdout:
            return Check("warn", "Firewall (ufw)",
                         "ufw está activo. Si no detecta el GamePad, abre UDP 50000:50001:\n"
                         "    sudo ufw allow 50000:50001/udp")
    return Check("ok", "Firewall", "No se detecta firewalld/ufw activo bloqueando UDP 50000-50001")


def _check_dsu_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.bind(("127.0.0.1", DSU_PORT))
        return Check("ok", f"Puerto DSU (127.0.0.1:{DSU_PORT})", "Libre")
    except OSError:
        return Check("warn", f"Puerto DSU (127.0.0.1:{DSU_PORT})",
                     "En uso (¿ya hay otra instancia de wup-desktop u otro servidor DSU corriendo?)")
    finally:
        s.close()


def run_doctor(bin_path=None):
    """Ejecuta todas las comprobaciones y devuelve una lista de Check."""
    if bin_path is None:
        bin_path = os.environ.get("DESKTOP2PAD", os.path.join(ROOT, "build", "desktop2pad"))
    env = wupdesktop.detect_environment()
    checks = [
        _check_binary(bin_path),
        _check_uinput(),
        _check_session(env),
    ]
    checks.extend(_check_gstreamer(env))
    checks.append(_check_audio())
    checks.extend(_check_desktop_tools(env))
    checks.append(_check_firewall())
    checks.append(_check_dsu_port())
    return checks


def has_failures(checks):
    return any(c.status == "fail" for c in checks)


def format_report(checks):
    tags = {"ok": "OK   ", "warn": "AVISO", "fail": "ERROR"}
    lines = ["=== Diagnóstico del sistema (wup-desktop --doctor) ==="]
    for c in checks:
        lines.append(f"[{tags.get(c.status, c.status.upper())}] {c.name}: {c.detail}")
    n_fail = sum(1 for c in checks if c.status == "fail")
    n_warn = sum(1 for c in checks if c.status == "warn")
    if n_fail:
        lines.append(f"Resultado: {n_fail} error(es), {n_warn} aviso(s).")
    elif n_warn:
        lines.append(f"Resultado: listo para funcionar ({n_warn} aviso(s) opcionales).")
    else:
        lines.append("Resultado: todo correcto.")
    return "\n".join(lines)
