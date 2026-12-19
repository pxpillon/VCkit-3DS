#!/usr/bin/env bash
# V30 lockstep test (see lockstep.c): the C core and VCkit's assembly core on the
# same random programs, compared after every short run. Needs an ARM Linux
# compiler and qemu-user (apt-get install gcc-arm-linux-gnueabihf qemu-user).
# Usage: wsrunner/pctest/cpu/run.sh [first seed] [seeds] [runs per seed]
#   CORE=<dir>  use an already patched core tree instead of making one
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
W="${WORK:-/tmp/vckit-cputest}"; mkdir -p "$W"
REV=4b01295838ea89e3f1355bbe4cb5cf98aa6108cd
if [ -z "${CORE:-}" ]; then
  CORE="$W/core"
  if [ ! -d "$CORE" ]; then
    git init -q "$CORE"; git -C "$CORE" fetch -q --depth 1 https://github.com/libretro/beetle-wswan-libretro $REV
  fi
  git -C "$CORE" checkout -q -f FETCH_HEAD 2>/dev/null || git -C "$CORE" checkout -q -f $REV
  git -C "$CORE" clean -fdq
  for p in "$HERE"/../../core-patches/*.patch; do git -C "$CORE" apply "$p"; done
fi
CC=arm-linux-gnueabihf-gcc
FL="-marm -O2 -I$CORE -I$CORE/mednafen -I$CORE/libretro-common/include -DINLINE=inline -D__LIBRETRO__ -w"
$CC $FL -c "$CORE/mednafen/wswan/v30mz.c" -o "$W/v30mz.o"
$CC -marm -c "$HERE/../../core-asm/v30fast.S" -o "$W/v30fast.o"
$CC $FL -c "$HERE/lockstep.c" -o "$W/lockstep.o"
$CC -static -no-pie -o "$W/lockstep" "$W/lockstep.o" "$W/v30mz.o" "$W/v30fast.o"
qemu-arm -E STEP="${STEP:-0}" "$W/lockstep" "${1:-1}" "${2:-200}" "${3:-3000}"
