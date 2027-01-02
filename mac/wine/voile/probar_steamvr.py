"""SteamVR real, con el driver de VRmin y un juego mínimo, en el motor Linux de Voile: sin Steam, VRmin Host ni visor.

    QVB_DATA=<carpeta> python3 mac/wine/voile/probar_steamvr.py <carpeta de SteamVR para Windows>

Hace de VRmin Host en el puerto 9002 (poses quietas) y mira si llegan los dos ojos con su color. Antes, probar.py.
"""
import json
import mmap
import os
from pathlib import Path
import socket
import struct
import subprocess as sp
import sys
import tempfile
import threading
import time
import importlib.util

AQUI = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("chat", AQUI.parents[1] / "app/recursos/vrchat.py")
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)
if len(sys.argv) > 1:
    v.STEAMVR = Path(sys.argv[1]).resolve()
v.provision_steamvr(AQUI.parents[1])
v.provision_graphics(AQUI.parents[1], True)

seen = dict(frames=0, good=0, last=None)


def read(s, n):
    data = b""
    while len(data) < n:
        part = s.recv(n - len(data))
        if not part:
            raise EOFError
        data += part
    return data


def photo(name, data, w, h, fmt):
    import zlib
    rows = bytearray()
    for y in range(0, h, 2):   # (a la mitad)
        row = data[y * w * 4:(y + 1) * w * 4]
        r, g, b = row[0::8], row[1::8], row[2::8]
        if fmt == 0:
            r, b = b, r
        line = bytearray(len(r) * 3)
        line[0::3], line[1::3], line[2::3] = r, g, b
        rows += b"\0" + line
    piece = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    (Path(os.environ["VRMIN_FOTOS"]) / name).write_bytes(b"\x89PNG\r\n\x1a\n" + piece(b"IHDR", struct.pack(">IIBBBBB", w // 2, (h + 1) // 2, 8, 2, 0, 0, 0))
                                                         + piece(b"IDAT", zlib.compress(bytes(rows), 1)) + piece(b"IEND", b""))


def poses(s):
    eye = lambda x: [x, 1.6, 0, 0, 0, 0, 1, -1.0, 1.0, -1.0, 1.0]
    hand = lambda x: [1, x, 1.2, -.3, 0, 0, 0, 1, x, 1.2, -.3, 0, 0, 0, 1] + [0] * 12
    line = [1] + eye(-.032) + eye(.032) + hand(-.2) + hand(.2)
    try:
        s.sendall(json.dumps(dict(type="config", eye=1152, eyeH=1232, fps=72, ctl="quest2")).replace(" ", "").encode() + b"\n")
        for n in range(1, 10**9):
            s.sendall(json.dumps(dict(type="pose", id=n, t=n * 1000 / 72, xr=line)).replace(" ", "").encode() + b"\n")
            time.sleep(1 / 72)
    except OSError:
        pass


def talk(s):
    shared = None
    try:
        while True:
            size, kind = struct.unpack(">IB", read(s, 5))
            data = read(s, size - 1)
            if kind == 9:
                print("host: control de", data.decode(), flush=True)
                threading.Thread(target=poses, args=(s,), daemon=True).start()
            elif kind == 5:
                nonce, slot = struct.unpack(">II", data[:8])
                path = v.HOME / data[8:].decode().removeprefix("/home/user/")
                print("host: imágenes por", path.name, flush=True)
                with open(path, "r+b") as f:
                    shared = mmap.mmap(f.fileno(), 0)
                shared[8:12] = struct.pack("<I", nonce)
            elif kind == 6:
                i, pose, fmt, w, h = struct.unpack(">BIBHH", data)
                at = 64 + i * slot + (h // 2) * w * 8
                left, right = shared[at + w * 2:at + w * 2 + 4], shared[at + w * 6:at + w * 6 + 4]
                if fmt == 0:   # BGRA
                    left, right = (bytes((p[2], p[1], p[0], p[3])) for p in (left, right))
                seen["frames"] += 1
                if os.environ.get("VRMIN_FOTOS") and seen["frames"] % 300 == 0:
                    photo(f"cuadro_{seen['frames']}.png", shared[64 + i * slot:64 + i * slot + w * 8 * h], w * 2, h, fmt)
                good = left[0] > 200 and left[2] < 60 and right[2] > 200 and right[0] < 60
                seen["good"] += good
                if left[1] > 200 and left[0] < 60 and left[2] < 60:
                    print("VERDE: el juego dibujó sin sus datos, cuadro", seen["frames"], flush=True)
                if (w, h, good) != seen["last"]:
                    seen["last"] = (w, h, good)
                    print(f"host: cuadro {seen['frames']} de {w}x{h} por ojo, izquierdo {tuple(left)}, derecho {tuple(right)}", flush=True)
                shared[32 + i * 4:36 + i * 4] = bytes(4)
    except (EOFError, OSError):
        pass


listener = socket.create_server(("127.0.0.1", 9002))


def accept():
    while True:
        s, _ = listener.accept()
        threading.Thread(target=talk, args=(s,), daemon=True).start()


threading.Thread(target=accept, daemon=True).start()
gfx = v.ENGINE / "graphics"
logs = v.C / "questvrbridge/openvr/logs"
with tempfile.TemporaryDirectory(dir="/private/tmp", prefix="vrmin-") as tmp:
    sock = Path(tmp)
    dxmt = str(gfx / "dxmt-native.framework/Versions/A/dxmt-native")
    env = dict(os.environ, NPT_BACKEND="dxmt", RENDER_SERVER_EXEC_PATH=str(gfx / "libexec/virgl_render_server"),
               NPT_D3D11_LIBRARY_PATH=dxmt, NPT_DXGI_LIBRARY_PATH=dxmt, NPT_D3D12_LIBRARY_PATH=dxmt)
    log = open(v.BASE / "servidor.log", "wb")
    wsd = sp.Popen([v.ENGINE / "engine/wsd", "--dir", sock], stdout=log, stderr=log)
    virgl = sp.Popen([gfx / "bin" / v.SERVER[True], "--no-virgl", "--no-fork", "--multi-clients", "--socket-path", sock / "vtest.sock"],
                     env=env, stdout=log, stderr=log)
    for _ in range(100):
        if (sock / "vtest.sock").is_socket():
            break
        time.sleep(.1)
    script = v.STEAMVR_SESSION.split("while [")[0] + "sleep 25; cd /opt/game && wine ./juego_vr.exe; r=$?; for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do wine ./juego_vr.exe pesado 2 || r=$?; wine ./juego_vr.exe entrega 3 || r=$?; done; wineserver -k; exit $r"
    cmd, env = v.guest(["/bin/sh", "-c", script], sock, AQUI, vr=True)
    try:
        game = sp.Popen(cmd, env=env, stdout=sp.PIPE, stderr=sp.STDOUT, text=True, errors="replace")
        taken = 0
        for line in game.stdout:
            print(line, end="", flush=True)
            if ("COLGADO" in line or "not signaled after 1 s" in line) and taken < 4:   # (qué hace cada proceso gráfico en ese momento)
                for n, pid in enumerate(sp.run(["/usr/bin/pgrep", "virgl_"], stdout=sp.PIPE, text=True).stdout.split()):
                    sp.Popen(["/usr/bin/sample", pid, "1", "-file", f"{os.environ.get('VRMIN_FOTOS', '/tmp')}/muestra{taken}_{pid}.txt"], stdout=sp.DEVNULL, stderr=sp.DEVNULL)
                taken += 1
        code = game.wait(timeout=60)
    except sp.TimeoutExpired:
        code = 91
    for p in (virgl, wsd):
        p.terminate()
    log.close()
for name in ("vrserver.txt", "vrcompositor.txt", "vrclient_juego_vr.txt"):
    if (logs / name).is_file():
        print(f"== {name}\n" + "\n".join(l for l in (logs / name).read_text(errors="replace").splitlines() if not any(x in l for x in ("Checking input type", "Unable to add action", "WaitNamedPipe", "CGpuMeasurementRenderer")))[-7000:])
print("== driver\n" + (v.C / "questvrbridge/driver_vrmin.log").read_text(errors="replace")[-4000:] if (v.C / "questvrbridge/driver_vrmin.log").is_file() else "== sin driver")
print("== servidor\n" + (v.BASE / "servidor.log").read_text(errors="replace")[-9000:])
print(f"== resultado: juego {code}, {seen['frames']} cuadros, {seen['good']} con los colores bien")
sys.exit(code or not seen["good"])
