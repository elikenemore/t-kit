"""Compile one source file with the firmware's own settings, without building or touching the build folder.
  python tools/cc.py src/app_radio.cpp [more files]
Run "pio run -t compiledb" in toolkit once first (and again after adding a file or a library)."""
import json, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "toolkit")
db = json.load(open(os.path.join(here, "compile_commands.json")))
ours = [e for e in db if e["file"].replace("\\", "/").startswith("src/")]


def split(command):
    """Windows rules: a quote groups, \\" is a real quote."""
    parts = re.findall(r'(?:"(?:\\"|[^"])*"|\\"|[^\s"])+', command)
    return [re.sub(r'(\\")|"', lambda m: '"' if m.group(1) else "", p) for p in parts]


def build(name):
    name = "src/" + os.path.basename(name)
    e = next((e for e in ours if e["file"].replace("\\", "/") == name), None)
    if e is None:  # a new file: borrow another one's settings
        e = next(e for e in ours if e["file"].endswith("main.cpp"))
    tmp = tempfile.TemporaryDirectory(prefix="tkcc")
    out = os.path.join(tmp.name, "x.o")
    args = split(e["command"])
    args[args.index("-o") + 1] = out
    args[-1] = name
    args = [a for a in args if a != "-MMD"]
    rsp = out + ".rsp"
    with open(rsp, "w") as f:
        f.write("\n".join('"%s"' % a.replace("\\", "/").replace('"', '\\"') for a in args[1:]))
    r = subprocess.run([args[0], "@" + rsp], cwd=here, capture_output=True, text=True, encoding="utf-8", errors="replace")
    tmp.cleanup()
    return name, r.returncode, r.stderr


with ThreadPoolExecutor(3) as pool:
    bad = 0
    for name, code, err in pool.map(build, sys.argv[1:]):
        bad |= code
        keep = [l for l in err.splitlines() if re.search(r"error|src[\\/].*warning|undefined", l)]
        print(name, "OK" if code == 0 else "FAILED")
        print("\n".join(keep[:40]) if keep else "", end="\n" if keep else "")
sys.exit(1 if bad else 0)
