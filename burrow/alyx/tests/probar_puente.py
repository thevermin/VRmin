#!/usr/bin/env python3
"""The bridge between the game and VRmin Host (puente.cpp), with a game and a VRmin Host made up here:
python3 burrow/alyx/tests/probar_puente.py [compiler]"""
import json
import math
import mmap
from pathlib import Path
import socket
import struct
import subprocess as sp
import sys
import tempfile
import threading
import time

HERE = Path(__file__).resolve().parents[1]
PIXELS = 4096 * 4096 * 8
BLOCK = 88 + PIXELS
HANDS = 64 + BLOCK * 2
W, H = 96, 64   # (both eyes)


def wait(what, test, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = test()
        if value:
            return value
        time.sleep(.005)
    raise SystemExit("no: " + what)


class Host:
    """What GameLink does in mac/renderer/main.swift."""
    def __init__(self):
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.control, self.name, self.haptics, self.frames = None, None, [], []
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            s, _ = self.server.accept()
            threading.Thread(target=self.client, args=(s,), daemon=True).start()

    def client(self, s):
        try:
            self.serve(s)
        except ConnectionResetError:   # (the bridge closed with something still on its way)
            pass

    stats = None

    def serve(self, s):
        file, slot, shm = s.makefile("rb"), 0, None
        s.sendall(b'{"type":"config","eye":512,"fps":60}\n')   # (everybody's settings, before knowing the game)
        while head := file.read(4):
            body = file.read(struct.unpack(">I", head)[0])
            kind = body[0]
            if kind == 9:
                self.name, self.control = body[1:].decode().split("\n")[0], s
                assert body.endswith(b"\nSteamVR")
                s.sendall(b'{"type":"config","eye":1440,"fps":72,"fovk":0.900,"index":0,"pv":1}\n')
            elif kind == 5:
                nonce, slot = struct.unpack(">II", body[1:9])
                with open(body[9:].decode(), "r+b") as f:
                    shm = mmap.mmap(f.fileno(), 0)
                assert len(shm) == 64 + slot * 3
                assert struct.unpack("<II", shm[:8]) == (0x31535256, nonce) and struct.unpack("<II", shm[12:20]) == (3, slot)
                shm[8:12] = struct.pack("<I", nonce)
            elif kind == 6:
                i, pose, rgba, ew, eh = struct.unpack(">BIBHH", body[1:])
                assert struct.unpack("<i", shm[32 + i * 4:36 + i * 4])[0] == 1
                self.frames.append((pose, rgba, ew, eh, bytes(shm[64 + i * slot:64 + i * slot + ew * 2 * eh * 4])))
                shm[32 + i * 4:36 + i * 4] = bytes(4)
            elif kind == 7:
                self.stats = json.loads(body[1:])
            elif kind == 14:
                self.haptics.append(json.loads(body[1:]))


# A loading room made up here: while the file of the game has something, a flat image of what it says
ROOM = """#include <stdint.h>
#include <stdio.h>
#include <string.h>
static char path[999]; static uint32_t n; static int w, h, rooms;
void *alyx_loading_create(const char *s, const char *g, const char *t) { strcpy(path, s); rooms++; return *g && *t ? path : 0; }
void alyx_loading_destroy(void *r) { (void)r; n = 0; rooms--; }
int32_t alyx_loading_resize(void *r, int32_t a, int32_t b) { (void)r; w = a; h = b; return 1; }
uint32_t alyx_loading_frame(void *r, const float *head, const float *t, float ipd, double stamp, double now, uint8_t *out, size_t size, float *at, double *when) {
  (void)r; (void)now; int c = EOF; FILE *f = fopen(path, "r"); if (f) { c = fgetc(f); fclose(f); }
  if (c == EOF) return n = 0;
  if (rooms != 1 || size != (size_t)w * h * 4 || ipd < .05 || t[0] > -1 || !head[15]) return 0;
  memset(out, c, size); memcpy(at, head, 64); *when = stamp; return ++n;
}"""


def pose_line(number, t, x=0.0, trigger=0.0, yaw=0.0, fingers=False):
    q = [0, math.sin(yaw / 2), 0, math.cos(yaw / 2)]
    eye = lambda side: [side * .032, 1.6, 0, 0, 0, 0, 1, -1.2, .9, -1.1, 1.0]
    hand = lambda side: [1, side * .2 + x, 1.1, -.3, *q, side * .2, 1.1, -.35, 0, 0, 0, 1,
                         trigger, .5, .25, -.75, 1, 1, 0, 1, 1, 0, 1, 0]
    xr = [1] + eye(-1) + eye(1) + hand(-1) + hand(1)
    assert len(xr) == 77
    line = {"type": "pose", "id": number, "t": t, "xr": xr}
    if fingers:   # (the right hand, followed without a controller)
        line["hj1"] = [j + i / 10 for j in range(26) for i in range(7)]
    return json.dumps(line, separators=(",", ":")).encode() + b"\n"


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        sp.run([sys.argv[1] if len(sys.argv) > 1 else "c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                HERE / "puente.cpp", "-o", tmp / "puente"], check=True)
        session = tmp / "sesion"
        session.mkdir()
        (tmp / "sala.c").write_text(ROOM)
        sp.run(["cc", "-shared", "-fPIC", tmp / "sala.c", "-o", tmp / "sala.so"], check=True)
        host = Host()
        bridge = sp.Popen([tmp / "puente", tmp / "juego.dat", session], env={
            "VRMIN_GAME_PORT": str(host.port), "VRMIN_FINGERS": str(tmp / "dedos"), "VRMIN_LOADING": str(tmp / "sala.so"), "VRMIN_LOADING_GAME": "juego",
            "VERANTYX_NATIVE_LOADING_FILE": str(tmp / "cargando"), "VERANTYX_NATIVE_STAGE_FILE": str(tmp / "sala")}, stdout=sp.PIPE, text=True)
        try:
            check(tmp, session, host)
        finally:
            bridge.terminate()
            out = bridge.communicate(timeout=5)[0]
            print(out)
        assert bridge.returncode == 0
        assert not list(session.glob("*.bin")), "the frames file stays behind"
        print("bien: puente de Alyx")


def check(tmp, session, host):
    wait("its name", lambda: host.name == "Half-Life Alyx")
    wait("the size of an eye", (session / "pantalla").exists)
    assert (session / "pantalla").read_text() == "1440 1440 72\n"
    assert not (session / "visor").exists()
    with open(tmp / "juego.dat", "r+b") as f:
        game = mmap.mmap(f.fileno(), 0)
    sequence = lambda: struct.unpack("<i", game[20:24])[0]
    host.control.sendall(pose_line(7, 1000.0))
    wait("a pose", lambda: sequence() == 2)
    wait("the headset", (session / "visor").exists)
    # (half a line, and then the rest)
    line = pose_line(8, 1010.0, x=.02, trigger=.5, yaw=.01)
    host.control.sendall(line[:200])
    time.sleep(.05)
    assert sequence() == 2
    host.control.sendall(line[200:])
    wait("a split pose", lambda: sequence() == 4)
    h = game[HANDS:HANDS + 312]
    head = struct.unpack("<16f", h[:64])
    assert head[:3] == (1, 0, 0) and abs(head[13] - 1.6) < 1e-5 and abs(head[12]) < 1e-6
    # A hand turned .01 about y whose palm is at (-.18, 1.1, -.3): the controller's origin, from which the game goes back
    # to the palm with the place the palm has in SteamVR's model of the controller
    left = struct.unpack("<16f", h[64:128])
    place = lambda p: [sum(left[c * 4 + i] * p[c] for c in range(3)) + left[12 + i] for i in range(3)]
    assert all(abs(a - b) < 1e-5 for a, b in zip(place((.007, -.00182941, .1019482)), (-.18, 1.1, -.3))), left
    tilt = math.radians(20.6)   # (and the palm's own forward, back where it was)
    ahead = [left[4 + i] * math.sin(tilt) - left[8 + i] * math.cos(tilt) for i in range(3)]
    assert all(abs(a - b) < 1e-5 for a, b in zip(ahead, (-math.sin(.01), 0, -math.cos(.01)))), ahead
    assert tuple(h[192:196]) == (1, 1, 128, 128)
    right_b, left_b, rx, ry, lx, ly = struct.unpack("<IIffff", h[196:220])
    assert right_b == 1 | 4 | 8 | 32 | 128 and left_b == right_b << 8 and (rx, ry) == (.25, -.75) == (lx, ly)
    speed = struct.unpack("<3f", h[220:232])
    assert abs(speed[0] - 2) < .15, speed   # (2 cm in 10 ms, and a little from turning)
    stamp = struct.unpack("<d", h[244:252])[0]
    assert abs(stamp - time.clock_gettime(time.CLOCK_MONOTONIC)) < 5
    tangents = struct.unpack("<8f", h[252:284])
    assert all(abs(a - b * .9) < 1e-5 for a, b in zip(tangents, (-1.2, .9, -1.1, 1.0) * 2))
    assert tuple(h[284:287]) == (128, 128, 1) and h[311] == 1
    assert abs(struct.unpack("<3f", h[287:299])[1] - 1) < 1e-2, "turn speed"
    assert struct.unpack("<If", game[HANDS + 384:HANDS + 392])[0] == 0x44504956
    assert [round(float(x), 2) for x in (tmp / "vr_verantyx_tangents.txt").read_text().split()] == [-1.08, .81, -.99, .9] * 2

    def draw(number, color, when, width=W):
        i = number & 1
        at = 64 + BLOCK * i
        game[at:at + 4] = bytes(4)
        game[at + 88:at + 88 + width * H * 4] = bytes(color) * (width * H)
        game[at + 4:at + 88] = struct.pack("<III16fd", width, H, 87, *head, when)
        game[at:at + 4] = struct.pack("<I", number)
        game[0:4] = struct.pack("<i", i)
        game[16:20] = struct.pack("<i", 2)
    draw(1, (1, 2, 3, 255), stamp)
    pose, rgba, ew, eh, pixels = wait("a frame", lambda: host.frames and host.frames[-1])
    assert (pose, rgba, ew, eh) == (8, 0, W // 2, H) and pixels == bytes((1, 2, 3, 255)) * (W * H)
    draw(2, (9, 9, 9, 255), stamp + 1)   # (drawn with a pose nobody sent: the Quest couldn't place it)
    time.sleep(.1)
    assert len(host.frames) == 1
    for n in range(3, 40):
        draw(n, (n, 0, 0, 255), stamp)
        wait(f"frame {n}", lambda: host.frames[-1][4][:1] == bytes([n]))
    draw(41, (41, 0, 0, 255), stamp, W * 4)   # (a bigger image: another shared file)
    wait("a bigger frame", lambda: host.frames[-1][2] == W * 2 and host.frames[-1][4][:1] == bytes([41]))
    stats = wait("bridge diagnostics", lambda: host.stats)
    assert stats["runtime"] == "alyx-arm64" and stats["backend"] == "moltenvk"
    assert stats["bridgeCopies"] > 0 and stats["bridgeCopyMs"] >= 0
    assert stats["bridgeBytes"] >= W * H * 4 * stats["bridgeCopies"]
    # The loading room takes the place of the game's image, and gives it back
    assert (session / "carga").exists()
    (tmp / "cargando").write_text("L")
    pose, rgba, ew, eh, pixels = wait("the loading room", lambda: host.frames[-1][4][:1] == b"L" and host.frames[-1])
    assert (pose, rgba, ew, eh) == (8, 0, 1440, 1440) and pixels[-4:] == b"LLLL"
    draw(43, (43, 0, 0, 255), stamp, W * 4)
    time.sleep(.1)
    assert host.frames[-1][4][:1] == b"L"
    (tmp / "cargando").write_text("")
    wait("the game again", lambda: host.frames[-1][4][:1] == bytes([43]))
    # Fingers
    fingers = lambda: struct.unpack("<III14f364f", (tmp / "dedos").read_bytes())
    assert fingers()[1:3] == (0, 0)
    host.control.sendall(pose_line(9, 1020.0, fingers=True))
    f = wait("fingers", lambda: fingers()[2] == 1 and fingers()[0] % 2 == 0 and fingers())
    assert f[1] == 0 and abs(f[-1] - 25.6) < 1e-4 and abs(f[3 + 14 + 182 + 8] - 1.1) < 1e-4, f
    right = struct.unpack("<16f", game[HANDS + 128:HANDS + 192])
    assert all(abs(a - b) < 1e-6 for a, b in zip(f[3 + 7:3 + 10], right[12:15]))
    at = HANDS + 400 + 16
    game[at + 4:at + 16] = struct.pack("<fff", .05, 1.0, .5)
    game[at:at + 4] = struct.pack("<I", 1)
    assert wait("a vibration", lambda: host.haptics) == [{"type": "haptic", "hand": 1, "dur": 50.0, "amp": .5, "freq": 0.0}]
    host.control.shutdown(socket.SHUT_RDWR)   # (VRmin Host restarts)
    host.name = None
    wait("coming back", lambda: host.name)


main()
