"""Prueba compartir texturas entre programas en el motor Linux de Voile, sin Steam, VRChat ni visor.

    QVB_DATA=<carpeta> python3 mac/wine/voile/probar.py [<virgl_test_server compilado>]

Baja Voile a esa carpeta si no está (605 MB), le pone el arreglo y abre prueba.exe.
"""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile
import time

AQUI = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("chat", AQUI.parents[1] / "app/recursos/vrchat.py")
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)

v.BASE.mkdir(parents=True, exist_ok=True)
(v.DATA / "logs").mkdir(exist_ok=True)
v.install()
v.fix_engine()
v.CLIENT.mkdir(exist_ok=True)
gfx = v.ENGINE / "graphics"
with open(v.DATA / "logs/vrchat.log", "wb", buffering=0) as log:
    try:
        v.probe(log)
    except RuntimeError as error:
        print(error, "\n", (v.DATA / "logs/vrchat.log").read_text(errors="replace")[-4000:])
        sys.exit(90)
v.provision_graphics(AQUI.parents[1], True)
with tempfile.TemporaryDirectory(dir="/private/tmp", prefix="vrmin-") as tmp:
    sock = Path(tmp)
    dxmt = str(gfx / "dxmt-native.framework/Versions/A/dxmt-native")
    env = dict(os.environ, NPT_BACKEND="dxmt", RENDER_SERVER_EXEC_PATH=str(gfx / "libexec/virgl_render_server"),
               NPT_D3D11_LIBRARY_PATH=dxmt, NPT_DXGI_LIBRARY_PATH=dxmt, NPT_D3D12_LIBRARY_PATH=dxmt)
    log = open(v.BASE / "servidor.log", "wb")
    wsd = sp.Popen([v.ENGINE / "engine/wsd", "--dir", sock], stdout=log, stderr=log)
    virgl = sp.Popen([gfx / "bin" / v.SERVER[True], "--no-virgl", "--no-fork", "--multi-clients", "--socket-path", sock / "vtest.sock"], env=env, stdout=log, stderr=log)
    for _ in range(100):
        if (sock / "vtest.sock").is_socket():
            break
        time.sleep(.1)
    exe = sys.argv[1] if len(sys.argv) > 1 else "prueba.exe"
    cmd, env = v.guest(["/bin/sh", "-c", f"cd /opt/game && wine ./{exe}; r=$?; wineserver -k; exit $r"], sock, AQUI, vr=False)
    try:
        code = sp.run(cmd, env=env, timeout=420).returncode
    except sp.TimeoutExpired:
        code = 91
    for p in (virgl, wsd):
        p.terminate()
    log.close()
    print("== servidor\n" + (v.BASE / "servidor.log").read_text(errors="replace")[-6000:])
print("== resultado", code)
sys.exit(code)
