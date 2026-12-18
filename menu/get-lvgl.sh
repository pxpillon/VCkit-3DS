#!/usr/bin/env bash
# Fetch LVGL (MIT) at the tested version into menu/lvgl/ (not committed).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
LVGL_TAG=v9.6.1
[ -d "$HERE/lvgl" ] || git clone -q --depth 1 -b "$LVGL_TAG" https://github.com/lvgl/lvgl "$HERE/lvgl"
