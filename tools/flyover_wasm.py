"""Builds toolkit/src/flyover_core.h as WebAssembly for the phone page and writes it, as text, into web/flyover-core.js.
  ~/.local/bin/uv.exe run --no-project tools/flyover_wasm.py            build it (after every change to the core)
  ~/.local/bin/uv.exe run --no-project tools/flyover_wasm.py --check    build it again and see whether the file still fits the core
The compiler is zig, which uv fetches. Same core and same zig give the same bytes, on every computer."""
import base64, gzip, os, shutil, subprocess, sys, tempfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
CORE, OUT = os.path.join(ROOT, "toolkit", "src", "flyover_core.h"), os.path.join(ROOT, "web", "flyover-core.js")
ZIG = "ziglang==0.17.1"
# Small beats fast here: it is as quick as -O3, and without SIMD old phones can run it too.
FLAGS = "c++ -target wasm32-wasi -mexec-model=reactor -std=c++17 -Oz -fno-exceptions -DFLY_WASM -s w.cpp -o fly.wasm".split()


def build():
    uv = shutil.which("uv") or os.path.expanduser("~/.local/bin/uv" + (".exe" if os.name == "nt" else ""))
    with tempfile.TemporaryDirectory() as d:  # beside each other, so that no path of this computer gets in
        with open(CORE, "rb") as f, open(os.path.join(d, "flyover_core.h"), "wb") as g:
            g.write(f.read().replace(b"\r\n", b"\n"))
        with open(os.path.join(d, "w.cpp"), "w", newline="\n") as f:
            f.write('#include "flyover_core.h"\n')
        r = subprocess.run([uv, "tool", "run", "--from", ZIG, "python-zig", *FLAGS], cwd=d, timeout=300)
        if r.returncode:
            sys.exit("The core did not compile")
        with open(os.path.join(d, "fly.wasm"), "rb") as f:
            return f.read()


wasm = build()
if wasm[:4] != b"\0asm":
    sys.exit("That is not WebAssembly")
text = ("// Flyover's sums for the phone. Made by tools/flyover_wasm.py from toolkit/src/flyover_core.h. Do not edit.\n"
        'window.TKitFlyoverCore="%s"\n' % base64.b64encode(wasm).decode()).encode()
if "--check" in sys.argv:
    old = open(OUT, "rb").read().replace(b"\r\n", b"\n") if os.path.exists(OUT) else b""
    if old != text:
        sys.exit("web/flyover-core.js is not from this core. Run tools/flyover_wasm.py")
    print("web/flyover-core.js fits the core")
else:
    with open(OUT, "wb") as f:
        f.write(text)
    print(f"web/flyover-core.js: {len(wasm)} bytes of WebAssembly, {len(gzip.compress(text, 9))} bytes to send")
