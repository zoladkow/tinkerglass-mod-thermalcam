#!/usr/bin/env python3
"""Generates assets/icon.rgba, the menu icon (NC01, 104x104, straight alpha): a targeting triangle in the colours of
tinkerglass's logo, with three warm dots. No image libraries: run it, commit the result.

    python3 assets/gen_icon.py [bars|warm|red] [file]
"""
import pathlib
import struct
import sys

N, SS = 104, 8                          # size, samples per pixel along each side
TEAL, BLUE = (0x5f, 0xd4, 0xc4), (0x5a, 0xb4, 0xf0)     # the logo's gradient
AMBER, RED = (0xff, 0xb0, 0x20), (0xff, 0x50, 0x46)     # the view's "locked" and "hottest"
LEFT = [(49.0, 20.0), (49.6, 32.5), (29.6, 63.0), (16.0, 70.0)]
BARS = [LEFT, [(N - x, y) for x, y in LEFT], [(30.8, 68.0), (73.2, 68.0), (82.5, 75.5), (21.5, 75.5)]]
DOTS, R = [(52.0, 44.0), (40.4, 58.6), (63.6, 58.6)], 5.0


def inside(p, x, y):
    s = [(bx - ax) * (y - ay) - (by - ay) * (x - ax) for (ax, ay), (bx, by) in zip(p, p[1:] + p[:1])]
    return all(v >= 0 for v in s) or all(v <= 0 for v in s)


def mix(a, b, t):
    t = min(1.0, max(0.0, t))
    return tuple(p + (q - p) * t for p, q in zip(a, b))


def colour(style, x, y):
    if any((x - cx) ** 2 + (y - cy) ** 2 <= R * R for cx, cy in DOTS):
        return {"bars": TEAL, "warm": mix(AMBER, RED, (y - 39) / 25), "red": RED}[style]
    if any(inside(p, x, y) for p in BARS):
        return RED if style == "red" else mix(TEAL, BLUE, ((x - 16) / 72 + (y - 20) / 56) / 2)
    return None


style = sys.argv[1] if len(sys.argv) > 1 else "warm"
out = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else pathlib.Path(__file__).with_name("icon.rgba")
px = bytearray()
for j in range(N):
    for i in range(N):
        c = [colour(style, i + (a + 0.5) / SS, j + (b + 0.5) / SS) for a in range(SS) for b in range(SS)]
        c = [v for v in c if v]
        px += bytes([round(sum(v[k] for v in c) / len(c)) for k in range(3)] + [round(255 * len(c) / SS**2)]) if c else bytes(4)
out.write_bytes(b"NC01" + struct.pack("<II", N, N) + px)
print(f"wrote {out} ({12 + len(px)} bytes)")
