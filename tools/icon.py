"""Draws the app icon: the ring of lights around the knob. Usage: icon.py out.png [size]"""
import colorsys, math, sys
from PIL import Image, ImageDraw
size = int(sys.argv[2]) if len(sys.argv) > 2 else 192
k = 4
s = size * k
im = Image.new("RGB", (s, s), (10, 12, 18))
d = ImageDraw.Draw(im)
c = s / 2
def disc(x, y, r, col): d.ellipse([x - r, y - r, x + r, y + r], fill=col)
disc(c, c, s * .40, (24, 28, 40))
for i in range(8):
    a = i * math.pi / 4
    r, g, b = colorsys.hsv_to_rgb(i / 8, .75, 1)
    disc(c + math.sin(a) * s * .315, c - math.cos(a) * s * .315, s * .055, (int(r * 255), int(g * 255), int(b * 255)))
disc(c, c, s * .205, (56, 64, 86))
disc(c, c, s * .185, (238, 242, 250))
disc(c + s * .075, c - s * .085, s * .032, (217, 119, 87))
im.resize((size, size), Image.LANCZOS).save(sys.argv[1], optimize=True)
