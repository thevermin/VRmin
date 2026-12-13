#!/usr/bin/env python3
"""Profundidad de una foto 360 con DAP (Depth Any Panoramas, Insta360, Apache 2.0): da metros (1 = 100 m).
Anda en el procesador, sin GPU: 1024×512 en unos 15 s; 1540×770 en unos 35 s (más detalle; más grande se queda sin
memoria con 8 GB). Se corre desde la carpeta del repo de DAP (github.com/Insta360-Research-Team/DAP), con sus pesos
(huggingface.co/Insta360-Research/DAP-weights, model.pth):

  cd DAP && python3 dap_profundidad.py foto.jpg 1540 770 salida.npy model.pth

Después: dap_a_vrmin.py salida.npy nombre_fx.png (la escala sale del piso)."""
import sys, time, yaml, numpy as np, torch, cv2
sys.path.insert(0, '.')
from networks.models import make
foto, W, H, out, pesos = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], sys.argv[5]
m = make(yaml.safe_load(open('config/infer.yaml'))['model'])
st = {k[7:] if k.startswith('module.') else k: v for k, v in torch.load(pesos, map_location='cpu').items()}
m.load_state_dict({k: v for k, v in st.items() if k in m.state_dict()}, strict=False); m.eval()
img = cv2.resize(cv2.cvtColor(cv2.imread(foto), cv2.COLOR_BGR2RGB), (W, H), interpolation=cv2.INTER_AREA)
t = time.time()
with torch.inference_mode():
    o = m(torch.from_numpy(img.astype(np.float32).transpose(2, 0, 1) / 255.0)[None])
d = o['pred_depth'] if isinstance(o, dict) else o
if isinstance(o, dict) and 'pred_mask' in o:   # (el cielo: lo más lejos)
    d = d.clone(); d[~((1 - o['pred_mask']) > 0.5)] = 1
d = d[0].squeeze().numpy().astype(np.float32) * 100.0
np.save(out, d)
print(f"{out}: {W}×{H} en {time.time() - t:.0f} s, mediana {np.median(d):.2f} m")
