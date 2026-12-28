#!/bin/bash
# Trabajar en una copia. No sustituir las ediciones del usuario al actualizar el repo.
set -euo pipefail
cd "$(dirname "$0")/.."
blender="${BLENDER:-/Applications/Blender.app/Contents/MacOS/Blender}"
file="${AURORA_FILE:-$HOME/VRminOS-Arte/Aurora-3D-v1.blend}"
case "${1:-abrir}" in
  abrir)
    mkdir -p "$(dirname "$file")"
    if [[ ! -e "$file" ]]; then cp -n docs/aurora/Aurora.blend "$file"; fi
    open -a Blender "$file"
    ;;
  exportar)
    [[ -f "$file" && -x "$blender" ]] || { echo "Falta la escena o Blender en Aplicaciones."; exit 1; }
    "$blender" -b "$file" -t 3 --python-exit-code 1 -P tools/blender/export_aurora.py
    ;;
  *) echo "Usá bash mac/aurora_lab.sh abrir o exportar"; exit 2 ;;
esac
