#!/bin/bash
set -eu
cd "$(dirname "$0")"
rev=89a78f2224fae83a99334ee87609be92daed17f1
sdk=".deps/openvr-$rev"
out="$1/driver_vrmin"
mkdir -p "$sdk" "$out/bin/win64" "$1/licenses"
for name in headers/openvr_driver.h LICENSE; do
    file="$sdk/$(basename "$name")"
    if [ ! -s "$file" ]; then
        curl -fsSL "https://raw.githubusercontent.com/ValveSoftware/openvr/$rev/$name" -o "$file.tmp"
        mv "$file.tmp" "$file"
    fi
done
echo "58b08c7e8e6836605c2bdb2b02459d43b6fe5d9db0c8664ae78d697e8d17a17e  $sdk/openvr_driver.h" | shasum -a 256 -c -
cp "$sdk/LICENSE" "$1/licenses/OpenVR.txt"
cp ../../mac/steamvr/driver_vrmin/driver.vrdrivermanifest "$out/"
x86_64-w64-mingw32-g++ -std=c++17 -O2 -DVRMIN_WINDOWS -I"$sdk" -shared -static -s \
    ../../mac/steamvr/driver_vrmin.cpp -o "$out/bin/win64/driver_vrmin.dll" -lws2_32 -ld3d11 -ld3dcompiler -ldxgi -ldxguid
