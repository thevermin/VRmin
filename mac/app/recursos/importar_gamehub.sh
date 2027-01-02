#!/bin/bash
# Trae un juego ya descargado en GameHub, o en el Steam de una botella de CrossOver, a la biblioteca de Steam de VRmin
# (copia instantánea de APFS: no ocupa espacio extra). Uso: importar_gamehub.sh APPID [carpeta steamapps de origen]
set -e
source "$(dirname "$0")/entorno.sh"
cd "$P"
APPID="$1"
SRC="${2:-$HOME/GameHub/steamapps}"; DE=GameHub; case "$SRC" in */CrossOver/Bottles/*) DE=CrossOver ;; esac
ACF="$SRC/appmanifest_$APPID.acf"
[ -f "$ACF" ] || { say "No encontré ese juego en $DE" "Couldn't find that game in $DE"; exit 1; }
[ -f "$STEAMDIR/steam.exe" ] || { say "Primero instalá Steam." "Install Steam first."; exit 1; }
steam_abierto && { say "Cerrá Steam primero (botón \"Cerrar todo\") para que vea el juego nuevo al abrirlo." "Close Steam first (\"Close\" button) so it sees the new game when it opens."; exit 1; }
DIR=$(sed -n 's/^[[:space:]]*"installdir"[[:space:]]*"\(.*\)".*/\1/p' "$ACF" | head -1)
[ -n "$DIR" ] && [ -d "$SRC/common/$DIR" ] || { say "Faltan los archivos del juego en $DE" "The game's files are missing in $DE"; exit 1; }
DST="$STEAMLIB/common/$DIR"
mkdir -p "$STEAMLIB/common"
if [ ! -d "$DST" ]; then
  say "Copiando \"$DIR\" (copia instantánea)..." "Copying \"$DIR\" (instant copy)..."
  if ! cp -cR "$SRC/common/$DIR" "$DST" 2>/dev/null; then
    # (en otro disco es una copia de verdad: ocupa lo mismo que el juego. Se hace aparte: si se corta, no queda a medias)
    rm -rf "$DST"
    if [ "$(du -sk "$SRC/common/$DIR" | cut -f1)" -ge "$(df -Pk "$STEAMLIB" | awk 'NR == 2 { print $4 }')" ]; then
      say "No hay lugar en el disco para copiar \"$DIR\"." "Not enough disk space to copy \"$DIR\"."; exit 1
    fi
    rm -rf "$DST.copiando"
    cp -R "$SRC/common/$DIR" "$DST.copiando" && mv "$DST.copiando" "$DST"
  fi
fi
# (en CrossOver, un «.original» puede ser de un mod: no se toca)
if [ "$DE" = CrossOver ]; then
  cp "$ACF" "$STEAMLIB/"
  say "Listo: \"$DIR\" ya está en tu biblioteca. Lo que instaló aparte (como la app de EA) y las partidas guardadas en CrossOver no se copian." \
      "Done: \"$DIR\" is in your library. Anything it installed separately (like the EA app) and saves kept in CrossOver aren't copied."
  exit 0
fi
# Si en GameHub habíamos modificado algo (guardando el original), se restaura el original
find "$DST" -name '*.original' -print0 | while IFS= read -r -d '' f; do mv -f "$f" "${f%.original}"; say "Restaurado: ${f#$DST/}" "Restored: ${f#$DST/}"; done
find "$DST" \( -name 'questvrbridge_log.txt' -o -name 'unity_actual.log' -o -name 'unity_anterior.log' -o -name 'unity_crash_*.log' \) -delete
cp "$ACF" "$STEAMLIB/"
say "Listo: \"$DIR\" ya está en tu biblioteca de Steam de QuestVRBridge." "Done: \"$DIR\" is now in your VRmin Steam library."
