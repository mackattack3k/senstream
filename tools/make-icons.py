#!/usr/bin/env python3
"""Draws the app's own icon, a play sign, in the four sizes a package needs (assets/*.png). Needs pillow."""
import os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "assets")
big = Image.new("RGBA", (704, 704))
d = ImageDraw.Draw(big)
for y in range(704):                                     # from violet to blue
    k = y / 703
    d.line([(0, y), (703, y)], fill=(int(150 - 130 * k), int(80 + 70 * k), int(190 + 20 * k), 255))
mask = Image.new("L", big.size)
ImageDraw.Draw(mask).rounded_rectangle((24, 24, 680, 680), 150, fill=255)
big.putalpha(mask)
d.polygon([(265, 200), (520, 352), (265, 504)], fill="white")
for name, size in (("tile_icon", 176), ("icon", 84), ("app_pane", 84), ("mini", 80)):
    inner = round(size * 0.74)                           # the car's own icons leave room around them
    out = Image.new("RGBA", (size, size))
    out.paste(big.resize((inner, inner), Image.LANCZOS), ((size - inner) // 2, (size - inner) // 2))
    out.save(os.path.join(OUT, name + ".png"))
