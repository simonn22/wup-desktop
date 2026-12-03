#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""Pruebas unitarias de wup_desktop.core y wup_desktop.doctor (sin Qt ni GamePad)."""
import json
import os
import socket
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)

from wup_desktop import core, doctor  # noqa: E402

fails = 0


def check(name, ok, detail=""):
    global fails
    print(("OK   " if ok else "FALLA"), name, ("-> " + detail) if (detail and not ok) else "")
    fails += 0 if ok else 1


# ------------------------------------------------------------ Config & overlay
with tempfile.TemporaryDirectory() as tmp:
    defaults_p = os.path.join(tmp, "defaults.json")
    user_p = os.path.join(tmp, "config.json")
    with open(defaults_p, "w") as f:
        json.dump({"axis_map": "yzx", "gyro_scale": 130, "rumble_strength": 80}, f)
    with open(user_p, "w") as f:
        json.dump({
            "mode": "gamepad",
            "gyro_scale": 135,          # int en campo float
            "stick_deadzone": 0,        # int 0 en campo float
            "input_hz": True,           # bool NO debe colarse en int
            "gyro_deadzone": False,     # bool NO debe colarse en float
            "rumble_strength": 60,
            "audio": True,
            "audio_sink": True,
            "audio_sink_default": True,
            "touch_output": "HDMI-A-1",
        }, f)
    cfg = core.Config.load(path=user_p, defaults=defaults_p)
    check("defaults se aplica si falta en user", cfg.axis_map == "yzx")
    check("int en JSON se convierte a float (gyro_scale)", cfg.gyro_scale == 135.0 and isinstance(cfg.gyro_scale, float))
    check("int 0 en JSON se convierte a float (stick_deadzone)", cfg.stick_deadzone == 0.0 and isinstance(cfg.stick_deadzone, float))
    check("bool no sobreescribe int (input_hz)", cfg.input_hz == 180 and type(cfg.input_hz) is int)
    check("bool no sobreescribe float (gyro_deadzone)", cfg.gyro_deadzone == 0.8 and isinstance(cfg.gyro_deadzone, float))
    check("rumble_strength cargado de user", cfg.rumble_strength == 60)

    bad_p = os.path.join(tmp, "bad.json")
    with open(bad_p, "w") as f:
        json.dump(["not", "a", "dict"], f)
    cfg_bad = core.Config.load(path=bad_p, defaults=defaults_p)
    check("JSON no-dict se ignora sin fallar", cfg_bad.mode == "monitor" and cfg_bad.axis_map == "yzx")

    inv_mode = os.path.join(tmp, "inv.json")
    with open(inv_mode, "w") as f:
        json.dump({"mode": "desconocido"}, f)
    cfg_inv = core.Config.load(path=inv_mode, defaults="/noexiste")
    check("modo desconocido cae a monitor", cfg_inv.mode == "monitor")

# ------------------------------------------------------------ build_args
cfg_gp = core.Config(mode="gamepad", audio=True, audio_sink=True, audio_sink_default=True,
                     screen_off=True, rumble_strength=40, touch_output="DP-1", input_hz=500)
args_gp = core.build_args(cfg_gp)
check("gamepad-only permite --audio y --audio-sink",
      "--gamepad-only" in args_gp and "--audio" in args_gp and "--audio-sink" in args_gp
      and "--audio-sink-default" in args_gp, repr(args_gp))
check("gamepad-only pasa --screen-off y --no-touch", "--screen-off" in args_gp and "--no-touch" in args_gp)
check("gamepad-only omite --touch-output", "--touch-output" not in args_gp)
check("input_hz se limita a 250", args_gp[args_gp.index("--input-hz") + 1] == "250")
check("rumble_strength se pasa correctamente", args_gp[args_gp.index("--rumble-strength") + 1] == "40")

args_cal = core.build_args(cfg_gp, force_gamepad=True)
check("force_gamepad=True omite --audio", "--gamepad-only" in args_cal and "--audio" not in args_cal)

cfg_mon = core.Config(mode="virtual", touch=True, touch_output="Virtual-1", rumble_strength=-10, input_hz=5)
args_mon = core.build_args(cfg_mon)
check("virtual pasa --touch-output", "--touch-output" in args_mon and "Virtual-1" in args_mon)
check("rumble_strength negativo se limita a 0", args_mon[args_mon.index("--rumble-strength") + 1] == "0")
check("input_hz bajo se limita a 30", args_mon[args_mon.index("--input-hz") + 1] == "30")

# ------------------------------------------------------------ parse_line / GyroMeter
check("parse_line estado S", core.parse_line("S calibrated -200 10 20") == ("S", ["calibrated", "-200", "10", "20"]))
t_line = "T 1500 08008 100 -200 300 -400 1 427 240 0 -8200 0 1110 10 20 -200 10 20 1"
parsed = core.parse_line(t_line)
check("parse_line telemetria T", parsed is not None and parsed[0] == "T" and parsed[1]["t"] == 1.5
      and parsed[1]["touched"] is True and parsed[1]["calibrated"] is True)
check("pressed_names decodifica A y +", set(core.pressed_names(0x8008)) == {"A", "+"})
check("parse_line ignora basura", core.parse_line("hola mundo") is None and core.parse_line("T 1 2") is None)

gm = core.GyroMeter()
# 100 pasos de 0.01 s a 1310 unidades/s sobre bias (10 dps a escala 131 -> 10 grados totales)
for i in range(101):
    gm.feed({"t": i * 0.01, "gyro": (1110, 10, 20), "bias": (-200, 10, 20), "calibrated": True})
# salto grande (0.5 s) debe ignorarse
gm.feed({"t": 1.5, "gyro": (50000, 0, 0), "bias": (0, 0, 0), "calibrated": True})
deg = gm.degrees(131.0)
check("GyroMeter integra 10 grados exactos e ignora saltos largos", abs(deg[0] - 10.0) < 0.05, repr(deg))
check("GyroMeter scale_for(10) ≈ 131", abs(gm.scale_for(10.0) - 131.0) < 0.5)
check("GyroMeter leakage == 0 en giro puro", gm.leakage() == 0.0)

# ------------------------------------------------------------ doctor parsers
kscreen_sample = (
    "\x1b[01;32mOutput: \x1b[0;0m1 DP-1 enabled\n"
    "\x1b[01;32mOutput: \x1b[0;0m2 HDMI-A-1 enabled\n"
    "Output: 2 HDMI-A-1 enabled\n"
)
check("parse_kscreen_outputs quita ANSI y duplicados",
      doctor.parse_kscreen_outputs(kscreen_sample) == ["DP-1", "HDMI-A-1"])

pactl_sample = """Source #1
\tState: RUNNING
\tName: alsa_input.usb-mic
\tDescription: USB Microphone

Source #2
\tState: IDLE
\tName: alsa_output.pci-0000.analog-stereo.monitor
\tDescription: Monitor of Built-in Audio Analog Stereo

Source #3
\tState: IDLE
\tName: wup_gamepad.monitor
\tDescription: Monitor of WUP GamePad
"""
srcs = doctor.parse_pactl_sources(pactl_sample)
check("parse_pactl_sources excluye wup_gamepad y prioriza .monitor",
      srcs == [
          ("alsa_output.pci-0000.analog-stereo.monitor", "Monitor of Built-in Audio Analog Stereo"),
          ("alsa_input.usb-mic", "USB Microphone"),
      ], repr(srcs))

check("firewalld_ports_cover detecta rango 50000-50001/udp",
      doctor.firewalld_ports_cover("80/tcp 50000-50001/udp") == (True, []))
check("firewalld_ports_cover detecta puertos sueltos",
      doctor.firewalld_ports_cover("50000/udp 50001/udp") == (True, []))
check("firewalld_ports_cover ignora TCP y reporta faltantes",
      doctor.firewalld_ports_cover("50000-50001/tcp 50000/udp") == (False, [50001]))
check("firewalld_ports_cover vacio -> faltan ambos",
      doctor.firewalld_ports_cover("") == (False, [50000, 50001]))

sample_checks = [doctor.Check("ok", "A", "bien"), doctor.Check("warn", "B", "ojo")]
check("has_failures False sin fail", not doctor.has_failures(sample_checks))
check("has_failures True con fail", doctor.has_failures(sample_checks + [doctor.Check("fail", "C", "mal")]))
rep = doctor.format_report(sample_checks)
check("format_report incluye tags OK y AVISO", "[OK   ]" in rep and "[AVISO]" in rep)

# ------------------------------------------------------------ live ctrl & battery
batt = core.parse_battery_status(["battery", "78", "1", "1", "4", "0"])
check("parse_battery_status valido", batt == {
    "battery": 78, "charging": True, "plugged": True, "backlight": 4, "screen_off": False,
}, repr(batt))
check("parse_battery_status ignora otros estados", core.parse_battery_status(["connected"]) is None)
check("parse_battery_status ignora malformados", core.parse_battery_status(["battery", "x"]) is None)

cmds = core.live_config_commands(core.Config(
    stick_deadzone=0.12, gyro_scale=130.5, gyro_deadzone=1.0,
    axis_map="yzx", accel_map="", gyro_flip="xz", accel_flip="",
    abxy_letters=True, rumble_strength=65,
))
check("live_config_commands genera los comandos esperados",
      "stick-deadzone 0.12" in cmds and "accel-map same" in cmds and "gyro-flip xz" in cmds
      and "accel-flip none" in cmds and "abxy-letters 1" in cmds and "rumble-strength 65" in cmds,
      repr(cmds))

with tempfile.TemporaryDirectory() as tmp:
    sp = os.path.join(tmp, "ctrl.sock")
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    srv.bind(sp)
    srv.settimeout(1.0)
    try:
        ok_send = core.send_live_config(core.Config(rumble_strength=55), sock_path=sp)
        raw = srv.recv(1024).decode("utf-8")
        check("send_live_config envia datagrama por AF_UNIX", ok_send and "rumble-strength 55" in raw, repr(raw))
    finally:
        srv.close()
    check("send_ctrl devuelve False si el socket no existe",
          not core.send_ctrl("telemetry 1", sock_path=os.path.join(tmp, "noexiste.sock")))

# ------------------------------------------------------------ touch_rect & video quality
check("compute_touch_rect 16:9 -> identidad",
      core.compute_touch_rect(1920, 1080) == (0.0, 0.0, 1.0, 1.0))
r_1610 = core.compute_touch_rect(1920, 1200)
check("compute_touch_rect 16:10 -> pillarbox simetrico",
      r_1610[1] == 0.0 and r_1610[3] == 1.0 and 0.04 < r_1610[0] < 0.06
      and abs((r_1610[0] + r_1610[2]) - 1.0) < 1e-6, repr(r_1610))
r_219 = core.compute_touch_rect(2560, 1080)
check("compute_touch_rect 21:9 -> letterbox simetrico",
      r_219[0] == 0.0 and r_219[2] == 1.0 and 0.10 < r_219[1] < 0.15
      and abs((r_219[1] + r_219[3]) - 1.0) < 1e-6, repr(r_219))

args_vid = core.build_args(core.Config(mode="monitor", video_kbps=6000, video_crf=22))
check("video_kbps y video_crf se pasan en modo monitor",
      "--video-kbps" in args_vid and "6000" in args_vid and "--video-crf" in args_vid and "22" in args_vid,
      repr(args_vid))
args_def = core.build_args(core.Config(mode="monitor"))
check("valores por defecto de video no añaden flags extra",
      "--video-kbps" not in args_def and "--video-crf" not in args_def)

# ------------------------------------------------------------ profiles & presets
with tempfile.TemporaryDirectory() as pdir:
    base = core.Config(axis_map="yzx", gyro_scale=129.8, gyro_flip="x", language="en")
    cemu = core.load_profile("cemu", base_cfg=base, profiles_dir=pdir)
    check("preset cemu activa virtual + abxy_letters + audio y conserva calibracion",
          cemu.mode == "virtual" and cemu.abxy_letters and cemu.audio and cemu.audio_sink
          and cemu.axis_map == "yzx" and cemu.gyro_scale == 129.8 and cemu.language == "en")
    steam = core.load_profile("steam", base_cfg=base, profiles_dir=pdir)
    check("preset steam activa gamepad + screen_off + audio_sink_default",
          steam.mode == "gamepad" and steam.screen_off and steam.audio and steam.audio_sink_default
          and not steam.abxy_letters and steam.gyro_flip == "x")

    saved = core.save_profile("Mi Juego / 3DS", core.Config(mode="window", video_kbps=5000), profiles_dir=pdir)
    check("save_profile normaliza el nombre y list_profiles lo devuelve",
          saved in core.list_profiles(profiles_dir=pdir), repr(saved))
    loaded = core.load_profile(saved, base_cfg=base, profiles_dir=pdir)
    check("load_profile recupera el perfil de usuario", loaded.mode == "window" and loaded.video_kbps == 5000)
    check("delete_profile elimina el perfil",
          core.delete_profile(saved, profiles_dir=pdir) and saved not in core.list_profiles(profiles_dir=pdir))
    try:
        core.load_profile("no_existe_xyz", base_cfg=base, profiles_dir=pdir)
        check("perfil desconocido lanza KeyError", False)
    except KeyError:
        check("perfil desconocido lanza KeyError", True)

print("\ntodo correcto" if not fails else f"\n{fails} FALLOS")
sys.exit(1 if fails else 0)
