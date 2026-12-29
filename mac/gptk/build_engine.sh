#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Builds the GPTK 3 OpenXR runtime that goes inside "VRmin Host.app" (crear_app.sh copies it from lib/):
#   vrmin_openxr.dll   the same source as the Wine runtime (mac/openxr), built with -DVRMIN_GPTK3 (mingw-w64, as windows.yml)
# The Khronos headers are not in the repository: they are downloaded here, at the versions windows.yml uses.
set -e
cd "$(dirname "$0")"
SRC=../openxr; OUT=lib
HDR="${BUILD_DIR:-${TMPDIR:-/tmp}/vrmin-khronos}"
mkdir -p "$OUT" "$HDR"
[ -d "$HDR/openxr" ] || git clone -q --depth 1 --branch release-1.1.43 https://github.com/KhronosGroup/OpenXR-SDK.git "$HDR/openxr"
[ -d "$HDR/vulkan" ] || git clone -q --depth 1 --branch v1.3.296 https://github.com/KhronosGroup/Vulkan-Headers.git "$HDR/vulkan"
x86_64-w64-mingw32-gcc -O2 -DVRMIN_GPTK3 -shared -o "$OUT/vrmin_openxr.dll" "$SRC/questvrbridge_openxr.c" \
  "$SRC/questvrbridge_openxr.def" -I"$HDR/openxr/include" -I"$HDR/vulkan/include" \
  -ld3d11 -ldxgi -ldxguid -luuid -lws2_32 -lwinmm -static-libgcc -Wl,--kill-at
echo "Listo: $(ls "$OUT" | tr '\n' ' ')"
