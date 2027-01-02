#!/bin/bash
set -eu
cd "$(dirname "$0")"
: "${OPENVR_HEADERS:?Set OPENVR_HEADERS to the directory containing openvr_driver.h}"
"${CXX:-x86_64-w64-mingw32-g++}" -std=c++17 -O2 -DVRMIN_VOILE -I"$OPENVR_HEADERS" -shared -static -s driver_vrmin.cpp -o driver_voile.dll -lws2_32 -ld3d11 -ld3dcompiler -ldxgi -ldxguid
