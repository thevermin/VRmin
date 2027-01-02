# QuestVRBridge · entorno común (lo usan los demás scripts con "source")
# RES  = archivos de la app (solo lectura, dentro de «VRmin Host.app»)
# P    = datos del usuario (motor, Windows, registros). Lo define la app con QVB_DATA.
RES="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
P="${QVB_DATA:-$HOME/Library/Application Support/QuestVRBridge}"
# PY = el Python que viene dentro de la app (el de /usr/bin pide instalar las herramientas de Apple, que nadie tendría
#      que necesitar para jugar); el del sistema solo si falta (app armada sin él)
PY="$RES/python/bin/python3"; [ -x "$PY" ] || PY=/usr/bin/python3
# (el Python de la app no trae certificados propios: usa los de macOS para HTTPS)
export SSL_CERT_FILE="${SSL_CERT_FILE:-/etc/ssl/cert.pem}"
# Mensajes en el idioma de la app (VRMIN_LANG=es → español; si no, inglés): say "español" "english"
say() { if [ "$VRMIN_LANG" = es ]; then echo "$1"; else echo "${2:-$1}"; fi; }
mkdir -p "$P/logs"
MOTOR="$P/motor"
WINEDIR="$MOTOR/wswine.bundle"
WINE_REAL="$WINEDIR/bin/wine"
WINE="$WINE_REAL"
WINESERVER="$WINEDIR/bin/wineserver"
FW="$MOTOR/Frameworks"
MARCA_MOTOR="gcenx-11.8+msync3+dxmt-vrmin4+mvk1+piezas5"   # (vrmin3: también el DXMT de 32 bits)

export WINEPREFIX="$P/prefijo"
export DYLD_FALLBACK_LIBRARY_PATH="$WINEDIR/lib:$FW:$FW/GStreamer.framework/Versions/1.0/lib:/usr/lib"
export GST_PLUGIN_PATH="$FW/GStreamer.framework/Versions/1.0/lib/gstreamer-1.0"
export GST_PLUGIN_SYSTEM_PATH="$GST_PLUGIN_PATH"
export WINEMSYNC=1
# (MoltenVK, para juegos Vulkan: traduce los shaders en varios núcleos a la vez, menos tirones al aparecer cosas nuevas)
export MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION=1
# La capa de Steam dentro de los juegos (gameoverlayrenderer) traba juegos y a Steam en Wine: desactivada.
# d3d11 incorporada (DXMT) va en los ajustes de Wine y no acá (ajustes_dll): las variables de entorno les ganan a los
# ajustes de cada programa, y Steam necesita uno propio.
if [ -f "$WINEPREFIX/.dll_d3d11" ]; then
  export WINEDLLOVERRIDES="dxgi,d3d10core=b;winemenubuilder.exe=d;gameoverlayrenderer,gameoverlayrenderer64=d"
else
  export WINEDLLOVERRIDES="dxgi,d3d11,d3d10core=b;winemenubuilder.exe=d;gameoverlayrenderer,gameoverlayrenderer64=d"
fi
# Juegos Unity: Mono lee mal el último error de Windows en hilos nuevos (archivos que no existen "existen").
# Este arreglo se carga en Wine y lo corrige sin tocar los juegos (ver arreglo_errores.c). Solo en Wine (por wine.sh):
# puesto para todo, macOS no abría sus propios programas de arm64e (curl, python…) en algunas Mac y el motor no se instalaba
if [ -f "$RES/arreglo_errores.dylib" ] && [ -x "$RES/wine.sh" ]; then
  export WINE_REAL QVB_ARREGLO="$RES/arreglo_errores.dylib"
  # (las partes grandes de las .dll que Wine copiaría en cada proceso, una vez para todos: ver arreglo_errores.c)
  export VRMIN_DLL_CACHE="$HOME/Library/Caches/VRminOS/dll"; mkdir -p "$VRMIN_DLL_CACHE" 2>/dev/null
  WINE="$RES/wine.sh"
fi
# Los juegos de 32 bits calculan con x87, que Rosetta traduce lentísimo: x87sidecar lo hace bien (ver arreglo_x87.c)
[ -x "$RES/x87sidecar" ] && export VRMIN_X87="$RES/x87sidecar"
# dxmt9: que no les saque el marco a los juegos en ventana, y su registro con los de los juegos
mkdir -p "$P/logs/juegos"; export DXMT9_BORDERLESS=0 DXMT9_LOG_PATH="$P/logs/juegos"
# Shared tools, Steam and SteamVR always start with DXMT. Decide which
# game Wine to use only after resolving the runtime and launch method.
GPTK_VERSION="3.0"
GPTK3_ACTIVO=0
gptk_instalado() {
  local root="$MOTOR/gptk/gptk3"
  [ -x "$root/wswine.bundle/bin/wine" ] && [ -x "$root/wswine.bundle/bin/wineserver" ] &&
    [ -s "$root/external/libd3dshared.dylib" ] &&
    [ -s "$root/external/D3DMetal.framework/D3DMetal" ]
}

seleccionar_motor_juego() {
  local G3="$MOTOR/gptk/gptk3"
  [ -z "${QVB_MOTOR_INSTALL:-}" ] && [ "$(cat "$P/motor_activo" 2>/dev/null)" = gptk3 ] || return 0
  case "$RUNTIME" in
    steamvr) say "SteamVR usa DXMT." "SteamVR uses DXMT."; return 0 ;;
    openxr|openvr) ;;
    *) return 0 ;;
  esac
  if [ "$LANZAR" != directo ] || [ -z "$EXE" ] || [ ! -f "$CARPETA/$EXE" ]; then
    say "Los juegos abiertos desde Steam usan DXMT." "Games launched by Steam use DXMT."
    return 0
  fi
  if ! gptk_instalado || [ ! -s "$RES/gptk/questvrbridge_openxr.dll" ] ||
      [ ! -s "$RES/gptk/questvrbridge_openxr.json" ] || [ ! -s "$RES/arreglo_gptk3.dylib" ] ||
      [ ! -s "$RES/arreglo_errores.dylib" ] || [ ! -x "$RES/wine.sh" ]; then
    say "GPTK 3 incompleto. Se usa DXMT." "Incomplete GPTK 3 installation. Using DXMT."
    return 0
  fi
  WINEDIR="$G3/wswine.bundle"
  WINE_REAL="$WINEDIR/bin/wine"
  WINESERVER="$WINEDIR/bin/wineserver"
  export WINE_REAL
  export DYLD_LIBRARY_PATH="$G3/external:$WINEDIR/lib/wine/x86_64-unix${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
  export DYLD_FALLBACK_LIBRARY_PATH="$WINEDIR/lib/wine/x86_64-unix:$G3/external:$FW:$FW/GStreamer.framework/Versions/1.0/lib:/usr/local/lib:/usr/lib"
  # Frames are encoded by QuestRenderer (as in the 23.12 setup), no interposer
  export VRMIN_GPTK_NAL=1
  # The GPTK 3 engine is really in use (jugar.sh picks the runtime by this): the pthread fix is only for this Wine
  GPTK3_ACTIVO=1
  export QVB_ARREGLO="${QVB_ARREGLO:+$QVB_ARREGLO:}$RES/arreglo_gptk3.dylib"
}
STEAMDIR="$WINEPREFIX/drive_c/Program Files (x86)/Steam"
STEAMLIB="$STEAMDIR/steamapps"

# De los procesos que llegan (uno por línea), solo los del Windows de VRmin: los que tienen abierto algo de su motor.
# El nombre no alcanza: los de CrossOver y otros Wine también se llaman «C:\…». (Sin la ruta completa: lsof escribe
# distinto los acentos que pueda tener)
de_vrmin() {
  local ids; ids=$(paste -sd, -)
  [ -n "$ids" ] || return 0
  lsof -nP -a -p "$ids" -Fpn 2>/dev/null | awk '
    /^p/ { pid = substr($0, 2); next }
    pid != "" && /\/motor\/(wswine\.bundle|gptk)\// { print pid; pid = "" }'
}
# VRChat corre en su propio motor (vrchat.py): al cerrarlo, cierra él el juego, SteamVR y lo demás. Falso si no estaba
cerrar_vrchat() {
  [ -z "${VRMIN_VOILE_SIGUE:-}" ] && pgrep -f "$RES/vrchat.py" >/dev/null 2>&1 || return 1
  pkill -f "$RES/vrchat.py"
  local i; for i in $(seq 1 30); do pgrep -f "$RES/vrchat.py" >/dev/null 2>&1 || break; sleep 0.5; done
  pkill -9 -f "$RES/vrchat.py"; pkill -9 -f "$P/voile/v"
  return 0
}
# Alyx ARM64 (alyx.py) se cierra solo y guarda: se le da su tiempo. Falso si no estaba
cerrar_alyx() {
  [ -z "${VRMIN_VOILE_SIGUE:-}" ] || return 1
  pgrep -f "$RES/alyx.py" >/dev/null 2>&1 || { pkill -9 -f "$P/alyx/runtime/"; return; }   # (o solo el juego, que quedó suelto)
  pkill -f "$RES/alyx.py"
  local i; for i in $(seq 1 100); do pgrep -f "$RES/alyx.py" >/dev/null 2>&1 || return 0; sleep 0.5; done
  pkill -9 -f "$RES/alyx.py"; pkill -9 -f "$P/alyx/runtime/"
  return 0
}
motor_listo() { [ -x "$WINE_REAL" ] && [ -f "$WINEDIR/lib/wine/x86_64-unix/winemetal.so" ] && [ -d "$FW" ] \
  && [ "$(cat "$WINEPREFIX/.wine_usado" 2>/dev/null)" = "$MARCA_MOTOR" ]; }
# (solo el steam.exe de verdad: el «start.exe /exec …\steam.exe» con que Wine lo abrió puede quedar vivo después de
#  que Steam se reinicia al actualizarse, y con «steam\.exe» a secas Steam parecía abierto para siempre)
steam_abierto() { pgrep -if '^c:\\program files \(x86\)\\steam\\steam\.exe' >/dev/null; }
# Ajustes de DLLs de Wine (una vez por Windows de VRmin): d3d11 incorporada (DXMT) para todos los programas, Steam
# incluido. Steam (de 32 bits) carga vrclient.dll con SteamVR abierto (para sus paneles en el visor); antes eso lo
# trababa dentro de Wine y se le sacaba d3d11 (sin ella no puede cargar vrclient.dll), pero entonces avisaba
# «Shared lib not found (102)» cada vez que buscaba SteamVR. Con el DXMT de VRmin de ahora se le devuelve.
# Vale desde la próxima vez que se abre Steam.
# Las letras de Windows (Arial, Verdana, Times…): macOS las trae, y la carpeta de fuentes de Wine está vacía. Los juegos de
# Unity miran esa carpeta: sin ellas, algunos textos (sobre todo en japonés o chino) quedaban en blanco. Son enlaces: no
# ocupan lugar, y un juego puede sumar las suyas. (Idea de Obelisk FX)
fuentes_windows() {
  local d="$WINEPREFIX/drive_c/windows" m="${MAC_FUENTES:-/System/Library/Fonts/Supplemental}" f
  [ -d "$d" ] && [ -d "$m" ] && [ ! -f "$WINEPREFIX/.fuentes" ] || return 0
  mkdir -p "$d/Fonts"
  for f in "$m"/{Arial,"Courier New","Times New Roman",Verdana,Georgia,"Trebuchet MS","Comic Sans MS",Tahoma,Impact,Webdings,Wingdings,"Microsoft Sans Serif"}*.ttf; do
    [ -f "$f" ] && [ ! -e "$d/Fonts/$(basename "$f")" ] && ln -s "$f" "$d/Fonts/"
  done
  touch "$WINEPREFIX/.fuentes"
}
# DirectX 8 y 9 directo a Metal (dxmt9, mac/wine/dx9): en lugar del de Wine, que va por OpenGL y es varias veces más
# lento. Necesita Metal 4 (macOS 26); en una Mac con un macOS anterior queda el de Wine. Un juego o un mod que trae su
# propio d3d9.dll sigue usando el suyo. Steam y su navegador se quedan con el de Wine.
# (con un archivo «dx9_de_wine» en la carpeta de datos, se vuelve al de Wine en todo)
DX9_VERSION=1
dx9_metal() {
  local d="$WINEPREFIX/drive_c/windows" m="$WINEPREFIX/.dx9_metal" quiero=metal-$DX9_VERSION a f orden
  [ -d "$d/syswow64" ] && [ -f "$RES/dx9/winemetal_dxmt9.so" ] || return 0
  [ "$(sw_vers -productVersion | cut -d. -f1)" -ge 26 ] && [ ! -f "$P/dx9_de_wine" ] || quiero=wine
  # (crear o actualizar el Windows de Wine puede volver a poner los suyos)
  [ "$(cat "$m" 2>/dev/null || echo wine)" = "$quiero" ] && { [ "$quiero" = wine ] || cmp -s "$RES/dx9/x86/d3d9.dll" "$d/syswow64/d3d9.dll"; } && return 0
  if [ "$quiero" = wine ]; then
    orden=builtin
  else
    orden=native,builtin
    for a in x64:system32 x86:syswow64; do
      for f in "$RES/dx9/${a%:*}/"*.dll "$RES/dx9/winemetal_dxmt9.so"; do
        cp "$f" "$d/${a#*:}/$(basename "$f").nuevo" && mv -f "$d/${a#*:}/$(basename "$f").nuevo" "$d/${a#*:}/$(basename "$f")" || return 1
      done
    done
  fi
  mkdir -p "$d/temp"
  {
    echo 'REGEDIT4'; echo
    printf '[HKEY_CURRENT_USER\\Software\\Wine\\DllOverrides]\n"d3d8"="%s"\n"d3d9"="%s"\n\n' $orden $orden
    for f in steam.exe steamwebhelper.exe steamwebhelper_real.exe; do
      printf '[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\%s\\DllOverrides]\n"d3d9"="builtin"\n\n' $f
    done
  } > "$d/temp/vrmin_dx9.reg"
  "$WINE" regedit /S 'C:\windows\temp\vrmin_dx9.reg' > /dev/null 2>&1 && echo "$quiero" > "$m"
  rm -f "$d/temp/vrmin_dx9.reg"
}
ajustes_dll() {
  [ -f "$WINEPREFIX/system.reg" ] || return 0
  if [ ! -f "$WINEPREFIX/.dll_d3d11" ]; then
    "$WINE" reg add 'HKCU\Software\Wine\DllOverrides' /v d3d11 /t REG_SZ /d builtin /f >/dev/null 2>&1 \
      && touch "$WINEPREFIX/.dll_d3d11" \
      && export WINEDLLOVERRIDES="dxgi,d3d10core=b;winemenubuilder.exe=d;gameoverlayrenderer,gameoverlayrenderer64=d"
  fi
  fuentes_windows
  dx9_metal
  # (lo que le falta a Wine para el servicio de Steam: ver agregar_export.py; también después de reinstalar el motor)
  local a
  for a in i386 x86_64; do
    "$PY" "$RES/agregar_export.py" "$WINEDIR/lib/wine/$a-windows/gdi32.dll" \
      D3DKMTSetProcessSchedulingPriorityClass=8 >/dev/null 2>&1
  done
  if [ ! -f "$WINEPREFIX/.steam_con_d3d11" ]; then
    "$WINE" reg delete 'HKCU\Software\Wine\AppDefaults\steam.exe\DllOverrides' /v d3d11 /f >/dev/null 2>&1
    touch "$WINEPREFIX/.steam_con_d3d11"
  fi
  return 0
}
