"""Keeps a bridge's file with a headset and two hands that move: the right trigger, one second on and one off.
python3 poses.py <file>"""
import math, mmap, struct, sys, time
HANDS = 64 + (88 + 4096 * 4096 * 8) * 2
SIZE = HANDS + 312 + 1024
with open(sys.argv[1], "w+b") as f:
    f.truncate(SIZE)
    m = mmap.mmap(f.fileno(), SIZE)
place = lambda x, y, z: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1]
n, start, seen = 0, time.monotonic(), (0, 0)
while True:
    t = time.monotonic() - start
    h = struct.pack("<48f4BII4f6fd8f3B6fB", *place(0, 1.6, 0), *place(-.2, 1.1, -.3), *place(.2, 1.1 + .1 * math.sin(t), -.3),
                    1, 1, 0, 255 * (int(t) % 2), 0, 0, 0, 0, .25, -.5, *[0] * 6, time.monotonic(), *[-1, 1, -1, 1] * 2, 0, 0, 1, *[0] * 6, 1)
    assert len(h) == 312
    m[20:24] = struct.pack("<i", n + 1); m[HANDS:HANDS + 312] = h; n += 2; m[20:24] = struct.pack("<i", n)
    now = tuple(struct.unpack("<Ifff", m[HANDS + 400 + k * 16:HANDS + 416 + k * 16]) for k in (0, 1))
    if now != seen:
        seen = now; print("poses: haptics", now, flush=True)
    time.sleep(1 / 90)
