#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
wup-desktop: captura el escritorio Linux (Wayland o X11) y lo manda al GamePad.
Ademas publica el GamePad como mando virtual, tactil y fuente de giroscopio (DSU).

Entornos soportados:
  - Wayland (KDE Plasma, GNOME, Hyprland, Sway, COSMIC, wlroots) via xdg-desktop-portal + PipeWire
  - X11 (GNOME X11, KDE X11, XFCE, Cinnamon, MATE, i3...) via GStreamer ximagesrc

Modos de pantalla:
  (por defecto)       comparte un monitor real (portal en Wayland, xrandr/ximagesrc en X11)
  --window            comparte una ventana concreta (desactiva el tactil por defecto)
  --virtual           monitor virtual (portal en KDE/GNOME, salida headless en Sway/Hyprland)
  --virtual-native    monitor virtual 854x480 nativo (krfb en KDE, portal en GNOME, headless en Sway/Hyprland)

GPL-3.0-or-later
"""
import argparse
import fcntl
import itertools
import json
import os
import signal
import subprocess
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from wup_desktop import ROOT, clean as wupclean, core as wupcore, desktop as wupdesktop, doctor as wupdoctor
import gi
from gi.repository import Gio, GLib
try:                                   # GStreamer solo hace falta para capturar o convertir imagenes
    gi.require_version("Gst", "1.0")
    from gi.repository import Gst
except (ValueError, ImportError):
    Gst = None
try:
    gi.require_version("GLibUnix", "2.0")
    from gi.repository import GLibUnix
    unix_signal_add = GLibUnix.signal_add
except (ValueError, ImportError, AttributeError):   # PyGObject/GLib antiguos
    unix_signal_add = GLib.unix_signal_add

BIN = os.environ.get("DESKTOP2PAD", os.path.join(ROOT, "build", "desktop2pad"))
RUNTIME = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
TOUCH_INFO = os.path.join(RUNTIME, "wup-desktop-touch")

PORTAL = "org.freedesktop.portal.Desktop"
PORTAL_PATH = "/org/freedesktop/portal/desktop"
SCREENCAST = "org.freedesktop.portal.ScreenCast"
SRC_MONITOR, SRC_WINDOW, SRC_VIRTUAL = 1, 2, 4

bus = None          # se abre en init_bus(); el modo solo mando no lo necesita
sender = ""
counter = itertools.count(1)


def init_bus():
    global bus, sender
    try:
        bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        sender = bus.get_unique_name().lstrip(":").replace(".", "_")
    except GLib.Error as e:
        sys.exit(f"No se pudo conectar al bus de sesión D-Bus ({e.message}). "
                 "Ejecútalo dentro de tu sesión gráfica (o usa --gamepad-only).")


# ------------------------------------------------------------------ portal

def portal_property(name, default=0):
    try:
        r = bus.call_sync(PORTAL, PORTAL_PATH, "org.freedesktop.DBus.Properties", "Get",
                          GLib.Variant("(ss)", (SCREENCAST, name)),
                          GLib.VariantType("(v)"), Gio.DBusCallFlags.NONE, -1, None)
        return r.unpack()[0]
    except GLib.Error:
        return default


def portal_request(method, build_params, env=None):
    """Llama a un metodo del portal y espera su senal Response."""
    token = f"wupdesktop{next(counter)}"
    req_path = f"/org/freedesktop/portal/desktop/request/{sender}/{token}"
    loop = GLib.MainLoop()
    out = {}

    def on_response(_c, _s, _o, _i, _sig, params):
        code, results = params.unpack()
        out["code"], out["results"] = code, results
        loop.quit()

    sub = bus.signal_subscribe(PORTAL, "org.freedesktop.portal.Request", "Response",
                               req_path, None, Gio.DBusSignalFlags.NONE, on_response)
    try:
        bus.call_sync(PORTAL, PORTAL_PATH, SCREENCAST, method,
                      build_params(token), None, Gio.DBusCallFlags.NONE, -1, None)
    except GLib.Error as e:
        bus.signal_unsubscribe(sub)
        hint = f" Instala xdg-desktop-portal y {env.portal_backend}." if env else ""
        sys.exit(f"No se pudo comunicar con xdg-desktop-portal ({method}): {e.message}.{hint}")
    loop.run()
    bus.signal_unsubscribe(sub)
    if out.get("code") != 0:
        sys.exit(f"El portal rechazo {method} (codigo {out.get('code')}). "
                 "Cancelaste el dialogo de compartir pantalla?")
    return out["results"]


def available_source_types():
    return portal_property("AvailableSourceTypes", 0)


def open_screencast(source_type, token_file=None, remember=True, env=None):
    avail_src = available_source_types()
    if avail_src == 0:
        hint = f" Instala xdg-desktop-portal y {env.portal_backend}." if env else ""
        sys.exit(f"El portal ScreenCast no esta disponible en D-Bus.{hint}")
    if not (avail_src & source_type):
        sys.exit("Tu portal de escritorio no ofrece ese tipo de fuente. "
                 "Prueba --virtual-native o el modo monitor real.")

    portal_ver = portal_property("version", 1)
    cursor_modes = portal_property("AvailableCursorModes", 2)
    sess_tok = f"wupdesktop_session_{next(counter)}"

    res = portal_request("CreateSession", lambda tok: GLib.Variant("(a{sv})", ({
        "handle_token": GLib.Variant("s", tok),
        "session_handle_token": GLib.Variant("s", sess_tok),
    },)), env=env)
    session = res["session_handle"]

    def select_params(tok):
        o = {
            "handle_token": GLib.Variant("s", tok),
            "types": GLib.Variant("u", source_type),
            "multiple": GLib.Variant("b", False),
        }
        if cursor_modes & 2:
            o["cursor_mode"] = GLib.Variant("u", 2)    # cursor incrustado
        elif cursor_modes & 1:
            o["cursor_mode"] = GLib.Variant("u", 1)    # cursor oculto (respaldo)
        if portal_ver >= 4:
            o["persist_mode"] = GLib.Variant("u", 2 if (remember and token_file) else 0)
            if remember and token_file and os.path.exists(token_file):
                o["restore_token"] = GLib.Variant("s", open(token_file).read().strip())
        return GLib.Variant("(oa{sv})", (session, o))

    portal_request("SelectSources", select_params, env=env)
    res = portal_request("Start", lambda tok: GLib.Variant("(osa{sv})", (
        session, "", {"handle_token": GLib.Variant("s", tok)})), env=env)
    if portal_ver >= 4 and remember and token_file and res.get("restore_token"):
        os.makedirs(os.path.dirname(token_file), exist_ok=True)
        with open(token_file, "w") as f:
            f.write(res["restore_token"])
    streams = res.get("streams") or []
    if not streams:
        sys.exit("El portal no devolvio ningun flujo de video.")
    node_id = streams[0][0]
    stream_props = dict(streams[0][1]) if len(streams[0]) > 1 and isinstance(streams[0][1], dict) else {}

    reply, fds = bus.call_with_unix_fd_list_sync(
        PORTAL, PORTAL_PATH, SCREENCAST, "OpenPipeWireRemote",
        GLib.Variant("(oa{sv})", (session, {})), GLib.VariantType("(h)"),
        Gio.DBusCallFlags.NONE, -1, None, None)
    return fds.get(reply.unpack()[0]), node_id, stream_props


# ------------------------------------------------------- salidas y tactil

def list_outputs(env=None):
    """Nombres de las salidas activas del escritorio actual."""
    return set(wupdesktop.list_outputs(env=env, bus=bus))


F_SETPIPE_SZ = 1031


def grow_pipe(fd, target=2097152):
    """Aumenta el buffer del pipe (hasta pipe-max-size) para reducir syscalls por frame."""
    try:
        with open("/proc/sys/fs/pipe-max-size") as f:
            target = min(target, int(f.read().strip()))
    except (OSError, ValueError):
        pass
    try:
        fcntl.fcntl(fd, F_SETPIPE_SZ, target)
    except OSError:
        pass


def make_touch_mapper(output_name, env=None, undo_holder=None, max_attempts=360):
    """Devuelve un callback para GLib.timeout_add que asigna el tactil virtual a un monitor."""
    attempts = 0
    env = env or wupdesktop.detect_environment()

    def _try_map():
        nonlocal attempts
        attempts += 1
        ev = ""
        try:
            with open(TOUCH_INFO) as f:
                ev = f.read().strip()
        except OSError:
            if attempts < max_attempts:
                return True
        ok, msg, undo_fn = wupdesktop.map_touch_to_output(output_name, ev, env=env, bus=bus)
        if ok:
            if undo_holder is not None and undo_fn is not None:
                undo_holder.append(undo_fn)
            print(msg, file=sys.stderr)
            return False
        if attempts >= max_attempts:
            print(f"No pude asignar el tactil a {output_name} ({msg}).", file=sys.stderr)
            print(wupdesktop.manual_touch_hint(env), file=sys.stderr)
            return False
        return True

    return _try_map


# ------------------------------------------------------------------- main

def backend_flags(args):
    """Opciones comunes que se pasan tal cual a desktop2pad."""
    f = ["--touch-info", TOUCH_INFO, "--ctrl-sock", wupcore.CTRL_SOCK]
    if args.no_input: f.append("--no-input")
    if args.no_touch: f.append("--no-touch")
    if args.no_reconnect: f.append("--no-reconnect")
    if args.desktop_controls: f += ["--desktop-controls", "--desktop-key", args.desktop_key]
    if args.telemetry: f.append("--telemetry")
    if args.abxy_letters: f.append("--abxy-letters")
    if args.debug_input: f.append("--debug-input")
    if args.gyro_test: f.append("--gyro-test")
    if args.rumble_test: f.append("--rumble-test")
    if args.gyro_scale: f += ["--gyro-scale", str(args.gyro_scale)]
    if args.gyro_deadzone is not None: f += ["--gyro-deadzone", str(args.gyro_deadzone)]
    if args.stick_deadzone is not None: f += ["--stick-deadzone", str(args.stick_deadzone)]
    if args.axis_map: f += ["--axis-map", args.axis_map]
    if args.accel_map: f += ["--accel-map", args.accel_map]
    if args.gyro_flip: f += ["--gyro-flip", args.gyro_flip]
    if args.accel_flip: f += ["--accel-flip", args.accel_flip]
    if args.input_hz is not None: f += ["--input-hz", str(args.input_hz)]
    if args.rumble_strength is not None: f += ["--rumble-strength", str(args.rumble_strength)]
    return f


def _video_scale_stage(use_hw=False):
    rate = "videorate drop-only=true max-rate=60 ! " if Gst.ElementFactory.find("videorate") else ""
    if use_hw:
        scale_conv = "vapostproc add-borders=true"
    elif Gst.ElementFactory.find("videoconvertscale"):
        scale_conv = "videoconvertscale add-borders=true method=bilinear n-threads=0 dither=none"
    else:
        scale_conv = "videoscale add-borders=true method=bilinear n-threads=0 ! videoconvert n-threads=0 dither=none"
    return rate, scale_conv


def video_pipeline_description(pw_fd, node_id, child_fd, use_hw=False, preferred_size=None):
    """Construye el pipeline GStreamer PipeWire -> escalado 854x480 BGRA/BGRx -> fdsink."""
    rate, scale_conv = _video_scale_stage(use_hw)
    pref = ""
    if preferred_size is not None:
        pw, ph = int(preferred_size[0]), int(preferred_size[1])
        pref = f"video/x-raw,width={pw},height={ph}; video/x-raw ! "
    return (
        f"pipewiresrc name=vsrc fd={pw_fd} path={node_id} do-timestamp=true keepalive-time=1000 ! "
        f"{pref}"
        f"queue max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream ! {rate}{scale_conv} ! "
        "video/x-raw,format={BGRA,BGRx},width=854,height=480,pixel-aspect-ratio=1/1 ! "
        f"fdsink fd={child_fd} sync=false"
    )


def x11_video_pipeline_description(child_fd, use_hw=False, rect=None, xid=None):
    """Construye el pipeline GStreamer X11 (ximagesrc) -> escalado 854x480 BGRA/BGRx -> fdsink."""
    rate, scale_conv = _video_scale_stage(use_hw)
    src = "ximagesrc name=vsrc use-damage=false show-pointer=true"
    if xid is not None:
        src += f" xid={int(xid)}"
    elif rect is not None:
        x, y, w, h = (int(rect[0]), int(rect[1]), int(rect[2]), int(rect[3]))
        if w > 0 and h > 0:
            src += f" startx={x} starty={y} endx={x + w - 1} endy={y + h - 1}"
    return (
        f"{src} ! video/x-raw,framerate=60000/1001 ! "
        f"queue max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream ! {rate}{scale_conv} ! "
        "video/x-raw,format={BGRA,BGRx},width=854,height=480,pixel-aspect-ratio=1/1 ! "
        f"fdsink fd={child_fd} sync=false"
    )


def audio_pipeline_description(device, write_fd):
    """Captura el audio del PC como S16LE estereo a 48 kHz y lo escribe en write_fd.

    Sin dispositivo: pipewiresrc con stream.capture.sink=true, que engancha el monitor de la
    salida predeterminada (lo que suena por los altavoces). Con dispositivo: pulsesrc con ese
    nombre (cualquier fuente de 'pactl list short sources', p. ej. 'NOMBRE.monitor')."""
    if device:
        src = "pulsesrc name=src buffer-time=20000 latency-time=5000"
    elif Gst is not None and Gst.ElementFactory.find("pipewiresrc") is None:
        src = "pulsesrc name=src buffer-time=20000 latency-time=5000"
    else:
        src = 'pipewiresrc do-timestamp=true stream-properties="props,stream.capture.sink=true,node.latency=256/48000"'
    return (f"{src} ! audioconvert ! audioresample ! "
            "audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
            "queue max-size-buffers=0 max-size-bytes=0 max-size-time=60000000 leaky=downstream ! "
            f"fdsink fd={write_fd} sync=false")


def prepare_audio(args):
    """Prepara la salida virtual (si se pidio) y el pipe de audio hacia desktop2pad."""
    if not args.audio:
        return None, None, None, ""
    if Gst is None:
        print("Audio desactivado: falta GStreamer para PyGObject.", file=sys.stderr)
        return None, None, None, ""
    sink = None
    audio_device = args.audio_device
    if args.audio_sink:
        if not wupclean.pactl_available():
            print("No encuentro pactl (pipewire-pulseaudio / pulseaudio-utils): sin salida virtual, "
                  "capturo la salida predeterminada.", file=sys.stderr)
        else:
            try:
                sink = wupclean.VirtualSink(args.audio_sink_default)
                sink.create(purge=False)
                audio_device = sink.monitor
                print("Salida de audio «WUP GamePad» creada: elige en el mezclador de audio del sistema "
                      "qué aplicaciones suenan en ella" +
                      (" (ya es la predeterminada)." if args.audio_sink_default else "."),
                      file=sys.stderr)
            except RuntimeError as e:
                print(f"{e}: capturo la salida predeterminada.", file=sys.stderr)
                sink = None
    if not audio_device:
        Gst.init(None)
        if Gst.ElementFactory.find("pipewiresrc") is None:
            mon = wupclean.default_audio_monitor()
            if mon:
                audio_device = mon
    audio_r, audio_w = os.pipe()           # GStreamer escribe en audio_w, el backend lee audio_r
    return audio_r, audio_w, sink, audio_device


def start_audio(device, write_fd, on_dead):
    """Arranca la captura de audio en su propio pipeline: si falla, el video sigue."""
    try:
        pipe = Gst.parse_launch(audio_pipeline_description(device, write_fd))
    except GLib.Error as e:
        print(f"Audio desactivado: no pude crear la captura ({e.message}).", file=sys.stderr)
        on_dead()
        return None
    if device:
        src = pipe.get_by_name("src")
        if src is not None:
            src.set_property("device", device)

    def on_msg(_bus, msg):
        if msg.type == Gst.MessageType.ERROR:
            err, dbg = msg.parse_error()
            print("Audio desactivado, error de GStreamer:", err, dbg, file=sys.stderr)
            pipe.set_state(Gst.State.NULL)
            on_dead()

    pipe.get_bus().add_signal_watch()
    pipe.get_bus().connect("message", on_msg)
    pipe.set_state(Gst.State.PLAYING)
    return pipe


def prepare_image(path):
    """Devuelve la ruta de un RGBA crudo 854x480 a partir de cualquier imagen (o None)."""
    if not path:
        return None
    if not os.path.exists(path):
        print(f"No existe la imagen {path}; se usa la de por defecto.", file=sys.stderr)
        return None
    if path.lower().endswith(".rgba"):
        return path
    out = os.path.join(RUNTIME, "wup-desktop-image.rgba")
    meta_path = out + ".meta"
    try:
        st = os.stat(path)
        meta = {"path": os.path.realpath(path), "mtime_ns": st.st_mtime_ns, "size": st.st_size}
    except OSError:
        meta = None
    if meta and os.path.exists(out) and os.path.getsize(out) == 854 * 480 * 4:
        try:
            with open(meta_path) as f:
                if json.load(f) == meta:
                    return out
        except (OSError, ValueError):
            pass
    if Gst is None:
        print("Falta GStreamer para convertir la imagen; se usa la de por defecto "
              "(o pasa un .rgba crudo de 854x480).", file=sys.stderr)
        return None
    Gst.init(None)
    pipe = Gst.parse_launch(
        "filesrc name=src ! decodebin ! videoscale add-borders=true ! videoconvert dither=none ! "
        "video/x-raw,format=RGBA,width=854,height=480,pixel-aspect-ratio=1/1 ! "
        "filesink name=dst")
    pipe.get_by_name("src").set_property("location", path)
    pipe.get_by_name("dst").set_property("location", out)
    pipe.set_state(Gst.State.PLAYING)
    msg = pipe.get_bus().timed_pop_filtered(
        10 * Gst.SECOND, Gst.MessageType.EOS | Gst.MessageType.ERROR)
    pipe.set_state(Gst.State.NULL)
    if msg is None or msg.type == Gst.MessageType.ERROR or \
            not os.path.exists(out) or os.path.getsize(out) != 854 * 480 * 4:
        print(f"No pude convertir {path}; se usa la imagen de por defecto.", file=sys.stderr)
        return None
    if meta:
        try:
            with open(meta_path, "w") as f:
                json.dump(meta, f)
        except OSError:
            pass
    return out


def run_gamepad_only(args):
    """Modo solo mando: el pad muestra una imagen fija y se usa como mando/DSU (y audio opcional)."""
    cmd = [BIN] + backend_flags(args) + ["--no-video", "--no-touch"]
    if args.screen_off:
        cmd.append("--screen-off")
    img = prepare_image(args.image)
    if img:
        cmd += ["--image", img]

    audio_r, audio_w, sink, audio_device = prepare_audio(args)
    if audio_r is not None:
        cmd += ["--audio-fd", str(audio_r)]
        if args.debug_audio:
            cmd.append("--debug-audio")

    try:
        child = subprocess.Popen(cmd, stdin=subprocess.DEVNULL,
                                 pass_fds=(audio_r,) if audio_r is not None else ())
    except Exception:
        if audio_r is not None:
            os.close(audio_r)
        if audio_w is not None:
            os.close(audio_w)
        if sink is not None:
            sink.destroy()
        raise
    if audio_r is not None:
        os.close(audio_r)                      # el hijo ya tiene su copia

    if audio_w is None:
        def stop(*_):
            if child.poll() is None:
                child.terminate()
        signal.signal(signal.SIGINT, stop)
        signal.signal(signal.SIGTERM, stop)
        print("Modo solo mando. Ctrl+C para parar.", file=sys.stderr)
        try:
            return child.wait()
        finally:
            if sink is not None:
                sink.destroy()

    Gst.init(None)
    loop = GLib.MainLoop()

    def on_child(_pid, status):
        try:
            child.returncode = os.waitstatus_to_exitcode(status)
        except AttributeError:
            child.returncode = status >> 8
        loop.quit()

    GLib.child_watch_add(GLib.PRIORITY_DEFAULT, child.pid, on_child)
    unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, lambda: loop.quit() or True)
    unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, lambda: loop.quit() or True)

    def audio_dead():                          # cierra el extremo: el backend sigue con silencio
        nonlocal audio_w
        if audio_w is not None:
            os.close(audio_w)
            audio_w = None

    audio_pipe = start_audio(audio_device, audio_w, audio_dead)
    print("Modo solo mando (con audio). Ctrl+C para parar.", file=sys.stderr)
    try:
        loop.run()
    finally:
        if audio_pipe is not None:
            audio_pipe.set_state(Gst.State.NULL)
        if audio_w is not None:
            os.close(audio_w)
        wupclean.stop_process(child, 1.5)
        if sink is not None:
            sink.destroy()
    return child.returncode if child.returncode is not None else 0


def main():
    ap = argparse.ArgumentParser(description="Escritorio Linux (Wayland / X11) -> Wii U GamePad")
    ap.add_argument("--window", action="store_true",
                    help="compartir una ventana concreta (desactiva el tactil por defecto)")
    ap.add_argument("--virtual", action="store_true",
                    help="monitor virtual (portal en KDE/GNOME, salida headless en Sway/Hyprland)")
    ap.add_argument("--virtual-native", action="store_true",
                    help="monitor virtual de 854x480 nativo (krfb en KDE, portal en GNOME, headless en Sway/Hyprland)")
    ap.add_argument("--output", metavar="NOMBRE", default="",
                    help="salida/monitor concreto a capturar en X11 (p. ej. DP-1; por defecto el primario)")
    ap.add_argument("--no-remember", action="store_true",
                    help="preguntar siempre que monitor elegir (no usar restore_token)")
    ap.add_argument("--gamepad-only", action="store_true",
                    help="modo solo mando: sin captura de pantalla, el pad muestra una imagen fija")
    ap.add_argument("--image", metavar="FICHERO",
                    help="imagen fija para --gamepad-only (png, jpg... o .rgba crudo 854x480)")
    ap.add_argument("--audio", action="store_true",
                    help="mandar tambien el audio del PC al GamePad (tambien funciona con --gamepad-only)")
    ap.add_argument("--audio-device", metavar="FUENTE", default="",
                    help="fuente de audio a capturar (por defecto: la salida predeterminada; "
                         "p. ej. 'alsa_output....monitor', ver 'pactl list short sources')")
    ap.add_argument("--audio-sink", action="store_true",
                    help="crear la salida de audio virtual «WUP GamePad» y mandar solo lo que suene "
                         "en ella (implica --audio; el PC deja de sonar para esas apps)")
    ap.add_argument("--audio-sink-default", action="store_true",
                    help="con --audio-sink: ponerla como salida predeterminada mientras dure la sesion")
    ap.add_argument("--cleanup", action="store_true",
                    help="eliminar restos de ejecuciones anteriores (monitores virtuales y salida de audio) y salir")
    ap.add_argument("--doctor", action="store_true",
                    help="comprobar dependencias, /dev/uinput, GStreamer, audio y firewall (UDP 50000-50001)")
    ap.add_argument("--profile", metavar="NOMBRE",
                    help="cargar un perfil guardado o preset integrado (cemu, steam, second_screen)")
    ap.add_argument("--list-profiles", action="store_true",
                    help="mostrar los presets integrados y perfiles guardados y salir")
    ap.add_argument("--debug-audio", action="store_true",
                    help="el backend imprime estadisticas del audio cada 5 s")
    ap.add_argument("--screen-off", action="store_true",
                    help="con --gamepad-only: apagar la luz de la pantalla del GamePad "
                         "(se enciende al cerrar; con --desktop-controls, TV+ZL la alterna)")
    ap.add_argument("--no-reconnect", action="store_true",
                    help="terminar si se pierde el GamePad (por defecto se reconecta solo)")
    ap.add_argument("--desktop-controls", action="store_true",
                    help="controles de escritorio: la tecla TV del pad (o HOME) hace de modificador: "
                         "sola abre el lanzador; + PLUS/MINUS volumen, X silencio, A play/pausa, "
                         "izquierda/derecha pista, R3 captura, arriba/abajo brillo, ZL pantalla, L3 modo raton")
    ap.add_argument("--desktop-key", choices=("tv", "home"), default="tv",
                    help="tecla modificadora de --desktop-controls (por defecto tv)")
    ap.add_argument("--no-touch", action="store_true", help="no crear la pantalla tactil virtual")
    ap.add_argument("--telemetry", action="store_true",
                    help="el backend imprime lineas 'T ...' con la entrada del pad (lo usa la GUI)")
    ap.add_argument("--accel-map", metavar="XYZ",
                    help="mapa de ejes del acelerometro (por defecto el de --axis-map); el acelerometro y "
                         "el giroscopio del pad pueden tener ordenes de ejes distintos")
    ap.add_argument("--axis-map", metavar="XYZ",
                    help="de que eje del pad sale (pitch, yaw, roll); por defecto xyz")
    ap.add_argument("--no-input", action="store_true", help="solo video, sin mando/tactil/DSU")
    ap.add_argument("--abxy-letters", action="store_true", help="A/B/X/Y segun las letras del pad")
    ap.add_argument("--debug-input", action="store_true", help="vuelca la entrada cruda del pad")
    ap.add_argument("--rumble-test", action="store_true",
                    help="al conectar, hace vibrar el GamePad 3 veces (prueba del motor)")
    ap.add_argument("--rumble-strength", type=int, metavar="PCT",
                    help="intensidad de vibracion PWM de 0 a 100%% (por defecto 100; 0 = apagada)")
    ap.add_argument("--gyro-test", action="store_true", help="mide los grados girados para afinar la escala")
    ap.add_argument("--gyro-scale", type=float, metavar="N",
                    help="unidades crudas por grado/segundo del giroscopio (131 por defecto)")
    ap.add_argument("--gyro-deadzone", type=float, metavar="DPS",
                    help="zona muerta del giroscopio en grados/segundo (0.8 por defecto)")
    ap.add_argument("--stick-deadzone", type=float, metavar="D",
                    help="zona muerta radial de los sticks de 0.0 a 0.5 (0.08 por defecto)")
    ap.add_argument("--gyro-flip", metavar="XYZ", help="invierte ejes del giroscopio, p. ej. xz")
    ap.add_argument("--accel-flip", metavar="XYZ", help="invierte ejes del acelerometro")
    ap.add_argument("--touch-output", help="nombre de la salida a la que asignar el tactil")
    ap.add_argument("--hw-scale", action="store_true",
                    help="escalar video en GPU con VA-API (vapostproc), con respaldo automatico a CPU")
    ap.add_argument("--video-kbps", type=int, metavar="KBPS",
                    help="bitrate maximo H.264 en kbps para libwupstream (2000..15000, por defecto 10000)")
    ap.add_argument("--video-crf", type=int, metavar="CRF",
                    help="calidad x264 CRF para libwupstream (12..30, menor = mejor calidad, por defecto 18)")
    ap.add_argument("--input-hz", type=int, metavar="HZ",
                    help="frecuencia de muestreo de entrada y DSU en Hz (30..250, por defecto 180)")
    pre_args, remaining = ap.parse_known_args()
    if pre_args.list_profiles:
        print("Presets integrados:")
        for key, (label, _) in wupcore.BUILTIN_PRESETS.items():
            print(f"  {key:15s} {label}")
        user_profs = wupcore.list_profiles()
        if user_profs:
            print("\nPerfiles guardados:")
            for name in user_profs:
                print(f"  {name}")
        return 0
    if pre_args.profile:
        try:
            prof_cfg = wupcore.load_profile(pre_args.profile)
        except KeyError:
            avail = list(wupcore.BUILTIN_PRESETS) + wupcore.list_profiles()
            sys.exit(f"Perfil desconocido: {pre_args.profile!r}. Disponibles: {', '.join(avail)}")
        # Elimina --profile del argv original y antepone los argumentos del perfil
        cleaned = []
        it = iter(sys.argv[1:])
        for tok in it:
            if tok == "--profile":
                next(it, None)
            elif tok.startswith("--profile="):
                continue
            else:
                cleaned.append(tok)
        args = ap.parse_args(wupcore.build_args(prof_cfg, telemetry=False) + cleaned)
    else:
        args = ap.parse_args()
    if args.doctor:
        checks = wupdoctor.run_doctor(BIN)
        print(wupdoctor.format_report(checks))
        return 1 if wupdoctor.has_failures(checks) else 0
    if args.audio_sink or args.audio_sink_default:
        args.audio_sink = True
        args.audio = True
    if not wupclean.acquire_instance_lock():
        sys.exit("Ya hay otra instancia de wup-desktop en marcha (solo puede haber una por el GamePad). "
                 "Ciérrala antes de iniciar otra o de usar --cleanup.")
    virt_n, sinks_n = wupclean.cleanup_leftovers()     # restos de una ejecucion que murio a la fuerza
    if virt_n or sinks_n:
        print(f"Limpieza de restos anteriores: {virt_n} monitor(es) virtual(es), {sinks_n} salida(s) de audio.",
              file=sys.stderr)
        time.sleep(0.5)                                 # deja que el compositor retire la salida virtual vieja
    if args.cleanup:
        return 0

    if not os.path.exists(BIN):
        sys.exit(f"No encuentro {BIN}. Ejecuta primero: sh build.sh")
    if "DESKTOP2PAD" not in os.environ:       # con un binario propio no se comprueba nada
        sources = [os.path.join(ROOT, "backend", n) for n in wupdoctor.BACKEND_SOURCES]
        newest = max((os.path.getmtime(p) for p in sources if os.path.exists(p)), default=0)
        if newest > os.path.getmtime(BIN):
            sys.exit("El binario desktop2pad es anterior a las fuentes (opciones nuevas como --screen-off, "
                     "--audio o --desktop-controls no las conocera).\nRecompila con:  sh build.sh")

    if args.gamepad_only:
        return run_gamepad_only(args)

    if args.window:
        args.no_touch = True

    if Gst is None:
        sys.exit("Falta GStreamer para PyGObject (python3-gobject, gstreamer1-plugins-base, gstreamer1-plugins-good).")
    Gst.init(None)
    env = wupdesktop.detect_environment()
    print(f"Entorno detectado: {env.label}.", file=sys.stderr)

    vm = None
    pw_fd = None
    node_id = None
    preferred_size = None
    x11_rect = None
    x11_xid = None
    touch_target = args.touch_output or None
    use_x11 = (env.session_type == "x11")

    if use_x11:
        if Gst.ElementFactory.find("ximagesrc") is None:
            sys.exit("Falta el plugin ximagesrc de GStreamer (gstreamer1-plugins-good / gstreamer1.0-plugins-good).")
        if args.virtual or args.virtual_native:
            sys.exit("El monitor virtual (--virtual / --virtual-native) requiere Wayland "
                     "(KDE Plasma, GNOME, Sway o Hyprland). En X11 usa el modo monitor real, --window o --gamepad-only.")
        if args.window:
            print("Haz clic en la ventana X11 que quieres enviar al GamePad…", file=sys.stderr)
            try:
                x11_xid = wupdesktop.pick_x11_window()
            except RuntimeError as e:
                sys.exit(str(e))
        else:
            outs = wupdesktop.list_output_infos(env)
            chosen = wupdesktop.select_x11_output(outs, preferred_name=args.output or args.touch_output)
            if chosen is not None and chosen.width and chosen.height:
                x11_rect = (chosen.x or 0, chosen.y or 0, chosen.width, chosen.height)
                if not touch_target:
                    touch_target = chosen.name
                print(f"Capturando monitor X11 {chosen.name} ({chosen.width}x{chosen.height}+{chosen.x}+{chosen.y}).",
                      file=sys.stderr)
            else:
                print("Capturando pantalla X11 completa (xrandr no devolvio geometria de monitores).",
                      file=sys.stderr)
    else:
        if Gst.ElementFactory.find("pipewiresrc") is None:
            sys.exit("Falta el plugin pipewiresrc de GStreamer (pipewire-gstreamer / gstreamer1.0-pipewire).")
        init_bus()
        need_touch_detect = not args.no_input and not args.no_touch and not args.touch_output
        before = list_outputs(env) if (args.virtual or args.virtual_native or need_touch_detect) else set()
        config = os.path.expanduser("~/.config")
        remember = not args.no_remember
        stream_props = {}

        if args.virtual_native:
            if env.desktop in ("kde", "sway", "hyprland"):
                try:
                    vm = wupdesktop.create_native_virtual_monitor(env, 854, 480)
                except RuntimeError as e:
                    sys.exit(str(e))
                print(f"Monitor virtual 854x480 creado ({vm.output_name}). Elígelo en el selector del sistema.",
                      file=sys.stderr)
                pw_fd, node_id, stream_props = open_screencast(
                    SRC_MONITOR, f"{config}/wup-desktop-token-native", remember, env=env)
            elif available_source_types() & SRC_VIRTUAL:
                preferred_size = (854, 480)
                print("Solicitando monitor virtual 854x480 al portal del escritorio…", file=sys.stderr)
                pw_fd, node_id, stream_props = open_screencast(
                    SRC_VIRTUAL, f"{config}/wup-desktop-token-native", remember, env=env)
            else:
                sys.exit(f"Tu portal ({env.label}) no soporta monitor virtual nativo. "
                         "Prueba el modo monitor real o --window.")
        elif args.virtual:
            if available_source_types() & SRC_VIRTUAL:
                pw_fd, node_id, stream_props = open_screencast(
                    SRC_VIRTUAL, f"{config}/wup-desktop-token-virtual", remember, env=env)
            elif env.desktop in ("sway", "hyprland"):
                print(f"El portal de {env.label} no expone monitores virtuales: creo una salida headless 854x480.",
                      file=sys.stderr)
                try:
                    vm = wupdesktop.create_native_virtual_monitor(env, 854, 480)
                except RuntimeError as e:
                    sys.exit(str(e))
                print(f"Salida virtual {vm.output_name} creada. Elígela en el selector del sistema.",
                      file=sys.stderr)
                pw_fd, node_id, stream_props = open_screencast(
                    SRC_MONITOR, f"{config}/wup-desktop-token-virtual", remember, env=env)
            else:
                sys.exit(f"Tu portal ({env.label}) no ofrece monitores virtuales (AvailableSourceTypes). "
                         "Prueba el modo monitor real, --window o --gamepad-only.")
        elif args.window:
            pw_fd, node_id, stream_props = open_screencast(SRC_WINDOW, None, False, env=env)
        else:
            pw_fd, node_id, stream_props = open_screencast(
                SRC_MONITOR, f"{config}/wup-desktop-token", remember, env=env)

        new_outputs = set()
        if need_touch_detect:
            if args.virtual or args.virtual_native:
                deadline = time.monotonic() + 1.0
                while True:
                    new_outputs = list_outputs(env) - before
                    if new_outputs or time.monotonic() >= deadline:
                        break
                    time.sleep(0.1)
            if vm is not None and vm.output_name:
                touch_target = vm.output_name
            elif new_outputs and (args.virtual or args.virtual_native):
                touch_target = sorted(new_outputs)[0]
            elif not args.window:
                after_infos = wupdesktop.list_output_infos(env=env, bus=bus)
                touch_target = wupdesktop.match_output_by_geometry(
                    after_infos,
                    position=stream_props.get("position"),
                    size=stream_props.get("size"),
                )
        if args.virtual or args.virtual_native:
            print("Mueve ventanas a la pantalla virtual desde los ajustes de pantalla de tu escritorio "
                  "(colócala junto a tu monitor principal).", file=sys.stderr)

    try:
        os.remove(TOUCH_INFO)
    except FileNotFoundError:
        pass

    cmd = [BIN, "--pixel-format", "bgra"] + backend_flags(args)
    audio_r, audio_w, sink, audio_device = prepare_audio(args)
    if audio_r is not None:
        cmd += ["--audio-fd", str(audio_r)]
        if args.debug_audio:
            cmd.append("--debug-audio")
    child_env = os.environ.copy()
    if args.video_kbps is not None:
        child_env["WUPSTREAM_KBPS"] = str(max(2000, min(15000, int(args.video_kbps))))
    if args.video_crf is not None:
        child_env["WUPSTREAM_CRF"] = str(max(12, min(30, int(args.video_crf))))
    child = subprocess.Popen(cmd, stdin=subprocess.PIPE, env=child_env,
                             pass_fds=(audio_r,) if audio_r is not None else ())
    grow_pipe(child.stdin.fileno())
    if audio_r is not None:
        os.close(audio_r)                      # el hijo ya tiene su copia

    want_hw = bool(args.hw_scale)
    if want_hw and Gst.ElementFactory.find("vapostproc") is None:
        print("Escalado por GPU (--hw-scale) no disponible: falta el plugin vapostproc; sigo en CPU.",
              file=sys.stderr)
        want_hw = False

    pw_fd_backup = os.dup(pw_fd) if (want_hw and pw_fd is not None) else None
    loop = GLib.MainLoop()
    pipe_state = {"pipe": None, "hw_active": False, "hw_announced": False, "last_rect": None}
    touch_undo = []

    def push_touch_rect(rect):
        cmd_s = f"touch-rect {rect[0]:.6f} {rect[1]:.6f} {rect[2]:.6f} {rect[3]:.6f}"
        if not wupcore.send_ctrl(cmd_s):
            GLib.timeout_add(400, lambda c=cmd_s: (wupcore.send_ctrl(c) and False) or False)

    def on_src_caps(pad, _pspec):
        caps = pad.get_current_caps()
        if not caps or caps.get_size() < 1:
            return
        st = caps.get_structure(0)
        ok_w, w = st.get_int("width")
        ok_h, h = st.get_int("height")
        if not (ok_w and ok_h and w > 0 and h > 0):
            return
        rect = wupcore.compute_touch_rect(w, h)
        if rect != pipe_state["last_rect"]:
            pipe_state["last_rect"] = rect
            GLib.idle_add(lambda r=rect: push_touch_rect(r) or False)

    def attach_pipeline(fd_for_pw, use_hw):
        if use_x11:
            desc = x11_video_pipeline_description(
                child.stdin.fileno(), use_hw=use_hw, rect=x11_rect, xid=x11_xid)
        else:
            desc = video_pipeline_description(
                fd_for_pw, node_id, child.stdin.fileno(), use_hw=use_hw, preferred_size=preferred_size)
        p = Gst.parse_launch(desc)
        vsrc = p.get_by_name("vsrc")
        if vsrc is not None and not args.no_input and not args.no_touch:
            spad = vsrc.get_static_pad("src")
            if spad is not None:
                spad.connect("notify::caps", on_src_caps)
        bus_p = p.get_bus()
        bus_p.add_signal_watch()
        bus_p.connect("message", on_message)
        pipe_state["pipe"] = p
        pipe_state["hw_active"] = use_hw
        return p

    def on_message(_bus, msg):
        nonlocal pw_fd_backup
        if msg.type == Gst.MessageType.STATE_CHANGED and msg.src == pipe_state["pipe"]:
            _, new_st, _ = msg.parse_state_changed()
            if new_st == Gst.State.PLAYING and pipe_state["hw_active"] and not pipe_state["hw_announced"]:
                pipe_state["hw_announced"] = True
                print("Escalado por GPU (VA-API / vapostproc) activo.", file=sys.stderr)
        elif msg.type == Gst.MessageType.ERROR:
            err, dbg = msg.parse_error()
            if pipe_state["hw_active"] and (use_x11 or pw_fd_backup is not None):
                print(f"Escalado por GPU (vapostproc) fallo ({err}); cambio automaticamente a CPU.",
                      file=sys.stderr)
                pipe_state["pipe"].set_state(Gst.State.NULL)
                fallback_fd = pw_fd_backup
                pw_fd_backup = None
                try:
                    attach_pipeline(fallback_fd, False).set_state(Gst.State.PLAYING)
                except GLib.Error as e:
                    print("Error de GStreamer en respaldo CPU:", e.message, file=sys.stderr)
                    loop.quit()
                return
            print("Error de GStreamer:", err, dbg, file=sys.stderr)
            loop.quit()
        elif msg.type == Gst.MessageType.EOS:
            loop.quit()

    try:
        attach_pipeline(pw_fd, want_hw)
    except GLib.Error as e:
        if want_hw and (use_x11 or pw_fd_backup is not None):
            print(f"No pude iniciar vapostproc ({e.message}); cambio automaticamente a CPU.", file=sys.stderr)
            fallback_fd = pw_fd_backup
            pw_fd_backup = None
            attach_pipeline(fallback_fd, False)
        else:
            raise

    GLib.child_watch_add(GLib.PRIORITY_DEFAULT, child.pid, lambda *_: loop.quit())
    unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, lambda: loop.quit() or True)
    unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, lambda: loop.quit() or True)

    if not args.no_input and not args.no_touch:
        if touch_target:
            GLib.timeout_add(250, make_touch_mapper(touch_target, env=env, undo_holder=touch_undo))
        else:
            print(wupdesktop.manual_touch_hint(env), file=sys.stderr)

    pipe_state["pipe"].set_state(Gst.State.PLAYING)
    audio_pipe = None
    if audio_w is not None:
        def audio_dead():                      # cierra el extremo: el backend sigue con silencio
            nonlocal audio_w
            if audio_w is not None:
                os.close(audio_w)
                audio_w = None
        audio_pipe = start_audio(audio_device, audio_w, audio_dead)
    print("Capturando. Ctrl+C para parar.", file=sys.stderr)
    try:
        loop.run()
    finally:
        for fn in touch_undo:
            try:
                fn()
            except Exception:
                pass
        if pipe_state["pipe"] is not None:
            pipe_state["pipe"].set_state(Gst.State.NULL)
        if pw_fd_backup is not None:
            try:
                os.close(pw_fd_backup)
            except OSError:
                pass
        if audio_pipe is not None:
            audio_pipe.set_state(Gst.State.NULL)
        if audio_w is not None:
            os.close(audio_w)
        try:
            child.stdin.close()
        except Exception:
            pass
        wupclean.stop_process(child, 1.5)
        if sink is not None:
            sink.destroy()
        if vm is not None:
            vm.destroy()


if __name__ == "__main__":
    sys.exit(main() or 0)