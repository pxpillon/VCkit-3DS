#!/usr/bin/env bash
# Build the VCkit WonderSwan runner CIA (Beetle Cygne core).
# Usage: BANNERTOOL=... MAKEROM=... build.sh [game.ws|.wsc]   (no game: test build,
# plays the first WonderSwan game in sdmc:/vckit-test/)
set -euo pipefail
ROM="${1:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
VERSION="${VERSION:-0.2.13}"
# Optimisation level for the core. Its Makefile uses -O2 (plus -funroll-loops);
# the GB runner's Gambatte ran best with -O3.
CORE_OPT="${CORE_OPT:-O3}"
# Link-time optimisation for the core (1 = on): the CPU core (v30mz.c) calls the
# memory and I/O functions in other files for every access; LTO lets GCC
# inline them across files.
CORE_LTO="${CORE_LTO:-1}"
# 0.1.12: optimisation level for the drawing code only (gfx.c: the line renderer,
# tcache.c: tile decoding). 0.1.11 showed that drawing a frame pushes the V30 CPU
# emulator out of the old 3DS's 16 KB instruction cache (Kerorican's V30 ran ~9 ms
# slower in drawn frames). Os makes the renderer's code smaller so both fit better.
# Empty = the same level as the rest of the core.
# 0.1.12 tried Os: no change to the V30 slowdown, Klonoa's drawing much slower. Off since 0.1.13.
GFX_OPT="${GFX_OPT-}"
# 0.1.6: profile-guided optimisation for the core, like the GB runner. off | record | use.
#  record: the core counts every branch and loop while played and the runner
#          saves the counts to sdmc:/3ds/vckit/ws-pgo-profile.bin when a game stops
#          (see main.c pgo_write)
#  use:    unpack wsrunner/pgo/ws-pgo-profile.bin (gcov-tool merge-stream) and let
#          GCC lay out and inline the core for the paths actually played
CORE_PGO="${CORE_PGO:-use}" # 0.2.0: from the recording of Kerorican + Klonoa on her o3ds (0.1.15; before: 0.1.6)
# devkitARM's GCC 16.1 crashes with LTO + -fprofile-use (found with the GB runner),
# so a "use" build is without LTO
[ "$CORE_PGO" = use ] && [ "${ALLOW_LTO_PGO:-0}" != 1 ] && CORE_LTO=0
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
git -C "$WORK/ws" clean -fdq   # new files a patch adds (v30mz-ops.inc) must not be left over
# VCkit patches (wsrunner/core-patches/*.patch, in name order): fast-memory, fix-eeprom, render, timing, v30-speed, v30-tight, zz-measure, zzz-small, zzzzz-asm
# (0.2.12 had zzzz-alu: one shared block for the 48 ALU instructions; slower on the o3ds, dropped in 0.2.13)
# (0.1.10-0.1.11 also had w-catchup: catch-up rendering, removed in 0.1.12, no gain; see how-it-works.md)
for p in "$HERE"/core-patches/*.patch; do [ -f "$p" ] && git -C "$WORK/ws" apply "$p"; done
# 0.2.13: VCkit's own ARM assembly V30 core (zzzzz-asm.patch builds it into the core)
cp "$HERE/core-asm/v30fast.S" "$WORK/ws/mednafen/wswan/"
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
# 0.2.1: with a profile, GCC's tracer (tail duplication: copies of hot code paths) grew the V30 loop from 55 KB
# to 70 KB, and 0.2.0 was slower than 0.1.14 for Kerorican. -fno-tracer for v30mz.c keeps it at ~61 KB
# 0.2.7 (side branch claude/ws-fast-v30): -O2 without loop unrolling for v30mz.c, to shrink the V30 loop
# towards the o3ds's 16 KB instruction cache (45 -> 40 KB, with zzz-small.patch); a test of whether code size is
# what limits the V30's speed
V30_FLAGS="${V30_FLAGS--fno-tracer -O2 -fno-unroll-loops}"
[ -n "$V30_FLAGS" ] && printf '\nmednafen/wswan/v30mz.o: CFLAGS += %s\n' "$V30_FLAGS" >> "$WORK/ws/Makefile"
if [ -n "$GFX_OPT" ]; then
  # a target-specific CFLAGS comes last on the command line, so it wins over -O3 / -funroll-loops
  printf '\nmednafen/wswan/gfx.o mednafen/wswan/tcache.o: CFLAGS += -%s -fno-unroll-loops\n' "$GFX_OPT" >> "$WORK/ws/Makefile"
fi
PGO_FLAGS=""
case "$CORE_PGO" in
  off) ;;
  record) PGO_FLAGS="-fprofile-generate -fprofile-info-section=gcov_info -fprofile-update=single" ;;
  # a function changed since the recording just gets no profile (GCC warns)
  use) PGO_FLAGS="${PGO_USE_FLAGS:--fprofile-use -fprofile-partial-training -Wno-missing-profile -Wno-error=coverage-mismatch}"
       [ -f "$HERE/pgo/ws-pgo-profile.bin" ] || { echo "no wsrunner/pgo/ws-pgo-profile.bin"; exit 1; } ;;
  *) echo "CORE_PGO must be off, record or use"; exit 1 ;;
esac
if [ -n "$PGO_FLAGS" ]; then
  sed -i "s|^   FLAGS += -mword-relocations\(.*\)$|   FLAGS += -mword-relocations\1 $PGO_FLAGS|" "$WORK/ws/Makefile"
  grep -q -- "$PGO_FLAGS" "$WORK/ws/Makefile"
fi
mkdir -p "$HERE/pgo"
docker run --rm -v "$WORK/ws":/src -v "$HERE/pgo":/pgo:ro -w /src devkitpro/devkitarm:latest \
  sh -c "make platform=ctr clean >/dev/null; find . -name '*.gcda' -delete;
         if [ $CORE_PGO = use ]; then cp /pgo/ws-pgo-profile.bin /tmp/p.bin && /opt/devkitpro/devkitARM/bin/arm-none-eabi-gcov-tool merge-stream /tmp/p.bin; fi &&
         make platform=ctr GIT_VERSION=' ${WS_REV:0:7}' -j$(nproc)"
cp "$WORK/ws/mednafen_wswan_libretro_ctr.a" "$HERE/core/"
rm -rf "$HERE/core/libretro-common"
cp -r "$WORK/ws/libretro-common" "$HERE/core/"

# 2. The runner
docker run --rm -v "$HERE/..":/src devkitpro/devkitarm:latest \
  sh -c "cd /src/wsrunner && make clean >/dev/null && make CORE_OPT=$CORE_OPT CORE_LTO=$CORE_LTO CORE_PGO=$CORE_PGO GFX_OPT=$GFX_OPT VCKIT_VERSION=$VERSION PGO_USE_FLAGS='$PGO_FLAGS'"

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
