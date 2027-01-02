#!/bin/bash
# Prueba DirectX 8, 9 y 10 en esta Mac, sin visor, sin Steam y sin ningún juego:  bash mac/probar_dx.sh
# Abre unas ventanitas (un triángulo naranja, unos segundos cada una), y al final muestra si dibujaron bien, a cuántos
# cuadros por segundo y con qué. También los videos de DirectX 9 y las cuentas x87. Necesita VRmin Host ya compilado.
#   bash mac/probar_dx.sh <número de Steam>   abre ese juego con los cuadros por segundo a la vista, y anota cada 20
#       segundos en qué se le va el procesador (logs/prueba_dx_procesador.log). Steam tiene que estar abierto.
cd "$(dirname "$0")"
QVB_DATA="${QVB_DATA:-$(defaults read local.questvrbridge.app dataDir 2>/dev/null)}"
if [ -z "$QVB_DATA" ] && [ -d "$HOME/Documents/QuestVRBridge/prototipo/motor" ]; then QVB_DATA="$HOME/Documents/QuestVRBridge/prototipo"; fi
if [ -n "$QVB_DATA" ]; then export QVB_DATA; else unset QVB_DATA; fi   # (lo lee también vrjuegos.py)
E="VRmin Host.app/Contents/Resources/qvb/entorno.sh"
[ -f "$E" ] || { echo "Falta VRmin Host: corré antes  bash mac/probar_lab.sh host"; exit 1; }
X="$PWD/wine/prueba_dx/programas"
VRMIN_LANG=es; source "$E"
[ -x "$WINE_REAL" ] || { echo "Primero instalá el motor desde VRmin Host."; exit 1; }
export WINEDEBUG=-all
ajustes_dll
LOG="$P/logs/prueba_dx.log"; DETALLE="$P/logs/prueba_dx_detalle.log"
if [ -z "$1" ]; then
  : > "$LOG"; : > "$DETALLE"
  for p in dx8_32 dx9_32 dx9_64 dx10_32 dx10_64 video9_32 x87_32; do
    # (si se cuelga, se corta a los 90 segundos)
    r="$(perl -e 'alarm 90; exec @ARGV' "$WINE" "$X/$p.exe" 2>> "$DETALLE" < /dev/null | tr -d '\r')"
    echo "${r:-$p SE CERRÓ SOLO O SE COLGÓ}" | tee -a "$LOG"
  done
  echo; echo "Guardado en $LOG"; exit 0
fi
steam_abierto || { echo "Abrí Steam desde VRmin Host, esperá a ver tu biblioteca y repetí."; exit 1; }
PERFIL="$(VRMIN_EN_LA_MAC=1 "$PY" "$RES/vrjuegos.py" resolver "$1")" || exit 1
eval "$PERFIL"
[ -f "$CARPETA/$EXE" ] || { echo "No encontré el programa del juego ($EXE)."; exit 1; }
echo "Abriendo $NOMBRE. Esta ventana espera hasta que lo cierres…"
cd "$CARPETA/$(dirname "$EXE")"
: > "$P/logs/prueba_dx_procesador.log"
export SteamAppId="$1" SteamGameId="$1" MTL_HUD_ENABLED=1 MTL_HUD_LOG_ENABLED=1
export VRMIN_PROFILE="$(cd "$P/logs" && echo "Z:$(pwd -P)/prueba_dx_procesador.log" | tr / '\\')"
"$WINE" "$CARPETA/$EXE" > "$P/logs/prueba_dx_juego.log" 2>&1 < /dev/null
echo "Juego cerrado."
