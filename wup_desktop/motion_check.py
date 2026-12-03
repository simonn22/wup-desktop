#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
wup-motion-check: comprueba y ajusta el movimiento que wup-desktop manda a CEMU por DSU.

CEMU no usa el giroscopio "a pelo": fusiona acelerometro y giroscopio para estimar la orientacion
del GamePad. Para que eso funcione los dos tienen que describir los MISMOS ejes fisicos y la
gravedad tiene que llegar en la convencion de un DualShock 4 / Switch Pro por DSU. Esta herramienta,
que hace de cliente DSU (127.0.0.1:26760, como CEMU), mide como esta saliendo tu GamePad y calcula
los ajustes que lo corrigen. No necesita abrir CEMU.

  1. Tres posturas quietas (se detectan solas, no hace falta pulsar nada) fijan el ACELEROMETRO:
     calcula --accel-map y --accel-flip. (El acelerometro y el giroscopio del pad pueden tener
     ordenes de ejes distintos, por eso tienen mapas independientes.)
  2. Unos 12 s de giros suaves comprueban que el GIROSCOPIO describe los mismos ejes que el
     acelerometro ya corregido (la gravedad tiene que girar como dice el giroscopio) y afinan su escala.
     Por defecto NO toca el giroscopio (si ya lo ajustaste a mano y va bien en CEMU, se respeta);
     con --fix-gyro tambien propone --axis-map y --gyro-flip.

Uso:  1) lanza wup-desktop con "Mando virtual" activo y espera a "GamePad conectado"
      2) ./bin/wup-motion-check            (--apply para guardar el resultado en la configuracion)
      ./bin/wup-motion-check --selftest    prueba el algoritmo sin GamePad

GPL-3.0-or-later
"""
import argparse
from collections import deque
import itertools
import json
import math
import os
import random
import socket
import struct
import sys
import time
import zlib

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from wup_desktop import ROOT

DSU_ADDR = ("127.0.0.1", 26760)
CONFIG = os.path.expanduser("~/.config/wup-desktop/config.json")
DEFAULTS = os.path.join(ROOT, "config", "defaults.json")
MOTION_KEYS = ("axis_map", "accel_map", "accel_flip", "gyro_flip", "gyro_scale")
DEG = math.pi / 180.0

# Convencion DSU de un DualShock 4 / Switch Pro (la que espera CEMU), medida por posturas:
#   plano boca arriba -> acel (0,-1,0) | borde superior al techo -> (0,0,+1) | borde izquierdo al techo -> (+1,0,0)
POSES = [
    ("plano sobre la mesa, boca arriba (pantalla hacia el techo)", (0, -1, 0)),
    ("vertical, con el borde SUPERIOR (el de L/R y ZL/ZR) apuntando al techo", (0, 0, 1)),
    ("vertical, con el borde IZQUIERDO apuntando al techo (apoyado sobre el borde derecho)", (1, 0, 0)),
]
# Relacion fisica entre acelerometro y giroscopio de esa misma convencion:  d(acel)/dt = -(D*gyro) x acel
# con gyro (pitch, yaw, roll) en rad/s y D = diag(+1,-1,-1) (cabeceo igual, guinada y alabeo invertidos
# respecto al marco de SDL, como hacen los servidores DSU que funcionan con CEMU).
D_TARGET = (1, -1, -1)

PERMS = [(p, s) for p in itertools.permutations(range(3)) for s in itertools.product((1, -1), repeat=3)]


# ------------------------------------------------------------------ algebra minima

def ap(pm, v):
    p, s = pm
    return (s[0] * v[p[0]], s[1] * v[p[1]], s[2] * v[p[2]])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def norm(v):
    return math.sqrt(sum(x * x for x in v))


def mean(vs):
    n = len(vs)
    return tuple(sum(v[i] for v in vs) / n for i in range(3))


def std(vs):
    m = mean(vs)
    n = len(vs)
    return tuple(math.sqrt(sum((v[i] - m[i]) ** 2 for v in vs) / n) for i in range(3))


def axes_str(signs):
    return "".join("xyz"[i] for i in range(3) if signs[i] < 0)


def pm_name(pm):
    p, s = pm
    return "(" + ", ".join(("-" if s[i] < 0 else "+") + "xyz"[p[i]] for i in range(3)) + ")"


# ------------------------------------------------------------------ resolver

def solve_accel(means):
    """Signed permutation que lleva las tres lecturas medidas a las esperadas."""
    best = None
    for pm in PERMS:
        r = sum(sum((x - y) ** 2 for x, y in zip(ap(pm, m), e)) for m, (_, e) in zip(means, POSES))
        if best is None or r < best[0]:
            best = (r, pm)
    return best[1], best[0]


def build_pairs(samples, pm_a):
    pairs = []
    for (t0, a0, g0), (t1, a1, g1) in zip(samples, samples[1:]):
        dt = (t1 - t0) / 1e6
        if not (0.002 < dt < 0.08):
            continue
        A0, A1 = ap(pm_a, a0), ap(pm_a, a1)
        pairs.append((dt, tuple((x + y) / 2 for x, y in zip(A0, A1)),
                      tuple((x + y) / 2 for x, y in zip(g0, g1)),
                      tuple(y - x for x, y in zip(A0, A1))))
    return pairs


def gyro_residual(pairs, pm, d=D_TARGET):
    res = 0.0
    for dt, am, gm, da in pairs:
        w = ap(pm, gm)
        c = cross(tuple(d[i] * w[i] * DEG for i in range(3)), am)
        for k in range(3):
            e = da[k] + c[k] * dt
            res += e * e
    return res


def solve_gyro(samples, pm_a, d=D_TARGET):
    """Busca la signed permutation de giroscopio coherente con el acelerometro ya corregido.
    Con d=D_TARGET devuelve la correccion que lo deja en la convencion DSU; con d=(1,1,1), la relacion
    que ya cumple el flujo actual. -> (pm, explicado 0..1, margen frente al segundo, ratio de escala, energia)"""
    pairs = build_pairs(samples, pm_a)
    r0 = sum(sum(x * x for x in da) for _, _, _, da in pairs)
    if len(pairs) < 100 or r0 < 0.05:
        return None
    ranked = sorted(((gyro_residual(pairs, pm, d), pm) for pm in PERMS), key=lambda t: t[0])
    (rb, pb), (r2, _) = ranked[0], ranked[1]
    # escala: da = -k * (w x a) dt, con w = d*H*gyro en rad/s; k ideal = 1
    num = den = 0.0
    for dt, am, gm, da in pairs:
        w = ap(pb, gm)
        c = cross(tuple(d[i] * w[i] * DEG for i in range(3)), am)
        for k in range(3):
            num += -da[k] * c[k] * dt
            den += (c[k] * dt) ** 2
    ratio = num / den if den > 0 else 1.0
    return pb, max(0.0, 1.0 - rb / r0), (r2 / rb if rb > 0 else 99.0), ratio, r0


def compose(cur_map, cur_flip, pm):
    """Convierte (correccion sobre la salida actual) en ajustes absolutos sobre el dato crudo.
    El backend hace: salida_i = flip_i * crudo[map[i]]."""
    f = [-1 if "xyz"[i] in cur_flip else 1 for i in range(3)]
    p, sg = pm
    return "".join(cur_map[p[i]] for i in range(3)), axes_str([sg[i] * f[p[i]] for i in range(3)])


# ------------------------------------------------------------------ cliente DSU

def _crc(b):
    return zlib.crc32(b) & 0xFFFFFFFF


class Dsu:
    def __init__(self, addr=DSU_ADDR):
        self.addr = addr
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.settimeout(0.2)
        self.cid = int.from_bytes(os.urandom(4), "little")
        self.last_sub = 0.0

    def subscribe(self):
        payload = struct.pack("<IBB6s", 0x100002, 0, 0, b"\0" * 6)
        pkt = b"DSUC" + struct.pack("<HHII", 1001, len(payload), 0, self.cid) + payload
        pkt = pkt[:8] + struct.pack("<I", _crc(pkt)) + pkt[12:]
        self.s.sendto(pkt, self.addr)
        self.last_sub = time.time()

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass

    def read(self):
        if time.time() - self.last_sub > 1.0:
            self.subscribe()
        try:
            d, _ = self.s.recvfrom(256)
        except socket.timeout:
            return None
        if len(d) < 100 or d[:4] != b"DSUS" or struct.unpack_from("<I", d, 16)[0] != 0x100002:
            return None
        return (struct.unpack_from("<Q", d, 68)[0],
                struct.unpack_from("<3f", d, 76), struct.unpack_from("<3f", d, 88))


def wait_first(dsu, timeout=15.0, cancel_check=None):
    t_end = time.time() + timeout
    while time.time() < t_end:
        if cancel_check and cancel_check():
            return None
        s = dsu.read()
        if s:
            return s
    return None


def capture_pose(dsu, prev, timeout=90.0, cancel_check=None, on_progress=None):
    """Espera a que el GamePad cambie de postura (si hay una anterior) y quede quieto ~1,2 s."""
    win = deque()
    t_end = time.time() + timeout
    moved = prev is None
    last_prog = -1.0
    while time.time() < t_end:
        if cancel_check and cancel_check():
            return None
        s = dsu.read()
        if not s:
            continue
        ts, a, g = s
        if not moved:
            if norm([a[i] - prev[i] for i in range(3)]) > 0.7:
                moved = True
            else:
                continue
        win.append((ts, a, g))
        while win and ts - win[0][0] > 1_200_000:
            win.popleft()
        span = (win[-1][0] - win[0][0]) if len(win) > 1 else 0
        if len(win) > 5:
            sd = std([w[1] for w in win])
            gm = norm(mean([w[2] for w in win]))
            still = max(sd) < 0.04 and gm < 12
            if on_progress:
                prog = min(1.0, span / 1_100_000.0) if still else 0.0
                if abs(prog - last_prog) >= 0.05:
                    last_prog = prog
                    on_progress(prog)
            if still and len(win) > 20 and span > 1_100_000:
                if on_progress:
                    on_progress(1.0)
                return mean([w[1] for w in win])
    return None


def capture_motion(dsu, seconds, cancel_check=None, on_progress=None, quiet=False):
    out = []
    t0 = time.time()
    t_end = t0 + seconds
    last_print = 0
    last_prog = -1.0
    while time.time() < t_end:
        if cancel_check and cancel_check():
            return None
        s = dsu.read()
        if s:
            out.append(s)
        now = time.time()
        if on_progress:
            prog = min(1.0, max(0.0, (now - t0) / max(seconds, 0.1)))
            if prog - last_prog >= 0.02:
                last_prog = prog
                on_progress(prog)
        if not quiet:
            left = int(t_end - now)
            if left != last_print and left % 3 == 0:
                last_print = left
                print(f"   ... {left + 1} s", flush=True)
    if on_progress:
        on_progress(1.0)
    return out


# ------------------------------------------------------------------ configuracion

def load_cfg():
    try:
        with open(CONFIG) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_default(cfg):
    """Copia los ajustes de movimiento de cfg a defaults.json (los de una instalacion nueva)."""
    try:
        with open(DEFAULTS) as f:
            d = json.load(f)
    except (OSError, ValueError):
        d = {}
    d.update({k: cfg[k] for k in MOTION_KEYS if k in cfg})
    with open(DEFAULTS, "w") as f:
        json.dump(d, f, indent=2, ensure_ascii=False)
        f.write("\n")


def save_cfg(cfg):
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    if os.path.exists(CONFIG):
        try:
            os.replace(CONFIG, CONFIG + ".bak")
        except OSError:
            pass
    with open(CONFIG, "w") as f:
        json.dump(cfg, f, indent=2, ensure_ascii=False)


# ------------------------------------------------------------------ analisis completo

def analyse(means, motion, cur, fix_gyro=False, say=print):
    """means: 3 lecturas de acelerometro; motion: muestras (ts, a, g).
    cur: dict con gmap (--axis-map), amap (--accel-map), af, gf, scale. Devuelve dict con el resultado."""
    res = {"ok": False}
    pm_a, r = solve_accel(means)
    quality = math.sqrt(r / 3)
    res["pm_a"], res["accel_err"] = pm_a, quality
    say(f"\nAcelerometro: la correccion necesaria es {pm_name(pm_a)}  (error medio {quality:.2f} g)")
    if quality > 0.25:
        say("  ! Las posturas no cuadran bien con ninguna orientacion posible: repite con el GamePad "
            "mas quieto y bien apoyado.")
        return res
    amap, af = compose(cur["amap"], cur["af"], pm_a)
    gmap, gf, scale = cur["gmap"], cur["gf"], cur["scale"]
    res.update(ok=True, accel_map=amap, accel_flip=af)

    # el giroscopio, respecto al acelerometro ya corregido
    free = solve_gyro(motion, pm_a, d=(1, 1, 1)) if motion else None
    if free is None:
        say("  ! No hay movimiento suficiente para comprobar el giroscopio. Repite girando mas el GamePad.")
        res.update(gyro_checked=False, axis_map=gmap, gyro_flip=gf, gyro_scale=scale)
        return res
    pmw, expl, margin, ratio, _ = free
    same_axes = pmw[0] == (0, 1, 2)
    res.update(gyro_checked=True, explained=expl, margin=margin, scale_ratio=ratio, gyro_same_axes=same_axes)
    reliable = expl >= 0.5 and margin >= 1.5
    say(f"Giroscopio:   explica el {expl * 100:.0f}% del giro de la gravedad (margen x{margin:.1f}); "
        + ("cada canal gira sobre el mismo eje que el del acelerometro."
           if (same_axes and reliable) else
           ("sus canales NO coinciden con los ejes del acelerometro." if reliable else "resultado poco fiable.")))
    if not reliable:
        say("  ! Gira el GamePad en las tres direcciones, con suavidad y sin sacudidas, y repite.")
    elif not same_axes and not fix_gyro:
        say("  ! El giroscopio esta permutado respecto al acelerometro: CEMU los fusionara mal. Si tus giros ya "
            "van bien\n    en juego, el problema es el orden de ejes del acelerometro (ya corregido arriba). "
            "Si no, repite con --fix-gyro.")
    if fix_gyro:
        g = solve_gyro(motion, pm_a)
        if g is not None:
            pm_g = g[0]
            gmap, gf = compose(cur["gmap"], cur["gf"], pm_g)
            say(f"  --fix-gyro: correccion del giroscopio a la convencion DSU = {pm_name(pm_g)}")
            res["pm_g"] = pm_g
    if reliable and 0.5 < ratio < 2.0:
        scale = cur["scale"] / ratio
    res.update(axis_map=gmap, gyro_flip=gf, gyro_scale=scale)
    return res


def print_result(res, cur):
    if not res.get("accel_map"):
        return
    print("\n--- Ajustes -------------------------------------------------------------")
    print(f"  actuales:     --axis-map {cur['gmap']}  --accel-map {cur['amap']}  --accel-flip '{cur['af']}'  "
          f"--gyro-flip '{cur['gf']}'  --gyro-scale {cur['scale']:g}")
    print(f"  recomendados: --axis-map {res['axis_map']}  --accel-map {res['accel_map']}  "
          f"--accel-flip '{res['accel_flip']}'  --gyro-flip '{res['gyro_flip']}'  "
          f"--gyro-scale {res['gyro_scale']:.1f}")
    unchanged = ((res["axis_map"], res["accel_map"], res["accel_flip"], res["gyro_flip"]) ==
                 (cur["gmap"], cur["amap"], cur["af"], cur["gf"]))
    if unchanged and abs(res.get("scale_ratio", 1) - 1) < 0.03:
        print("\nTu configuracion ya sigue la convencion DSU: los ejes no son el problema. Si CEMU sigue sin\n"
              "reaccionar como una Wii U, anota en que juego y que hace mal (deriva, sentido invertido, poca\n"
              "sensibilidad, solo falla al inclinar...) para seguir buscando.")
    elif unchanged:
        print("\nLos ejes estan bien; solo se afina la escala del giroscopio.")


# ------------------------------------------------------------------ autoprueba (sin GamePad)

def _simulate(rng, q_acc, q_gyr, scale_err, seconds=12.0, hz=60.0):
    """Cuerpo rigido en (r,u,n) -> salida DSU 'actual' = (convencion DSU) transformada por q_*.
    Devuelve (medias de posturas, muestras de movimiento)."""
    def target_acc(f):           # f = lectura del acelerometro en (r,u,n); DSU: x=-r, y=-n, z=+u
        return (-f[0], -f[2], f[1])

    def target_gyr(w):           # w = velocidad angular en (r,u,n) en grados/s; DSU: (pitch, yaw, roll)
        return (w[0], -w[2], w[1])

    poses_f = [(0, 0, 1), (0, 1, 0), (-1, 0, 0)]
    means = [ap(q_acc, target_acc(f)) for f in poses_f]

    comps = [[(rng.uniform(0.2, 0.8), rng.uniform(0, 6.28), rng.uniform(0.6, 1.4)) for _ in range(3)] for _ in range(3)]

    def omega(t):                # rad/s en (r,u,n)
        return tuple(sum(a * math.sin(2 * math.pi * fr * t + ph) for fr, ph, a in comps[i]) for i in range(3))

    f = [0.0, 0.0, 1.0]
    samples, t, dt_int = [], 0.0, 0.001
    next_s = 0.0
    while t < seconds:
        w = omega(t)
        c = cross(w, f)
        f = [f[i] - c[i] * dt_int for i in range(3)]
        n = norm(f)
        f = [x / n for x in f]
        t += dt_int
        if t >= next_s:
            next_s += 1.0 / hz
            a = ap(q_acc, target_acc(f))
            gdeg = target_gyr([x / DEG for x in w])
            g = ap(q_gyr, gdeg)
            noise = lambda s: rng.gauss(0, s)
            samples.append((int(t * 1e6),
                            tuple(a[i] + noise(0.004) for i in range(3)),
                            tuple(g[i] * scale_err + noise(0.4) for i in range(3))))
    return means, samples


def _inv(pm):
    probe = (1.0, 2.0, 3.0)
    return next(q for q in PERMS if ap(q, ap(pm, probe)) == probe)


def selftest():
    rng = random.Random(7)
    fails = 0
    probe = (1.0, 2.0, 3.0)

    def pipe(v, mp, fl):         # lo que hace el backend: salida_i = flip_i * crudo[map[i]]
        return tuple((-1 if "xyz"[i] in fl else 1) * v["xyz".index(mp[i])] for i in range(3))

    for trial in range(16):
        fix_gyro = trial % 2 == 1
        qa, qg = rng.choice(PERMS), rng.choice(PERMS)       # crudo = qa(DSU) para acel, qg(DSU) para giro
        cur = dict(gmap="".join(rng.sample("xyz", 3)), amap="".join(rng.sample("xyz", 3)),
                   af="".join(c for c in "xyz" if rng.random() < 0.5),
                   gf="".join(c for c in "xyz" if rng.random() < 0.5), scale=131.0)
        scale_err = rng.choice([1.0, 1.04, 0.95])
        # flujo actual = pipeline(crudo); lo expresamos como signed permutation desde la convencion DSU
        have_a = pipe(ap(qa, probe), cur["amap"], cur["af"])
        have_g = pipe(ap(qg, probe), cur["gmap"], cur["gf"])
        q_acc = next(pm for pm in PERMS if ap(pm, probe) == have_a)
        if fix_gyro:
            q_gyr = next(pm for pm in PERMS if ap(pm, probe) == have_g)
        else:       # caso real: el giroscopio ya esta alineado con los ejes (solo signos) y el acel esta revuelto
            q_gyr = ((0, 1, 2), tuple(rng.choice((1, -1)) for _ in range(3)))
        means, motion = _simulate(rng, q_acc, q_gyr, scale_err)
        res = analyse(means, motion, cur, fix_gyro=fix_gyro, say=lambda *_: None)
        ok = bool(res.get("ok"))
        if ok:
            # el acelerometro nuevo debe dar la convencion DSU: crudo -> DSU
            ok = pipe(ap(qa, probe), res["accel_map"], res["accel_flip"]) == probe
            if fix_gyro:
                ok = ok and pipe(ap(qg, probe), res["axis_map"], res["gyro_flip"]) == probe
            else:
                ok = ok and (res["axis_map"], res["gyro_flip"]) == (cur["gmap"], cur["gf"]) and res.get("gyro_same_axes")
            exp_scale = cur["scale"] * scale_err
            ok = ok and abs(res["gyro_scale"] - exp_scale) / exp_scale < 0.03
        print(("OK   " if ok else "FALLA"),
              f"prueba {trial + 1} ({'--fix-gyro' if fix_gyro else 'solo acel'}): accel-map {cur['amap']}->{res.get('accel_map')} "
              f"af='{res.get('accel_flip')}' | giro {cur['gmap']}->{res.get('axis_map')} gf='{res.get('gyro_flip')}' "
              f"| escala {res.get('gyro_scale', 0):.1f}")
        fails += not ok
    print("\ntodo correcto" if not fails else f"\n{fails} FALLOS")
    return 1 if fails else 0


# ------------------------------------------------------------------ main

def main():
    ap_ = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap_.add_argument("--apply", action="store_true", help="guardar el resultado en la configuracion de wup-desktop")
    ap_.add_argument("--save-default", action="store_true",
                     help="ademas, guardar estos ajustes de movimiento como predeterminados del proyecto (defaults.json)")
    ap_.add_argument("--fix-gyro", action="store_true",
                     help="proponer tambien --axis-map y --gyro-flip (por defecto el giroscopio no se toca)")
    ap_.add_argument("--selftest", action="store_true", help="probar el algoritmo con datos simulados")
    ap_.add_argument("--port", type=int, default=26760)
    ap_.add_argument("--seconds", type=float, default=12.0, help="duracion de la fase de giros (12 s)")
    ap_.add_argument("--current-map", help="--axis-map con el que corre wup-desktop (giroscopio)")
    ap_.add_argument("--current-accel-map", help="--accel-map con el que corre (por defecto, el del giroscopio)")
    ap_.add_argument("--current-accel-flip")
    ap_.add_argument("--current-gyro-flip")
    ap_.add_argument("--current-gyro-scale", type=float)
    args = ap_.parse_args()
    if args.selftest:
        return selftest()

    cfg = load_cfg()
    gmap = args.current_map or cfg.get("axis_map", "xyz")
    cur = dict(gmap=gmap,
               amap=args.current_accel_map or cfg.get("accel_map") or gmap,
               af=args.current_accel_flip if args.current_accel_flip is not None else cfg.get("accel_flip", ""),
               gf=args.current_gyro_flip if args.current_gyro_flip is not None else cfg.get("gyro_flip", ""),
               scale=args.current_gyro_scale or float(cfg.get("gyro_scale", 131.0)))
    print("Ajustes con los que debe estar corriendo wup-desktop ahora mismo:\n"
          f"  --axis-map {cur['gmap']} --accel-map {cur['amap']} --accel-flip '{cur['af']}' "
          f"--gyro-flip '{cur['gf']}' --gyro-scale {cur['scale']:g}\n"
          "(se leen de la configuracion; si lo lanzaste con otros, usa --current-map, --current-accel-map,\n"
          " --current-accel-flip, --current-gyro-flip y --current-gyro-scale)\n")

    dsu = Dsu((DSU_ADDR[0], args.port))
    print("Esperando datos DSU de wup-desktop (tiene que estar en marcha y con el GamePad conectado)...")
    if not wait_first(dsu):
        print("No llega nada por DSU. Arranca wup-desktop con el mando virtual activo y espera a 'GamePad conectado'.")
        return 2
    print("Conectado. Voy a pedirte tres posturas; no hace falta pulsar nada: se detectan solas.\n")
    means, prev = [], None
    for i, (desc, _) in enumerate(POSES, 1):
        print(f"Postura {i}/3: pon el GamePad {desc}.  Quieto ~2 s...", flush=True)
        m = capture_pose(dsu, prev)
        if m is None:
            print("No detecto una postura estable. Sujeta el GamePad quieto y repite.")
            return 2
        print(f"   leido: ({m[0]:+.2f}, {m[1]:+.2f}, {m[2]:+.2f}) g   |a| = {norm(m):.2f}")
        means.append(m)
        prev = m
    print(f"\nAhora gira el GamePad con suavidad en todas direcciones (cabecear, girar a los lados, "
          f"inclinar) durante {args.seconds:g} s. Sin sacudidas.", flush=True)
    time.sleep(1.0)
    motion = capture_motion(dsu, args.seconds)
    res = analyse(means, motion, cur, fix_gyro=args.fix_gyro)
    print_result(res, cur)
    if res.get("ok") and args.apply:
        cfg.update(axis_map=res["axis_map"],
                   accel_map="" if res["accel_map"] == res["axis_map"] else res["accel_map"],
                   accel_flip=res["accel_flip"], gyro_flip=res["gyro_flip"],
                   gyro_scale=round(res["gyro_scale"], 1))
        save_cfg(cfg)
        print(f"\nGuardado en {CONFIG} (copia anterior en .bak). Reinicia wup-desktop para aplicarlo.")
        if args.save_default:
            save_default(cfg)
            print(f"Guardado como predeterminado del proyecto en {DEFAULTS}.")
    elif res.get("ok"):
        print("\nPara guardarlo en la configuracion repite con --apply (y --save-default para que sea tambien el\n"
              "predeterminado del proyecto), o ponlo a mano en la pestana Giroscopio.")
    return 0 if res.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
