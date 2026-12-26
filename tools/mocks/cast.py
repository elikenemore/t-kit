"""A pretend Chromecast: TLS, a length, then six protobuf fields with JSON in the last one."""
import json, socket, struct, threading
from web import NASTY, certificate


def varint(n):
    out = b""
    while n > 127:
        out += bytes([n & 127 | 128]); n >>= 7
    return out + bytes([n])


def frame(source, to, space, text):
    t = lambda f, s: bytes([f << 3 | 2]) + varint(len(s.encode())) + s.encode()
    m = b"\x08\0" + t(2, source) + t(3, to) + t(4, space) + b"\x28\0" + t(6, text)
    return struct.pack(">I", len(m)) + m


def parts(m):
    at, out = 0, {}
    def number():
        nonlocal at
        v = k = 0
        while True:
            b = m[at]; at += 1; v |= (b & 127) << k; k += 7
            if b < 128: return v
    while at < len(m):
        key = number()
        if key & 7 == 0: out[key >> 3] = number()
        else:
            n = number(); out[key >> 3] = m[at:at + n].decode("utf-8", "replace"); at += n
    return out


def start(ip, net, say, bad):
    tls = certificate()

    def one(port, title, evil):
        st = dict(level=0.4, muted=False, playing=True)

        def status(n):
            return json.dumps({"type": "RECEIVER_STATUS", "requestId": n, "status": {"applications": [{"appId": "CC1AD845", "displayName": NASTY if evil else "Music", "statusText": "Blue Lanterns",
                "transportId": "web-1", "sessionId": "s1"}], "volume": {"controlType": "attenuation", "level": st["level"], "muted": st["muted"], "stepInterval": 0.05}}})

        def media(n):
            return json.dumps({"type": "MEDIA_STATUS", "requestId": n, "status": [{"mediaSessionId": 7, "playerState": "PLAYING" if st["playing"] else "PAUSED", "currentTime": 31.5,
                "media": {"duration": 200, "metadata": {"title": "Blue Lanterns", "artist": "The Paper Boats"}}}]})

        def talk(raw):
            try:
                c = tls.wrap_socket(raw, server_side=True)
                f = c.makefile("rb")
                if evil:
                    c.sendall(b"\0\0\0\x05\xff\xff\xff\xff\xff" + b"\0\0\0\x03\x12\xff\x7f" + frame("a", "b", "c", "[" * 3000) + b"\x7f\xff\xff\xff" + b"x" * 2000)
                while True:
                    m = parts(f.read(struct.unpack(">I", f.read(4))[0]))
                    d, space = json.loads(m[6]), m[4]
                    back = lambda text: c.sendall(frame(m[3], m[2], space, text))
                    if d["type"] == "PING": back('{"type":"PONG"}')
                    elif d["type"] == "SET_VOLUME":
                        say(title, m[6]); st.update({k: v for k, v in d["volume"].items()}); back(status(d["requestId"]))
                    elif d["type"] == "GET_STATUS": back(media(d["requestId"]) if space.endswith("media") else status(d["requestId"]))
                    elif d["type"] in ("PLAY", "PAUSE"): say(title, m[6]); st["playing"] = d["type"] == "PLAY"; back(media(d["requestId"]))
            except (OSError, struct.error, ValueError, KeyError, IndexError):
                pass
            raw.close()

        def listen():
            s = socket.create_server((ip, port))
            while True:
                c, who = s.accept()
                if who[0].startswith(net): threading.Thread(target=talk, args=(c,), daemon=True).start()
                else: c.close()
        threading.Thread(target=listen, daemon=True).start()
        return ("_googlecast._tcp", title.replace(" ", "-") + "-1", port, {"id": "mock%d" % port, "fn": NASTY if evil else title, "md": "Google Home Mini", "ca": "199428"})
    return [one(18886, "Bedroom speaker", False)] + ([one(18887, "Bad cast", True)] if bad else [])
