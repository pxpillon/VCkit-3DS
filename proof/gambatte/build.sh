#!/usr/bin/env bash
# Proof build: RetroArch 3DS with only the Gambatte core inside, as one CIA.
# With a ROM it boots straight into that game (vckit-autoboot.patch); without one
# it opens RetroArch's normal menu (used for the speed test on real hardware).
set -euo pipefail
# Usage: BANNERTOOL=... MAKEROM=... build.sh [path/to/game.gb|.gbc]
ROM="${1:-}"
VERSION="${VERSION:-1.0.10}"   # test build number shown in the 3DS system settings
IFS=. read -r V_MAJ V_MIN V_MIC <<< "$VERSION"
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HERE/work}"
OUT="$HERE/out"
RA_REV=0ef8f840d0a52fd8ca1fd4cf16fbf0921e1dbcc7   # libretro/RetroArch, tested
GB_REV=c29be25df4e65241cb91830f138e2ef93a4cbdbd   # libretro/gambatte-libretro, tested
mkdir -p "$WORK" "$OUT"

get() { # url dir rev
  if [ ! -d "$2" ]; then
    git init -q "$2" && git -C "$2" fetch -q --depth 1 "$1" "$3" && git -C "$2" checkout -q FETCH_HEAD
  fi
}
get https://github.com/libretro/RetroArch "$WORK/ra" "$RA_REV"
get https://github.com/libretro/gambatte-libretro "$WORK/gb" "$GB_REV"

# 1. The Gambatte core as a static library for the 3DS.
docker run --rm -v "$WORK/gb":/src -w /src devkitpro/devkitarm:latest \
  make -f Makefile.libretro platform=ctr -j"$(nproc)"

# 2. RetroArch linked with it, plus our patch (boot the ROM in romfs:/vckit/).
git -C "$WORK/ra" apply --check "$HERE/vckit-autoboot.patch" 2>/dev/null && \
  git -C "$WORK/ra" apply "$HERE/vckit-autoboot.patch"
cp "$WORK/gb/gambatte_libretro_ctr.a" "$WORK/ra/libretro_ctr.a"
docker run --rm -v "$WORK/ra":/src -w /src devkitpro/devkitarm:latest \
  make -f Makefile.ctr BUILD_CIA=0 BUILD_3DSX=0 -j"$(nproc)" retroarch_3ds.elf

# 3. Pack it as a CIA (RetroArch's own .rsf, plus a RomFs for the ROM).
A="$WORK/ra/pkg/ctr/assets"
T="$WORK/cia"; rm -rf "$T"; mkdir -p "$T/romfs/vckit"
[ -n "$ROM" ] && cp "$ROM" "$T/romfs/vckit/" || echo "no ROM: opens the RetroArch menu" > "$T/romfs/readme.txt"
cp "$WORK/ra/pkg/ctr/tools/template.rsf" "$T/app.rsf"
printf '\nRomFs:\n  RootPath: %s\n' "$T/romfs" >> "$T/app.rsf"
"$BANNERTOOL" makebanner -i "$A/gambatte_banner.png" -a "$A/silent.wav" -o "$T/b.bnr"
"$BANNERTOOL" makesmdh -s "Gambatte Test" -l "VCkit Gambatte test" -p "VCkit" -i "$A/gambatte.png" -o "$T/i.icn"
"$MAKEROM" -f cia -o "$OUT/vckit-gambatte-test.cia" -rsf "$T/app.rsf" -target t -exefslogo \
  -elf "$WORK/ra/retroarch_3ds.elf" -icon "$T/i.icn" -banner "$T/b.bnr" \
  -DAPP_TITLE="Gambatte Test" -DAPP_PRODUCT_CODE=CTR-P-VGBT -DAPP_UNIQUE_ID=0xF7C20 \
  -DAPP_SYSTEM_MODE=64MB -DAPP_SYSTEM_MODE_EXT=124MB -DAPP_ENCRYPTED=false -major "$V_MAJ" -minor "$V_MIN" -micro "$V_MIC"
echo "Built: $OUT/vckit-gambatte-test.cia"
