#!/usr/bin/env bash
# PC check: runs two builds of the WonderSwan core on generated test ROMs and
# compares every frame (picture, sound, full save state). Usage:
#   wsrunner/pctest/run.sh "<patches for A>" "<patches for B>"   (names without .patch)
# e.g. run.sh "fast-memory render timing v30-speed" "fast-memory render timing v30-speed w-catchup"
# ARM=1: build both for ARM Linux and run them with qemu-arm (needed to test the
#   assembly V30 core, wsrunner/core-asm; apt-get install gcc-arm-linux-gnueabihf qemu-user)
# AX=... / BX=...: extra compiler flags for A / B, e.g. AX=-DVCKIT_NO_ASM (A = C core only)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
W="${WORK:-/tmp/vckit-pctest}"; mkdir -p "$W"; cd "$W"
REV=4b01295838ea89e3f1355bbe4cb5cf98aa6108cd
for v in A B; do
  rm -rf $v; git init -q $v; git -C $v fetch -q --depth 1 https://github.com/libretro/beetle-wswan-libretro $REV
  git -C $v checkout -q FETCH_HEAD
  list="$1"; [ $v = B ] && list="$2"
  for p in $list; do git -C $v apply "$HERE/../core-patches/$p.patch"; done
  cp "$HERE/../core-asm/v30fast.S" $v/mednafen/wswan/
  sed -i 's/global: retro_\*;/global: retro_*; vckit_*;/' $v/link.T   # host.c's VCKIT_ASM_OFF needs the opcode tables
  x="${AX:-}"; [ $v = B ] && x="${BX:-}"
  make -C $v platform=unix ${ARM:+CC=arm-linux-gnueabihf-gcc} EXTRA_INCLUDES="$x" -j"$(nproc)" >/dev/null
done
CC=gcc; RUN=""
if [ -n "${ARM:-}" ]; then CC=arm-linux-gnueabihf-gcc; RUN="qemu-arm -L /usr/arm-linux-gnueabihf"; fi
$CC -O2 -I"$HERE/../../runner/source" -o host "$HERE/host.c" -ldl
$CC -shared -fPIC -o fixtime.so "$HERE/fixtime.c"   # the RTC reads the real time: fixed for repeatable runs
[ -d roms ] || python3 "$HERE/gen.py" roms 300 200
rm -rf outA outB; mkdir outA outB
if [ -n "$RUN" ]; then PRE="$RUN -E LD_PRELOAD=$W/fixtime.so"; else export LD_PRELOAD="$W/fixtime.so"; PRE=""; fi
export PRE
ls roms | xargs -P "$(nproc)" -I{} sh -c '$PRE ./host A/mednafen_wswan_libretro.so roms/{} 300 7 > outA/{}.txt 2>&1; $PRE ./host B/mednafen_wswan_libretro.so roms/{} 300 7 > outB/{}.txt 2>&1' || true
echo "ROMs that differ: $(diff -rq outA outB | wc -l) of $(ls roms | wc -l)"
