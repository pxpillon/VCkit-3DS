#!/usr/bin/env bash
# Build the VCkit WonderSwan runner CIA (Beetle Cygne core).
# Usage: BANNERTOOL=... MAKEROM=... build.sh [game.ws|.wsc]   (no game: test build,
# plays the first WonderSwan game in sdmc:/vckit-test/)
set -euo pipefail
ROM="${1:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
VERSION="${VERSION:-0.1.5}"
# Optimisation level for the core. Its Makefile uses -O2 (plus -funroll-loops);
# the GB runner's Gambatte ran best with -O3.
CORE_OPT="${CORE_OPT:-O3}"
# Link-time optimisation for the core (1 = on): the CPU core (v30mz.c) calls the
# memory and I/O functions in other files for every access; LTO lets GCC
# inline them across files.
CORE_LTO="${CORE_LTO:-1}"
IFS=. read -r MAJ MIN MIC <<< "$VERSION"
WS_REV=4b01295838ea89e3f1355bbe4cb5cf98aa6108cd   # libretro/beetle-wswan-libretro, 2026-07-31
WORK="${WORK:-$HERE/work}"
mkdir -p "$WORK" "$HERE/core" "$HERE/out"

# 1. The core, as a static library for the 3DS
if [ ! -d "$WORK/ws" ]; then
  git init -q "$WORK/ws"
  git -C "$WORK/ws" fetch -q --depth 1 https://github.com/libretro/beetle-wswan-libretro "$WS_REV"
  git -C "$WORK/ws" checkout -q FETCH_HEAD
fi
git -C "$WORK/ws" reset -q --hard
# VCkit patches (wsrunner/core-patches/*.patch, in name order): fast-memory, render, timing, v30-speed, zz-measure
for p in "$HERE"/core-patches/*.patch; do [ -f "$p" ] && git -C "$WORK/ws" apply "$p"; done
# -O2 -> CORE_OPT
sed -i "s/^   FLAGS += -O2 -DNDEBUG/   FLAGS += -$CORE_OPT -DNDEBUG/" "$WORK/ws/Makefile"
grep -q -- "-$CORE_OPT -DNDEBUG" "$WORK/ws/Makefile"
if [ "$CORE_LTO" = 1 ]; then
  # ctr block: compile with -flto, archive with gcc-ar (plain ar can't index LTO objects)
  sed -i 's|^   FLAGS += -mword-relocations$|   FLAGS += -mword-relocations -flto|' "$WORK/ws/Makefile"
  sed -i 's|^   AR = $(DEVKITARM)/bin/arm-none-eabi-ar$(EXE_EXT)$|   AR = $(DEVKITARM)/bin/arm-none-eabi-gcc-ar$(EXE_EXT)|' "$WORK/ws/Makefile"
  grep -q -- "-mword-relocations -flto" "$WORK/ws/Makefile"
  grep -q "arm-none-eabi-gcc-ar" "$WORK/ws/Makefile"
fi
docker run --rm -v "$WORK/ws":/src -w /src devkitpro/devkitarm:latest \
  sh -c "make platform=ctr clean >/dev/null; make platform=ctr GIT_VERSION=' ${WS_REV:0:7}' -j$(nproc)"
cp "$WORK/ws/mednafen_wswan_libretro_ctr.a" "$HERE/core/"
rm -rf "$HERE/core/libretro-common"
cp -r "$WORK/ws/libretro-common" "$HERE/core/"

# 2. The runner
docker run --rm -v "$HERE/..":/src devkitpro/devkitarm:latest \
  sh -c "cd /src/wsrunner && make clean >/dev/null && make CORE_OPT=$CORE_OPT CORE_LTO=$CORE_LTO VCKIT_VERSION=$VERSION"

# 3. The CIA (icon and banner: the GB runner's for now)
A="$HERE/../runner/assets"
T="$WORK/cia"; rm -rf "$T"; mkdir -p "$T/romfs/vckit"
[ -n "$ROM" ] && cp "$ROM" "$T/romfs/vckit/" || echo "test build" > "$T/romfs/readme.txt"
sed "s|^RomFs:.*|RomFs:\n  RootPath: $T/romfs|" "$A/app.rsf" > "$T/app.rsf"
# 0.1.3: allow svcControlPerformanceCounter (0x3E) for the hardware counters in the log
sed -i 's|^    OutputDebugString: 61$|    OutputDebugString: 61\n    ControlPerformanceCounter: 62|' "$T/app.rsf"
"$BANNERTOOL" makebanner -i "$A/banner.png" -a "$A/banner.wav" -o "$T/b.bnr"
"$BANNERTOOL" makesmdh -s "VCkit WS Test" -l "VCkit WonderSwan runner test" -p "VCkit" \
  -i "$A/icon.png" -o "$T/i.icn"
"$MAKEROM" -f cia -o "$HERE/out/vckit-ws-runner-test.cia" -rsf "$T/app.rsf" -target t -exefslogo \
  -elf "$HERE/build/vckit-ws-runner.elf" -icon "$T/i.icn" -banner "$T/b.bnr" \
  -DAPP_TITLE="VCkit WS Test" -DAPP_PRODUCT_CODE=CTR-P-VWSR -DAPP_UNIQUE_ID=0xF7C30 \
  -DAPP_SYSTEM_MODE=64MB -DAPP_SYSTEM_MODE_EXT=Legacy -DAPP_ENCRYPTED=false \
  -major "$MAJ" -minor "$MIN" -micro "$MIC"
echo "Built: $HERE/out/vckit-ws-runner-test.cia"
