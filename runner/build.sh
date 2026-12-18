#!/usr/bin/env bash
# Build the VCkit runner CIA (Game Boy / Color, Gambatte core).
# Usage: BANNERTOOL=... MAKEROM=... build.sh [game.gb|.gbc]   (no game: test build,
# plays the first game in sdmc:/vckit-test/)
set -euo pipefail
ROM="${1:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
VERSION="${VERSION:-0.2.8}"
# Optimisation level for the Gambatte core. Its Makefile uses O2 for the 3DS;
# 0.1.6 tries O3 to see if it lowers the ~18 ms busy-scene frames on the o3ds.
CORE_OPT="${CORE_OPT:-O3}"
# 0.2.3: link-time optimisation for the core (1 = on). The core is compiled to
# GCC's intermediate form and optimised as one program when the runner is
# linked, so small functions (memory reads/writes, PPU steps) can be merged
# into the CPU loop across files. Same code, same accuracy; only speed changes.
CORE_LTO="${CORE_LTO:-1}"
# 0.2.4: profile-guided optimisation for the core. off | record | use.
#  record: a slower build that counts which code paths really run and saves
#          them on exit to sdmc:/3ds/vckit/pgo-profile.bin (see main.c pgo_write)
#  use:    unpack runner/pgo/pgo-profile.bin (gcov-tool merge-stream) and let GCC
#          lay out and inline the core for those paths. -fprofile-partial-training
#          keeps code the recording never reached optimised as usual, so games
#          other than the recorded one aren't slowed.
CORE_PGO="${CORE_PGO:-use}" # 0.2.5 was the fastest (Kirby ~57 FPS vs ~52 with LTO)
# devkitARM's GCC 16.1 crashes (lto1 segfault in input_symtab, at the final
# link) when the core is both LTO and -fprofile-use, with or without
# -fprofile-partial-training. So a "use" build is without LTO. The profile
# still fits: it was recorded with LTO on, but GCC instruments each file
# before LTO, and the use build gives no mismatch warnings.
[ "$CORE_PGO" = use ] && [ "${ALLOW_LTO_PGO:-0}" != 1 ] && CORE_LTO=0
# CIA version: makerom allows at most 15 for the last number, so 0.1.15 was followed by 0.2.0
IFS=. read -r MAJ MIN MIC <<< "$VERSION"
GB_REV=c29be25df4e65241cb91830f138e2ef93a4cbdbd   # libretro/gambatte-libretro, tested
WORK="${WORK:-$HERE/work}"
DOCKER="docker run --rm -v $HERE/..:/src devkitpro/devkitarm:latest"
mkdir -p "$WORK" "$HERE/core" "$HERE/out"

# 1. The Gambatte core, as a static library for the 3DS
if [ ! -d "$WORK/gb" ]; then
  git init -q "$WORK/gb"
  git -C "$WORK/gb" fetch -q --depth 1 https://github.com/libretro/gambatte-libretro "$GB_REV"
  git -C "$WORK/gb" checkout -q FETCH_HEAD
fi
# Back to the pinned source, then VCkit's patches (runner/core-patches/):
# mbc7.patch adds the MBC7 tilt cartridge (Kirby Tilt 'n' Tumble)
# sgb.patch adds the Super Game Boy (colours, borders; ported from gambatte-core)
git -C "$WORK/gb" reset -q --hard
rm -f "$WORK/gb/libgambatte/src/mem/mbc7.h"
rm -f "$WORK/gb/libgambatte/libretro/blipper_filter_bank16.h"
rm -f "$WORK/gb/libgambatte/src/mem/sgb.cpp" "$WORK/gb/libgambatte/src/mem/sgb.h"
for p in "$HERE"/core-patches/*.patch; do git -C "$WORK/gb" apply "$p"; done
sed -i "s/-O[0-9s] -DNDEBUG/-$CORE_OPT -DNDEBUG/" "$WORK/gb/Makefile.libretro"
if [ "$CORE_LTO" = 1 ]; then
  # ctr block of Makefile.libretro: compile with -flto, archive with gcc-ar
  # (plain ar can't index LTO objects)
  sed -i 's|^   CFLAGS += -Wall -mword-relocations$|   CFLAGS += -Wall -mword-relocations -flto|' "$WORK/gb/Makefile.libretro"
  sed -i 's|^   AR = $(DEVKITARM)/bin/arm-none-eabi-ar$(EXE_EXT)$|   AR = $(DEVKITARM)/bin/arm-none-eabi-gcc-ar$(EXE_EXT)|' "$WORK/gb/Makefile.libretro"
  grep -q -- "-mword-relocations -flto" "$WORK/gb/Makefile.libretro"
  grep -q "arm-none-eabi-gcc-ar" "$WORK/gb/Makefile.libretro"
fi
PGO_FLAGS=""
case "$CORE_PGO" in
  off) ;;
  record) PGO_FLAGS="-fprofile-generate -fprofile-info-section=gcov_info -fprofile-update=single" ;;
  # -Wno-error=coverage-mismatch (0.2.6, SGB): a function changed since the
  # recording just gets no profile (GCC warns and compiles it normally);
  # the rest of the file keeps it, as long as no line above it moved.
  use) PGO_FLAGS="${PGO_USE_FLAGS:--fprofile-use -fprofile-partial-training -Wno-missing-profile -Wno-error=coverage-mismatch}"
       [ -f "$HERE/pgo/pgo-profile.bin" ] || { echo "no runner/pgo/pgo-profile.bin"; exit 1; } ;;
  *) echo "CORE_PGO must be off, record or use"; exit 1 ;;
esac
if [ -n "$PGO_FLAGS" ]; then
  sed -i "s|^   CFLAGS += -Wall -mword-relocations\(.*\)$|   CFLAGS += -Wall -mword-relocations\1 $PGO_FLAGS|" "$WORK/gb/Makefile.libretro"
  grep -q -- "$PGO_FLAGS" "$WORK/gb/Makefile.libretro"
fi
mkdir -p "$HERE/pgo"
docker run --rm -v "$WORK/gb":/src -v "$HERE/pgo":/pgo:ro -w /src devkitpro/devkitarm:latest \
  sh -c "make -f Makefile.libretro platform=ctr clean >/dev/null && find . -name '*.gcda' -delete &&
         if [ $CORE_PGO = use ]; then cp /pgo/pgo-profile.bin /tmp/p.bin && /opt/devkitpro/devkitARM/bin/arm-none-eabi-gcov-tool merge-stream /tmp/p.bin && find /src -name '*.gcda' | head -40; fi &&
         make -f Makefile.libretro platform=ctr -j$(nproc)"
cp "$WORK/gb/gambatte_libretro_ctr.a" "$HERE/core/"
# The helpers the core expects its host to provide (RetroArch has them built in)
rm -rf "$HERE/core/libretro-common"
cp -r "$WORK/gb/libgambatte/libretro-common" "$HERE/core/"

# 2. The runner (the VCkit menu joins once the core runs smoothly)
$DOCKER sh -c "cd /src/runner && make clean >/dev/null && make CORE_OPT=$CORE_OPT CORE_LTO=$CORE_LTO CORE_PGO=$CORE_PGO VCKIT_VERSION=$VERSION PGO_USE_FLAGS='$PGO_FLAGS'"

# 3. The CIA
T="$WORK/cia"; rm -rf "$T"; mkdir -p "$T/romfs/vckit"
[ -n "$ROM" ] && cp "$ROM" "$T/romfs/vckit/" || echo "test build" > "$T/romfs/readme.txt"
sed "s|^RomFs:.*|RomFs:\n  RootPath: $T/romfs|" "$HERE/assets/app.rsf" > "$T/app.rsf"
"$BANNERTOOL" makebanner -i "$HERE/assets/banner.png" -a "$HERE/assets/banner.wav" -o "$T/b.bnr"
"$BANNERTOOL" makesmdh -s "VCkit GB Test" -l "VCkit Game Boy runner test" -p "VCkit" \
  -i "$HERE/assets/icon.png" -o "$T/i.icn"
"$MAKEROM" -f cia -o "$HERE/out/vckit-gb-runner-test.cia" -rsf "$T/app.rsf" -target t -exefslogo \
  -elf "$HERE/build/vckit-runner.elf" -icon "$T/i.icn" -banner "$T/b.bnr" \
  -DAPP_TITLE="VCkit GB Test" -DAPP_PRODUCT_CODE=CTR-P-VGBR -DAPP_UNIQUE_ID=0xF7C21 \
  -DAPP_SYSTEM_MODE=64MB -DAPP_SYSTEM_MODE_EXT=Legacy -DAPP_ENCRYPTED=false \
  -major "$MAJ" -minor "$MIN" -micro "$MIC"
echo "Built: $HERE/out/vckit-gb-runner-test.cia"
