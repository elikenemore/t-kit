"""Puts saved screenshots on one sheet: python tools/sheet.py out.png name [name ...] (names without .png, from shots/)"""
import os, sys
from PIL import Image, ImageDraw
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "shots")
names = sys.argv[2:]
ims = [(n, Image.open(os.path.join(D, n + ".png"))) for n in names if os.path.exists(os.path.join(D, n + ".png"))]
w, h, cols = ims[0][1].width, ims[0][1].height + 22, 2 if len(ims) < 5 else 3
out = Image.new("RGB", (cols * (w + 10), -(-len(ims) // cols) * (h + 8)), (60, 60, 70))
d = ImageDraw.Draw(out)
for i, (n, im) in enumerate(ims):
    x, y = i % cols * (w + 10) + 5, i // cols * (h + 8) + 4
    d.text((x, y + 4), n, fill="white"); out.paste(im, (x, y + 20))
out.save(sys.argv[1])
