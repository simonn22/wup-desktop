# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
wupcore: lógica de wup-desktop independiente de Qt (se puede probar sin interfaz).

  - Config: carga/guarda ~/.config/wup-desktop/config.json. Los valores por defecto de una instalacion
    nueva (o de una clave que falte) salen de defaults.json junto al programa: ahi van los ajustes de
    movimiento calibrados (bin/wup-motion-check --save-default los actualiza)
  - build_args: convierte la configuración en argumentos de bin/wup-desktop
  - parse_line: interpreta las líneas "T ..." y "S ..." que imprime desktop2pad
  - GyroMeter: integra el giroscopio para medir grados girados y calcular la escala

GPL-3.0-or-later
"""
import json
import os
import re
import socket
from dataclasses import dataclass, field, asdict

from wup_desktop import ROOT

CONFIG_DIR = os.path.expanduser("~/.config/wup-desktop")
CONFIG_FILE = os.path.join(CONFIG_DIR, "config.json")
PROFILES_DIR = os.path.join(CONFIG_DIR, "profiles")
DEFAULTS_FILE = os.path.join(ROOT, "config", "defaults.json")
CTRL_SOCK = os.path.join(os.environ.get("XDG_RUNTIME_DIR") or "/tmp", "wup-desktop-ctrl.sock")

BUILTIN_PRESETS = {
    "cemu": (
        "CEMU / Wii U (monitor virtual + táctil + audio + letras Nintendo)",
        {
            "mode": "virtual",
            "input": True,
            "touch": True,
            "abxy_letters": True,
            "audio": True,
            "audio_sink": True,
            "audio_sink_default": False,
            "desktop_controls": True,
            "screen_off": False,
        },
    ),
    "steam": (
        "Solo mando + auriculares (pantalla apagada + Xbox + audio exclusivo)",
        {
            "mode": "gamepad",
            "input": True,
            "touch": False,
            "abxy_letters": False,
            "audio": True,
            "audio_sink": True,
            "audio_sink_default": True,
            "desktop_controls": True,
            "screen_off": True,
        },
    ),
    "second_screen": (
        "Segunda pantalla / Escritorio (monitor virtual + táctil + controles)",
        {
            "mode": "virtual",
            "input": True,
            "touch": True,
            "abxy_letters": False,
            "audio": False,
            "audio_sink": False,
            "audio_sink_default": False,
            "desktop_controls": True,
            "screen_off": False,
        },
    ),
}

MODES = {
    "monitor": "Monitor real",
    "window": "Ventana concreta (sin táctil)",
    "virtual": "Monitor virtual (portal / escritorio, reducido a 854×480)",
    "native": "Monitor virtual nativo 854×480 (experimental)",
    "gamepad": "Solo mando (imagen fija en el GamePad)",
}


@dataclass
class Config:
    mode: str = "monitor"
    remember_source: bool = True        # recordar el monitor elegido anteriormente (restore_token)
    hw_scale: bool = False              # escalar video en GPU con VA-API (vapostproc) y respaldo CPU
    video_kbps: int = 10000             # bitrate maximo H.264 para libwupstream (2000..15000 kbps)
    video_crf: int = 18                 # calidad x264 CRF para libwupstream (12..30, menor = mas calidad)
    input_hz: int = 180                 # frecuencia de muestreo de entrada / DSU (30..250 Hz)
    abxy_letters: bool = False          # False = posiciones Xbox
    touch: bool = True                  # tactil como pantalla tactil del escritorio
    screen_off: bool = False            # solo mando: apagar la luz de la pantalla del GamePad
    reconnect: bool = True              # si se pierde el GamePad, buscarlo y reconectar solo
    desktop_controls: bool = False      # una tecla del pad hace de modificador: volumen, lanzador...
    desktop_key: str = "tv"             # "tv" o "home"
    language: str = ""                  # idioma de la GUI: "es", "en"; vacio = el del sistema
    minimize_to_tray: bool = False      # ocultar la ventana a la bandeja del sistema al cerrar
    audio: bool = False                 # mandar el audio del PC al GamePad
    audio_sink: bool = False            # salida virtual «WUP GamePad» (el PC no suena)
    audio_sink_default: bool = False    # ponerla como predeterminada durante la sesion
    audio_device: str = ""              # fuente a capturar (vacio = salida predeterminada)
    rumble_test: bool = False           # hacer vibrar el pad 3 veces al conectar (prueba)
    rumble_strength: int = 100          # intensidad de vibracion PWM (0..100%; 0 = apagada)
    input: bool = True                  # mando/tactil/DSU
    image: str = ""                     # imagen para el modo solo mando
    gyro_scale: float = 131.0           # unidades crudas por grado/segundo
    gyro_deadzone: float = 0.8          # grados/segundo
    stick_deadzone: float = 0.08        # fraccion 0..0.5 (8% por defecto)
    axis_map: str = "xyz"               # de que eje del pad sale (pitch, yaw, roll)
    accel_map: str = ""                 # mapa de ejes del acelerometro; vacio = el mismo que axis_map
    gyro_flip: str = ""                 # p. ej. "xz"
    accel_flip: str = ""
    touch_output: str = ""              # salida/monitor para el tactil (vacio = automatico)
    extra: dict = field(default_factory=dict)

    def _apply_dict(self, data):
        if not isinstance(data, dict):
            return False
        for k, v in data.items():
            if not hasattr(self, k):
                continue
            cur = getattr(self, k)
            if isinstance(cur, bool):
                if isinstance(v, bool):
                    setattr(self, k, v)
            elif isinstance(cur, float):
                if isinstance(v, (int, float)) and not isinstance(v, bool):
                    setattr(self, k, float(v))
            elif isinstance(cur, int):
                if isinstance(v, int) and not isinstance(v, bool):
                    setattr(self, k, v)
            elif isinstance(v, type(cur)):
                setattr(self, k, v)
        return True

    def _overlay(self, path):
        try:
            with open(path) as f:
                data = json.load(f)
        except (OSError, ValueError):
            return False
        return self._apply_dict(data)

    @classmethod
    def load(cls, path=CONFIG_FILE, defaults=DEFAULTS_FILE):
        cfg = cls()
        cfg._overlay(defaults)                  # valores por defecto calibrados del proyecto
        cfg._overlay(path)                      # lo que el usuario haya guardado manda
        if cfg.mode not in MODES:
            cfg.mode = "monitor"
        return cfg

    def save(self, path=CONFIG_FILE):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = path + ".tmp"
        with open(tmp, "w") as f:
            json.dump(asdict(self), f, indent=2)
        os.replace(tmp, path)


# ------------------------------------------------------------------ perfiles

def _profile_slug(name):
    slug = re.sub(r"[^A-Za-z0-9._ -]+", "_", (name or "").strip()).strip(". ")
    return slug


def list_profiles(profiles_dir=PROFILES_DIR):
    """Nombres de perfiles guardados por el usuario (ordenados)."""
    try:
        entries = os.listdir(profiles_dir)
    except OSError:
        return []
    return sorted(e[:-5] for e in entries if e.endswith(".json") and not e.startswith("."))


def save_profile(name, cfg, profiles_dir=PROFILES_DIR):
    """Guarda `cfg` como perfil de usuario y devuelve el nombre normalizado."""
    slug = _profile_slug(name)
    if not slug:
        raise ValueError("Nombre de perfil vacío")
    path = os.path.join(profiles_dir, f"{slug}.json")
    cfg.save(path)
    return slug


def load_profile(name, base_cfg=None, profiles_dir=PROFILES_DIR):
    """Carga un perfil de usuario o preset integrado sobre `base_cfg` (conservando calibracion)."""
    cfg = Config(**asdict(base_cfg)) if base_cfg is not None else Config.load()
    slug = _profile_slug(name)
    if slug:
        path = os.path.join(profiles_dir, f"{slug}.json")
        if os.path.exists(path):
            cfg._overlay(path)
            if cfg.mode not in MODES:
                cfg.mode = "monitor"
            return cfg
    if name in BUILTIN_PRESETS:
        cfg._apply_dict(BUILTIN_PRESETS[name][1])
        return cfg
    raise KeyError(name)


def delete_profile(name, profiles_dir=PROFILES_DIR):
    """Borra un perfil guardado por el usuario. Devuelve True si existia."""
    slug = _profile_slug(name)
    if not slug:
        return False
    path = os.path.join(profiles_dir, f"{slug}.json")
    try:
        os.remove(path)
        return True
    except OSError:
        return False


def _axes_ok(s):
    return all(c in "xyz" for c in s) and len(set(s)) == len(s)


def build_args(cfg, telemetry=True, force_gamepad=False):
    """Argumentos para bin/wup-desktop segun la configuracion."""
    a = []
    mode = "gamepad" if force_gamepad else cfg.mode
    if mode == "window":
        a.append("--window")
    elif mode == "virtual":
        a.append("--virtual")
    elif mode == "native":
        a.append("--virtual-native")
    elif mode == "gamepad":
        a.append("--gamepad-only")
        if cfg.screen_off:
            a.append("--screen-off")
        elif cfg.image:
            a += ["--image", cfg.image]
    if not cfg.remember_source and mode in ("monitor", "virtual", "native"):
        a.append("--no-remember")
    if cfg.hw_scale and mode != "gamepad":
        a.append("--hw-scale")
    if mode != "gamepad":
        kbps = max(2000, min(15000, int(cfg.video_kbps)))
        crf = max(12, min(30, int(cfg.video_crf)))
        if kbps != 10000:
            a += ["--video-kbps", str(kbps)]
        if crf != 18:
            a += ["--video-crf", str(crf)]
    if cfg.input_hz:
        a += ["--input-hz", str(max(30, min(250, int(cfg.input_hz))))]
    if telemetry:
        a.append("--telemetry")
    if not cfg.input:
        a.append("--no-input")
    if not cfg.touch or mode in ("gamepad", "window"):
        a.append("--no-touch")
    if cfg.audio and not force_gamepad:
        a.append("--audio")
        if cfg.audio_sink:
            a.append("--audio-sink")
            if cfg.audio_sink_default:
                a.append("--audio-sink-default")
        elif cfg.audio_device.strip():
            a += ["--audio-device", cfg.audio_device.strip()]
    if not cfg.reconnect:
        a.append("--no-reconnect")
    if cfg.desktop_controls and cfg.input:
        a.append("--desktop-controls")
        if cfg.desktop_key in ("tv", "home"):
            a += ["--desktop-key", cfg.desktop_key]
    if cfg.abxy_letters:
        a.append("--abxy-letters")
    if cfg.rumble_test:
        a.append("--rumble-test")
    a += ["--rumble-strength", str(max(0, min(100, int(cfg.rumble_strength))))]
    if cfg.gyro_scale and cfg.gyro_scale > 1:
        a += ["--gyro-scale", f"{cfg.gyro_scale:g}"]
    a += ["--gyro-deadzone", f"{max(cfg.gyro_deadzone, 0):g}"]
    a += ["--stick-deadzone", f"{max(min(cfg.stick_deadzone, 0.5), 0.0):g}"]
    if len(cfg.axis_map) == 3 and all(c in "xyz" for c in cfg.axis_map):
        a += ["--axis-map", cfg.axis_map]
    if len(cfg.accel_map) == 3 and all(c in "xyz" for c in cfg.accel_map):
        a += ["--accel-map", cfg.accel_map]
    if cfg.gyro_flip and _axes_ok(cfg.gyro_flip):
        a += ["--gyro-flip", cfg.gyro_flip]
    if cfg.accel_flip and _axes_ok(cfg.accel_flip):
        a += ["--accel-flip", cfg.accel_flip]
    if cfg.touch_output and mode not in ("gamepad", "window"):
        a += ["--touch-output", cfg.touch_output]
    return a


# ------------------------------------------------------------ telemetria

BUTTONS = {
    0x8000: "A", 0x4000: "B", 0x2000: "X", 0x1000: "Y",
    0x0800: "←", 0x0400: "→", 0x0200: "↑", 0x0100: "↓",
    0x0080: "ZL", 0x0040: "ZR", 0x0020: "L", 0x0010: "R",
    0x0008: "+", 0x0004: "−", 0x0002: "HOME",
    0x10000: "L3", 0x20000: "R3", 0x40000: "TV",
}


def parse_line(line):
    """('T', dict) para telemetria, ('S', [palabras]) para estado, None si no es de ninguno."""
    parts = line.split()
    if not parts:
        return None
    tag = parts[0]
    if tag == "S":
        return ("S", parts[1:])
    if tag == "T" and len(parts) == 20:
        try:
            return ("T", {
                "t": int(parts[1]) * 0.001,
                "buttons": int(parts[2], 16),
                "lx": int(parts[3]), "ly": int(parts[4]),
                "rx": int(parts[5]), "ry": int(parts[6]),
                "touched": bool(int(parts[7])), "tx": int(parts[8]), "ty": int(parts[9]),
                "accel": (int(parts[10]), int(parts[11]), int(parts[12])),
                "gyro": (int(parts[13]), int(parts[14]), int(parts[15])),
                "bias": (int(parts[16]), int(parts[17]), int(parts[18])),
                "calibrated": bool(int(parts[19])),
            })
        except ValueError:
            return None
    return None


def send_ctrl(cmd, sock_path=CTRL_SOCK):
    """Envia uno o varios comandos (separados por \\n) al socket de control de desktop2pad."""
    if not sock_path or not cmd:
        return False
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    try:
        s.sendto(cmd.encode("utf-8"), sock_path)
        return True
    except OSError:
        return False
    finally:
        s.close()


def live_config_commands(cfg):
    """Lista de comandos de control en vivo correspondientes a la configuracion actual."""
    cmds = [
        f"stick-deadzone {max(min(cfg.stick_deadzone, 0.5), 0.0):g}",
        f"gyro-deadzone {max(cfg.gyro_deadzone, 0):g}",
        f"abxy-letters {1 if cfg.abxy_letters else 0}",
        f"rumble-strength {max(0, min(100, int(cfg.rumble_strength)))}",
    ]
    if cfg.gyro_scale and cfg.gyro_scale > 1:
        cmds.append(f"gyro-scale {cfg.gyro_scale:g}")
    if len(cfg.axis_map) == 3 and all(c in "xyz" for c in cfg.axis_map):
        cmds.append(f"axis-map {cfg.axis_map}")
    if len(cfg.accel_map) == 3 and all(c in "xyz" for c in cfg.accel_map):
        cmds.append(f"accel-map {cfg.accel_map}")
    else:
        cmds.append("accel-map same")
    cmds.append(f"gyro-flip {cfg.gyro_flip if (cfg.gyro_flip and _axes_ok(cfg.gyro_flip)) else 'none'}")
    cmds.append(f"accel-flip {cfg.accel_flip if (cfg.accel_flip and _axes_ok(cfg.accel_flip)) else 'none'}")
    return cmds


def send_live_config(cfg, sock_path=CTRL_SOCK):
    """Envia todos los ajustes en vivo en un solo datagrama."""
    return send_ctrl("\n".join(live_config_commands(cfg)), sock_path=sock_path)


def compute_touch_rect(src_w, src_h, dst_w=854, dst_h=480):
    """Area util normalizada (x0, y0, x1, y1) del video escalado con add-borders=true."""
    if not src_w or not src_h or src_w <= 0 or src_h <= 0:
        return (0.0, 0.0, 1.0, 1.0)
    src_ar = float(src_w) / float(src_h)
    dst_ar = float(dst_w) / float(dst_h)
    if abs(src_ar - dst_ar) < 0.01:
        return (0.0, 0.0, 1.0, 1.0)
    if src_ar > dst_ar:                         # letterbox (bandas arriba y abajo)
        active_h = dst_ar / src_ar
        margin = (1.0 - active_h) * 0.5
        return (0.0, margin, 1.0, 1.0 - margin)
    active_w = src_ar / dst_ar                  # pillarbox (bandas izquierda y derecha)
    margin = (1.0 - active_w) * 0.5
    return (margin, 0.0, 1.0 - margin, 1.0)


def parse_battery_status(words):
    """Interpreta palabras de 'S battery <pct> <chg> <plug> <bl> <off>' -> dict o None."""
    if not words or words[0] != "battery" or len(words) < 6:
        return None
    try:
        return {
            "battery": int(words[1]),
            "charging": bool(int(words[2])),
            "plugged": bool(int(words[3])),
            "backlight": int(words[4]),
            "screen_off": bool(int(words[5])),
        }
    except ValueError:
        return None


def pressed_names(mask):
    return [name for bit, name in BUTTONS.items() if mask & bit]


# ------------------------------------------------------------ giroscopio

class GyroMeter:
    """Integra gyro - sesgo a lo largo del tiempo (dt reales de la telemetria)."""

    def __init__(self):
        self.reset()

    def reset(self):
        self.raw_seconds = [0.0, 0.0, 0.0]    # unidades crudas * segundos
        self._last_t = None

    def feed(self, sample):
        """Acepta un dict de parse_line. Ignora saltos largos (pausas, reconexiones)."""
        if not sample["calibrated"]:
            self._last_t = sample["t"]
            return
        t = sample["t"]
        if self._last_t is not None:
            dt = t - self._last_t
            if 0 < dt < 0.25:
                for i in range(3):
                    self.raw_seconds[i] += (sample["gyro"][i] - sample["bias"][i]) * dt
        self._last_t = t

    def degrees(self, scale):
        """Grados girados por eje suponiendo `scale` unidades por grado/segundo."""
        return [r / scale for r in self.raw_seconds]

    def dominant_axis(self):
        return max(range(3), key=lambda i: abs(self.raw_seconds[i]))

    def scale_for(self, real_degrees):
        """Unidades por grado/segundo si el giro real fue de `real_degrees` sobre el eje dominante."""
        if real_degrees <= 0:
            return None
        raw = abs(self.raw_seconds[self.dominant_axis()])
        if raw < 1:
            return None
        return raw / real_degrees

    def leakage(self):
        """Cuanto giro hubo en los otros ejes respecto al dominante (0 = giro limpio)."""
        d = self.dominant_axis()
        main = abs(self.raw_seconds[d]) or 1.0
        others = [abs(self.raw_seconds[i]) for i in range(3) if i != d]
        return max(others) / main