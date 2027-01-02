#!/bin/bash
# build-dxgi.sh SRC OUT LLVM_MINGW_BIN WINEMETAL_DLL : builds only DXMT's 64-bit dxgi.dll with llvm-mingw
set -e
SRC="$1"; O="$2"; TC="$3"; WM="$4"; mkdir -p "$O"; cd "$SRC"
{ echo "LIBRARY winemetal.dll"; echo EXPORTS; "$TC/llvm-readobj" --coff-exports "$WM" | awk '/Name: ./{print "    "$2}'; } > "$O/winemetal.def"
"$TC/llvm-dlltool" -m i386:x86-64 -d "$O/winemetal.def" -l "$O/libwinemetal.a"
FL=(-O3 -DNDEBUG -DNOMINMAX -D_WIN32_WINNT=0xa00 -fblocks -w -Iinclude -Ilibs -Isrc/util -Isrc/winemetal -Isrc/dxmt -Isrc/airconv -Isrc/dxgi)
pids=()
for f in src/dxgi/{dxgi_adapter,dxgi_factory,dxgi_output,dxgi_options,dxgi}.cpp src/util/{util_env,util_string,util_bloom,util_md5,thread,wsi_monitor_win32,wsi_window_win32,wsi_platform_win32}.cpp \
  src/util/com/{com_guid,com_private_data}.cpp src/util/config/config.cpp src/util/log/log.cpp src/util/sha1/sha1_util.cpp src/dxmt/dxmt_format.cpp; do
  "$TC/x86_64-w64-mingw32-clang++" -std=c++20 "${FL[@]}" -c "$f" -o "$O/$(basename "$f" .cpp).o" & pids+=($!)
done
"$TC/x86_64-w64-mingw32-clang" "${FL[@]}" -c src/util/sha1/sha1.c -o "$O/sha1.o"
"$TC/x86_64-w64-mingw32-windres" -i src/dxgi/version.rc -o "$O/version.o"
for p in "${pids[@]}"; do wait "$p"; done
"$TC/x86_64-w64-mingw32-clang++" -shared -static -Wl,--file-alignment=4096 -Wl,--no-insert-timestamp -Wl,-s -o "$O/raw.dll" "$O"/*.o src/dxgi/dxgi.def "$O/libwinemetal.a" -lgdi32 -luser32 -ladvapi32 -lsetupapi -ldxguid -luuid
python3 -I - "$O/raw.dll" "$O/dxgi.dll" <<'PY'
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); pe=struct.unpack('<I',d[0x3c:0x40])[0]
assert d[:2]==b'MZ' and pe>=0x60 and d[pe:pe+4]==b'PE\0\0',hex(pe)
d[0x40:0x60]=b'Wine builtin DLL'.ljust(32,b'\0'); open(sys.argv[2],'wb').write(d)   # what "winebuild --builtin" does
PY
echo built "$O/dxgi.dll"
