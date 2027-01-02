#!/bin/bash
# Abre un juego VR:  jugar.sh APPID [--en-la-mac] [argumentos extra]
# 1) decide el runtime y los argumentos del juego (vrjuegos.py: tu elección > lo conocido > lo detectado)
# 2) deja el Windows de VRmin apuntando a ese runtime (runtime.sh)
# 3) lo abre por Steam (lo normal) o directo (para probar con variables de entorno y diagnóstico)
# Todo queda en logs/juegos/APPID.log
source "$(dirname "$0")/entorno.sh"
source "$RES/runtime.sh"
cd "$P"
APPID="$1"; shift
# («--en-la-mac»: esta vez sin VR, en una ventana de la Mac, sin el Quest)
[ "$1" = "--en-la-mac" ] && { export VRMIN_EN_LA_MAC=1; shift; }
[ -n "$APPID" ] || { say "Falta el número del juego" "Missing the game number"; exit 1; }
motor_listo || { say "Primero instalá el motor." "Install the engine first."; exit 1; }
# (los de fuera de Steam, «p-…», no lo necesitan)
case "$APPID" in p-*) ;; *) steam_abierto || { say "Steam no está abierto. Abrilo y esperá a ver tu biblioteca." "Steam isn't open. Open it and wait until you see your library."; exit 1; } ;; esac

PERFIL="$("$PY" "$RES/vrjuegos.py" resolver "$APPID")" || exit 1
eval "$PERFIL"

mkdir -p "$P/logs/juegos"
LOG="$P/logs/juegos/$APPID.log"
{
  echo
  echo "======== $(date '+%Y-%m-%d %H:%M:%S') · $NOMBRE ($APPID)"
  say "Detectado: $DETECTADO" "Detected: $DETECTADO"
  [ -n "$SUGERENCIAS" ] && say "Sugerencias: $SUGERENCIAS" "Suggestions: $SUGERENCIAS"
  say "Runtime: $RUNTIME_NOMBRE (elegido: $PEDIDO) · abrir: $LANZAR" "Runtime: $RUNTIME_NOMBRE (chosen: $PEDIDO) · launch: $LANZAR"
  [ -n "$AVISO" ] && say "AVISO: $AVISO" "WARNING: $AVISO"
  [ ${#ARGS[@]} -gt 0 ] && say "Argumentos: ${ARGS[*]}" "Arguments: ${ARGS[*]}"
} | tee -a "$LOG"
# Run selection in this shell: a pipeline would discard the Wine environment.
seleccionar_motor_juego > >(tee -a "$LOG")
motor_listo || { say "Motor incompleto." "Engine incomplete."; exit 1; }
# (para la pantalla de carga del visor: qué juego se está abriendo, aunque se abra desde VRmin Host, y con qué runtime:
#  con SteamVR real avisa que tarda más) y su carpeta (con SteamVR real, VRmin Host le da al driver los ajustes de este
#  juego: SteamVR arranca antes que él)
printf '%s\t%s\t%s\t%s\t%s\n' "$APPID" "$NOMBRE" "$(date +%s)" "$RUNTIME" "$(basename "$CARPETA")" > "$P/lanzando.txt" 2>/dev/null

# Ajustes vacíos (0 bytes): pasa si el juego se cerró a la fuerza mientras los guardaba, y algunos juegos (Beat Saber)
# quedan en negro al leerlos. Se apartan (no se borran) para que el juego cree unos nuevos.
find "$WINEPREFIX/drive_c/users/"*/AppData/LocalLow -maxdepth 3 -type f \( -name "settings.ini" -o -name "settings.cfg" -o -name "*.settings" \) -size 0 2>/dev/null |
  while read -r f; do mv "$f" "$f.vacio.$(date +%s)" && say "Ajustes vacíos apartados: $f" "Empty settings moved aside: $f" | tee -a "$LOG"; done

# Siempre la última versión de nuestro runtime
mkdir -p "$WINEPREFIX/drive_c/questvrbridge"
# (with GPTK 3, the runtime is its own: the one built from mac/openxr with -DVRMIN_GPTK3, see mac/gptk/build_engine.sh)
RT="$RES/openxr"; [ "${GPTK3_ACTIVO:-}" = 1 ] && RT="$RES/gptk"
cp "$RT/questvrbridge_openxr.dll" "$RT/questvrbridge_openxr.json" "$WINEPREFIX/drive_c/questvrbridge/" || exit 1
# GPTK 3: games that need one swapchain per eye. The list lives in the data folder (juegos_por_ojo.txt, seeded from the
# default bundled with the app); each launch copies it into the prefix, where the DLL reads it.
if [ "$RT" = "$RES/gptk" ]; then
  LISTA="$P/juegos_por_ojo.txt"
  [ -f "$LISTA" ] || cp "$RES/juegos_por_ojo.txt" "$LISTA" 2>/dev/null || printf '%s\n' "# One game per line: the name the game reports, as in the log line xrCreateInstance de NAME" > "$LISTA"
  cp "$LISTA" "$WINEPREFIX/drive_c/questvrbridge/array_off_apps.txt"
fi
[ -f "$RES/openxr/questvrbridge_openxr32.dll" ] && cp "$RES/openxr/questvrbridge_openxr32.dll" "$RES/openxr/questvrbridge_openxr32.json" "$WINEPREFIX/drive_c/questvrbridge/"
fallo_runtime() {
  if [ "$(cut -f1 "$P/lanzando.txt" 2>/dev/null)" = "$APPID" ]; then rm -f "$P/lanzando.txt"; fi
  exit 1
}
preparar_runtime "$RUNTIME" 2>&1 | tee -a "$LOG"
[ "${PIPESTATUS[0]}" = 0 ] || fallo_runtime
# (SteamVR real: abierto antes que el juego y cerrado cuando el juego se cierra; con otro runtime, si quedó abierto de
#  un juego anterior, se cierra)
if [ "$RUNTIME" = "steamvr" ]; then
  abrir_steamvr 2>&1 | tee -a "$LOG"
  [ "${PIPESTATUS[0]}" = 0 ] || fallo_runtime
  cerrar_steamvr_con_el_juego "$(basename "$CARPETA")"
else cerrar_steamvr; fi
cerrar_ea_con_el_juego "$(basename "$CARPETA")"
# (OpenComposite: el grip de Touch como botón donde el juego lo usa para agarrar; OpenComposite busca esos controles en
#  la carpeta desde donde se abre el juego)
[ "$RUNTIME" = "openvr" ] && "$PY" "$RES/vrjuegos.py" controles_oc "$CARPETA" "$CARPETA/$(dirname "${EXE:-.}")" 2>&1 | tee -a "$LOG"
ajustes_dll
gpu_luid_dxmt 2>&1 | tee -a "$LOG"
microfono_wine 2>&1 | tee -a "$LOG"

# (juegos que necesitan un .bat de VRmin para abrir, como Titanfall 2 VR: se pone en su carpeta, con el compilador de
#  shaders de Microsoft que ya trae Steam, porque el de Wine dibuja mal alguno)
if [ -n "$EXE" ] && [ -f "$RES/lanzadores/$EXE" ]; then
  cp "$RES/lanzadores/$EXE" "$CARPETA/$EXE"
  C47="$STEAMDIR/bin/cef/cef.win64/d3dcompiler_47.dll"
  if [ -f "$C47" ] && [ ! -f "$CARPETA/d3dcompiler_47.dll" ]; then cp "$C47" "$CARPETA/"; fi
fi
# (en un disco externo sin el formato de la Mac, macOS deja archivitos «._algo» junto a los del juego, y algunos juegos
#  los toman por suyos y fallan al cargar. Se borran solo esos: los que empiezan con su firma. Idea de Obelisk FX)
case "$(cd "$CARPETA" 2>/dev/null && pwd -P)" in /Volumes/?*/?*)
  find "$CARPETA" -type f -name '._*' 2>/dev/null | while IFS= read -r f; do
    [ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" = 00051607 ] && rm -f "$f"
  done ;;
esac

if [ "$LANZAR" = "directo" ] && [ -n "$EXE" ] && [ -f "$CARPETA/$EXE" ]; then
  # Directo: el juego es hijo de este proceso, así que recibe las variables de entorno y el diagnóstico.
  # (Steam tiene que estar abierto igual; el juego se conecta a él.)
  say "Abriendo directo: $EXE" "Opening directly: $EXE" | tee -a "$LOG"
  case "$APPID" in p-*) ;; *) [ -f "$CARPETA/$(dirname "$EXE")/steam_appid.txt" ] || echo "$APPID" > "$CARPETA/$(dirname "$EXE")/steam_appid.txt" ;; esac
  if [ "$DIAGNOSTICO" = "1" ]; then
    export WINEDEBUG=err+all,warn+module,warn+vulkan,warn+seh,+loaddll
    export XR_LOADER_DEBUG=all
    say "Diagnóstico: WINEDEBUG=$WINEDEBUG XR_LOADER_DEBUG=all" "Diagnostics: WINEDEBUG=$WINEDEBUG XR_LOADER_DEBUG=all" | tee -a "$LOG"
  else
    export WINEDEBUG=-all,err+module,err+loaddll
  fi
  export DXMT_LOG_PATH="$P/logs"
  # (con un archivo «medir_juegos» en la carpeta de datos, DXMT anota cada minuto en qué se le va el procesador al juego)
  [ -f "$P/medir_juegos" ] && export VRMIN_PROFILE=1
  # Where the eye images come from: OpenComposite (OpenVR) hands them over directly, OpenXR games through their layers
  export VRMIN_SOURCE=$([ "$RUNTIME" = openvr ] && echo oc || echo xr)
  # (SteamVR real: lo que Steam les pasa a los juegos que abre; así el juego sabe que es de Steam y no pide volver a
  #  abrirse por Steam, y SteamVR lo reconoce y le da sus controles. Con los otros runtimes, como antes)
  [ "$RUNTIME" = "steamvr" ] && export SteamAppId="$APPID" SteamGameId="$APPID"
  for e in "${ENVS[@]}"; do
    # (con el diagnóstico, su WINEDEBUG gana: si no, el del perfil del juego lo apagaba y no quedaba nada)
    [ "$DIAGNOSTICO" = "1" ] && case "$e" in WINEDEBUG=*) continue ;; esac
    export "$e"; echo "Variable: $e" >> "$LOG"
  done
  cd "$CARPETA/$(dirname "$EXE")"
  # (un .bat lo abre el cmd de Wine, desde su carpeta: así encuentra lo que llama con rutas relativas)
  case "$EXE" in
    *.[bB][aA][tT]) "$WINE" cmd /c "$(basename "$EXE")" "${ARGS[@]}" "$@" >> "$LOG" 2>&1 < /dev/null & ;;
    *) (
      start=$SECONDS
      result=0
      "$WINE" "$CARPETA/$EXE" "${ARGS[@]}" "$@" || result=$?
      if [ "$DIAGNOSTICO" = "1" ]; then
        printf '\n[VRmin] app=%s runtime=%s exit=%s elapsed=%ss\n' "$APPID" "$RUNTIME" "$result" "$((SECONDS-start))"
      fi
      exit "$result"
    ) >> "$LOG" 2>&1 < /dev/null & ;;
  esac
  disown
else
  [ "$LANZAR" = "directo" ] && say "No encontré el ejecutable ($EXE): lo abro por Steam" "Couldn't find the executable ($EXE): opening it through Steam" | tee -a "$LOG"
  [ ${#ENVS[@]} -gt 0 ] && say "(las variables de entorno solo se aplican al abrir directo)" "(environment variables only apply when opening directly)" | tee -a "$LOG"
  say "Pidiendo a Steam que abra el juego (si pregunta cómo abrirlo, elegí SteamVR / realidad virtual)" "Asking Steam to open the game (if it asks how to launch it, choose SteamVR / virtual reality)" | tee -a "$LOG"
  export WINEDEBUG=-all
  "$WINE" "C:\\Program Files (x86)\\Steam\\steam.exe" -applaunch "$APPID" "${ARGS[@]}" "$@" >> "$P/logs/steam.log" 2>&1 &
fi
# (para el modo automático: si no llega ninguna imagen, la próxima vez se prueba el otro runtime)
"$PY" "$RES/vrjuegos.py" intento "$APPID" "$RUNTIME" > /dev/null 2>&1
sleep 3
say "Registros: logs/juegos/$APPID.log · runtime: prefijo/drive_c/questvrbridge/questvrbridge_log.txt" "Logs: logs/juegos/$APPID.log · runtime: prefijo/drive_c/questvrbridge/questvrbridge_log.txt"
