# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
doctor: enumeracion de salidas/fuentes y diagnostico del sistema (--doctor).

Comprueba binario, /dev/uinput, sesion Wayland, plugins GStreamer, pactl, herramientas KDE,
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

from wup_desktop import ROOT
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
    """Lista ordenada de nombres de salida de KWin segun kscreen-doctor (vacia si no existe)."""
    try:
        res = subprocess.run(["kscreen-doctor", "-o"], capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.SubprocessError):
        return []
    if res.returncode != 0:
        return []
    return parse_kscreen_outputs(res.stdout)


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


def _check_session():
    stype = os.environ.get("XDG_SESSION_TYPE", "")
    desktop = os.environ.get("XDG_CURRENT_DESKTOP", "")
    wayland = os.environ.get("WAYLAND_DISPLAY", "")
    if stype == "wayland" or wayland:
        label = f"Wayland ({desktop})" if desktop else "Wayland"
        return Check("ok", "Sesión gráfica", label)
    return Check("warn", "Sesión gráfica",
                 f"No parece Wayland (XDG_SESSION_TYPE={stype or 'desconocido'}). "
                 "La captura está pensada para KDE Plasma / Wayland; --gamepad-only sí funcionará.")


def _check_gstreamer():
    try:
        import gi
        gi.require_version("Gst", "1.0")
        from gi.repository import Gst
        Gst.init(None)
    except Exception as e:
        return [Check("fail", "GStreamer (PyGObject)",
                      f"No disponible ({e}). Instala python3-gobject, gstreamer1-plugins-base y pipewire-gstreamer.")]

    checks = []
    missing_req = []
    if Gst.ElementFactory.find("pipewiresrc") is None:
        missing_req.append("pipewiresrc")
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
                            "pipewiresrc" + (", " + ", ".join(opt) if opt else "")))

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


def _check_kde_tools():
    checks = []
    if shutil.which("kscreen-doctor"):
        outs = list_outputs()
        detail = ", ".join(outs) if outs else "sin salidas detectadas"
        checks.append(Check("ok", "Salidas KDE (kscreen-doctor)", detail))
    else:
        checks.append(Check("warn", "Salidas KDE (kscreen-doctor)",
                            "No instalado (no se podrá asignar automáticamente el táctil al monitor virtual)."))

    has_krfb = shutil.which("krfb-virtualmonitor") is not None
    has_setpriv = shutil.which("setpriv") is not None
    if has_krfb:
        note = "con setpriv" if has_setpriv else "sin setpriv (recomendado util-linux)"
        checks.append(Check("ok", "Monitor nativo (krfb)", f"krfb-virtualmonitor disponible ({note})"))
    else:
        checks.append(Check("warn", "Monitor nativo (krfb)",
                            "krfb-virtualmonitor no instalado (opcional; solo para --virtual-native)."))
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
    checks = [
        _check_binary(bin_path),
        _check_uinput(),
        _check_session(),
    ]
    checks.extend(_check_gstreamer())
    checks.append(_check_audio())
    checks.extend(_check_kde_tools())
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
