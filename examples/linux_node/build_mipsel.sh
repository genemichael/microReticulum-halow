#!/bin/bash
# Cross-build rns-halow-node for MT7628 OpenWrt routers (Heltec HD01, HT-H7608):
# little-endian MIPS 32r2, musl, soft float, statically linked so it needs nothing
# from the router. Needs zig (brew install zig) and cmake. Run tools/fetch_deps.sh first.
set -euo pipefail
cd "$(dirname "$0")"
TARGET="${TARGET:-mipsel-linux-musleabi}"
CPU="${CPU:-mips32r2}"
OUT=build-mipsel
mkdir -p "$OUT/bin"
printf '#!/bin/sh\nexec zig cc -target %s -mcpu=%s "$@"\n' "$TARGET" "$CPU" > "$OUT/bin/cc"
printf '#!/bin/sh\nexec zig c++ -target %s -mcpu=%s "$@"\n' "$TARGET" "$CPU" > "$OUT/bin/c++"
chmod +x "$OUT/bin/cc" "$OUT/bin/c++"
cmake -S . -B "$OUT" -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=mipsel \
  -DCMAKE_C_COMPILER="$PWD/$OUT/bin/cc" -DCMAKE_CXX_COMPILER="$PWD/$OUT/bin/c++" \
  -DCMAKE_BUILD_TYPE=MinSizeRel -DRNS_STATIC=ON > "$OUT/cmake.log" 2>&1
cmake --build "$OUT" -j8 > "$OUT/build.log" 2>&1 || { tail -30 "$OUT/build.log"; exit 1; }
zig objcopy --strip-all "$OUT/rns-halow-node" "$OUT/rns-halow-node.stripped" 2>/dev/null || cp "$OUT/rns-halow-node" "$OUT/rns-halow-node.stripped"
ls -l "$OUT/rns-halow-node" "$OUT/rns-halow-node.stripped"
shasum -a 256 "$OUT/rns-halow-node.stripped"
