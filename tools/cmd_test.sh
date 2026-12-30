#!/bin/sh
# Builds and starts tools/cmd_test.cpp. KEEP=folder keeps what it built, TRIES=300000 sends more broken lines, SEED=2 sends others.
# CXXFLAGS="-fsanitize=address,undefined -fno-sanitize=vptr" ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0 looks at the memory too.
set -e
cd "$(dirname "$0")/.."
T=${KEEP:-$(mktemp -d)}
mkdir -p "$T"
L=toolkit/lib/TFT_eSPI
F="-O1 -g -w -fno-pie ${CXXFLAGS:-} -Itools/screens -Itoolkit/lib/qrcodegen/src -I$L -Itoolkit/src -Itoolkit/lib/lua/src"
gcc $F -c toolkit/lib/qrcodegen/src/qrcodegen.c -o "$T/qr.o"
ls toolkit/lib/lua/src/*.c | F="$F" T="$T" xargs -P 4 -I '{}' sh -c 'gcc $F -c "{}" -o "$T/lua_$(basename "{}" .c).o"'
for f in tools/cmd_test $L/TFT_eSPI toolkit/src/cmd toolkit/src/cable toolkit/src/store toolkit/src/ui toolkit/src/widgets toolkit/src/icons toolkit/src/home toolkit/src/mic toolkit/src/app_today toolkit/src/app_room toolkit/src/app_battery toolkit/src/app_clock toolkit/src/app_settings toolkit/src/app_light toolkit/src/app_sound toolkit/src/app_game toolkit/src/scripts; do
  echo "$f.cpp" "$T/$(basename $f).o"
done | F="$F" xargs -P 4 -L 1 sh -c 'g++ -std=gnu++17 $F -c "$0" -o "$1"'
g++ -no-pie ${CXXFLAGS:-} "$T"/*.o -o "$T/cmd_test"
"$T/cmd_test"
