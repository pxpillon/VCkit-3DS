#!/usr/bin/env bash
# Build VCkit Link (.3dsx and .cia). Needs Docker (devkitpro/devkitarm), plus host
# bannertool and makerom (set BANNERTOOL / MAKEROM if they're not on PATH).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
BANNERTOOL="${BANNERTOOL:-bannertool}"
MAKEROM="${MAKEROM:-makerom}"
VERSION="${VERSION:-$(cat "$HERE/VERSION")}"
IFS=. read -r MAJ MIN MIC <<< "$VERSION"

docker run --rm -v "$HERE":/src -w /src devkitpro/devkitarm:latest make -j"$(nproc)"

mkdir -p "$HERE/out"
"$BANNERTOOL" makesmdh -s "VCkit Link" -l "Connects your 3DS to the VCkit app" -p "VCkit" \
  -i "$HERE/assets/icon.png" -o "$HERE/build/icon.smdh"
"$BANNERTOOL" makebanner -i "$HERE/assets/banner.png" -a "$HERE/assets/banner.wav" -o "$HERE/build/banner.bnr"
"$MAKEROM" -f cia -o "$HERE/out/vckit-link.cia" -rsf "$HERE/assets/app.rsf" -target t -exefslogo \
  -elf "$HERE/vckit-link.elf" -icon "$HERE/build/icon.smdh" -banner "$HERE/build/banner.bnr" \
  -DAPP_TITLE="VCkit Link" -DAPP_PRODUCT_CODE="CTR-P-VLNK" -DAPP_UNIQUE_ID=0xF7C10 \
  -DAPP_SYSTEM_MODE=64MB -DAPP_SYSTEM_MODE_EXT=Legacy -DAPP_ENCRYPTED=false \
  -major "$MAJ" -minor "$MIN" -micro "$MIC"
cp "$HERE/vckit-link.3dsx" "$HERE/out/"
# The VCkit app carries a copy, to send it to the 3DS by QR.
cp "$HERE/out/vckit-link.cia" "$HERE/../app/assets/companion/vckit-link.cia"
echo "$VERSION" > "$HERE/../app/assets/companion/version.txt"
echo "Built: $HERE/out/vckit-link.cia"
