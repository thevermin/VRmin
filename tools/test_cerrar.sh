#!/bin/bash
# «Cerrar todo» y «Cerrar juego» solo cierran lo del Windows de VRmin: un juego abierto en CrossOver (se llama igual) sigue
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'kill -9 $OTRO $O2 2>/dev/null; rm -rf "$T"' EXIT
export QVB_DATA="$T/datos con espacios"; B=motor/wswine.bundle/bin
mkdir -p "$QVB_DATA/$B" "$QVB_DATA/prefijo" "$T/CrossOver"
printf 'int sleep(unsigned);int main(void){sleep(60);return 0;}' > "$T/p.c"
cc $CERRAR_ARCH "$T/p.c" -o "$QVB_DATA/$B/juego" && cp "$QVB_DATA/$B/juego" "$T/CrossOver/juego" || exit 1
N='C:\Program Files (x86)\Steam\steamapps\common\Prueba\prueba.exe'
abrir() { ( exec -a "$N" "$1/juego" ) & }
vivo() { kill -0 "$1" 2>/dev/null && [ "$(ps -o stat= -p "$1" | cut -c1)" != Z ]; }
mal=0; ver() { if "${@:2}"; then echo "bien  $1"; else echo "MAL   $1"; mal=1; fi; }
no() { ! "$@"; }
abrir "$T/CrossOver"; OTRO=$!
for s in cerrar_juego.sh cerrar.sh; do
  abrir "$QVB_DATA/$B"; NUESTRO=$!; sleep 1
  bash mac/app/recursos/$s > "$T/salida" 2>&1
  ver "$s cierra lo de VRmin" no vivo $NUESTRO
  ver "$s no toca lo de otro Wine" vivo $OTRO
done
exit $mal
