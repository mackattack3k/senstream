#!/usr/bin/env python3
"""Draws the letters the app uses into one picture, content/font.bin, so that the unit needs no font renderer.

    .venv/bin/python tools/make-font.py <folder with Inter-Medium.ttf and Inter-Bold.ttf>

The file: "FNT1", then as 16-bit numbers the picture's width and height, the count of letters and 0; for each letter, sorted by size and code:
code, size, x, y, w, h, left, top, advance in 1/16; then the picture, a byte a point. Needs pillow."""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "content", "font.bin")
SIZES = ((20, "Medium"), (26, "Medium"), (40, "Bold"), (96, "Bold"))
CODES = [*range(0x20, 0x7F), *range(0xA1, 0x180), *range(0x218, 0x21C), *range(0x391, 0x3CF), *range(0x400, 0x460), *range(0x2010, 0x2027), 0x2039, 0x203A, 0x20AC, 0x2116, 0x2122, 0x2212]
NAME = sorted(set(map(ord, "Senstream")))         # the biggest are only for the app's name
W = 1024
cells, x, y, tall = [], 1, 1, 0
sheet = Image.new("L", (W, 4096))
for k, (size, weight) in enumerate(SIZES):
    font = ImageFont.truetype(os.path.join(sys.argv[1], "Inter-%s.ttf" % weight), size)
    nothing = font.getmask("\uFFFF").getbbox(), font.getlength("\uFFFF")
    for c in NAME if size == 96 else CODES:
        ch = chr(c)
        box = font.getbbox(ch, anchor="ls")
        if (font.getmask(ch).getbbox(), font.getlength(ch)) == nothing and c > 0x7F: continue      # not in the font
        l, t, r, b = box
        w, h = r - l, b - t
        if x + w + 1 > W: x, y, tall = 1, y + tall + 1, 0
        if w and h: ImageDraw.Draw(sheet).text((x - l, y - t), ch, font=font, fill=255, anchor="ls")
        cells.append((c, k, x, y, w, h, l, t + size, round(font.getlength(ch) * 16)))
        x += w + 1; tall = max(tall, h)
H = y + tall + 1
with open(OUT, "wb") as f:
    f.write(b"FNT1" + struct.pack("<4H", W, H, len(cells), 0) + b"".join(struct.pack("<6H2hH", *c) for c in cells) + sheet.crop((0, 0, W, H)).tobytes())
print("%s: %d letters, %dx%d, %d kB" % (OUT, len(cells), W, H, os.path.getsize(OUT) // 1024))
