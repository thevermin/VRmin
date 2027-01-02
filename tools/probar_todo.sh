#!/bin/bash
# Corre todas las pruebas de tools/ (las que necesitan Swift, solo en una Mac). Sale con error si alguna falla.
cd "$(dirname "$0")/.."
export LIBGL_ALWAYS_SOFTWARE=1
T=$(mktemp -d); mal=0; saltadas=0
probar() { # nombre, comando…
  local n=$1; shift
  if "$@" > "$T/salida" 2>&1; then echo "bien  $n"; else echo "MAL   $n"; tail -15 "$T/salida" | sed 's/^/      /'; mal=$((mal+1)); fi
}
for f in tools/test_*.py; do
  if grep -qE "xcrun|run\(\['swift|output\(\[.swift" "$f" && ! command -v xcrun >/dev/null; then echo "—     $(basename "$f") (solo en una Mac)"; saltadas=$((saltadas+1)); continue; fi
  probar "$(basename "$f")" python3 "$f"
done
cpp() { c++ -O2 -std=c++17 -w "$1" -lpthread -o "$T/p" && "$T/p"; }
for f in tools/test_*.cpp; do probar "$(basename "$f")" cpp "$f"; done
red() { cc -O2 -w -Icomun -Icomun/mbedtls/include -Icomun/mbedtls/library '-DMBEDTLS_CONFIG_FILE="red_mbedtls.h"' tools/test_red.c comun/red.c comun/mbedtls/library/*.c -lpthread -o "$T/p" && "$T/p"; }
probar test_red.c red
probar test_cerrar.sh bash tools/test_cerrar.sh
probar test_dll_compartida.sh bash tools/test_dll_compartida.sh
probar test_cerrar_ea.sh bash tools/test_cerrar_ea.sh
probar test_dx9.sh bash tools/test_dx9.sh
probar test_steam_abrir.sh bash tools/test_steam_abrir.sh
probar test_biblioteca_externa.sh bash tools/test_biblioteca_externa.sh
probar test_muestra_juego.sh bash tools/test_muestra_juego.sh
probar test_visor_wifi.sh bash tools/test_visor_wifi.sh
rm -rf "$T"
echo "$mal con problemas, $saltadas salteadas"
[ $mal = 0 ]
