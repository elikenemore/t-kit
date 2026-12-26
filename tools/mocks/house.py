"""A pretend home for testing the Smart home app without touching a real device.
  python tools/mocks/house.py [--ip 192.168.137.1] [--bad] [--only roku,wled] [--tuya 3.4]
Every pretend device lives at this PC's address on the test hotspot. It answers only that network (first three
numbers of --ip) and joins multicast only there. --bad adds devices that answer broken, slow, huge or hostile things.
What it is told is printed, so a test can compare. Needs openssl on the path for the Hue and Cast ones,
and the tinytuya package for the Smart Life one, see tuya.py."""
import argparse, socket, struct, sys, threading, time
import cast, udp, web

ap = argparse.ArgumentParser()
ap.add_argument("--ip", default="192.168.137.1")
ap.add_argument("--bad", action="store_true")
ap.add_argument("--only", default="")
ap.add_argument("--tuya", default="3.3", choices=("3.1", "3.3", "3.4", "3.5"), help="what the Smart Life device speaks")
a = ap.parse_args()
NET = a.ip.rsplit(".", 1)[0] + "."
started = time.time()


def say(*words):
    print("%6.1f" % (time.time() - started), *words, flush=True)


def group(address, port):
    """A socket that hears one multicast group on the hotspot only."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", port))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(address) + socket.inet_aton(a.ip))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(a.ip))
    return s


def ssdp(devices):
    """devices: (search target, LOCATION, USN, SERVER)"""
    s = group("239.255.255.250", 1900)
    while True:
        try:
            data, who = s.recvfrom(2048)
        except OSError:
            continue
        if not who[0].startswith(NET) or who[0] == a.ip or not data.startswith(b"M-SEARCH"):
            continue
        want = next((l.split(b":", 1)[1].strip().decode("latin1") for l in data.split(b"\r\n") if l.lower().startswith(b"st:")), "")
        say("ssdp", who, want)
        for st, location, usn, server in devices:
            if want in ("ssdp:all", st):
                s.sendto(("HTTP/1.1 200 OK\r\nCache-Control: max-age=3600\r\nST: %s\r\nLocation: %s\r\nUSN: %s\r\nServer: %s\r\n\r\n"
                          % (st, location, usn, server)).encode(), who)


def name(n):
    return b"".join(bytes([len(p)]) + p for p in n) + b"\0"


def record(n, kind, body, ttl=10):
    return name(n) + struct.pack(">HHIH", kind, 1, ttl, len(body)) + body


def mdns(services):
    """services: (type "_wled._tcp", name, port, {txt})"""
    s = group("224.0.0.251", 5353)
    while True:
        try:
            data, who = s.recvfrom(4096)
        except OSError:
            continue
        if not who[0].startswith(NET) or who[0] == a.ip or len(data) < 12 or data[2] & 0x80:
            continue
        asked, at = set(), 12
        try:
            for _ in range(struct.unpack(">H", data[4:6])[0]):
                parts = []
                while data[at]:
                    if data[at] >= 0xC0:
                        to = (data[at] & 0x3F) << 8 | data[at + 1]
                        at += 1
                        while data[to] and data[to] < 0xC0:
                            parts.append(data[to + 1:to + 1 + data[to]]); to += 1 + data[to]
                        break
                    parts.append(data[at + 1:at + 1 + data[at]]); at += 1 + data[at]
                at += 5
                asked.add(b".".join(parts).decode("latin1").lower())
        except IndexError:
            continue
        say("mdns", who, len(asked), "questions")
        for kind, title, port, txt in services:
            full = kind + ".local"
            if full not in asked and "_services._dns-sd._udp.local" not in asked:
                continue
            t = [p.encode() for p in full.split(".")]
            if full not in asked:
                s.sendto(struct.pack(">HHHHHH", struct.unpack(">H", data[:2])[0], 0x8400, 0, 1, 0, 0)
                         + record([b"_services", b"_dns-sd", b"_udp", b"local"], 12, name(t)), who)
                continue
            me, host = [title.encode()[:63]] + t, [b"mock-%d" % port, b"local"]
            facts = b"".join(bytes([len(x)]) + x for x in (("%s=%s" % kv).encode()[:255] for kv in txt.items())) or b"\0"
            s.sendto(struct.pack(">HHHHHH", struct.unpack(">H", data[:2])[0], 0x8400, 0, 1, 0, 3) + record(t, 12, name(me))
                     + record(me, 33, struct.pack(">HHH", 0, 0, port) + name(host)) + record(me, 16, facts)
                     + record(host, 1, socket.inet_aton(a.ip)), who)
        if a.bad:  # a name that points at itself, one cut short, counts that lie
            for junk in (b"\0\0\x84\0\0\0\0\1\0\0\0\0\xc0\x0c\0\x0c\0\1\0\0\0\1\0\2\xc0\x0c", b"\0\0\x84\0\xff\xff\xff\xff\0\0\0\0\x3fabc",
                         b"\0\0\x84\0\0\0\0\1\0\0\0\0\1a\0\0\x21\0\1\0\0\0\1\xff\xff\0\0"):
                s.sendto(junk, who)


home = web.Home(a.ip, NET, say, a.bad)
parts = [p for p in a.only.split(",") if p]
on = lambda n: not parts or n in parts
found, services = [], []
for n in ("roku", "speaker", "sonos", "wled", "shelly", "tasmota", "hue"):
    if on(n):
        f, s = getattr(home, n)()
        found += f; services += s
if on("cast"):
    services += cast.start(a.ip, NET, say, a.bad)
for n in ("wiz", "govee", "lifx", "kasa"):
    if on(n):
        threading.Thread(target=getattr(udp, n), args=(a.ip, NET, say, a.bad), daemon=True).start()
if on("tuya"):
    try:
        import tinytuya, tuya
        threading.Thread(target=tuya.tuya, args=(a.ip, NET, say, a.bad, a.tuya), daemon=True).start()
    except ImportError:
        say("no Smart Life device: start it with  uv run --with tinytuya")
if on("others"):  # things that only announce themselves
    services += [("_ipp._tcp", "Office printer", 631, {"ty": "Inkjet 500"}), ("_airplay._tcp", "Den TV", 7000, {"model": "TV6,2"}),
                 ("_spotify-connect._tcp", "Kitchen", 5555, {}), ("_smb._tcp", "NAS", 445, {})]
    if a.bad:
        found += [("urn:schemas-upnp-org:device:MediaRenderer:1", "http://192.168.1.1:80/steal.xml", "uuid:elsewhere", "x"),
                  ("urn:schemas-upnp-org:device:MediaRenderer:1", "http://%s:99999/" % a.ip, "uuid:badport", "x"),
                  ("urn:schemas-upnp-org:device:MediaRenderer:1", "ftp://[::1", "uuid:" + "A" * 900, "%s%n%x")]
threading.Thread(target=ssdp, args=(found,), daemon=True).start()
threading.Thread(target=mdns, args=(services,), daemon=True).start()
say("home at", a.ip, "with", len(found), "ssdp and", len(services), "mdns names", "and bad ones" if a.bad else "")
try:
    while True:
        time.sleep(1)
except KeyboardInterrupt:
    pass
