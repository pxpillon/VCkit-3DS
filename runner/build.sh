#!/usr/bin/env bash
# Build the VCkit runner CIA (Game Boy / Color, Gambatte core).
# Usage: BANNERTOOL=... MAKEROM=... build.sh [game.gb|.gbc]   (no game: test build,
# plays the first game in sdmc:/vckit-test/)
set -euo pipefail
ROM="${1:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
VERSION="${VERSION:-0.2.1}"
# Optimisation level for the Gambatte core. Its Makefile uses O2 for the 3DS;
# 0.1.6 tries O3 to see if it lowers the ~18 ms busy-scene frames on the o3ds.
CORE_OPT="${CORE_OPT:-O3}"
# CIA version: makerom allows at most 15 for the last number, so 0.1.15 was followed by 0.2.1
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
git -C "$WORK/gb" reset -q --hard
rm -f "$WORK/gb/libgambatte/src/mem/mbc7.h"
rm -f "$WORK/gb/libgambatte/libretro/blipper_filter_bank16.h"
for p in "$HERE"/core-patches/*.patch; do git -C "$WORK/gb" apply "$p"; done
sed -i "s/-O[0-9s] -DNDEBUG/-$CORE_OPT -DNDEBUG/" "$WORK/gb/Makefile.libretro"
docker run --rm -v "$WORK/gb":/src -w /src devkitpro/devkitarm:latest \
  sh -c "make -f Makefile.libretro platform=ctr clean >/dev/null && make -f Makefile.libretro platform=ctr -j$(nproc)"
cp "$WORK/gb/gambatte_libretro_ctr.a" "$HERE/core/"
# The helpers the core expects its host to provide (RetroArch has them built in)
rm -rf "$HERE/core/libretro-common"
cp -r "$WORK/gb/libgambatte/libretro-common" "$HERE/core/"

# 2. The runner (the VCkit menu joins once the core runs smoothly)
$DOCKER sh -c "cd /src/runner && make clean >/dev/null && make CORE_OPT=$CORE_OPT"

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
