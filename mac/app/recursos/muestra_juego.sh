#!/bin/bash
# El juego abierto va lento: 3 segundos de en qué se le va el tiempo (la herramienta «sample» de macOS), a
# logs/juegos/lento.log. Lo pide el servidor, pocas veces por partida (ver SlowGame en main.swift). Queda en la Mac, y va
# en el reporte si armás uno.
source "$(dirname "$0")/entorno.sh"
# El juego: de los que están en una carpeta de Steam, el que más procesador usa (sin SteamVR)
PID=$(ps -axo pid=,pcpu=,command= | grep -i '[s]teamapps.common' | grep -vi 'common.steamvr' | grep -i '\.exe' | sort -rnk2 | awk 'NR==1 {print $1}')
[ -n "$PID" ] || exit 1
mkdir -p "$P/logs/juegos"
T=$(mktemp) || exit 1
# (sin las líneas de ntdll.so que no dicen qué función es: son cientos iguales por hilo, casi todo el archivo)
/usr/bin/sample "$PID" 3 -file "$T" >/dev/null 2>&1 && grep -av '???  (in ntdll\.so)' "$T" > "$T.2" && mv "$T.2" "$P/logs/juegos/lento.log"; R=$?
rm -f "$T" "$T.2"; exit $R
