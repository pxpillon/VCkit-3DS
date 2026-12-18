#!/usr/bin/env bash
# Phase 1 proof: build a Snes9x 3DS CIA with a custom icon, banner and title ID.
# Every step here is something the VCkit app must later do on its own.
set -euo pipefail
# Usage: build.sh [path/to/game.sfc]   (no ROM = plain emulator with file menu)
ROM="${1:-}"

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HERE/work}"
SRC="$WORK/snes9x_3ds"
OUT="$HERE/out"

TITLE="VCkit Test"
DESC="VCkit proof build"
AUTHOR="VCkit"
PRODUCT_CODE="CTR-P-VCKT"
UNIQUE_ID="0xF7C01"          # app will auto-generate this per title

mkdir -p "$WORK" "$OUT"

# 1. Get the maintained emulator source (matbo87 fork, builds with current devkitARM).
if [ ! -d "$SRC" ]; then
  git clone --depth 1 --recurse-submodules --shallow-submodules \
    https://github.com/matbo87/snes9x_3ds "$SRC"
fi

# 1b. Pre-fetch the patched-graphics library on the host; the container's git has no
#     proxy certificate, so it can't download it itself.
if [ ! -d "$SRC/libs/citro3d/.git" ]; then
  git clone -q https://github.com/devkitPro/citro3d.git "$SRC/libs/citro3d"
  git -C "$SRC/libs/citro3d" fetch -q origin tag v1.7.1
fi

# 1c. VCkit patch: boot a ROM packed in romfs:/vckit/ straight away, skipping the menu.
git -C "$SRC" apply --check "$HERE/vckit-autoboot.patch" 2>/dev/null && \
  git -C "$SRC" apply "$HERE/vckit-autoboot.patch"

# 1d. Pack the ROM (if any) inside the CIA. Saves still go to the SD card.
rm -rf "$SRC/romfs/vckit"
if [ -n "$ROM" ]; then
  mkdir -p "$SRC/romfs/vckit"
  cp "$ROM" "$SRC/romfs/vckit/"
fi

# 2. Swap in our icon and banner art.
cp "$HERE/assets/icon.png" "$SRC/resources/icon.png"
cp "$HERE/assets/banner.png" "$SRC/resources/banner.png"

# 3. Swap in our metadata (name, product code, title ID).
cat > "$SRC/resources/AppInfo" <<EOF
APP_TITLE = $TITLE
APP_DESCRIPTION = $DESC
APP_AUTHOR = $AUTHOR
APP_PRODUCT_CODE = $PRODUCT_CODE
APP_UNIQUE_ID = $UNIQUE_ID
APP_VERSION_MAJOR = 1
APP_VERSION_MINOR = 0
APP_VERSION_MICRO = 0
EOF

# 4. Build bannertool (MIT) and make banner.bnr from our banner.png + a sound.
#    The devkitARM image doesn't ship bannertool, so we build it on the host.
BT="$WORK/bannertool"
if [ ! -x "$BT/b/bannertool" ]; then
  git clone -q --depth 1 --recurse-submodules https://github.com/carstene1ns/3ds-bannertool "$BT"
  cmake -S "$BT" -B "$BT/b" -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$BT/b" -j"$(nproc)"
fi
BANNER_WAV="${BANNER_WAV:-$HERE/assets/banner.wav}"
"$BT/b/bannertool" makebanner -i "$HERE/assets/banner.png" -a "$BANNER_WAV" \
  -o "$SRC/resources/banner.bnr"

# 5. Compile the emulator and wrap it into a CIA with makerom.
docker run --rm -v "$SRC":/src -w /src devkitpro/devkitarm:latest bash -c '
  set -e
  git config --global --add safe.directory "*"
  make -j"$(nproc)" cia
'

cp "$SRC"/output/src.cia "$OUT/vckit-test.cia"
echo "Built: $OUT/vckit-test.cia"
