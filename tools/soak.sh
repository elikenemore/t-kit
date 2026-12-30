#!/bin/sh
# Builds tools/soak.cpp and lets a few made-up lives run at the same time. SEEDS="7 8" picks others, DAYS=400 makes them longer, KEEP=folder keeps what it built.
# CXXFLAGS="-fsanitize=address,undefined -fno-sanitize=vptr" ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0 looks at the memory too.
# Seeds from 101 on look closer at the record of the battery.
# The seeds are chosen: each bug this test has found so far shows with at least one of them when it is put back.
set -e
cd "$(dirname "$0")/.."
T=${KEEP:-$(mktemp -d)}
mkdir -p "$T"
L=toolkit/lib/TFT_eSPI
F="-O2 -g -w -fno-pie -DSOAK ${CXXFLAGS:-} -Itools/screens -Itoolkit/lib/qrcodegen/src -I$L -Itoolkit/src"
gcc $F -c toolkit/lib/qrcodegen/src/qrcodegen.c -o "$T/qr.o"
for f in tools/soak $L/TFT_eSPI toolkit/src/store toolkit/src/ui toolkit/src/widgets toolkit/src/icons toolkit/src/mic toolkit/src/app_room toolkit/src/app_battery toolkit/src/app_clock; do
  echo "$f.cpp" "$T/$(basename $f).o"
done | F="$F" xargs -P 4 -L 1 sh -c 'g++ -std=gnu++17 $F -c "$0" -o "$1"'
g++ -no-pie ${CXXFLAGS:-} "$T"/*.o -o "$T/soak"
echo ${SEEDS:-1 2 3 4 5 6 7 11 101 102 103 104} | tr ' ' '\n' | xargs -P 4 -I '{}' "$T/soak" '{}' ${DAYS:-}
