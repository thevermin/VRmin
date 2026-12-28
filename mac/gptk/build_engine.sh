#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Builds the GPTK 3 OpenXR runtime that goes inside "VRmin Host.app" (crear_app.sh copies it from lib/):
#   vrmin_openxr.dll        GPTK 3's OpenXR runtime (mingw-w64, same flags as windows.yml)
# Everything comes from src/. The Khronos headers are in src/ext-include (see NOTICE.md).
set -e
cd "$(dirname "$0")"
SRC=src; OUT=lib; INC=src/ext-include
mkdir -p "$OUT"
x86_64-w64-mingw32-gcc -O2 -shared -o "$OUT/vrmin_openxr.dll" "$SRC/questvrbridge_openxr.c" \
  "$SRC/questvrbridge_openxr.def" -I"$INC" -ld3d11 -ldxgi -ldxguid -luuid -lws2_32 -lwinmm \
  -static-libgcc -Wl,--kill-at
echo "Listo: $(ls "$OUT" | tr '\n' ' ')"
