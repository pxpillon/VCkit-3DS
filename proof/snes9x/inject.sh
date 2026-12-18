#!/usr/bin/env bash
# Per-game CIA build from a prebuilt template. No devkitARM needed.
# This is the exact job the VCkit app will run on Android (via makerom + bannertool).
#
# Usage: inject.sh <template_dir> <rom> <icon.png 48x48> <banner.png 256x128> <banner.wav> \
#                  "<Title>" "<Subtitle>" "<Publisher>" <unique_id e.g. 0xF7C03> <out.cia>
#
# template_dir holds what is built once on a PC (by build.sh):
#   snes9x.elf   emulator with vckit-autoboot.patch applied
#   app.rsf      makerom settings file
#   romfs/       the emulator's base romfs (gfx/, mappings.txt)
set -euo pipefail

TPL="$1"; ROM="$2"; ICON="$3"; BANNER="$4"; WAV="$5"
TITLE="$6"; SUB="$7"; PUB="$8"; UID_HEX="$9"; OUT="${10}"
BANNERTOOL="${BANNERTOOL:-bannertool}"
MAKEROM="${MAKEROM:-makerom}"

WORK="$(mktemp -d)"
trap 'rm -rf -- "$WORK"' EXIT

# 1. Game folder inside the CIA = base romfs + the ROM in vckit/
cp -r "$TPL/romfs" "$WORK/romfs"
mkdir -p "$WORK/romfs/vckit"
cp "$ROM" "$WORK/romfs/vckit/"
# Optional: SAVE=path/to/game.srm packs a save that is copied to the SD card on first start.
if [ -n "${SAVE:-}" ]; then
  cp "$SAVE" "$WORK/romfs/vckit/save.srm"
  echo "Stamp=$(( $(gzip -c < "$SAVE" | tail -c8 | od -An -tu4 -N4) & 0x7fffffff ))" > "$WORK/romfs/vckit/save.txt"
fi

# 2. Icon + name/publisher file (SMDH), and the banner file
"$BANNERTOOL" makesmdh -s "$TITLE" -l "$SUB" -p "$PUB" -i "$ICON" -o "$WORK/icon.smdh"
"$BANNERTOOL" makebanner -i "$BANNER" -a "$WAV" -o "$WORK/banner.bnr"

# 3. Wrap it all into a CIA. Product code is derived from the unique ID so it never clashes.
PCODE="CTR-P-V$(printf '%04X' $((UID_HEX & 0xFFFF)))"
"$MAKEROM" -f cia -o "$OUT" -rsf "$TPL/app.rsf" -target t -exefslogo \
  -elf "$TPL/snes9x.elf" -icon "$WORK/icon.smdh" -banner "$WORK/banner.bnr" \
  -DAPP_TITLE="$TITLE" -DAPP_PRODUCT_CODE="$PCODE" -DAPP_UNIQUE_ID="$UID_HEX" \
  -DAPP_ROMFS="$WORK/romfs" -DAPP_SYSTEM_MODE="64MB" -DAPP_SYSTEM_MODE_EXT="Legacy" \
  -DAPP_ENCRYPTED=false -major 1 -minor 0 -micro 0

echo "Built: $OUT"
