"""The pretend devices that speak UDP: WiZ, Govee, LIFX, and Kasa (which also takes TCP)."""
import json, os, socket, struct, threading, time


def port(ip, number):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", number))
    return s


def hear(s, net, ip):
    while True:
        try:
            data, who = s.recvfrom(2048)
        except OSError:  # Windows reports a closed port of the other side here
            continue
        if who[0].startswith(net) and who[0] != ip:
            yield data, who


def junk(s, who, start=b""):
    for b in (b"", b"\0", start + b"{" * 1200, start + os.urandom(200), start + b'{"method":"getPilot","result":{"mac":{"a":[1]},"dimming":"x","r":-9999999999,"temp":1e99}}', b"\xff" * 36):
        s.sendto(b, who)


def wiz(ip, net, say, bad):
    s, st = port(ip, 38899), dict(state=True, dimming=60, temp=2700)
    for data, who in hear(s, net, ip):
        if bad: junk(s, who)
        try:
            d = json.loads(data)
        except ValueError:
            continue
        m, p = d.get("method"), d.get("params", {})
        if m == "registration": r = {"mac": "0200000000a1", "success": True}
        elif m == "getSystemConfig": r = {"mac": "0200000000a1", "moduleName": "ESP25_SHRGB_01", "fwVersion": "1.33.0"}
        elif m == "getPilot": r = {"mac": "0200000000a1", "rssi": -50, **st}
        elif m == "setPilot":
            say("wiz", data.decode())
            for a, b in (("r", ("temp", "sceneId")), ("temp", ("r", "g", "b", "sceneId")), ("sceneId", ("r", "g", "b", "temp"))):
                if a in p:
                    for k in b: st.pop(k, None)
            st.update(p); r = {"success": True}
        else: continue
        s.sendto(json.dumps({"method": m, "env": "pro", "result": r}).encode(), who)


def govee(ip, net, say, bad):
    scan, cmd = port(ip, 4001), port(ip, 4003)
    scan.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton("239.255.255.250") + socket.inet_aton(ip))
    st = dict(onOff=1, brightness=80, color=dict(r=80, g=120, b=255), colorTemInKelvin=0)
    pack = lambda c, d: json.dumps({"msg": {"cmd": c, "data": d}}).encode()

    def scans():
        for data, who in hear(scan, net, ip):
            if b"scan" in data:
                if bad: junk(scan, (who[0], 4002))
                scan.sendto(pack("scan", dict(ip=ip, device="02:00:00:00:00:00:00:A2", sku="H6076", bleVersionHard="3")), (who[0], 4002))
    threading.Thread(target=scans, daemon=True).start()
    for data, who in hear(cmd, net, ip):
        try:
            m = json.loads(data)["msg"]; v = m["data"]
        except (ValueError, KeyError):
            continue
        if m["cmd"] == "devStatus":
            cmd.sendto(pack("devStatus", st), (who[0], 4002)); continue
        say("govee", data.decode())
        if m["cmd"] == "turn": st["onOff"] = v["value"]
        if m["cmd"] == "brightness": st["brightness"] = v["value"]; st["onOff"] = 1
        if m["cmd"] == "colorwc": st.update(color=v["color"], colorTemInKelvin=v["colorTemInKelvin"])


def lifx(ip, net, say, bad):
    s, c, power = port(ip, 56700), [21845, 65535, 40000, 3500], [65535]
    mac = bytes([0xD0, 0x73, 0xD5, 0, 0, 0xA3])
    for data, who in hear(s, net, ip):
        if bad: junk(s, who, data[:36])
        if len(data) < 36 or struct.unpack("<H", data[:2])[0] != len(data):
            continue
        kind, flags = struct.unpack("<H", data[32:34])[0], data[22]

        def send(k, body):
            s.sendto(struct.pack("<HHI", 36 + len(body), 0x1400, struct.unpack("<I", data[4:8])[0]) + mac + b"\0\0" + b"\0" * 6 + bytes([0, data[23]]) + b"\0" * 8 + struct.pack("<HH", k, 0) + body, who)
        if kind == 2: send(3, struct.pack("<BI", 1, 56700))
        elif kind == 101: send(107, struct.pack("<4HHH", *c, 0, power[0]) + b"Reading lamp".ljust(32, b"\0") + b"\0" * 8)
        elif kind == 117: power[0] = struct.unpack("<H", data[36:38])[0]; say("lifx power", power[0])
        elif kind == 119:
            v = struct.unpack("<BBHHHHIfhBBBBB", data[36:61])
            for i in range(4):
                if v[10 + i]: c[i] = v[2 + i]
            say("lifx colour", c)
        elif kind == 102: c[:] = struct.unpack("<4H", data[37:45]); say("lifx colour", c)
        if flags & 2: send(45, b"")


def scramble(b, key=171):
    out = bytearray()
    for x in b:
        key ^= x; out.append(key)
    return bytes(out)


def clear(b, key=171):
    out = bytearray()
    for x in b:
        out.append(key ^ x); key = x
    return bytes(out)


def kasa(ip, net, say, bad):
    st = dict(alias="Desk dimmer", model="HS220(US)", mac="02:00:00:00:00:A4", deviceId="80A4", relay_state=1, brightness=55, feature="TIM")

    def answer(data):
        try:
            d = json.loads(clear(data))
        except ValueError:
            return b""
        if "set_relay_state" in d.get("system", {}): st["relay_state"] = d["system"]["set_relay_state"]["state"]; say("kasa", d); r = {"system": {"set_relay_state": {"err_code": 0}}}
        elif "smartlife.iot.dimmer" in d: st["brightness"] = d["smartlife.iot.dimmer"]["set_brightness"]["brightness"]; say("kasa", d); r = {"smartlife.iot.dimmer": {"set_brightness": {"err_code": 0}}}
        else: r = {"system": {"get_sysinfo": dict(st, err_code=0)}}
        return scramble(json.dumps(r).encode())

    def tcp():
        t = socket.create_server((ip, 9999))
        while True:
            c, who = t.accept()
            c.settimeout(3)
            try:
                if who[0].startswith(net):
                    n = struct.unpack(">I", c.recv(4))[0]
                    out = answer(c.recv(n))
                    c.sendall((struct.pack(">I", 0xFFFFFFF0) if bad and n % 2 else struct.pack(">I", len(out))) + out)
            except (OSError, struct.error):
                pass
            c.close()
    threading.Thread(target=tcp, daemon=True).start()
    s = port(ip, 9999)
    for data, who in hear(s, net, ip):
        if bad: junk(s, who)
        s.sendto(answer(data), who)
