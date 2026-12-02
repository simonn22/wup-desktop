#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""GamePad falso para probar el movimiento de punta a punta (sin hardware).

Simula por UDP el protocolo de libwupstream (anuncio 'B', saludos 'H', informes 'I') con un cuerpo
rigido que pasa por tres posturas quietas y luego gira libremente. Los datos se entregan en un
marco "crudo" arbitrario (--raw) respecto a la convencion DSU, para comprobar que
wup-motion-check lo detecta y lo corrige con el backend REAL (desktop2pad).

  --raw "x,z,y"        crudo_i = signo * convencion_DSU[eje]; p. ej. "x,-z,y"
  --gyro-units 136.2   unidades crudas por grado/segundo (el backend asume 131 salvo --gyro-scale)
"""
import argparse, math, random, socket, struct, threading, time

ap = argparse.ArgumentParser()
ap.add_argument("--raw", default="x,y,z", help="marco crudo del acelerometro respecto a la convencion DSU")
ap.add_argument("--raw-gyro", default=None, help="idem para el giroscopio (por defecto, igual que --raw)")
ap.add_argument("--gyro-units", type=float, default=131.0)
ap.add_argument("--bias", default="-205,4,28")
ap.add_argument("--t-pose2", type=float, default=6.0)
ap.add_argument("--t-pose3", type=float, default=11.0)
ap.add_argument("--t-motion", type=float, default=16.0)
ap.add_argument("--t-end", type=float, default=42.0)
ap.add_argument("--seed", type=int, default=3)
args = ap.parse_args()

def parse_rows(spec):
    out = []
    for tok in spec.split(","):
        tok = tok.strip()
        out.append((-1 if tok.startswith("-") else 1, "xyz".index(tok[-1])))
    return out


rows = parse_rows(args.raw)
rows_g = parse_rows(args.raw_gyro or args.raw)
bias = [int(x) for x in args.bias.split(",")]
rng = random.Random(args.seed)
comps = [[(rng.uniform(0.2, 0.8), rng.uniform(0, 6.28), rng.uniform(0.6, 1.4)) for _ in range(3)] for _ in range(3)]


def omega(t):                      # rad/s en (r,u,n)
    return [sum(a * math.sin(2 * math.pi * fr * t + ph) for fr, ph, a in comps[i]) for i in range(3)]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


poses = [(0.0, [0, 0, 1]), (args.t_pose2, [0, 1, 0]), (args.t_pose3, [-1, 0, 0])]   # lectura f en (r,u,n)
f = [0.0, 0.0, 1.0]
t_prev = None
state = {"peer": None}
srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", 50000)); srv.settimeout(0.05)
ann = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)


def reader():
    while True:
        try:
            data, a = srv.recvfrom(4000)
        except socket.timeout:
            continue
        except OSError:
            return
        if data[:1] == b"H":
            state["peer"] = a


threading.Thread(target=reader, daemon=True).start()


def target_acc(f):                 # DSU: x=-r, y=-n, z=+u
    return [-f[0], -f[2], f[1]]


def target_gyr(w):                 # DSU (pitch, yaw, roll) en grados/s
    d = 180 / math.pi
    return [w[0] * d, -w[2] * d, w[1] * d]


def to_raw(v, r=None):
    return [s * v[i] for s, i in (r or rows)]


t0 = time.time(); next_i = t0; last_b = 0
while True:
    now = time.time(); t = now - t0
    if t > args.t_end:
        break
    if now - last_b > 0.3:
        ann.sendto(b"B\x03" + bytes(14), ("127.0.0.1", 50001)); last_b = now
    if state["peer"] and now >= next_i:
        if t < args.t_motion:
            f = [float(x) for x in [p for tt, p in poses if t >= tt][-1]]
            w = [0.0, 0.0, 0.0]
        else:
            dt = now - (t_prev or now)
            w = omega(t - args.t_motion)
            c = cross(w, f)
            f = [f[i] - c[i] * dt for i in range(3)]
            n = math.sqrt(sum(x * x for x in f)); f = [x / n for x in f]
        t_prev = now
        acc = to_raw(target_acc(f)); gyr = to_raw(target_gyr(w), rows_g)
        rep = bytearray(128)
        for i in range(3):
            struct.pack_into("<h", rep, 15 + 2 * i, int(round(acc[i] * 8200)))
            v = int(round(gyr[i] * args.gyro_units + bias[i])) & 0xFFFFFF
            rep[21 + 3 * i:24 + 3 * i] = v.to_bytes(3, "little")
        pkt = bytearray(136); pkt[0] = ord("I")
        struct.pack_into("<H", pkt, 2, int((now % 0.0166833) * 997300))
        pkt[4] = 3; pkt[8:136] = rep
        srv.sendto(bytes(pkt), state["peer"])
        next_i += 1 / 59.94
    time.sleep(0.002)
print("fake terminado", flush=True)
