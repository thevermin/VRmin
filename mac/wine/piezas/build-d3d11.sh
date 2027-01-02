#!/bin/bash
# build-d3d11.sh SRC OUT LLVM_MINGW_BIN DXMT_X64_DIR : builds only DXMT's 64-bit d3d11.dll with llvm-mingw.
# DXMT_X64_DIR: x86_64-windows from dxmt-vrmin-3 (its winemetal.dll, and the compiled shaders inside its d3d11.dll)
set -e
SRC="$1"; O="$2"; TC="$3"; X="$4"; mkdir -p "$O"; cd "$SRC"
{ echo "LIBRARY winemetal.dll"; echo EXPORTS; "$TC/llvm-readobj" --coff-exports "$X/winemetal.dll" | awk '/Name: ./{print "    "$2}'; } > "$O/winemetal.def"
"$TC/llvm-dlltool" -m i386:x86-64 -d "$O/winemetal.def" -l "$O/libwinemetal.a"
# (not -ldxgi: mingw's also has the D3DKMT functions, which DXMT's dxgi.dll doesn't export; they come from gdi32)
"$TC/llvm-dlltool" -m i386:x86-64 -d src/dxgi/dxgi.def -D dxgi.dll -l "$O/libdxgi.a"
python3 -I - "$X/d3d11.dll" "$O" <<'PY'
import struct,sys
d=open(sys.argv[1],'rb').read(); i=d.index(b'MTLB\x01\x80'); n=struct.unpack_from('<Q',d,i+16)[0]; m=d[i:i+n]; assert 1e5<n<1e6,n
open(sys.argv[2]+'/dxmt_command.h','w').write('unsigned char dxmt_command[] = {'+','.join(map(str,m))+'};\nunsigned int dxmt_command_len = %d;\n'%n)
PY
sed 's/@VCS_TAG@/vrmin/;s/@[A-Z_]*@/vrmin/g' version.h.in > "$O/version.h"
FL=(-O3 -DNDEBUG -DNOMINMAX -DDXMT_PAGE_SIZE=4096 -D_WIN32_WINNT=0xa00 -fblocks -w -I"$O" -Iinclude -Ilibs -Isrc/util -Isrc/winemetal -Isrc/dxmt -Isrc/airconv -Isrc/dxgi -Isrc/d3d11 -Isrc/d3d10)
L=$(sed -n "/^d3d11_src/,/^]/p;/^d3d10_src/,/^]/p" src/d3d11/meson.build | grep -o "'[^']*'" | tr -d "'" | sed 's|^|src/d3d11/|')
L="$L $(sed -n "/^dxmt_src/,/^]/p" src/dxmt/meson.build | grep -o "'[^']*'" | tr -d "'" | sed 's|^|src/dxmt/|')"
L="$L $(echo src/util/{util_env,util_string,util_bloom,util_md5,thread,wsi_monitor_win32,wsi_window_win32,wsi_platform_win32}.cpp src/util/com/{com_guid,com_private_data}.cpp src/util/config/config.cpp src/util/log/log.cpp src/util/sha1/sha1_util.cpp libs/DXBCParser/{DXBCUtils,BlobContainer,ShaderBinary}.cpp)"
printf '%s\n' $L | xargs -P "$(nproc)" -I{} sh -c 'o="$1/$(basename "$2" .cpp).o"; shift 2; exec "$@" -c "$0" -o "$o"' {} "$O" {} "$TC/x86_64-w64-mingw32-clang++" -std=c++20 "${FL[@]}"
"$TC/x86_64-w64-mingw32-clang" "${FL[@]}" -c src/util/sha1/sha1.c -o "$O/sha1.o"
"$TC/x86_64-w64-mingw32-windres" -i src/d3d11/version.rc -o "$O/version.o"
"$TC/x86_64-w64-mingw32-clang++" -shared -static -Wl,--file-alignment=4096 -Wl,--no-insert-timestamp -Wl,-s -o "$O/raw.dll" "$O"/*.o src/d3d11/d3d11.def "$O/libwinemetal.a" "$O/libdxgi.a" -lgdi32 -luser32 -ladvapi32 -lsetupapi -ldxguid -luuid
python3 -I - "$O/raw.dll" "$O/d3d11.dll" <<'PY'
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); pe=struct.unpack('<I',d[0x3c:0x40])[0]
assert d[:2]==b'MZ' and pe>=0x60 and d[pe:pe+4]==b'PE\0\0',hex(pe)
d[0x40:0x60]=b'Wine builtin DLL'.ljust(32,b'\0'); open(sys.argv[2],'wb').write(d)   # what "winebuild --builtin" does
PY
echo built "$O/d3d11.dll"
