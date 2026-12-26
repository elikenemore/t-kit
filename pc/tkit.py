# /// script
# requires-python = ">=3.11"
# dependencies = ["pyserial>=3.5", "websocket-client>=1.8"]
# ///
"""T-Kit on the computer. Connects to the T-Embed by USB, or by Wi-Fi when the cable is out, and
 - shows the control page at http://127.0.0.1:8737/ (only on this computer),
 - passes what you ask the device on to Claude Code, and the answer back (claude_relay.py),
 - lets Claude Code sessions work the device (tkit_mcp.py talks to this program).
Start it with T-Kit.bat, or: uv run --script pc/tkit.py [--port PORT | --wifi] [--no-browser] [--no-claude]"""
import base64, json, os, queue, socket, struct, subprocess, sys, threading, time, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, urlparse
import serial, websocket
from serial.tools import list_ports

HERE = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.join(HERE, "..", "web")
HOME = os.path.join(os.environ.get("LOCALAPPDATA") or os.path.expanduser("~/.local/share"), "T-Kit")
PORT = int(os.environ.get("TKIT_PORT") or 8737)
W, H = 320, 170
NO_WINDOW = 0x08000000 if sys.platform == "win32" else 0


class Config(dict):
    path = os.path.join(HOME, "config.json")

    def __init__(self):
        try:
            with open(self.path, encoding="utf-8") as f:
                super().__init__(json.load(f))
        except (OSError, ValueError):
            super().__init__()

    def put(self, **kw):
        if all(self.get(k) == v for k, v in kw.items()):
            return
        self.update(kw)
        os.makedirs(HOME, exist_ok=True)
        with open(self.path + ".new", "w", encoding="utf-8") as f:
            json.dump(self, f, indent=1)
        os.replace(self.path + ".new", self.path)


class Usb:
    name = "usb"

    def __init__(self, port):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout, s.write_timeout = port, 115200, 0.2, 3
        s.dtr = s.rts = False  # left off, so closing this program does not restart the device
        s.open()
        self.s, self.where, self.buf = s, port, b""

    def read(self):
        """The messages that came in: ('>', text), ('!', text) or ('#', head, bytes)."""
        self.buf += self.s.read(max(1, self.s.in_waiting))
        *lines, self.buf = self.buf.split(b"\n")
        for l in lines:
            l = l.strip(b"\r")
            if l[:1] == b"#":
                head, _, b64 = l[1:].rpartition(b" ")
                try:
                    yield "#", head.decode(), base64.b64decode(b64)
                except ValueError:
                    yield "#", "broken", b""
            elif l[:1] in (b">", b"!"):
                yield chr(l[0]), l[1:].decode("utf-8", "replace")

    def write(self, line):
        self.s.write(line.encode() + b"\n")

    def close(self):
        self.s.close()


class Wifi:
    name = "wifi"

    def __init__(self, host, code):
        self.s = websocket.create_connection(f"ws://{host}/ws", timeout=4)
        self.where = host
        self.s.send("hello " + code)
        if '"ok":true' not in self.s.recv():
            self.s.close()
            raise PermissionError("wrong code")
        self.s.settimeout(20)

    def read(self):
        kind, m = self.s.recv_data()
        if kind == websocket.ABNF.OPCODE_CLOSE:
            raise ConnectionError("closed")
        if kind == websocket.ABNF.OPCODE_BINARY:
            head, _, data = m.partition(b"\n")
            yield "#", head.decode().lstrip("#"), data
        elif m[:1] in (b">", b"!"):
            yield chr(m[0]), m[1:].decode("utf-8", "replace")

    def write(self, line):
        self.s.send(line)

    def close(self):
        self.s.close()


class Link:
    """Owns the connection. One thread reads, everyone else goes through command()."""

    def __init__(self, config, port=None):
        self.config, self.want, self.t = config, port, None
        self.lock, self.answers = threading.Lock(), queue.Queue()
        self.owed = 0  # answers we stopped waiting for
        self.booted, self.held = False, 0
        self.screen, self.frame_no, self.looks, self.viewer = bytearray(W * H * 2), 0, 0, 0.0
        self.info, self.events, self.event_no = None, [], 0
        self.problem = "Looking for the T-Embed..."
        self.changed = threading.Condition()
        self.listeners = []

    def start(self):
        threading.Thread(target=self.read_loop, daemon=True).start()
        threading.Thread(target=self.poll_loop, daemon=True).start()

    # ---- connecting
    def usb_port(self):
        if self.want == "wifi":  # leaves the USB port to other programs
            return None
        return self.want or next((p.device for p in list_ports.comports() if p.vid == 0x303A), None)

    def open(self):
        if time.time() < self.held:
            self.problem = "Paused while new firmware is written"
            return False
        port = self.usb_port()
        if port:
            try:
                self.t = Usb(port)
                return True
            except (serial.SerialException, OSError):
                self.problem = f"{port} is in use by another program"
        else:
            self.problem = "Plug the T-Embed in with USB"
        if self.config.get("host") and self.config.get("code"):
            for host in dict.fromkeys((self.config["host"], "tkit.local")):
                try:
                    self.t = Wifi(host, self.config["code"])
                    return True
                except PermissionError:
                    self.problem = "The access code changed. Connect the USB cable once"
                    return False
                except (OSError, websocket.WebSocketException):
                    pass
            if not port:
                self.problem = "Not found on Wi-Fi. Is the T-Embed on? You can also plug it in with USB"
        return False

    def drop(self):
        t, self.t, self.info, self.owed = self.t, None, None, 0
        self.problem = "Looking for the T-Embed..."
        self.answers.put(None)
        try:
            t and t.close()
        except Exception:
            pass

    def hold(self, seconds):
        """Lets go of the port, so that another program can write firmware."""
        self.held = time.time() + seconds
        with self.lock:
            self.drop()

    def read_loop(self):
        while True:
            t = self.t
            if not t:
                if not self.open():
                    time.sleep(1.5)
                continue
            try:
                for m in t.read():
                    self.got(*m)
            except websocket.WebSocketTimeoutException:
                pass
            except Exception:
                if self.t is t:
                    self.drop()
                    time.sleep(0.5)

    def got(self, kind, text, data=None):
        if kind == ">":
            self.answers.put(("", text))
        elif kind == "#":
            self.answers.put((text, data))
        else:
            try:
                e = json.loads(text)
            except ValueError:
                return
            if e.get("event") == "boot":  # it restarted, so whatever we were waiting for is not coming
                self.owed, self.booted = 0, True
                self.answers.put(None)
                return
            with self.changed:
                self.event_no += 1
                e["no"], e["at"] = self.event_no, round(time.time(), 1)
                self.events = self.events[-299:] + [e]
                self.changed.notify_all()
            for f in self.listeners:
                f(e)

    # ---- asking
    def command(self, line, timeout=8):
        """Sends one line. Gives ('', json text) or (head, bytes), or None if nothing came."""
        with self.lock:
            if not self.t:
                return None
            try:
                while self.owed > 0:  # a late answer must not be taken for this one's
                    if self.answers.get(timeout=4):
                        self.owed -= 1
            except queue.Empty:
                self.owed = 0
            while not self.answers.empty():
                self.answers.get_nowait()
            try:
                self.t.write(line)
                return self.answers.get(timeout=timeout)
            except queue.Empty:
                self.owed += 1
                return None
            except Exception:
                self.drop()
                return None

    def ask(self, line, timeout=8):
        r = self.command(line, timeout)
        if r is None:
            return {"error": "The T-Embed did not answer" if self.t else self.problem}
        try:
            return {"error": "That answer is not text"} if r[0] else json.loads(r[1])
        except ValueError:
            return {"error": "Unexpected answer"}

    # ---- keeping up with it
    def poll_loop(self):
        next_info, clock_set, last, fresh = 0, None, None, True
        while True:
            watching = time.time() - self.viewer < 4
            time.sleep(0.03 if watching else 0.1)
            t = self.t
            if not t:
                continue
            if t is not last or self.booted:
                self.booted, next_info, clock_set, last = False, 0, None, t
                fresh = True
            now = time.time()
            if now >= next_info:
                r = self.ask("info", 3)
                if "version" in r:
                    boot = round(now - r["uptime"])
                    if clock_set is None or abs(boot - clock_set) > 5:  # new or restarted: hand it the time
                        self.ask(f"time {int(time.time())}")
                        clock_set = boot
                    self.info = r
                    if t.name == "usb":
                        self.remember(r)
                elif self.t:
                    self.info, self.problem = None, "Connected, but T-Kit is not answering"
                next_info = now + 3
            if self.info and watching:
                r = self.command("shot" if fresh else "shotd", 4)
                if r and r[0]:
                    fresh = not self.paint(*r)

    def remember(self, info):
        """Over USB it tells its Wi-Fi address and code, so that it is found later without the cable."""
        if info.get("url") and info["url"] != self.config.get("url"):
            s = self.ask("link status")
            if s.get("mode") == "home" and s.get("address"):
                self.config.put(url=info["url"], host=s["address"].removeprefix("http://").strip("/"), code=s["code"])

    def paint(self, head, data):
        """Pictures come as (count, two color bytes). Count 0 skips that many pixels that did not change."""
        kind = head.split(" ")[0]
        if kind == "same":
            with self.changed:
                self.looks += 1
                self.changed.notify_all()
            return True
        if kind not in ("frame", "patch"):
            return False
        with self.changed:
            at, px = 0, self.screen
            for i in range(0, len(data) - 2, 3):
                n = data[i]
                if n:
                    px[at:at + n * 2] = data[i + 1:i + 3] * n
                    at += n * 2
                else:
                    at += (data[i + 1] << 8 | data[i + 2]) * 2
            if at != W * H * 2:
                self.screen = bytearray(W * H * 2)
                return False
            self.frame_no += 1
            self.looks += 1
            self.changed.notify_all()
        return True


def wav(rate, pcm):
    peak = max(1, max((abs(v) for v in struct.unpack(f"<{len(pcm) // 2}h", pcm)), default=1))
    if peak < 26000:  # bring quiet recordings up
        k = min(26000 / peak, 12)
        pcm = struct.pack(f"<{len(pcm) // 2}h", *(int(v * k) for v in struct.unpack(f"<{len(pcm) // 2}h", pcm)))
    return b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(pcm)) + pcm


# ---------------------------------------------------------------- this computer's own Wi-Fi
def netsh(*a):
    r = subprocess.run(["netsh", "wlan", *a], capture_output=True, creationflags=NO_WINDOW)
    return r.stdout.decode("utf-8", "replace").splitlines()


def known_networks(link):
    """Networks near the T-Embed that this computer has a password for, strongest first."""
    if sys.platform != "win32":
        return []
    mine = {l.split(":", 1)[1].strip() for l in netsh("show", "profiles") if " : " in l}
    near = link.ask("wifi list").get("networks") or []
    return [n["ssid"] for n in sorted(near, key=lambda n: -n.get("rssi", -100)) if n.get("ssid") in mine]


def share_network(link, ssid):
    if ssid not in known_networks(link):
        return {"error": "This computer has no password for that network"}
    out = netsh("show", "profile", f"name={ssid}", "key=clear")
    key = next((l.split(":", 1)[1].strip() for l in out if "Key Content" in l), "")
    return link.ask(f"wifi {ssid}\t{key}")


# ---------------------------------------------------------------- the page
class Handler(BaseHTTPRequestHandler):
    link = relay = None
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, body, kind="application/json", code=200, **extra):
        if not isinstance(body, (bytes, bytearray)):
            body = (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in extra.items():
            self.send_header(k.replace("_", "-"), str(v))
        self.end_headers()
        self.wfile.write(body)

    def local(self):
        """Only our own page may talk to us, not other web sites open in the browser."""
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0]
        return host in ("127.0.0.1", "localhost")

    def do_GET(self):
        if not self.local():
            return self.reply({"error": "no"}, code=403)
        u, l = urlparse(self.path), self.link
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path == "/":
            with open(os.path.join(WEB, "index.html"), encoding="utf-8") as f:
                return self.reply(f.read().replace("<head>", "<head><script>window.TKIT_PC=1</script>", 1), "text/html; charset=utf-8")
        if u.path == "/icon.png":
            with open(os.path.join(WEB, "icon.png"), "rb") as f:
                return self.reply(f.read(), "image/png")
        if u.path in ("/claude.js", "/flyover.js", "/flyover-core.js"):
            with open(os.path.join(WEB, u.path[1:]), encoding="utf-8") as f:
                return self.reply(f.read(), "text/javascript; charset=utf-8")
        if u.path == "/frame":  # 320x170, two bytes a pixel, high byte first. no=<number you have> waits up to 2 s for another, now=1 looks at the device once more
            l.viewer = time.time()
            have = int(q.get("no", -1))
            with l.changed:
                looks = l.looks + 2 if "now" in q else 0  # one look may have been on its way already
                l.changed.wait_for(lambda: l.frame_no > 0 and l.frame_no != have and l.looks >= looks, 3 if looks else 2)
                no, px = l.frame_no, b"" if l.frame_no in (0, have) else bytes(l.screen)
            return self.reply(px, "application/octet-stream", X_No=no)
        if u.path == "/state":  # wait=<s> waits for an event after number `since`
            since, wait = int(q.get("since", 0)), min(float(q.get("wait", 0)), 60)
            with l.changed:
                if wait:
                    l.changed.wait_for(lambda: l.event_no > since, wait)
                new = [e for e in l.events if e["no"] > since]
            t = l.t
            return self.reply({"info": l.info, "problem": None if l.info else l.problem, "via": t.name if t else None, "where": t.where if t else None,
                               "last": l.event_no, "events": new, "claude": self.relay.state() if self.relay else {"on": False, "problem": "Switched off"}})
        if u.path == "/networks":
            return self.reply({"networks": known_networks(l)})
        if u.path == "/recording.wav":
            r = l.command("sound wav", 40)
            if not r or not r[0].startswith("pcm"):
                return self.reply({"error": "Make a recording first, and leave the recorder open"}, code=404)
            _, rate, n = r[0].split(" ")
            if len(r[1]) != int(n) * 2:
                return self.reply({"error": "The recording came cut short, try again"}, code=500)
            return self.reply(wav(int(rate), r[1]), "audio/wav", Content_Disposition=f'attachment; filename="t-embed {time.strftime("%Y-%m-%d %H.%M.%S")}.wav"')
        self.reply({"error": "not found"}, code=404)

    def do_POST(self):
        body = self.rfile.read(min(int(self.headers.get("Content-Length") or 0), 200000))
        if not self.local() or self.headers.get("X-TKit") != "1":  # other sites cannot send this header
            return self.reply({"error": "no"}, code=403)
        try:
            q = json.loads(body or b"{}")
            assert isinstance(q, dict)
        except (ValueError, AssertionError):
            return self.reply({"error": "bad request"}, code=400)
        path = urlparse(self.path).path
        if path == "/release":
            self.link.hold(min(int(q.get("seconds", 120)), 600))
            return self.reply({"ok": True})
        if path == "/resume":
            self.link.held = 0
            return self.reply({"ok": True})
        if path == "/network":
            return self.reply(share_network(self.link, str(q.get("ssid", ""))))
        if path == "/claude":
            return self.reply(self.relay.set(q) if self.relay else {"error": "Started with --no-claude"})
        if path != "/":
            return self.reply({"error": "not found"}, code=404)
        r = None
        for c in q.get("cmds") or []:  # one after another, stops at the first that goes wrong
            if not isinstance(c, str) or "\n" in c or "\r" in c or len(c.encode()) > 3990:
                return self.reply({"error": "That is too long, or has line breaks"}, code=400)
            r = self.link.command(c, float(q.get("wait", 8)))
            if r is None:
                return self.reply({"error": "The T-Embed did not answer" if self.link.t else self.link.problem})
            if not r[0] and '"error"' in r[1][:12]:
                break
        if r is None:
            return self.reply({"error": "bad request"}, code=400)
        if r[0]:
            return self.reply(r[1], "application/octet-stream", X_Head=quote(r[0]))
        self.reply(r[1])


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], ConnectionError):  # a page that was closed or reloaded is nothing to report
            super().handle_error(request, client_address)


def running():
    with socket.socket() as t:
        t.settimeout(0.5)
        return t.connect_ex(("127.0.0.1", PORT)) == 0


def main():
    a = sys.argv[1:]
    url = f"http://127.0.0.1:{PORT}/"
    if running():
        print("T-Kit is already running.")
        if "--no-browser" not in a:
            webbrowser.open(url)
        return
    config = Config()
    link = Handler.link = Link(config, "wifi" if "--wifi" in a else a[a.index("--port") + 1] if "--port" in a else None)
    if "--no-claude" not in a:
        from claude_relay import Relay
        Handler.relay = Relay(link, config, HOME)
    srv = Server(("127.0.0.1", PORT), Handler)
    link.start()
    print(f"T-Kit is running at {url}\nKeep this window open: it connects the T-Embed with Claude. Close it to stop.")
    if "--no-browser" not in a:
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if Handler.relay:
            Handler.relay.close()


if __name__ == "__main__":
    main()
