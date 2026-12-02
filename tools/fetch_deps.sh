#!/bin/bash
# Fetch microReticulum and its dependencies into deps/ at the versions this project was built with.
set -eu
cd "$(dirname "$0")/.."
mkdir -p deps
get() { # name url ref
	if [ -d "deps/$1/.git" ]; then echo "deps/$1 present"; return; fi
	git clone --quiet "$2" "deps/$1"
	git -C "deps/$1" checkout --quiet "$3"
	echo "deps/$1 at $(git -C deps/$1 rev-parse --short HEAD)"
}
# microReticulum: upstream master at 0.5.1 plus 19 commits (2026-11-10).
RNS_PIN=5dd9af9c0559271c0efba97ed24cf4d8600c90a6
get microReticulum https://github.com/attermann/microReticulum.git $RNS_PIN
get Crypto         https://github.com/attermann/Crypto.git         984dc891330986c302a86c4e312d4f5abcc28359
get microStore     https://github.com/genemichael/microStore.git   cdfddfad501b4c6f19c311c411a303730b77a7bf
get ArduinoJson    https://github.com/bblanchon/ArduinoJson.git    v7.4.3
get MsgPack        https://github.com/hideakitai/MsgPack.git       v0.4.2
get ArxContainer   https://github.com/hideakitai/ArxContainer.git  v0.7.0
get ArxTypeTraits  https://github.com/hideakitai/ArxTypeTraits.git v0.3.2
get DebugLog       https://github.com/hideakitai/DebugLog.git      v0.8.4

# deps/microReticulum from an earlier fetch is left alone by get(). Say so instead of patching the wrong version.
HAVE=$(git -C deps/microReticulum rev-parse HEAD)
if [ "$HAVE" != "$RNS_PIN" ]; then
	echo "deps/microReticulum is at $HAVE, this project now uses $RNS_PIN."
	echo "Remove deps/microReticulum and run this script again. Nothing was patched."
	exit 1
fi

# Local fixes to microReticulum, each a patch file in patches/. Neither is in upstream at the pin above.
#  link-packet-mtu: a packet made for a link was cut to 464 bytes before the link's agreed size was applied,
#    so a resource sent on a link with MTU above 500 (any link over TCP) never completed.
#  bz2-receive: take in a resource the sender compressed (Python does by default). Uses components/urns/libbz2.
#  announce-loop-erase: the announce re-send loop erased the table entry it was standing on when a path
#    request had just been answered for it. Undefined behaviour; it crashed the host build (2026-12-02).
# The earlier jobs-self-wait patch is gone: upstream fixed that hang in 7aae4e6.
for p in microReticulum-link-packet-mtu microReticulum-bz2-receive microReticulum-announce-loop-erase; do
	if git -C deps/microReticulum apply --reverse --check ../../patches/$p.patch 2>/dev/null; then
		echo "patches/$p.patch already applied"
	elif git -C deps/microReticulum apply --check ../../patches/$p.patch 2>/dev/null; then
		git -C deps/microReticulum apply ../../patches/$p.patch
		echo "applied patches/$p.patch"
	else
		echo "patches/$p.patch DOES NOT APPLY. Stop and check by hand."
		exit 1
	fi
done
