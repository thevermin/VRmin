#!/bin/bash
# Cierra solo el juego abierto (no Steam): primero le pide que se cierre y, si no responde, lo termina.
#   cerrar_juego.sh            cualquier juego abierto (SteamVR no cuenta; si está abierto solo, sin juego, se cierra él)
#   cerrar_juego.sh <carpeta>  solo ese juego (su carpeta en steamapps/common)
source "$(dirname "$0")/entorno.sh"
case "${1:-VRChat}" in VRChat) cerrar_vrchat && { say "Juego cerrado." "Game closed."; exit 0; } ;; esac
case "${1:-Half-Life Alyx}" in "Half-Life Alyx") cerrar_alyx && { say "Juego cerrado." "Game closed."; exit 0; } ;; esac
# (por Steam la ruta es de Windows, con «\»; abierto directo es de la Mac, con «/»)
export FILTRO="steamapps\\common\\${1:-}" FILTRO2="steamapps/common/${1:-}"   # (awk lo lee de ENVIRON: sin procesar las barras)
# Sin carpeta, SteamVR (también en steamapps/common) no es un juego: con un juego abierto desde su menú se cierra el
# juego y se vuelve a la sala de SteamVR, como en un Valve Index
export SIN=""; [ -z "${1:-}" ] && SIN="steamvr"
todos() { ps -axo pid=,command= | awk 'BEGIN { f = tolower(ENVIRON["FILTRO"]); g = tolower(ENVIRON["FILTRO2"]); s = ENVIRON["SIN"] }
  { cmd = tolower(substr($0, index($0, $2))) }
  (index(cmd, f) || index(cmd, g)) && !(s != "" && (index(cmd, f s "\\") || index(cmd, g s "/"))) { print $1 "\t" cmd }'; }
juego() { todos | cut -f1 | de_vrmin; }   # (los juegos abiertos en CrossOver no se tocan)
juegos() { todos | awk -F'\t' -v ids=" $(juego | tr '\n' ' ')" 'index(ids, " " $1 " ")'; }
P1=$(juego)
# VRmin: los juegos propios (juegos_propios.json) no están en steamapps/common,
# así que el filtro de arriba no los ve. Buscar por la carpeta que jugar.sh
# dejó en lanzando.txt (campo 5), comparando sin distinción de mayúsculas.
if [ -z "$P1" ] && [ -f "$P/lanzando.txt" ]; then
  DIR="$(cut -f5 "$P/lanzando.txt" 2>/dev/null | tail -1)"
  if [ -n "$DIR" ]; then
    LOW="$(printf '%s' "$DIR" | tr '[:upper:]' '[:lower:]')"
    P1="$(ps -axo pid=,command= | awk -v d="$LOW" 'tolower($0) ~ d && /\.exe/ { print $1; exit }')"
  fi
fi
# VRmin: si el PID vino del fallback (juego propio, fuera de steamapps/common),
# juego() sigue devolviendo vacío y el bloque de abajo creería que ya cerró.
# Cerrar directamente ese PID: pedirle a Windows que termine el .exe y, si
# sigue vivo, matarlo. Sin esto «Cerrar juego» no hacía nada con los juegos propios.
if [ -n "$P1" ] && [ -z "$(juego)" ]; then
  EXE="$(ps -p "$P1" -o command= | grep -o '[^\\/]*\.exe' | head -1)"
  [ -n "$EXE" ] && WINEDEBUG=-all "$WINE" taskkill /IM "$EXE" >/dev/null 2>&1 &
  sleep 2
  kill -9 "$P1" 2>/dev/null || true
  say "Juego cerrado." "Game closed."
  exit 0
fi
if [ -z "$P1" ]; then
  # Sin juego, pero con SteamVR abierto solo (abrir_steamvr.sh): «Cerrar» desde el visor lo cierra a él
  if [ -z "${1:-}" ] && pgrep -f 'vrserver\.exe' >/dev/null; then
    source "$RES/runtime.sh"
    cerrar_steamvr
    ( esconder_steam ) > /dev/null 2>&1 < /dev/null &
    say "SteamVR cerrado." "SteamVR closed."
    exit 0
  fi
  say "No hay ningún juego abierto." "No game is open."; exit 0
fi
# El nombre del programa (…\Juego.exe) para pedirle a Windows que lo cierre como corresponde
juegos | cut -f2- | grep -o '[^\\/]*\.exe' | sort -u | while IFS= read -r exe; do
  WINEDEBUG=-all "$WINE" taskkill /IM "$exe" >/dev/null 2>&1 &
done
for i in $(seq 1 8); do sleep 0.5; [ -z "$(juego)" ] && break; done
P2=$(juego)
[ -n "$P2" ] && kill $P2 2>/dev/null && sleep 2
P3=$(juego)
[ -n "$P3" ] && kill -9 $P3 2>/dev/null
say "Juego cerrado." "Game closed."
# Con SteamVR real abierto para este juego: se cierra ya (lo cerraste vos, desde VRmin: se vuelve a VRmin, no a la sala
# de SteamVR). Si no, lo cerraba el que vigila el juego, 30 a 45 segundos después. En segundo plano: se cierra bien
# (hasta 15 s) sin hacerte esperar
if pgrep -f 'vrserver\.exe' >/dev/null 2>&1; then
  source "$RES/runtime.sh"
  [ -f "$Q/.vigia_steamvr" ] && ( cerrar_steamvr; esconder_steam ) > /dev/null 2>&1 < /dev/null &
  disown 2>/dev/null || true
fi
