"""The pretend devices that speak HTTP: Roku, UPnP speaker, Sonos, WLED, Shelly, Tasmota, Hue bridge."""
import json, os, re, socket, ssl, struct, subprocess, tempfile, threading, time, zlib
from html import escape, unescape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlparse

NASTY = 'A"><script>\x01\x1b[2J%s%n\\u0000 \u00c9t\u00e9 \u2019 \U0001F4FA ' + "W" * 300


def certificate():
    """A self-signed one, made fresh each time, as these devices have."""
    d = tempfile.mkdtemp(prefix="mock")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-days", "30", "-subj", "/CN=mock",
                    "-keyout", os.path.join(d, "k"), "-out", os.path.join(d, "c")], check=True, capture_output=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(os.path.join(d, "c"), os.path.join(d, "k"))
    return c


def png(r, g, b):
    """A 120 x 90 app logo: a coloured card with a lighter ball."""
    rows = b"".join(b"\0" + b"".join(bytes((255, 255, 255) if (x - 60) ** 2 + (y - 45) ** 2 < 700 else (r, g, b)) for x in range(120)) for y in range(90))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", 120, 90, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


class Home:
    def __init__(self, ip, net, say, bad):
        self.ip, self.net, self.say, self.bad = ip, net, say, bad

    def serve(self, title, port, answer, tls=None, bad=None):
        """answer(method, path, query, body, headers) gives (status, text or bytes) or None for 404."""
        home = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do(self):
                if not self.client_address[0].startswith(home.net):
                    return
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                u = urlparse(self.path)
                if self.command != "GET" or u.query:
                    home.say(title, self.command, unquote(self.path), body.decode("latin1")[-150:].replace("\r\n", " "))
                    if self.command != "GET" and "Content-Length" not in self.headers:
                        home.say(title, "MISSING Content-Length")
                if bad == "slow":
                    time.sleep(6)
                if bad == "broken":
                    self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\n<root><device><friendlyName>Half a na"); self.close_connection = True; return
                if bad == "huge":
                    self.wfile.write(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n")
                    try:
                        for _ in range(3000):
                            self.wfile.write(b"1000\r\n" + b"<root>" + b"x" * 4090 + b"\r\n")
                    except OSError:
                        home.say(title, "it hung up on the endless answer, good")
                    self.close_connection = True; return
                got = answer(self.command, u.path, parse_qs(u.query), body.decode("utf-8", "replace"), self.headers) or (404, "")
                data = got[1] if isinstance(got[1], bytes) else got[1].encode()
                self.send_response(got[0])
                if len(data) > 3000 and not isinstance(got[1], bytes):  # long texts in pieces, as small servers do
                    self.send_header("Transfer-Encoding", "chunked"); self.end_headers()
                    for i in range(0, len(data), 1000):
                        self.wfile.write(b"%X\r\n" % len(data[i:i + 1000]) + data[i:i + 1000] + b"\r\n")
                    self.wfile.write(b"0\r\n\r\n")
                else:
                    self.send_header("Content-Length", str(len(data))); self.end_headers(); self.wfile.write(data)

            do_GET = do_POST = do_PUT = do

            def log_message(self, *x):
                pass

        s = ThreadingHTTPServer((self.ip, port), Handler)
        s.daemon_threads = True
        s.handle_error = lambda *x: None
        if tls:
            s.socket = tls.wrap_socket(s.socket, server_side=True, do_handshake_on_connect=False)
        threading.Thread(target=s.serve_forever, daemon=True).start()

    # ------------------------------------------------------------ Roku
    def roku(self):
        def one(port, title, blocked=False, bad=None):
            st = dict(on=True, vol=24, mute=False, app=("tvinput.hdmi1", "Game console"), typed="", at=0)
            apps = [("tvinput.hdmi1", "tvin", "Game console"), ("tvinput.dtv", "tvin", "Antenna TV"), ("12", "appl", "Netflix"), ("13", "appl", "Prime Video"),
                    ("837", "appl", "YouTube"), ("2285", "appl", "Hulu"), ("291097", "appl", "Disney Plus"), ("151908", "appl", "The Roku Channel"),
                    ("22297", "appl", "Spotify Music"), ("551012", "appl", "Apple TV"), ("34376", "appl", "ESPN &amp; more")]
            if bad == "evil":
                apps = [(str(i), "appl", escape(NASTY)) for i in range(300)] + [("../../x?y=1", "appl", "Path"), ("", "appl", "Empty")]

            def answer(method, path, q, body, h):
                if path == "/query/device-info":
                    name = escape(NASTY) if bad == "evil" else title
                    return 200, f"""<?xml version="1.0" encoding="UTF-8" ?>\n<device-info>\n<udn>29600000-0000-1000-8000-{port:012d}</udn><serial-number>YN00{port}</serial-number>
<vendor-name>TCL</vendor-name><model-name>43S455</model-name><is-tv>true</is-tv><is-stick>false</is-stick><wifi-mac>02:00:00:00:{port >> 8:02x}:{port & 255:02x}</wifi-mac>
<friendly-device-name>{name} (long)</friendly-device-name><user-device-name>{name}</user-device-name><power-mode>{"PowerOn" if st["on"] else "Ready"}</power-mode>
<supports-find-remote>true</supports-find-remote><supports-audio-volume-control>true</supports-audio-volume-control><ecp-setting-mode>{"limited" if blocked else "enabled"}</ecp-setting-mode></device-info>"""
                if path == "/query/active-app":
                    return 200, f'<?xml version="1.0"?>\n<active-app>\n\t<app id="{st["app"][0]}" type="appl" version="1">{st["app"][1]}</app>\n</active-app>'
                if path == "/query/apps":
                    return 200, "<?xml version='1.0'?>\n<apps>\n" + "".join(f'\t<app id="{i}" type="{t}" version="5.1.98">{n}</app>\n' for i, t, n in apps) + "</apps>"
                if blocked and not path.startswith("/launch"):
                    return 403, "ECP command not allowed in Limited mode."
                if path == "/query/media-player":
                    st["at"] += 1000
                    return 200, f'<?xml version="1.0"?>\n<player error="false" state="play"><plugin bandwidth="1" id="12" name="Netflix"/><position>{st["at"]} ms</position><duration>6000000 ms</duration></player>'
                if path == "/query/audio-device":
                    return 200, f'<?xml version="1.0"?><audio-device><global><muted>{str(st["mute"]).lower()}</muted><volume>{st["vol"]}</volume></global></audio-device>'
                if path.startswith("/query/icon/"):
                    k = zlib.crc32(path.encode())
                    return 200, (b"\x89PNG\r\n\x1a\n" + b"\xff" * 5000 if bad else png(k & 255, k >> 8 & 127, k >> 16 & 255))
                if method != "POST":
                    return 400, ""
                if path.startswith("/keypress/"):
                    k = unquote(path[10:])
                    if k == "VolumeUp": st["vol"] = min(100, st["vol"] + 1)
                    if k == "VolumeDown": st["vol"] = max(0, st["vol"] - 1)
                    if k == "VolumeMute": st["mute"] = not st["mute"]
                    if k == "PowerOff": st["on"] = False
                    if k in ("PowerOn", "Home"): st["on"] = True
                    if k.startswith("Lit_"):
                        st["typed"] += k[4:]
                        self.say(title, "typed so far:", st["typed"])
                    return 200, ""
                if path.startswith("/launch/"):
                    st["app"] = next(((i, n) for i, t, n in apps if i == path[8:]), st["app"])
                    return 200, ""
            self.serve(title, port, answer, bad=bad)
            return ("roku:ecp", f"http://{self.ip}:{port}/", f"uuid:roku:ecp:YN00{port}", "Roku/12.0 UPnP/1.0 Roku/12.0")
        found = [one(8060, "Living room TV"), one(8061, "Bedroom Roku", blocked=True)]
        if self.bad:
            found += [one(8062 + i, "Bad Roku " + b, bad=b) for i, b in enumerate(("broken", "slow", "huge", "evil"))]
        return found, []

    # ------------------------------------------------------------ UPnP and Sonos
    def upnp(self, port, title, sonos=False, bad=None):
        st = dict(vol=30, mute=False, play=True, track=0, at=time.time())
        songs = [("Blue Lanterns", "The Paper Boats"), ("Late Train Home", "Mira Holt"), ("Caf\u00e9 at Noon & Rain", "Los Vecinos")]
        top = "/MediaRenderer/" if sonos else "/ctl/"

        def answer(method, path, q, body, h):
            if path.endswith(".xml"):
                name = escape(NASTY) if bad == "evil" else title
                rc = ("/ctl/" + "../" * 400) if bad == "evil" else top + "RenderingControl/Control"
                return 200, f"""<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device><deviceType>urn:schemas-upnp-org:device:MediaRenderer:1</deviceType>
<friendlyName>{"192.168.137.1 - " + name if sonos else name}</friendlyName><manufacturer>{"Sonos, Inc." if sonos else "Acme"}</manufacturer><modelName>{"Sonos One" if sonos else "AVR 200"}</modelName>
<roomName>{name}</roomName><UDN>uuid:{"RINCON_" if sonos else ""}{port}</UDN><serviceList><service><serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType><controlURL>{top}cm</controlURL></service>
<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType><controlURL>{rc}</controlURL></service>
<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType><controlURL>{top}AVTransport/Control</controlURL></service></serviceList></device></root>"""
            act = re.search(r'#(\w+)"?', h.get("SOAPACTION", ""))
            if not act:
                return 500, ""
            act, arg = act.group(1), lambda n: re.search(f"<{n}>([^<]*)</{n}>", body).group(1)
            out = ""
            if act == "GetVolume": out = f"<CurrentVolume>{'99999999999' if bad else st['vol']}</CurrentVolume>"
            elif act == "SetVolume": st["vol"] = int(arg("DesiredVolume"))
            elif act == "SetRelativeGroupVolume":
                st["vol"] = max(0, min(100, st["vol"] + int(arg("Adjustment")))); out = f"<NewVolume>{st['vol']}</NewVolume>"
            elif act == "GetGroupVolume": out = f"<CurrentVolume>{st['vol']}</CurrentVolume>"
            elif act in ("GetMute", "GetGroupMute"): out = f"<CurrentMute>{int(st['mute'])}</CurrentMute>"
            elif act in ("SetMute", "SetGroupMute"): st["mute"] = arg("DesiredMute") == "1"
            elif act == "GetTransportInfo": out = f"<CurrentTransportState>{'PLAYING' if st['play'] else 'PAUSED_PLAYBACK'}</CurrentTransportState>"
            elif act == "Play": st["play"] = arg("Speed") == "1"
            elif act == "Pause": st["play"] = False
            elif act in ("Next", "Previous"): st["track"] = (st["track"] + (1 if act == "Next" else -1)) % len(songs); st["at"] = time.time()
            elif act == "GetPositionInfo":
                t, who = (NASTY, NASTY) if bad == "evil" else songs[st["track"]]
                didl = f'<DIDL-Lite xmlns:dc="x" xmlns:upnp="y"><item id="-1"><dc:title>{escape(t)}</dc:title><dc:creator>{escape(who)}</dc:creator></item></DIDL-Lite>'
                s = int(time.time() - st["at"]) % 200
                out = f"<Track>1</Track><TrackDuration>0:03:20</TrackDuration><TrackMetaData>{escape(didl)}</TrackMetaData><RelTime>0:{s // 60:02d}:{s % 60:02d}</RelTime>"
            else: return 500, "<errorCode>401</errorCode>"
            return 200, f'<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"><s:Body><u:{act}Response xmlns:u="x">{out}</u:{act}Response></s:Body></s:Envelope>'
        self.serve(title, port, answer, bad=bad)
        out = [("urn:schemas-upnp-org:device:MediaRenderer:1", f"http://{self.ip}:{port}/description.xml", f"uuid:{port}::urn:schemas-upnp-org:device:MediaRenderer:1", "Linux UPnP/1.0")]
        if sonos:
            out = [("urn:schemas-upnp-org:device:ZonePlayer:1", f"http://{self.ip}:{port}/xml/device_description.xml", f"uuid:RINCON_{port}::urn:schemas-upnp-org:device:ZonePlayer:1", "Linux UPnP/1.0 Sonos/80.1")]
        return out

    def speaker(self):
        f = self.upnp(18871, "Den receiver")
        if self.bad:
            for i, b in enumerate(("broken", "slow", "huge", "evil")):
                f += self.upnp(18872 + i, "Bad speaker " + b, bad=b)
        return f, []

    def sonos(self):
        return self.upnp(1400, "Kitchen", sonos=True), []

    # ------------------------------------------------------------ WLED
    def wled(self):
        def one(port, title, bad=None):
            st = {"on": True, "bri": 128, "fx": 0, "col": [255, 120, 0]}
            fx = ["Solid", "Blink", "Breathe", "Wipe", "Wipe Random", "Random Colors", "Sweep", "Dynamic", "Colorloop", "Rainbow", "RSVD", "Scan", "-", "Fireworks", "Ocean", "Candle"]

            def state():
                return {"on": st["on"], "bri": st["bri"], "ps": -1, "seg": [{"id": 0, "fx": st["fx"], "col": [st["col"], [0, 0, 0], [0, 0, 0]]}]}

            def answer(method, path, q, body, h):
                if path == "/json/eff":
                    return 200, json.dumps([NASTY] * 400 if bad else fx)
                if path == "/json/si":
                    if bad: return 200, "[" * 5000 + "]" * 5000
                    return 200, json.dumps({"state": state(), "info": {"name": title, "ver": "16.1.0", "mac": "0200000000%02x" % (port & 255), "leds": {"count": 60}, "fxcount": len(fx)}})
                if path == "/json/state" and method == "GET":
                    return 200, json.dumps(state())
                if path == "/json/state" and method == "POST":
                    d = json.loads(body)
                    if "on" in d: st["on"] = not st["on"] if d["on"] == "t" else bool(d["on"])
                    if "bri" in d: st["bri"] = max(1, min(255, int(d["bri"]))); st["on"] = d.get("on", True) is not False
                    seg = d.get("seg", {}); seg = seg[0] if isinstance(seg, list) else seg
                    if "col" in seg: st["col"] = seg["col"][0]
                    if "fx" in seg: st["fx"] = int(seg["fx"]) % len(fx)
                    return 200, json.dumps(state()) if d.get("v") else '{"success":true}'
            self.serve(title, port, answer)
            return ("_wled._tcp", "wled-" + title.lower().replace(" ", "-"), port, {"mac": "0200000000%02x" % (port & 255)})
        return [], [one(18880, "Desk strip")] + ([one(18881, "Bad strip", bad=True)] if self.bad else [])

    # ------------------------------------------------------------ Shelly and Tasmota
    def shelly(self):
        old, new = dict(on=False), dict(on=True, bri=60)

        def gen1(method, path, q, body, h):
            if path == "/shelly": return 200, '{"type":"SHPLG-S","mac":"020000008882","auth":false,"fw":"1.14"}'
            if path == "/relay/0":
                t = q.get("turn", [""])[0]
                old["on"] = {"on": True, "off": False, "toggle": not old["on"]}.get(t, old["on"])
                return 200, json.dumps({"ison": old["on"]})
            if path == "/status": return 200, json.dumps({"relays": [{"ison": old["on"]}], "meters": [{"power": 41.5 if old["on"] else 0}]})
            if path == "/settings": return 200, '{"name":"Coffee maker"}'

        def gen2(method, path, q, body, h):
            if path == "/shelly": return 200, '{"name":"Hall light","id":"shellyplus1-1","mac":"020000008883","gen":2,"app":"PlusDimmer","auth_en":false}'
            if path == "/rpc/Light.Set":
                if "on" in q: new["on"] = q["on"][0] == "true"
                if "brightness" in q: new["bri"] = int(q["brightness"][0])
                return 200, "{}"
            if path == "/rpc/Shelly.GetStatus": return 200, json.dumps({"ble": {}, "light:0": {"id": 0, "output": new["on"], "brightness": new["bri"], "apower": 7.2}, "wifi": {"rssi": -50}})
            return 404, '{"code":404,"message":"No handler"}'
        self.serve("Coffee maker", 18882, gen1)
        self.serve("Hall light", 18883, gen2)
        return [], [("_http._tcp", "shellyplug-s-1", 18882, {"id": "shellyplug-s-1"}), ("_shelly._tcp", "shellyplus1-1", 18883, {"gen": "2"})]

    def tasmota(self):
        st = dict(on=False, dim=40)

        def answer(method, path, q, body, h):
            if path != "/cm": return None
            c = q.get("cmnd", [""])[0].split(" ")
            if c[0] == "Status": return 200, json.dumps({"Status": {"DeviceName": "Porch lamp", "FriendlyName": ["Porch lamp"], "Power": "1" if st["on"] else "0"}, "StatusNET": {"Mac": "02:00:00:00:88:84"}})
            if c[0] == "Power" and len(c) > 1: st["on"] = {"ON": True, "OFF": False, "1": True, "0": False}.get(c[1].upper(), not st["on"])
            if c[0] == "Dimmer" and len(c) > 1: st["dim"] = int(c[1]); st["on"] = st["dim"] > 0
            return 200, json.dumps({"POWER": "ON" if st["on"] else "OFF", "Dimmer": st["dim"]})
        self.serve("Porch lamp", 18884, answer)
        return [], []

    # ------------------------------------------------------------ Hue bridge: the button counts as pressed 6 s after the first try
    def hue(self):
        rooms = {"r1": ["Living room", "g1", True, 70.0], "r2": ["Bedroom", "g2", False, 30.0], "r3": ["Porch", "g3", True, 100.0]}
        first = []

        def answer(method, path, q, body, h):
            if path == "/api" and method == "POST":
                first.append(time.time())
                if time.time() - first[0] < 6: return 200, '[{"error":{"type":101,"address":"","description":"link button not pressed"}}]'
                return 200, '[{"success":{"username":"mock-key-0123456789abcdefghijklmnopqrst","clientkey":"00"}}]'
            if path == "/api/config" or path == "/api/0/config": return 200, '{"name":"Hue Bridge","bridgeid":"020000FFFE008885","modelid":"BSB002"}'
            if h.get("hue-application-key") != "mock-key-0123456789abcdefghijklmnopqrst": return 403, '{"errors":[{"description":"unauthorized user"}]}'
            if path == "/clip/v2/resource/room":
                return 200, json.dumps({"errors": [], "data": [{"id": r, "metadata": {"name": v[0], "archetype": "x" * 200}, "children": [{"rid": "x" * 36}] * 20,
                                        "services": [{"rid": v[1], "rtype": "grouped_light"}], "type": "room"} for r, v in rooms.items()]})
            if path == "/clip/v2/resource/zone": return 200, '{"errors":[],"data":[]}'
            m = re.match(r"/clip/v2/resource/grouped_light/?(\w*)$", path)
            if m and method == "GET":
                return 200, json.dumps({"errors": [], "data": [{"id": v[1], "on": {"on": v[2]}, "dimming": {"brightness": v[3]}, "type": "grouped_light"} for v in rooms.values() if m.group(1) in ("", v[1])]})
            if m and method == "PUT":
                d, r = json.loads(body), next(v for v in rooms.values() if v[1] == m.group(1))
                if "on" in d: r[2] = d["on"]["on"]
                if "dimming" in d: r[3] = d["dimming"]["brightness"]
                return 200, '{"data":[{"rid":"x"}],"errors":[]}'
        self.serve("Hue Bridge", 18885, answer, tls=certificate())
        return [], [("_hue._tcp", "Hue Bridge - 008885", 18885, {"bridgeid": "020000FFFE008885", "modelid": "BSB002"})]
