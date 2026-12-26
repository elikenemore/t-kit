"""Talk to a T-Embed running T-Kit over USB.
  uv run --with pyserial,pillow python tk.py [-p PORT] "info" "open radio" "shot radio.png" "wait 1" ...
"wait <s>" pauses, "shot <file.png>" saves the screen (2x size), anything else is sent as a command."""
import atexit, base64, io, json, struct, sys, time
import serial
from serial.tools import list_ports


def find_port():
    for p in list_ports.comports():
        if p.vid == 0x303A:
            return p.device
    sys.exit("No T-Embed found on USB")


class TKit:
    def __init__(self, port=None):
        self.s = serial.Serial()
        self.s.port = port or find_port()
        self.s.baudrate = 115200
        self.s.timeout = 0.2
        self.s.dtr = True   # both on together: no reset
        self.s.rts = True
        self.s.open()
        atexit.register(self.close)
        self.events = []
        self.noise = []
        self.owed = 0       # replies we stopped waiting for
        self.late = []

    def close(self):
        """Lets go of the port without restarting the device: RTS has to drop before DTR."""
        if self.s.is_open:
            self.s.rts = False
            self.s.dtr = False
            self.s.close()

    def line(self, timeout):
        end, buf = time.time() + timeout, b""
        while time.time() < end:
            buf += self.s.readline()
            if buf.endswith(b"\n"):
                return buf.decode("utf-8", "replace").rstrip("\r\n")
        return None

    def send(self, cmd, timeout=6):
        """One command, one reply. A reply that came too late for an earlier command is thrown away here."""
        while self.owed:
            l = self.line(20)
            if l is None:
                break   # it is never coming
            if l[:1] in (">", "#"):
                self.owed -= 1
                self.late.append(l[:200])
            else:
                (self.events if l.startswith("!") else self.noise).append(l)
        self.owed = 0
        self.s.write((cmd + "\n").encode())
        end = time.time() + timeout
        while time.time() < end:
            l = self.line(end - time.time())
            if l is None:
                break
            if l.startswith(">"):
                return json.loads(l[1:], strict=False)
            if l.startswith("#"):
                return l
            (self.events if l.startswith("!") else self.noise).append(l)
        self.owed += 1
        return None

    def picture(self):
        """The screen as (width, height, RGB bytes), or None when part of it got lost on the way."""
        l = self.send("shot", 10)
        if not isinstance(l, str) or not l.startswith("#frame"):
            raise RuntimeError(f"no frame: {l!r}")
        _, w, h, data = (l + " ").split(" ", 3)
        w, h, px = int(w), int(h), bytearray()
        try:
            raw = base64.b64decode(data)
        except ValueError:
            return None
        for i in range(0, len(raw) - 2, 3):
            v = raw[i + 1] << 8 | raw[i + 2]
            r, g, b = v >> 11, (v >> 5) & 63, v & 31
            px += bytes((r * 255 // 31, g * 255 // 63, b * 255 // 31)) * raw[i]
        return (w, h, bytes(px)) if len(px) == w * h * 3 else None

    def shot(self, path):
        from PIL import Image
        for _ in range(4):
            got = self.picture()
            if got:
                break
        else:
            raise RuntimeError("the picture keeps arriving incomplete")
        w, h, px = got
        Image.frombytes("RGB", (w, h), px).resize((w * 2, h * 2), Image.NEAREST).save(path)
        return path


def main():
    a = sys.argv[1:]
    port = None
    if a[:1] == ["-p"]:
        port, a = a[1], a[2:]
    t = TKit(port)
    for c in a:
        if c.startswith("wait "):
            end = time.time() + float(c[5:])
            while time.time() < end:
                l = t.line(end - time.time())
                if l:
                    print("   ", l[:600])
        elif c.startswith("shot "):
            print(c, "->", t.shot(c[5:]))
        else:
            r = t.send(c)
            print(c, "->", json.dumps(r) if not isinstance(r, str) else r[:300])
    for e in t.events[-20:] + t.noise[-20:]:
        print("   ", e[:600])


if __name__ == "__main__":
    main()
