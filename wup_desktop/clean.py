# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
wupclean: recursos auxiliares de wup-desktop y su limpieza (solo biblioteca estandar).

  - bloqueo de instancia unica (el kernel lo libera aunque el proceso muera a la fuerza);
  - krfb-virtualmonitor: se lanza con PDEATHSIG (si wup-desktop muere, hasta con SIGKILL, el
    kernel mata a krfb), se cierra con terminate -> espera -> kill, y los restos de ejecuciones
    anteriores se eliminan al arrancar;
  - salida de audio virtual "WUP GamePad" (module-null-sink de PipeWire/PulseAudio): se crea al
    empezar, se descarga al terminar y los restos de una ejecucion anterior se purgan.

GPL-3.0-or-later
"""
import atexit
import fcntl
import os
import shutil
import signal
import socket
import subprocess
import time

SINK_NAME = "wup_gamepad"
KRFB_NAME = "wup-pad"

_lock_fd = None


# ------------------------------------------------------------ instancia unica

def acquire_instance_lock():
    """True si somos la unica instancia. El bloqueo se suelta solo al morir el proceso."""
    global _lock_fd
    path = os.path.join(os.environ.get("XDG_RUNTIME_DIR") or "/tmp", f"wup-desktop-{os.getuid()}.lock")
    fd = os.open(path, os.O_RDWR | os.O_CREAT, 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        os.close(fd)
        return False
    _lock_fd = fd
    return True


# ------------------------------------------------------------------ procesos

def stop_process(p, grace=2.0):
    """terminate -> espera `grace` s -> kill. Nunca deja zombis ni procesos que ignoren SIGTERM."""
    if p is None or p.poll() is not None:
        return
    try:
        p.terminate()
        p.wait(grace)
    except subprocess.TimeoutExpired:
        p.kill()
        try:
            p.wait(1.0)
        except subprocess.TimeoutExpired:
            pass
    except OSError:
        pass


def _my_processes(comm_prefix=None):
    """(pid, argv) de los procesos del usuario actual (filtrando opcionalmente por /proc/pid/comm)."""
    me = os.getuid()
    my_pid = os.getpid()
    try:
        it = os.scandir("/proc")
    except OSError:
        return
    with it:
        for entry in it:
            name = entry.name
            if not name.isdigit():
                continue
            pid = int(name)
            if pid == my_pid:
                continue
            try:
                if entry.stat(follow_symlinks=False).st_uid != me:
                    continue
                if comm_prefix is not None:
                    with open(f"/proc/{name}/comm", "r", errors="replace") as f:
                        if not f.read().strip().startswith(comm_prefix):
                            continue
                with open(f"/proc/{name}/cmdline", "rb") as f:
                    argv = [a.decode(errors="replace") for a in f.read().split(b"\0") if a]
            except OSError:
                continue
            if argv:
                yield pid, argv


def _alive(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def kill_stale_krfb():
    """Mata krfb-virtualmonitor --name wup-pad que quedaron de una ejecucion anterior."""
    victims = []
    for pid, argv in _my_processes(comm_prefix="krfb-virtualmon"):
        if os.path.basename(argv[0]) != "krfb-virtualmonitor":
            continue
        if "--name" in argv and argv[argv.index("--name") + 1:argv.index("--name") + 2] == [KRFB_NAME]:
            victims.append(pid)
    for pid in victims:
        try:
            os.kill(pid, signal.SIGTERM)
        except OSError:
            pass
    deadline = time.time() + 2.0
    while time.time() < deadline and any(_alive(p) for p in victims):
        time.sleep(0.1)
    for pid in victims:
        if _alive(pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
    return len(victims)


def kill_stale_hyprland_virtual():
    """Elimina una salida headless 'wup-pad' en Hyprland si quedó de una ejecución anterior."""
    if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE") or not shutil.which("hyprctl"):
        return 0
    try:
        r = subprocess.run(["hyprctl", "monitors", "-j"], capture_output=True, text=True, timeout=3)
    except (OSError, subprocess.SubprocessError):
        return 0
    if r.returncode != 0 or f'"{KRFB_NAME}"' not in r.stdout:
        return 0
    try:
        rm = subprocess.run(["hyprctl", "output", "remove", KRFB_NAME],
                            capture_output=True, text=True, timeout=3)
        return 1 if rm.returncode == 0 else 0
    except (OSError, subprocess.SubprocessError):
        return 0


def default_audio_monitor():
    """Devuelve '<default_sink>.monitor' vía pactl (útil en sistemas PulseAudio sin pipewiresrc)."""
    if not pactl_available():
        return ""
    r = _pactl("get-default-sink")
    sink = r.stdout.strip() if r.returncode == 0 else ""
    return f"{sink}.monitor" if sink else ""


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def spawn_krfb(width, height, password, port):
    """Lanza krfb-virtualmonitor atado a nuestra vida (PDEATHSIG vía setpriv si existe)."""
    cmd = ["krfb-virtualmonitor", "--name", KRFB_NAME, "--resolution", f"{width}x{height}",
           "--password", password, "--port", str(port)]
    if shutil.which("setpriv"):
        cmd = ["setpriv", "--pdeathsig", "TERM"] + cmd
    return subprocess.Popen(cmd)


# --------------------------------------------------------------------- audio

def pactl_available():
    return shutil.which("pactl") is not None


def _pactl(*args, timeout=3):
    try:
        return subprocess.run(["pactl", *args], capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError):
        return subprocess.CompletedProcess(args, 127, "", "")


def stale_sink_modules():
    ids = []
    for line in _pactl("list", "short", "modules").stdout.splitlines():
        parts = line.split("\t")
        if len(parts) >= 3 and parts[1] == "module-null-sink" and f"sink_name={SINK_NAME}" in parts[2].split():
            ids.append(parts[0])
    return ids


def purge_stale_sinks():
    ids = stale_sink_modules()
    for mid in ids:
        _pactl("unload-module", mid)
    return len(ids)


class VirtualSink:
    """Salida de audio virtual «WUP GamePad». Lo que suene en ella va solo al GamePad."""

    def __init__(self, make_default=False):
        self.make_default = make_default
        self.module = None
        self.prev_default = None

    @property
    def monitor(self):
        return f"{SINK_NAME}.monitor"

    def create(self, purge=True):
        if purge:
            purge_stale_sinks()
        base = ["load-module", "module-null-sink", f"sink_name={SINK_NAME}",
                "rate=48000", "channels=2", "channel_map=front-left,front-right"]
        # primero con nombre bonito (lleva espacio, hay que entrecomillarlo); si falla, sin espacio
        for props in ('sink_properties="device.description=\'WUP GamePad\'"',
                      "sink_properties=device.description=WUP-GamePad"):
            r = _pactl(*base, props)
            if r.returncode == 0 and r.stdout.strip().isdigit():
                self.module = r.stdout.strip()
                break
        if self.module is None:
            raise RuntimeError("pactl no pudo crear la salida virtual")
        atexit.register(self.destroy)
        if self.make_default:
            prev = _pactl("get-default-sink").stdout.strip()
            if prev and prev != SINK_NAME:
                self.prev_default = prev
            _pactl("set-default-sink", SINK_NAME)

    def destroy(self):
        if self.module is None:
            return
        if self.prev_default and _pactl("get-default-sink").stdout.strip() == SINK_NAME:
            _pactl("set-default-sink", self.prev_default)   # solo si el usuario no lo cambió
        _pactl("unload-module", self.module)
        self.module = None


# --------------------------------------------------------------------- todo

def cleanup_leftovers():
    """Elimina restos de ejecuciones anteriores. Devuelve (monitores_limpiados, salidas_audio_descargadas)."""
    virtuals = kill_stale_krfb() + kill_stale_hyprland_virtual()
    sinks = purge_stale_sinks() if pactl_available() else 0
    return virtuals, sinks
