# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial>=3.5", "pillow>=10"]
# ///
"""Goes through every app of a T-Embed running T-Kit over USB and looks for trouble.

  uv run tools/check.py                    every app: open it, all its demo pages, leave it again
  uv run tools/check.py rf wifi            only these apps
  uv run tools/check.py --keys 80          afterwards 80 random knob and button presses in each app where
                                           a random press cannot send, switch or delete anything
  uv run tools/check.py --seed 7 --keys 80 the same presses again
  uv run tools/check.py -p PORT --out DIR  another port, another folder for the pictures (default: shots/check)

Reported as a problem: a restart, a command without an answer, memory that does not come back, a screen that
redraws slowly. The pictures are for a person to look at."""
import argparse, json, pathlib, random, sys, time

sys.path.insert(0, str(pathlib.Path(__file__).parent))
from tk import TKit

ROOT = pathlib.Path(__file__).resolve().parent.parent

# A random press in these could send a code, switch a real device, change settings or power off,
# or lose something the owner saved: the Wi-Fi password, paired computers, stickers, alarms, stations.
HANDS_OFF = {"rf", "ir", "smart", "create", "guests", "extend", "prank", "settings", "battery", "claude", "link",
             "wifi", "knob", "nfc", "clock", "radio", "room", "today"}  # Today opens the others
SPOKEN = {"wifi": "settings wifi"}  # "wifi" by itself is a command of the device, not of the app
CALM = {"battery": 8, "clock": 8, "room": 11}   # these ask for fewer pictures per second on purpose
SLOW = 14                           # below this a screen feels sluggish
LEAK = 6000                         # bytes; Wi-Fi and Bluetooth keep small buffers of their own


class Check:
    def __init__(self, port, out):
        self.t = TKit(port)
        self.out = out
        self.bad = []
        out.mkdir(parents=True, exist_ok=True)

    def problem(self, text):
        self.bad.append(text)
        print("   !!", text, flush=True)

    def send(self, cmd, timeout=8):
        r = self.t.send(cmd, timeout)
        if r is None:
            self.problem(f"no answer to '{cmd}'")
        return r if isinstance(r, dict) else {}

    def info(self):
        return self.send("info")

    def restarted(self, before, name):
        now = self.info()
        if not now or now.get("uptime", 0) < before.get("uptime", 0):
            self.problem(f"{name}: the device restarted ({now.get('reset', 'no reason given')})")
            time.sleep(3)
            return True
        return False

    def leave(self):
        self.send("home")
        time.sleep(.6)

    def app(self, name):
        self.leave()
        before = self.info()
        self.send("open " + name)
        time.sleep(1.2)
        self.t.shot(str(self.out / f"{name}.png"))
        fps = [self.info().get("fps", 0)]
        say = SPOKEN.get(name, name)
        pages = self.t.send(f"{say} demo 1", 8)
        pages = pages.get("pages", 0) if isinstance(pages, dict) and pages.get("ok") else 0
        for n in range(1, pages + 1):
            if n > 1:
                self.send(f"{say} demo {n}")
            time.sleep(.9)
            self.t.shot(str(self.out / f"{name}_{n}.png"))
            fps.append(self.info().get("fps", 0))
        low = self.info().get("stack", 0)
        if self.restarted(before, name):
            return
        self.leave()
        self.compare(name, before, f"{pages} demo pages, fps {min(fps):.0f}-{max(fps):.0f}, stack left {low}")
        if min(fps) < CALM.get(name, SLOW):
            self.problem(f"{name}: slow screen, {min(fps)} fps on page {fps.index(min(fps))}")

    def compare(self, name, before, text):
        """Memory after leaving the app. The first visit may keep some for good, a second one must not."""
        after = self.info()
        lost = before.get("heap", 0) - after.get("heap", 0)
        if lost > LEAK:
            self.send("open " + name)
            time.sleep(1)
            self.leave()
            time.sleep(1.5)
            again = self.info()
            more = after.get("heap", 0) - again.get("heap", 0)
            text += f", second visit lost {more}"
            if more > LEAK / 2:
                self.problem(f"{name}: memory does not come back ({lost}, then {more} bytes)")
        print(f"{name:9} {text}, memory {before.get('heap')} -> {after.get('heap')}, lowest {after.get('heapMin')}",
              flush=True)

    def keys(self, name, count, dice):
        """Random presses, as a child would do it."""
        self.leave()
        before = self.info()
        self.send("open " + name)
        time.sleep(.5)
        done = []
        for _ in range(count):
            k = dice.choices(["turn 1", "turn -1", f"turn {dice.choice([-9, -4, 3, 8])}", "click", "hold", "back"],
                             [28, 18, 12, 26, 5, 11])[0]
            done.append(k)
            r = self.t.send("key " + k, 12)
            if r is None:
                self.problem(f"{name}: stuck after {', '.join(done[-8:])}")
                break
            time.sleep(dice.choice([.02, .05, .1, .3]))
            now = self.info()
            if now.get("uptime", 0) < before.get("uptime", 0):
                self.problem(f"{name}: restarted ({now.get('reset')}) within {', '.join(done[-20:])}")
                time.sleep(3)
                return
            if now.get("app") != name:   # walked out: back in at once, or the next press opens another app
                self.send("open " + name)
        self.leave()
        self.compare(name, before, f"{len(done)} random presses")


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("apps", nargs="*")
    a.add_argument("-p", "--port")
    a.add_argument("--out", type=pathlib.Path, default=ROOT / "shots" / "check")
    a.add_argument("--keys", type=int, default=0)
    a.add_argument("--seed", type=int, default=1)
    a = a.parse_args()

    c = Check(a.port, a.out)
    listed = c.send("apps")
    ids = [x["id"] if isinstance(x, dict) else x for x in listed.get("apps", [])]
    if not ids:
        sys.exit(f"The device did not list its apps: {json.dumps(listed)[:300]}")
    unknown = [n for n in a.apps if n not in ids]
    if unknown:
        sys.exit(f"No such app: {', '.join(unknown)}. There are: {', '.join(ids)}")
    ids = a.apps or ids
    start = c.info()
    print(f"T-Kit {start.get('version')}, {len(ids)} apps, up {start.get('uptime')} s, memory {start.get('heap')}\n")
    for name in ids:
        c.app(name)
    if a.keys:
        print()
        for name in ids:
            if name not in HANDS_OFF:
                c.keys(name, a.keys, random.Random(f"{a.seed} {name}"))
    c.leave()
    for line in c.t.noise[-30:]:
        print("    log:", line[:200])
    print("\n" + ("PROBLEMS\n  " + "\n  ".join(c.bad) if c.bad else "No problems found."))
    print("Pictures:", a.out)
    sys.exit(1 if c.bad else 0)


main()
