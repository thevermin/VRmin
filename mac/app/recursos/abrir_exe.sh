#!/bin/bash
# Abre un programa de Windows (un instalador, por ejemplo) en el Windows de VRmin: abrir_exe.sh <archivo.exe>
source "$(dirname "$0")/entorno.sh"
case "$1" in *.[eE][xX][eE]) ;; *) say "Elegí un archivo .exe." "Choose an .exe file."; exit 1 ;; esac
[ -f "$1" ] || { say "No encuentro $1." "Can't find $1."; exit 1; }
motor_listo || { say "Primero instalá el motor en VRmin Host." "Install the engine in VRmin Host first."; exit 1; }
ajustes_dll
say "Abriendo $(basename "$1")…" "Opening $(basename "$1")…"
WINEDEBUG=-all "$WINE" "$1" > "$P/logs/programa.log" 2>&1 < /dev/null
