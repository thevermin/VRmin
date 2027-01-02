#!/bin/bash
# La app de EA que abrió un juego se cierra con él; la que ya estaba abierta, no. Con el servicio de EA no se mete
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'kill -9 $(jobs -p) $EA $SRV $J 2>/dev/null; rm -rf "$T"' EXIT
export QVB_DATA="$T/datos con espacios"; B="$QVB_DATA/motor/wswine.bundle/bin"; X="$QVB_DATA/prefijo/drive_c"
mkdir -p "$B" "$X/questvrbridge" "$X/Program Files/Electronic Arts" "$T/b" "$T/r"
printf 'int sleep(unsigned);int main(void){sleep(60);return 0;}' > "$T/p.c"; cc "$T/p.c" -o "$B/p" || exit 1
printf '#!/bin/bash\n/bin/sleep $(awk "BEGIN{print $1/10}")\n' > "$T/b/sleep"; chmod +x "$T/b/sleep"   # (diez veces más rápido)
cp mac/app/recursos/*.sh "$T/r/"; printf 'source "%s/entorno.sh"; source "%s/runtime.sh"; cerrar_ea_con_el_juego Prueba\n' "$T/r" "$T/r" > "$T/jugar.sh"
E='C:\Program Files\Electronic Arts\EA Desktop\EA Desktop\'
vivo() { kill -0 "$1" 2>/dev/null && [ "$(ps -o stat= -p "$1" | cut -c1)" != Z ]; }
jugar() { PATH="$T/b:$PATH" bash "$T/jugar.sh"; }
mal=0; ver() { if "${@:2}"; then echo "bien  $1"; else echo "MAL   $1"; mal=1; fi; }; no() { ! "$@"; }
juego() { ( exec -a 'Z:\Volumes\Juegos\steamapps\common\Prueba\prueba.exe' "$B/p" ) & J=$!; }
jugar
( exec -a "${E}EADesktop.exe" "$B/p" ) & EA=$!; ( exec -a "${E}EABackgroundService.exe" "$B/p" ) & SRV=$!
/bin/sleep 2; ver "mientras el juego no abrió, sigue" vivo $EA
juego; /bin/sleep 3; ver "con el juego abierto, sigue" vivo $EA
kill -9 $J; for i in $(seq 30); do vivo $EA && /bin/sleep .5; done; ver "al cerrar el juego, se cierra" no vivo $EA; ver "el servicio queda" vivo $SRV
( exec -a "${E}EADesktop.exe" "$B/p" ) & EA=$!; /bin/sleep .3
jugar; juego; /bin/sleep 2; kill -9 $J; /bin/sleep 8; ver "si ya estaba abierta, no se toca" vivo $EA
exit $mal
