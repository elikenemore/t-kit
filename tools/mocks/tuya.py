"""A pretend "Smart Life" (Tuya) device: an LED fireplace with more flame colors than its app shows. Speaks 3.1, 3.3, 3.4 and 3.5.
Its messages are made and opened by the tinytuya package, so T-Kit is not only checked against itself:
  uv run --with tinytuya tools/mocks/house.py --only tuya --tuya 3.4
The key for "smart tuya add" is KEY, the id is ID. tuya_test.py checks it (and the firmware's half) without any network."""
import hmac, json, select, socket, threading, time
from hashlib import md5, sha256

ID, KEY = "ebmock0123456789abcd", "mockmockmockkey1"
FIRE = {"1": True, "2": "white", "3": 600, "5": "00b403e801f4", "101": "orange", "102": 3, "103": True, "104": 72, "105": "hello"}
SPEC = {"services": [{"properties": [
    {"abilityId": 1, "code": "switch_led", "accessMode": "rw", "typeSpec": {"type": "bool"}},
    {"abilityId": 2, "code": "work_mode", "accessMode": "rw", "typeSpec": {"type": "enum", "range": ["white", "colour", "scene", "music"]}},
    {"abilityId": 3, "code": "bright_value_v2", "accessMode": "rw", "typeSpec": {"type": "value", "min": 10, "max": 1000, "step": 1, "scale": 0, "unit": ""}},
    {"abilityId": 5, "code": "colour_data_v2", "accessMode": "rw", "typeSpec": {"type": "string", "maxlen": 255}},
    {"abilityId": 101, "code": "flame_color", "name": "Flame color", "accessMode": "rw", "typeSpec": {"type": "enum", "range": ["orange", "red", "blue", "purple", "green", "white", "rainbow"]}},
    {"abilityId": 102, "code": "flame_speed", "accessMode": "rw", "typeSpec": {"type": "value", "min": 1, "max": 5, "step": 1, "scale": 0, "unit": ""}},
    {"abilityId": 103, "code": "ember_bed", "accessMode": "rw", "typeSpec": {"type": "bool"}},
    {"abilityId": 104, "code": "temp_current_f", "accessMode": "ro", "typeSpec": {"type": "value", "min": 0, "max": 120, "step": 1, "scale": 0, "unit": "F"}}]}]}


class Fire:
    """One device. talk() gives a function for one connection: bytes in, list of bytes out, None = it hangs up."""
    def __init__(self, version="3.3", key=KEY, dps=None, old=False, say=print):
        import tinytuya
        self.t, self.version, self.key, self.dps, self.old, self.say = tinytuya, version, key.encode(), dict(dps or FIRE), old, say
        self.seq = 1000

    def talk(self):
        t, v = self.t, float(self.version)
        state, buf = {"key": self.key}, b""
        gcm = v >= 3.5

        def send(cmd, text, ret=0, seq=0, head=False):
            text = text.encode() if isinstance(text, str) else text
            if head and v >= 3.2: text = self.version.encode() + b"\0" * 12 + text
            if gcm:
                self.seq += 1
                return t.pack_message(t.TuyaMessage(self.seq, cmd, ret, text, 0, True, t.PREFIX_6699_VALUE, True), hmac_key=state["key"])
            c = t.AESCipher(state["key"])
            if v >= 3.4: text = c.encrypt(text, False)
            elif v >= 3.2:
                h = text[:15] if head else b""
                text = h + c.encrypt(text[len(h):], False) if text else b""
            elif head:
                b = c.encrypt(text)
                text = b"3.1" + md5(b"data=" + b + b"||lpv=3.1||" + self.key).hexdigest()[8:24].encode() + b
            body = (b"" if ret is None else ret.to_bytes(4, "big")) + text
            return t.pack_message(t.TuyaMessage(seq, cmd, 0, body, 0, True, t.PREFIX_55AA_VALUE, None), hmac_key=state["key"] if v >= 3.4 else None)

        def told(dps):
            now = {"t": int(time.time())}
            return json.dumps({"protocol": 4, **now, "data": {"dps": dps}} if v >= 3.4 else {"devId": ID, "dps": dps, **now}, separators=(",", ":"))

        def one(frame):
            m = t.unpack_message(frame, hmac_key=state["key"] if v >= 3.4 else None, no_retcode=True)
            if not m.crc_good: return None  # another key: a real one hangs up
            text = m.payload
            c = t.AESCipher(state["key"])
            if v == 3.4: text = c.decrypt(text, False, decode_text=False)
            if m.cmd == t.SESS_KEY_NEG_START and v >= 3.4:
                state["his"], state["mine"] = text, b"0123456789abcdef"
                return [send(t.SESS_KEY_NEG_RESP, state["mine"] + hmac.new(self.key, text, sha256).digest(), seq=m.seqno)]
            if m.cmd == t.SESS_KEY_NEG_FINISH and v >= 3.4:
                if text != hmac.new(self.key, state["mine"], sha256).digest(): return None
                both, c = bytes(a ^ b for a, b in zip(state["his"], state["mine"])), t.AESCipher(self.key)
                state["key"] = c.encrypt(both, use_base64=False, pad=False, iv=state["his"][:12])[12:28] if gcm else c.encrypt(both, False, pad=False)
                return []
            if v >= 3.4 and state["key"] == self.key: return None  # no hello, no talk
            if text.startswith(self.version.encode()): text = text[19 if v < 3.2 else 15:]
            elif m.cmd in (t.CONTROL, t.CONTROL_NEW) and v >= 3.2: return None
            try:
                if v < 3.2: text = c.decrypt(text, decode_text=False) if m.cmd == t.CONTROL else text
                elif v < 3.4: text = c.decrypt(text, False, decode_text=False)
                j = json.loads(text or b"{}")
            except ValueError:  # what another key leaves
                return [send(m.cmd, "json obj data unvalid", 1, m.seqno)]
            if m.cmd == t.HEART_BEAT: return [send(m.cmd, "", seq=m.seqno)]
            if self.old and m.cmd == t.DP_QUERY: return [send(m.cmd, "json obj data unvalid", 1, m.seqno)]
            if m.cmd in (t.DP_QUERY, t.DP_QUERY_NEW): return [send(m.cmd, told(self.dps), seq=m.seqno)]
            if m.cmd in (t.CONTROL, t.CONTROL_NEW):
                dps = j.get("dps") or j.get("data", {}).get("dps", {})
                if self.old and all(x is None for x in dps.values()):
                    return [send(m.cmd, "", seq=m.seqno), send(t.STATUS, told({k: self.dps[k] for k in dps if k in self.dps}), head=True)]
                self.say("tuya", self.version, json.dumps(dps))
                if not dps or any(k not in self.dps or type(x) is not type(self.dps[k]) for k, x in dps.items()):
                    return [send(m.cmd, "json obj data unvalid" if v < 3.4 else "", 1, m.seqno)]
                self.dps.update(dps)
                return [send(m.cmd, "", seq=m.seqno), send(t.STATUS, told(dps), head=True)]
            return []

        def feed(data):
            nonlocal buf
            buf += data
            out = []
            while len(buf) > 18:
                n = t.parse_header(buf).total_length
                if len(buf) < n: break
                r = one(buf[:n])
                buf = buf[n:]
                if r is None: return None
                out += r
            return out
        return feed

    def serve(self, s, ok=lambda who: True):
        """One connection at a time, as many real ones."""
        s.listen(1)
        while True:
            c, who = s.accept()
            if not ok(who[0]): c.close(); continue
            c.settimeout(20)
            feed = self.talk()
            try:
                while True:
                    data = c.recv(4096)
                    out = feed(data) if data else None
                    if out is None: break
                    for i, m in enumerate(out):  # in pieces: they do not come in one go on a real network either
                        c.sendall(m[:9]); time.sleep(0.02); c.sendall(m[9:])
            except (OSError, ValueError, KeyError, TypeError) as e:  # TypeError: tinytuya about another version's message
                self.say("tuya hangs up", repr(e)[:80])
            c.close()

    def shout(self, ip):
        """What it calls out: (port, message)"""
        t = self.t
        text = json.dumps({"ip": ip, "gwId": ID, "active": 2, "ablilty": 0, "encrypt": True, "productKey": "keymockmockmock1", "version": self.version}, separators=(",", ":")).encode()
        if self.version == "3.1":
            return 6666, t.pack_message(t.TuyaMessage(0, 0x0A, 0, b"\0\0\0\0" + text, 0, True, t.PREFIX_55AA_VALUE, None))
        if self.version == "3.5":
            return 7000, t.pack_message(t.TuyaMessage(0, 0x13, 0, text, 0, True, t.PREFIX_6699_VALUE, True), hmac_key=t.udpkey)
        return 6667, t.pack_message(t.TuyaMessage(0, 0x13, 0, b"\0\0\0\0" + t.AESCipher(t.udpkey).encrypt(text, False), 0, True, t.PREFIX_55AA_VALUE, None))


def tuya(ip, net, say, bad, version="3.3"):
    fire = Fire(version, say=say)
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((ip, 6668))
    threading.Thread(target=fire.serve, args=(s, lambda who: who.startswith(net)), daemon=True).start()
    out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    out.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    out.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    out.bind((ip if version != "3.5" else "", 7000))
    port, text = fire.shout(ip)
    say("tuya", version, "id", ID, "key", KEY)
    while True:
        if select.select([out], [], [], 5)[0]:
            try: data, who = out.recvfrom(2048)
            except OSError: continue
            if not who[0].startswith(net) or who[0] == ip or version != "3.5": continue
            say("tuya was asked where it is by", who)
            out.sendto(text, (who[0], 7000))
        elif version != "3.5":
            out.sendto(text, (net + "255", port))
            if bad:
                for junk in (b"", b"\0\0\x55\xaa" + b"\xff" * 12, text[:-9], text[:20] + b"\0" * 40, b"\0\0\x66\x99" + b"\0" * 60, b"{\"gwId\":\"" + b"A" * 900 + b"\"}"):
                    out.sendto(junk, (net + "255", port))
