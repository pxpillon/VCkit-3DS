#!/usr/bin/env bash
# Cross-compile makerom (MIT) and bannertool (MIT) for Android arm64 with the NDK.
# Output: out/arm64-v8a/{makerom,bannertool}
# Usage: NDK=/path/to/android-ndk-r30 build-tools.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HERE/work}"; OUT="$HERE/out/arm64-v8a"
API=29
: "${NDK:?set NDK to the Android NDK folder}"
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CC="$BIN/aarch64-linux-android$API-clang"; CXX="$BIN/aarch64-linux-android$API-clang++"; AR="$BIN/llvm-ar"
mkdir -p "$WORK" "$OUT"

# makerom: plain makefile, just swap in the NDK compilers
[ -d "$WORK/ctr" ] || git clone -q --depth 1 https://github.com/3DSGuy/Project_CTR "$WORK/ctr"
make -C "$WORK/ctr/makerom" deps -j"$(nproc)" CC="$CC" CXX="$CXX" AR="$AR" PROJECT_PLATFORM=GNU
make -C "$WORK/ctr/makerom" -j"$(nproc)" CC="$CC" CXX="$CXX" AR="$AR" PROJECT_PLATFORM=GNU
cp "$WORK/ctr/makerom/bin/makerom" "$OUT/"

# bannertool: cmake + NDK toolchain, plus a 1-line fix clang needs
if [ ! -d "$WORK/bannertool" ]; then
  git clone -q --depth 1 --recurse-submodules https://github.com/carstene1ns/3ds-bannertool "$WORK/bannertool"
  git -C "$WORK/bannertool" apply "$HERE/bannertool-clang.patch"
fi
cmake -S "$WORK/bannertool" -B "$WORK/bannertool/ba" \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release
cmake --build "$WORK/bannertool/ba" -j"$(nproc)"
cp "$WORK/bannertool/ba/bannertool" "$OUT/"
"$BIN/llvm-strip" "$OUT/makerom" "$OUT/bannertool"
ls -la "$OUT"
