#!/usr/bin/env bash
# Flash the built firmware. "flash.sh full" also writes the bootloader and partition table.
cd "$(dirname "$0")/../toolkit" || exit 1
B=.pio/build/tkit; P=${PORT:-COM3}
A=(0x10000 $B/firmware.bin)
[ "$1" = full ] && A=(0x0 $B/bootloader.bin 0x8000 $B/partitions.bin 0xe000 "$HOME/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin" 0x10000 $B/firmware.bin)
"$HOME/.local/bin/uv.exe" tool run --python 3.12 esptool --port $P --baud 921600 write-flash "${A[@]}" 2>&1 | grep -vE 'Writing at|^$' | tail -12
