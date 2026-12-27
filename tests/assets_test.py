#!/usr/bin/env python3
"""The icons in assets/: each leaves room around its art, like the car's own icons do. Reads the PNGs with no library.

    .venv/bin/python tests/assets_test.py"""
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else "  -> %s" % (detail,)))
    fails += not ok


def alpha(path):                                         # the alpha of each pixel, rows of an 8-bit RGBA PNG
    b, at, idat = open(path, "rb").read(), 8, b""
    while at < len(b):
        n, kind = struct.unpack(">I4s", b[at:at + 8])
        if kind == b"IHDR": w, h, depth, colour, _, _, laced = struct.unpack(">IIBBBBB", b[at + 8:at + 21])
        if kind == b"IDAT": idat += b[at + 8:at + 8 + n]
        at += 12 + n
    assert (depth, colour, laced) == (8, 6, 0), "only 8-bit RGBA, not interlaced"
    raw, rows, prev = zlib.decompress(idat), [], bytearray(w * 4)
    for y in range(h):
        f, line = raw[y * (w * 4 + 1)], bytearray(raw[y * (w * 4 + 1) + 1:(y + 1) * (w * 4 + 1)])
        for i in range(len(line)):
            a, up = line[i - 4] if i >= 4 else 0, prev[i]
            c = prev[i - 4] if i >= 4 else 0
            p = a + up - c
            pr = a if abs(p - a) <= abs(p - up) and abs(p - a) <= abs(p - c) else up if abs(p - up) <= abs(p - c) else c
            line[i] = (line[i] + (0, a, up, (a + up) // 2, pr)[f]) & 255
        rows.append(line[3::4]); prev = line
    return w, h, rows


for name, size in (("tile_icon", 176), ("icon", 84), ("app_pane", 84), ("mini", 80)):
    w, h, rows = alpha(os.path.join(HERE, "assets", name + ".png"))
    check("%s is %d by %d" % (name, size, size), (w, h) == (size, size), (w, h))
    seen = [(x, y) for y in range(h) for x in range(w) if rows[y][x] > 8]
    x0, x1, y0, y1 = min(x for x, _ in seen), max(x for x, _ in seen), min(y for _, y in seen), max(y for _, y in seen)
    k = (x1 - x0 + 1) / w
    check("%s: the art takes 65 to 85 percent of the icon" % name, 0.65 <= k <= 0.85 and 0.65 <= (y1 - y0 + 1) / h <= 0.85, k)
    check("%s: the art is in the middle" % name, abs(x0 - (w - 1 - x1)) <= 1 and abs(y0 - (h - 1 - y1)) <= 1, (x0, x1, y0, y1))

sys.exit(1 if fails else 0)
