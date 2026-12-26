# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5", "pillow>=10"]
# ///
"""Makes the pictures in docs/shots from the made-up demo pages of a T-Embed running T-Kit.

  uv run tools/pictures.py             take everything again from the device, then build demo.gif and social.png
  uv run tools/pictures.py --take rf   only this picture
  uv run tools/pictures.py --build     only build demo.gif and social.png from what was taken before

The scenes are in tools/scenes.json: a name, the commands that bring the screen up, and for the moving demo
how long to film and which keys to press meanwhile. A third part of a key is the command that is sent
instead of the press, for made-up pages that a real press would leave."""
import argparse, colorsys, json, math, pathlib, sys, time
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = ROOT / "docs" / "shots"
FILM = ROOT / "shots" / "film"
W, H = 320, 170


# ---------------------------------------------------------------- taking them
def grab(t):
    """The screen as it is now, at its own size."""
    for _ in range(4):
        got = t.picture()
        if got:
            return Image.frombytes("RGB", got[:2], got[2])
    raise RuntimeError("the picture keeps arriving incomplete")


def take(scenes, port):
    sys.path.insert(0, str(HERE))
    from tk import TKit
    t, last = TKit(port), ""
    for s in scenes:
        t.send("home")
        time.sleep(.4)
        for c in s["do"]:
            if c.startswith("wait "):
                time.sleep(float(c[5:]))
                continue
            r = t.send(c.replace("$id", last), 10)
            if isinstance(r, dict) and "id" in r:
                last = str(r["id"])         # "$id" in a later command: the number this one answered with
            if r is None or isinstance(r, dict) and r.get("ok") is False:
                print(f"   {s['name']}: '{c}' -> {r}")
        time.sleep(s.get("settle", .8))
        still(grab(t)).save(OUT / f"{s['name']}.png", optimize=True)
        print(s["name"], flush=True)
        if not s.get("film"):
            continue
        folder = FILM / s["name"]
        folder.mkdir(parents=True, exist_ok=True)
        for old in folder.glob("*.png"):    # only this tool writes here
            old.unlink()
        keys, start, n = list(s.get("keys", [])), time.time(), 0
        while time.time() - start < s["film"]:
            at = time.time() - start
            while keys and keys[0][0] <= at:
                k = keys.pop(0)
                t.send(k[2] if len(k) > 2 else "key " + k[1])
            grab(t).save(folder / f"{n:03} {int((time.time() - start) * 1000):05}.png")
            n += 1
            time.sleep(max(0, .09 - (time.time() - start - at)))
        print(f"   {n} frames")
    t.send("home")


# ---------------------------------------------------------------- putting them together
def rounded(size, r, scale=4):
    m = Image.new("L", (size[0] * scale, size[1] * scale))
    ImageDraw.Draw(m).rounded_rectangle((0, 0, m.width - 1, m.height - 1), r * scale, fill=255)
    return m.resize(size, Image.LANCZOS)


def still(im):
    """A picture for the README: twice the size, round corners, a thin edge so that it shows on black too."""
    im = im.resize((W * 2, H * 2), Image.NEAREST).convert("RGBA")
    edge = Image.new("RGBA", im.size, (58, 66, 92, 255))
    edge.paste(im.crop((2, 2, im.width - 2, im.height - 2)), (2, 2), rounded((im.width - 4, im.height - 4), 14))
    edge.putalpha(rounded(im.size, 16))
    return edge


BODY = (24, 26, 33)


def lamp(color, level):
    """Brighter and cleaner than the color on the screen, as a light has it."""
    h, l, s = colorsys.rgb_to_hls(*(c / 255 for c in color))
    return tuple(int(c * 255) for c in colorsys.hls_to_rgb(h, min(.68, .30 + .36 * level), min(1, s * 1.15)))


def device(back, s=2):
    """Draws the case without the screen; returns it, where the screen goes and where the knob is."""
    w, h = 968 * s, 420 * s
    im = Image.new("RGB", (w, h), back)
    d = ImageDraw.Draw(im)
    box = (20 * s, 22 * s, w - 20 * s, h - 22 * s)
    d.rounded_rectangle(box, 40 * s, fill=(52, 56, 70))
    d.rounded_rectangle([box[0] + 2 * s, box[1] + 2 * s, box[2] - 2 * s, box[3] - 2 * s], 38 * s, fill=BODY)
    glass = (42 * s, 40 * s, 698 * s, 380 * s)
    d.rounded_rectangle([glass[0] - 8 * s, glass[1] - 8 * s, glass[2] + 8 * s, glass[3] + 8 * s], 22 * s, fill=(9, 10, 14))
    return im, (50 * s, 40 * s), (828 * s, 210 * s)


def framed(screen, color, turn, base, s=2):
    """The device with this picture on its screen, the ring in this color, the knob turned."""
    im, at, (cx, cy) = base[0].copy(), base[1], base[2]
    big = screen.resize((W * 2 * s, H * 2 * s), Image.NEAREST)
    im.paste(big, at, rounded(big.size, 12 * s, 1))
    d = ImageDraw.Draw(im)
    ring = 98 * s
    for i in range(8):      # eight lights around the knob
        a = math.radians(i * 45 + 22.5)
        near = .5 + .5 * math.cos(a - math.radians(turn) * 1.0)
        x, y, r = cx + ring * math.cos(a), cy + ring * math.sin(a), 11 * s
        c = lamp(color, near ** 2)
        for k in range(5, 0, -1):
            f = .10 * (6 - k) / 5
            d.ellipse((x - r - k * 3 * s, y - r - k * 3 * s, x + r + k * 3 * s, y + r + k * 3 * s),
                      fill=tuple(int(BODY[j] + (c[j] - BODY[j]) * f) for j in range(3)))
        d.ellipse((x - r, y - r, x + r, y + r), fill=c)
    r = 74 * s
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(66, 71, 88))
    d.ellipse((cx - r + 3 * s, cy - r + 3 * s, cx + r - 3 * s, cy + r - 3 * s), fill=(37, 40, 51))
    for i in range(36):     # ribs
        a = math.radians(i * 10 + turn)
        d.line((cx + (r - 14 * s) * math.cos(a), cy + (r - 14 * s) * math.sin(a),
                cx + (r - 5 * s) * math.cos(a), cy + (r - 5 * s) * math.sin(a)), fill=(22, 24, 31), width=3 * s)
    r -= 18 * s
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(47, 51, 64))
    a = math.radians(turn - 90)
    x, y = cx + (r - 13 * s) * math.cos(a), cy + (r - 13 * s) * math.sin(a)
    d.ellipse((x - 5 * s, y - 5 * s, x + 5 * s, y + 5 * s), fill=lamp(color, .8))
    return im.resize((im.width // s, im.height // s), Image.LANCZOS)


def film(scenes, back=(10, 12, 18)):
    """demo.gif: the filmed scenes one after another, each pushed in from the right."""
    base, frames, times, turn, last = device(back), [], [], 0.0, None

    def add(screen, color, ms):
        frames.append(framed(screen, color, turn, base))
        times.append(ms)

    for s in scenes:
        color = tuple(int(s["color"][i:i + 2], 16) for i in (1, 3, 5))
        files = sorted((FILM / s["name"]).glob("*.png"))
        if not files:
            print("   not filmed yet:", s["name"])
            continue
        shots = [(int(f.stem.split()[1]), Image.open(f).convert("RGB")) for f in files]
        if last is not None:
            for p in (.3, .62, .85):
                both = Image.new("RGB", (W, H))
                x = int(W * p)
                both.paste(last, (-x, 0))
                both.paste(shots[0][1], (W - x, 0))
                turn += 5
                add(both, color, 60)
        presses = [k for k in s.get("keys", []) if k[1].startswith("turn")]
        for i, (ms, im) in enumerate(shots):
            end = shots[i + 1][0] if i + 1 < len(shots) else ms + 300
            if "each" in s:         # full screens take seconds to fetch: show each one this long instead
                end = ms + s["each"]
            for k in [k for k in presses if k[0] * 1000 <= ms]:
                turn += 18 * int(k[1].split()[1])
                presses.remove(k)
            if frames and i and not ImageChops.difference(im, shots[i - 1][1]).getbbox():
                times[-1] += end - ms       # nothing moved: keep the picture longer
            else:
                add(im, color, end - ms)
        last = shots[-1][1]
    if not frames:
        return
    # one palette for all, so that nothing flickers between the frames
    step = max(1, len(frames) // 24)
    some = frames[::step]
    sheet = Image.new("RGB", (some[0].width, some[0].height * len(some)))
    for i, f in enumerate(some):
        sheet.paste(f, (0, i * f.height))
    colors = sheet.quantize(255, method=Image.Quantize.MEDIANCUT)
    flat = [f.quantize(palette=colors, dither=Image.Dither.NONE) for f in frames]
    times = [max(20, round(t / 10) * 10) for t in times]
    flat[0].save(OUT / "demo.gif", save_all=True, append_images=flat[1:], duration=times, loop=0, optimize=False, disposal=1)
    print(f"demo.gif: {len(frames)} frames, {sum(times) / 1000:.0f} s, {(OUT / 'demo.gif').stat().st_size / 1e6:.1f} MB")


def font(size, bold=True):
    for name in (("segoeuib.ttf", "DejaVuSans-Bold.ttf") if bold else ("segoeui.ttf", "DejaVuSans.ttf")):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default(size)


def social(names):
    """social.png: what other sites show for a link to the project (1280 x 640)."""
    im = Image.new("RGB", (1280, 640), (10, 12, 18))
    d = ImageDraw.Draw(im)
    d.text((64, 150), "T-Kit", font=font(104), fill=(238, 242, 250))
    d.text((68, 292), "Pocket tools for the\nLilyGO T-Embed CC1101", font=font(33, False), fill=(200, 208, 224), spacing=10)
    d.text((68, 410), "Radio, remotes, tags, Bluetooth,\nWi-Fi, music, and apps that\nClaude writes for you", font=font(24, False),
           fill=(150, 160, 182), spacing=9)
    x0, y0, w, h, gap = 566, 34, 340, 181, 14
    for i, n in enumerate(names[:6]):
        p = Image.open(OUT / f"{n}.png").convert("RGBA").resize((w, h), Image.LANCZOS)
        im.paste(p, (x0 + i % 2 * (w + gap), y0 + i // 2 * (h + gap)), p)
    im.save(OUT / "social.png", optimize=True)
    print("social.png")


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--take", nargs="+", metavar="NAME")
    a.add_argument("--build", action="store_true")
    a.add_argument("-p", "--port")
    a = a.parse_args()
    plan = json.loads((HERE / "scenes.json").read_text("utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)
    if not a.build:
        take([s for s in plan["scenes"] if not a.take or s["name"] in a.take], a.port)
    if a.build or not a.take:
        film([s for n in plan["film"] for s in plan["scenes"] if s["name"] == n])
        social(plan["social"])


main()
