#!/usr/bin/env python3
"""Pasa la profundidad de world360 (depth_360.py: 1024×512, 16 bits en rojo y verde, inversa de la distancia, de 0,7 m
a 45 m) al _fx.png de un espacio de VRmin (rojo = nubes; verde y azul = la distancia en 16 bits, logarítmica, de 0,3 m
a 5 km). Lo más lejano queda a 45 m, como lo deja world360: si pasara al infinito, el bosque tupido del fondo (que
world360 también pone a 45 m) se despegaría del piso al mover la cabeza.

  python3 w360_a_vrmin.py depth.png salida_fx.png [--nubes viejo_fx.png] [--ancho 4096]

--nubes: de dónde sacar el canal de las nubes (el _fx.png que ya tenía el espacio); sin eso, sin nubes que se mueven.
"""
import argparse
import numpy as np
from PIL import Image

NEAR, FAR = 0.7, 45.0              # (las de world360)
L0, L1 = np.log(0.3), np.log(5000.0)  # (las de VRmin: main.cpp, smoothDepth)

ap = argparse.ArgumentParser()
ap.add_argument("depth")
ap.add_argument("out")
ap.add_argument("--nubes")
ap.add_argument("--ancho", type=int, default=4096)
a = ap.parse_args()

d = np.asarray(Image.open(a.depth).convert("RGB")).astype(np.uint32)
inv = ((d[:, :, 0] << 8) | d[:, :, 1]) / 65535.0 / NEAR          # 1 / metros
W, H = a.ancho, a.ancho // 2
# (se agranda la cercanía, no la distancia: así un borde contra el cielo no deja una franja a media distancia)
inv = np.asarray(Image.fromarray(inv.astype(np.float32)).resize((W, H), Image.Resampling.BILINEAR), dtype=np.float64)
dist = 1.0 / np.clip(inv, 1.0 / FAR, 1.0 / NEAR)
q = np.round(np.clip((np.log(dist) - L0) / (L1 - L0), 0, 1) * 65535).astype(np.uint32)

r = np.zeros((H, W), np.uint8)
if a.nubes:
    r = np.asarray(Image.open(a.nubes).convert("RGB").resize((W, H), Image.Resampling.BILINEAR))[:, :, 0]
Image.fromarray(np.stack([r, (q >> 8).astype(np.uint8), (q & 255).astype(np.uint8)], -1)).save(a.out)
print(f"{a.out}: {W}×{H}, piso a 45° {np.median(dist[int(H * .75)]):.2f} m, a 45 m {np.mean(dist > FAR * 0.99) * 100:.0f} %")
