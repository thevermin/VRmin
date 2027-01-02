#!/bin/bash
# Compila las pruebas de DirectX (8, solo de 32 bits como en Windows; 9 y 10, de 32 y 64) con llvm-mingw:  compilar.sh <carpeta de llvm-mingw> <salida>
set -e
cd "$(dirname "$0")"
for dx in 8 9 10; do for a in i686:32 x86_64:64; do
  [ $dx$a = 8x86_64:64 ] && continue
  l="-ld3d$dx"; [ $dx = 8 ] || l="$l -ld3dcompiler_47"
  "$1/bin/${a%:*}-w64-mingw32-clang++" -O2 -w -static -DDX=$dx prueba_dx.cpp -o "$2/dx${dx}_${a#*:}.exe" $l -lgdi32 -luuid
done; done
"$1/bin/i686-w64-mingw32-clang++" -O2 -w -static video9.cpp -o "$2/video9_32.exe" -ld3d9 -ld3dcompiler_47 -lgdi32 -luuid
"$1/bin/i686-w64-mingw32-clang++" -O2 -mno-sse -mfpmath=387 -static x87.cpp -o "$2/x87_32.exe"
