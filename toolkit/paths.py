# Runs before every build: finds the framework's own libraries, and packs the pages of the web folder and the list of makers into the firmware.
import gzip
import os

Import("env")
root = os.path.join(env.PioPlatform().get_package_dir("framework-arduinoespressif32"), "libraries")
env.Append(CPPPATH=[os.path.join(root, d, "src") for d in ("SPI", "Wire", "FS", "LittleFS", "Preferences", "WiFi", "DNSServer", "ESPmDNS", "Update")])

project = env["PROJECT_DIR"]
web = os.path.join(project, "..", "web")


def array(name, data):
    rows = [",".join(map(str, data[i:i + 32])) for i in range(0, len(data), 32)]
    return "static const uint8_t %s[] = {\n%s};\n" % (name, ",\n".join(rows))


def read(name):
    with open(os.path.join(web, name), "rb") as f:
        return f.read()


def packed(name):
    return gzip.compress(read(name).replace(b"\r\n", b"\n"), 9, mtime=0)


text = "// Made by paths.py from the web folder. Do not edit.\n#pragma once\n#include <stdint.h>\n"
text += array("PAGE_GZ", packed("index.html"))
text += array("GUEST_GZ", packed("guest.html"))
if os.path.exists(os.path.join(web, "claude.js")):
    text += "#define HAS_CLAUDE_JS 1\n" + array("CLAUDE_GZ", packed("claude.js"))
text += array("ICON_PNG", read("icon.png")) + array("MANIFEST", read("manifest.webmanifest"))


def write(name, text):
    out = os.path.join(project, "src", name)
    old = open(out).read() if os.path.exists(out) else ""
    if text != old:
        with open(out, "w", newline="\n") as f:
            f.write(text)


write("page.gen.h", text)
with open(os.path.join(project, "..", "tools", "makers.bin"), "rb") as f:
    write("makers.gen.h", "// Made by paths.py from tools/makers.bin: who makes the Wi-Fi part with which address. Do not edit.\n#pragma once\n#include <stdint.h>\n" + array("MAKERS_BIN", f.read()))
