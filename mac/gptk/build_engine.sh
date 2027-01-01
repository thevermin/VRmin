#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Builds the GPTK 3 pieces that go inside "VRmin Host.app" (crear_app.sh copies them from lib/):
#   vrmin_openxr.dll        the same source as the Wine runtime (mac/openxr), built with -DVRMIN_GPTK3 (mingw-w64, as windows.yml);
#                           with the flag its readback publishes only the eye texture pointers and the quads (NAL path below)
#   vrmin_interposer.dylib  x86_64, loaded into the Wine processes: blits both eyes into one SBS IOSurface and
#                           hands it to QuestRenderer over a mach port; the renderer encodes it like the other engines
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
i686-w64-mingw32-gcc -O2 -msse2 -mfpmath=sse -DVRMIN_GPTK3 -shared -o "$OUT/vrmin_openxr32.dll" "$SRC/questvrbridge_openxr.c" \
  "$SRC/questvrbridge_openxr.def" -I"$HDR/openxr/include" -I"$HDR/vulkan/include" \
  -ld3d11 -ldxgi -ldxguid -luuid -lws2_32 -lwinmm -static-libgcc -Wl,--kill-at -Wl,--enable-stdcall-fixup
xcrun clang -arch x86_64 -mmacosx-version-min=14.2 -O2 -dynamiclib src/d3dmetal_imp_probe.m -o "$OUT/vrmin_interposer.dylib" \
  -framework Foundation -framework Metal -framework MetalFX -framework IOSurface -framework CoreVideo \
  -framework VideoToolbox -framework CoreMedia -framework Accelerate -lobjc
echo "Listo: $(ls "$OUT" | tr '\n' ' ')"
