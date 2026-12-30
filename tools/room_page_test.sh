#!/bin/sh
# Runs tools/room_page_test.mjs in four parts side by side, in a third of the time. DEVICE CHROME [folder for pictures], see there.
# Start it from the folder that has playwright-core.
T=$(mktemp -d)
HERE=$(cd "$(dirname "$0")" && pwd)
n=0
for part in "live old table" "apps" "update" "backup look" "paper math loud"; do
  n=$((n + 1))
  { PART="$part" node "$HERE/room_page_test.mjs" "$@" > "$T/$n" 2>&1; echo $? > "$T/$n.code"; } &
done
wait
cat "$T"/[0-9]
BAD=$(cat "$T"/*.code | grep -vc '^0$')
rm -r "$T"
[ "$BAD" = 0 ] || { echo "$BAD parts FAILED"; exit 1; }
