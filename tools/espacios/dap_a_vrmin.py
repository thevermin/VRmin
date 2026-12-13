#!/usr/bin/env python3
"""DAP (Depth Any Panoramas) → el _fx.png de un espacio de VRmin. La escala sale del piso: la foto se supone sacada a
1,7 m (como el resto de VRmin), así que el piso, 45° hacia abajo, tiene que quedar a 1,7·√2 = 2,40 m.
  python3 a_vrmin.py profundidad.npy salida_fx.png [--nubes viejo_fx.png]"""
import sys, numpy as np, cv2
L0, L1 = np.log(0.3), np.log(5000.0)
d = np.load(sys.argv[1]).astype(np.float64)
h = d.shape[0]
piso = np.median(d[int(h * 0.75) - 2:int(h * 0.75) + 2])
d *= (1.7 * 2 ** 0.5) / piso
W, H = 4096, 2048
inv = cv2.resize((1.0 / np.clip(d, 0.3, 5000)).astype(np.float32), (W, H), interpolation=cv2.INTER_LINEAR)
dist = 1.0 / np.clip(inv, 1 / 5000, 1 / 0.3)
q = np.round(np.clip((np.log(dist) - L0) / (L1 - L0), 0, 1) * 65535).astype(np.uint32)
r = np.zeros((H, W), np.uint8)
if len(sys.argv) > 4 and sys.argv[3] == "--nubes":
    r = cv2.resize(cv2.imread(sys.argv[4]), (W, H))[:, :, 2]
cv2.imwrite(sys.argv[2], np.dstack([(q & 255).astype(np.uint8), (q >> 8).astype(np.uint8), r]))
print(f"{sys.argv[2]}: escala ×{(1.7 * 2 ** 0.5) / piso:.3f}, mediana {np.median(dist):.2f} m, lo más lejos {dist.max():.0f} m")
