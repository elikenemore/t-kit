#!/bin/sh
# Builds and starts tools/screens.cpp. KEEP=folder keeps what it built. The pictures land in the folder given (default: shots/screens) as PNG.
set -e
cd "$(dirname "$0")/.."
OUT=$(realpath -m "${1:-shots/screens}")
T=${KEEP:-$(mktemp -d)}
mkdir -p "$OUT" "$T/out"
L=toolkit/lib/TFT_eSPI
F="-O1 -g -w -fno-pie ${CXXFLAGS:-} -Itools/screens -Itoolkit/lib/qrcodegen/src -I$L -Itoolkit/src -Itoolkit/lib/lua/src"
export REPO=$PWD
gcc $F -c toolkit/lib/qrcodegen/src/qrcodegen.c -o "$T/qr.o"
ls toolkit/lib/lua/src/*.c | F="$F" T="$T" xargs -P 4 -I '{}' sh -c 'gcc $F -c "{}" -o "$T/lua_$(basename "{}" .c).o"'
for f in tools/screens $L/TFT_eSPI toolkit/src/cable toolkit/src/store toolkit/src/ui toolkit/src/widgets toolkit/src/icons toolkit/src/home toolkit/src/mic toolkit/src/app_today toolkit/src/app_room toolkit/src/app_battery toolkit/src/app_clock toolkit/src/app_settings toolkit/src/app_light toolkit/src/app_sound toolkit/src/app_game toolkit/src/scripts; do
  echo "$f.cpp" "$T/$(basename $f).o"
done | F="$F" xargs -P 4 -L 1 sh -c 'g++ -std=gnu++17 $F -c "$0" -o "$1"'
g++ -no-pie ${CXXFLAGS:-} "$T"/*.o -o "$T/screens"
RESULT=0
(cd "$T" && ./screens) || RESULT=1  # the pictures are worth a look then too
python3 - "$T/out" "$OUT" <<'P' || cp "$T"/out/*.ppm "$OUT"
import pathlib, sys
from PIL import Image
for f in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm")):
    Image.open(f).save(pathlib.Path(sys.argv[2]) / (f.stem + ".png"), optimize=True)
P
echo "Pictures: $OUT"
exit $RESULT
