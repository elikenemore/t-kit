"""T-Kit's half of the "Smart Life" protocol against tinytuya's, on this computer only:
  uv run --with tinytuya tools/mocks/tuya_test.py
Builds tuya_test.cpp, starts the pretend fireplace of tuya.py on 127.0.0.1 in every version, asks and changes it,
and does the same with tinytuya itself, so the pretend device is known to be right too."""
import os, socket, subprocess, sys, tempfile, threading
import tinytuya, tuya

here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.join(tempfile.mkdtemp(), "tuya_test.exe")
uv = os.environ.get("UV") or "uv"
subprocess.run([uv, "tool", "run", "--from", "ziglang", "python-zig", "c++", "-std=c++17", "-O1", "-g", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                os.path.join(here, "tuya_test.cpp"), "-o", exe, "-lbcrypt", "-lws2_32"], check=True)
bad = 0


def check(what, ok, more=""):
    global bad
    bad += not ok
    print(("ok   " if ok else "BAD  ") + what + ("" if ok else "\n" + str(more)))


def run(*a):
    r = subprocess.run([exe, *map(str, a)], capture_output=True, text=True, timeout=60)
    return r.returncode, (r.stdout + r.stderr[-800:]).strip()


code, text = run()
check("signatures, colors, words, itself, rubbish", code == 0, text)
for version, old in (("3.1", False), ("3.3", False), ("3.3", True), ("3.4", False), ("3.5", False)):
    told = []
    fire = tuya.Fire(version, old=old, say=lambda *w: told.append(w))
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    threading.Thread(target=fire.serve, args=(s,), daemon=True).start()
    port, v = s.getsockname()[1], version.replace(".", "")
    name = version + (" (old way)" if old else "")
    d = tinytuya.OutletDevice(tuya.ID, "127.0.0.1", tuya.KEY, version=float(version), port=port, connection_timeout=3)
    if old: d.set_dpsUsed({"1": None, "101": None})
    st = d.status()
    check(name + " tinytuya reads the pretend one", (st or {}).get("dps", {}).get("1") is True, st)
    if not old:
        d.set_value("102", 4)
        check(name + " tinytuya changes it", fire.dps["102"] == 4, told)
    d.close()
    dps = '{"1":false,"101":"purple"}'
    code, text = run("talk", port, v, tuya.KEY, *(["old"] if old else []), dps)
    check(name + " T-Kit reads and changes it", code == 0 and 'orange' in text and '"101":"purple"' in text and fire.dps["101"] == "purple" and fire.dps["1"] is False, text)
    code, text = run("talk", port, v, tuya.KEY, *(["old"] if old else []), '{"1":"no"}')
    check(name + " a refusal is noticed", code == 0 and text.replace("\r", "").split("\n")[-2].split(" ")[1] == "1", text)
    code, text = run("talk", port, v, "anotherkey123456")
    check(name + " another key is noticed", (code == 1) if version != "3.1" else True, text)
    if not old:
        code, text = run("open", fire.shout("192.0.2.9")[1].hex())
        check(name + " what it calls out", code == 0 and tuya.ID in text and '"version":"%s"' % version in text, text)
print("all right" if not bad else "%d BROKEN" % bad)
sys.exit(bad)
