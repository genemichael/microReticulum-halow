#!/bin/bash
# Make ONE flashable file from the last build: bootloader, partition table and app merged.
# Usage: ./tools/make_image.sh [output.bin]      (default build/rc32-68-halow.bin)
# Write it to a board at address 0:
#   python -m esptool --chip esp32s3 -p PORT -b 460800 write_flash 0x0 build/rc32-68-halow.bin
# A one-file image also covers the settings area, so writing it ERASES the board's saved settings
# and identities: the board starts as new. To keep them, use ./flash.sh instead.
set -eu
cd "$(dirname "$0")/.."
: "${IDF_PATH:=$HOME/esp/esp-idf}"
BOARD="${BOARD:-rc32-68}"
B="build/mesh/$BOARD"
[ -s "$B/mesh.bin" ] && [ -s "$B/flash_args" ] || { echo "no build in $B: run ./build.sh first"; exit 1; }
case "${1:-}" in /*) OUT="$1";; "") OUT="$PWD/build/$BOARD-halow.bin";; *) OUT="$PWD/$1";; esac
source "$IDF_PATH/export.sh" >/dev/null 2>&1
(cd "$B" && python -m esptool --chip esp32s3 merge_bin -o "$OUT" "@flash_args" >/dev/null)
ls -l "$OUT"
shasum -a 256 "$OUT" | cut -d' ' -f1
echo "Write it with: python -m esptool --chip esp32s3 -p PORT -b 460800 write_flash 0x0 $OUT"
