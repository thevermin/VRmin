#!/bin/bash
set -eu
cd "$(dirname "$0")"
c="$(cd ../../comun && pwd)"
dir=".deps/tls"
mkdir -p "$dir"
export c dir
# Each translation unit has its own object. Header/config changes invalidate the cache.
if [ ! -e "$dir/.built" ] || [ "$c/red_mbedtls.h" -nt "$dir/.built" ] || [ "$c/red.h" -nt "$dir/.built" ] || [ -n "$(find "$c/mbedtls" -name '*.h' -newer "$dir/.built" -print -quit)" ]; then
    rm -f "$dir"/*.o
fi
printf '%s\0' "$c/red.c" "$c"/mbedtls/library/*.c | xargs -0 -P 4 -n 1 bash -c '
  o="$dir/$(basename "$1" .c).o"
  if [ ! -f "$o" ] || [ "$1" -nt "$o" ]; then
    x86_64-w64-mingw32-gcc -O2 -D_WIN32_WINNT=0x0A00 -I"$c" -I"$c/mbedtls/include" -I"$c/mbedtls/library" -DMBEDTLS_CONFIG_FILE=\"red_mbedtls.h\" -c "$1" -o "$o"
  fi' _
x86_64-w64-mingw32-ar rcs "$dir/libred.a" "$dir"/*.o
touch "$dir/.built"
