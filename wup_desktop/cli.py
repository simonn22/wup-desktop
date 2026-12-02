#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
wup-desktop: captura el escritorio (KDE Plasma / Wayland) y lo manda al GamePad.
Ademas publica el GamePad como mando virtual, tactil y fuente de giroscopio (DSU).

Modos de pantalla:
  (por defecto)       comparte un monitor real (el selector de KDE aparece la 1a vez)
  --window            comparte una ventana concreta (desactiva el tactil por defecto)
  --virtual           monitor virtual del portal de KDE (ahora mismo siempre 1920x1080,
                      se reduce a 854x480 con la misma proporcion 16:9)
  --virtual-native    monitor virtual de 854x480 reales con krfb-virtualmonitor
                      (experimental; requiere el paquete krfb)

Dependencias (Fedora):
  sudo dnf install python3-gobject gstreamer1-plugins-base gstreamer1-plugins-good \
                   pipewire-gstreamer xdg-desktop-portal-kde kscreen krfb

GPL-3.0-or-later
"""
import argparse
import atexit
import fcntl
import itertools
import json
import os
import re
import secrets
import signal
import subprocess
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from wup_desktop import ROOT, clean as wupclean, core as wupcore, doctor as wupdoctor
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
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    sender = bus.get_unique_name().lstrip(":").replace(".", "_")


# ------------------------------------------------------------------ portal

def portal_request(method, build_params):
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
    bus.call_sync(PORTAL, PORTAL_PATH, SCREENCAST, method,
                  build_params(token), None, Gio.DBusCallFlags.NONE, -1, None)
    loop.run()
    bus.signal_unsubscribe(sub)
    if out.get("code") != 0:
        sys.exit(f"El portal rechazo {method} (codigo {out.get('code')}). "
                 "Cancelaste el dialogo de compartir pantalla?")
    return out["results"]


def available_source_types():
    r = bus.call_sync(PORTAL, PORTAL_PATH, "org.freedesktop.DBus.Properties", "Get",
                      GLib.Variant("(ss)", (SCREENCAST, "AvailableSourceTypes")),
                      GLib.VariantType("(v)"), Gio.DBusCallFlags.NONE, -1, None)
    return r.unpack()[0]


def open_screencast(source_type, token_file=None, remember=True):
    if not available_source_types() & source_type:
        sys.exit("Tu portal no ofrece ese tipo de fuente. "
                 "Prueba --virtual-native o el modo normal.")

    res = portal_request("CreateSession", lambda tok: GLib.Variant("(a{sv})", ({
        "handle_token": GLib.Variant("s", tok),
        "session_handle_token": GLib.Variant("s", "wupdesktop_session"),
    },)))
    session = res["session_handle"]

    def select_params(tok):
        o = {
            "handle_token": GLib.Variant("s", tok),
            "types": GLib.Variant("u", source_type),
            "multiple": GLib.Variant("b", False),
            "cursor_mode": GLib.Variant("u", 2),    # cursor incrustado
            "persist_mode": GLib.Variant("u", 2 if (remember and token_file) else 0),
        }
        if remember and token_file and os.path.exists(token_file):
            o["restore_token"] = GLib.Variant("s", open(token_file).read().strip())
        return GLib.Variant("(oa{sv})", (session, o))

    portal_request("SelectSources", select_params)
    res = portal_request("Start", lambda tok: GLib.Variant("(osa{sv})", (
        session, "", {"handle_token": GLib.Variant("s", tok)})))
    if remember and token_file and res.get("restore_token"):
        os.makedirs(os.path.dirname(token_file), exist_ok=True)
        with open(token_file, "w") as f:
            f.write(res["restore_token"])
    node_id = res["streams"][0][0]

    reply, fds = bus.call_with_unix_fd_list_sync(
        PORTAL, PORTAL_PATH, SCREENCAST, "OpenPipeWireRemote",
        GLib.Variant("(oa{sv})", (session, {})), GLib.VariantType("(h)"),
        Gio.DBusCallFlags.NONE, -1, None, None)
    return fds.get(reply.unpack()[0]), node_id


# ------------------------------------------------------- salidas y tactil

def list_outputs():
    """Nombres de salida de KWin segun kscreen-doctor (vacio si no esta instalado)."""
    return set(wupdoctor.list_outputs())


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


def make_touch_mapper(output_name, max_attempts=360):
    """Devuelve un callback para GLib.timeout_add que asigna el tactil virtual a un monitor."""
    attempts = 0

    def _try_map():
        nonlocal attempts
        attempts += 1
        try:
            with open(TOUCH_INFO) as f:
                ev = f.read().strip()
            bus.call_sync("org.kde.KWin", f"/org/kde/KWin/InputDevice/{ev}",
                          "org.freedesktop.DBus.Properties", "Set",
                          GLib.Variant("(ssv)", ("org.kde.KWin.InputDevice", "outputName",
                                                 GLib.Variant("s", output_name))),
                          None, Gio.DBusCallFlags.NONE, 2000, None)
            print(f"Tactil asignado a la salida {output_name}.", file=sys.stderr)
            return False
        except Exception:
            if attempts >= max_attempts:
                print("No pude asignar el tactil al monitor. Hazlo a mano: Ajustes del sistema -> "
                      "Dispositivos de entrada -> Pantalla tactil -> Salida.", file=sys.stderr)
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


def video_pipeline_description(pw_fd, node_id, child_fd, use_hw=False):
    """Construye el pipeline GStreamer de captura -> escalado 854x480 BGRA/BGRx -> fdsink."""
    rate = "videorate drop-only=true max-rate=60 ! " if Gst.ElementFactory.find("videorate") else ""
    if use_hw:
        scale_conv = "vapostproc add-borders=true"
    elif Gst.ElementFactory.find("videoconvertscale"):
        scale_conv = "videoconvertscale add-borders=true n-threads=0 dither=none"
    else:
        scale_conv = "videoscale add-borders=true n-threads=0 ! videoconvert n-threads=0 dither=none"
    return (
        f"pipewiresrc name=pwsrc fd={pw_fd} path={node_id} do-timestamp=true keepalive-time=1000 ! "
        f"queue max-size-buffers=2 leaky=downstream ! {rate}{scale_conv} ! "
        "video/x-raw,format={BGRA,BGRx},width=854,height=480,pixel-aspect-ratio=1/1 ! "
        "queue max-size-buffers=1 leaky=downstream ! "
        f"fdsink fd={child_fd} sync=false"
    )


def audio_pipeline_description(device, write_fd):
    """Captura el audio del PC como S16LE estereo a 48 kHz y lo escribe en write_fd.

    Sin dispositivo: pipewiresrc con stream.capture.sink=true, que engancha el monitor de la
    salida predeterminada (lo que suena por los altavoces). Con dispositivo: pulsesrc con ese
    nombre (cualquier fuente de 'pactl list short sources', p. ej. 'NOMBRE.monitor')."""
    if device:
        src = "pulsesrc name=src buffer-time=40000 latency-time=10000"
    else:
        src = 'pipewiresrc do-timestamp=true stream-properties="props,stream.capture.sink=true"'
    return (f"{src} ! audioconvert ! audioresample ! "
            "audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
            "queue max-size-buffers=0 max-size-bytes=0 max-size-time=200000000 leaky=downstream ! "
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
                print("Salida de audio «WUP GamePad» creada: elige en el mezclador de Plasma qué "
                      "aplicaciones suenan en ella" +
                      (" (ya es la predeterminada)." if args.audio_sink_default else "."),
                      file=sys.stderr)
            except RuntimeError as e:
                print(f"{e}: capturo la salida predeterminada.", file=sys.stderr)
                sink = None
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
    ap = argparse.ArgumentParser(description="Escritorio KDE -> Wii U GamePad")
    ap.add_argument("--window", action="store_true",
                    help="compartir una ventana concreta (desactiva el tactil por defecto)")
    ap.add_argument("--virtual", action="store_true", help="monitor virtual del portal de KDE")
    ap.add_argument("--virtual-native", action="store_true",
                    help="monitor virtual de 854x480 con krfb-virtualmonitor (experimental)")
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
                    help="eliminar restos de ejecuciones anteriores (krfb y salida virtual) y salir")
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
    krfb_n, sinks_n = wupclean.cleanup_leftovers()     # restos de una ejecucion que murio a la fuerza
    if krfb_n or sinks_n:
        print(f"Limpieza de restos anteriores: {krfb_n} krfb-virtualmonitor, {sinks_n} salida(s) virtual(es).",
              file=sys.stderr)
        time.sleep(0.5)                                 # que KWin retire la salida virtual vieja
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
        sys.exit("Falta GStreamer para PyGObject (gstreamer1-plugins-base, pipewire-gstreamer).")
    init_bus()
    Gst.init(None)
    krfb = None
    need_touch_detect = (
        (args.virtual or args.virtual_native)
        and not args.no_input and not args.no_touch and not args.touch_output
    )
    before = list_outputs() if (args.virtual_native or need_touch_detect) else set()
    config = os.path.expanduser("~/.config")
    remember = not args.no_remember

    if args.virtual_native:
        password = secrets.token_hex(8)   # krfb abre un VNC: que no sea adivinable
        try:
            krfb = wupclean.spawn_krfb(854, 480, password, wupclean.free_port())
        except FileNotFoundError:
            sys.exit("Falta krfb-virtualmonitor (paquete krfb).")
        atexit.register(wupclean.stop_process, krfb, 2.0)   # cubre sys.exit y excepciones
        deadline = time.time() + 8.0
        while True:
            time.sleep(0.5 if before else 2.5)
            if krfb.poll() is not None:
                sys.exit(f"krfb-virtualmonitor termino (codigo {krfb.returncode}): "
                         "no pude crear el monitor virtual.")
            if not before or list_outputs() - before or time.time() > deadline:
                break      # sin kscreen-doctor no se puede comprobar: espera fija de 2,5 s
        print("Monitor virtual 854x480 creado. Elige 'wup-pad' en el selector de KDE.",
              file=sys.stderr)
        pw_fd, node_id = open_screencast(SRC_MONITOR, f"{config}/wup-desktop-token-native", remember)
    elif args.virtual:
        pw_fd, node_id = open_screencast(SRC_VIRTUAL, f"{config}/wup-desktop-token-virtual", remember)
    elif args.window:
        pw_fd, node_id = open_screencast(SRC_WINDOW, None, False)
    else:
        pw_fd, node_id = open_screencast(SRC_MONITOR, f"{config}/wup-desktop-token", remember)

    new_outputs = set()
    if need_touch_detect:
        deadline = time.monotonic() + 1.0
        while True:
            new_outputs = list_outputs() - before
            if new_outputs or time.monotonic() >= deadline:
                break
            time.sleep(0.1)
    # Solo en modo virtual: al compartir un monitor real o una ventana, KDE puede crear salidas
    # virtuales auxiliares (p. ej. 'Virtual-...konsole') que no son la pantalla a la que tocar.
    touch_target = args.touch_output or (
        sorted(new_outputs)[0] if new_outputs and (args.virtual or args.virtual_native) else None)
    if (args.virtual or args.virtual_native):
        print("Mueve ventanas a la pantalla virtual desde Ajustes del sistema -> Pantalla "
              "(colocala junto a tu monitor).", file=sys.stderr)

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

    pw_fd_backup = os.dup(pw_fd) if want_hw else None
    loop = GLib.MainLoop()
    pipe_state = {"pipe": None, "hw_active": False, "hw_announced": False, "last_rect": None}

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
        p = Gst.parse_launch(video_pipeline_description(fd_for_pw, node_id, child.stdin.fileno(), use_hw))
        pwsrc = p.get_by_name("pwsrc")
        if pwsrc is not None and not args.no_input and not args.no_touch:
            spad = pwsrc.get_static_pad("src")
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
            if pipe_state["hw_active"] and pw_fd_backup is not None:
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
        if want_hw and pw_fd_backup is not None:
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
            GLib.timeout_add(250, make_touch_mapper(touch_target))
        else:
            print("Tactil: asignalo a tu monitor en Ajustes -> Dispositivos de entrada -> "
                  "Pantalla tactil (o usa --touch-output NOMBRE).", file=sys.stderr)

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
        wupclean.stop_process(krfb, 2.0)


if __name__ == "__main__":
    sys.exit(main() or 0)