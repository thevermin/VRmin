#!/bin/bash
# Instala el "motor" de QuestVRBridge en la carpeta de datos:
#  - Wine 11 (compilación para Mac de Gcenx, la que distribuye WineHQ) + bibliotecas de Sikarugir (GStreamer…)
#    (Wine 11: texturas compartidas entre programas, para la copia directa de DXMT. El Wine 11 de Sikarugir
#     no puede abrir programas nuevos: wineboot falla con «failed to start wineboot 1», probado en CI)
#  - msync (de CrossOver: la sincronización entre programas de Windows sin pasar por wineserver): wineserver y
#    ntdll.so de Wine 11.8 compilados con mac/wine/msync.patch (.github/workflows/wine.yml), encima del Wine de Gcenx
#  - DXMT (DirectX 11 -> Metal): la versión de notpop (github.com/notpop/dxmt, Wine 11 Metal view fix) con
#    mac/dxmt/msaa-8x-to-4x.patch, compilada por VRmin (.github/workflows/dxmt.yml) y publicada con VRmin 0.55. El
#    DXMT oficial v0.80 no puede crear la ventana de Metal con el Wine de Gcenx («Failed to create metal view»: los
#    juegos se cierran a los 5 segundos) y el más nuevo no dibuja algunos juegos (Aircar)
#  - Un Windows (prefijo) con nuestro runtime OpenXR registrado
#  - OpenComposite para juegos OpenVR/SteamVR (sin tocar archivos de los juegos)
set -e
export QVB_MOTOR_INSTALL=1   # (always the DXMT engine, even if the app picked GPTK 3; see entorno.sh)
source "$(dirname "$0")/entorno.sh"
cd "$P"
# Todo lo que pasa queda también en logs/instalar_motor.log (para revisar errores)
exec > >(tee -a "$P/logs/instalar_motor.log") 2>&1
echo "======== $(date '+%Y-%m-%d %H:%M:%S') · instalar_motor.sh"
trap 'c=$?; [ $c -ne 0 ] && echo "ERROR: terminó con código $c en la línea $LINENO"' EXIT
BASE="https://github.com/Sikarugir-App"
# wine-devel 11.8: exporta las funciones de la ventana de Mac que necesita DXMT (la 11.0 estable y la 11.18 no)
ENGINE="gcenx wine-devel 11.8"
# (primero la copia sin cambios que guarda VRmin en su release, después la de Gcenx, que le cambió el nombre el 30/11/2026)
ENGINE_URL="https://github.com/thevermin/VRmin/releases/download/v0.62/wine-devel-11.8-macos-x64.tar.xz https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.8/wine-devel-11.8-macos-x64.tar.xz"
ENGINE_SHA="5c9f0984961ee6289f4f2c4fe751c27f02b6c28855154e3f99b7e2bd8108b620"
ENGINE_APP="Wine Devel.app"
# (Sikarugir borra las versiones viejas de la plantilla —el 10/12/2026 dejó solo la 1.0.30 y la 1.0.21 daba 404, #49—:
#  primero la copia sin cambios que guarda VRmin en su release, después la de Sikarugir)
TPL="Template-1.0.30"
TPL_URL="https://github.com/thevermin/VRmin/releases/download/v0.62/$TPL.tar.xz $BASE/Template/releases/download/v1.0/$TPL.tar.xz"
TPL_SHA="addfb59e7eebf19a8a5cd119f968c73c6ab81ef0b3f6b47d4ebc74383e920eca"
# (3: el DXMT oficial de octubre con los arreglos de steamac, .github/workflows/dxmt.yml)
DXMT_URL="https://github.com/thevermin/VRmin/releases/download/v0.62/dxmt-vrmin-3.tar.gz"
DXMT_SHA="1b8a1f3593496171d5baf579ba3e1db4fb15ba914a98a23126ff7fe94bca0f4c"
DXMT_DIR="$P/dxmt/vrmin-3"
# (2: también win32u, con Vulkan para SteamVR real: las texturas compartidas por Metal, y FreeType)
MSYNC_URL="https://github.com/thevermin/VRmin/releases/download/v0.62/wine-msync-vrmin-4.tar.gz"
MSYNC_SHA="654976ad9677aeb189112d9c8f40ce3a9627e7feb6e3bf3e36cd7473103919d5"
# MoltenVK de VRmin: el fork de UTM (1.4.1 con geometry shaders) con los arreglos de steamac (.github/workflows/moltenvk.yml)
MVK_URL="https://github.com/thevermin/VRmin/releases/download/v0.62/moltenvk-vrmin-1.tar.gz"
MVK_SHA="b335b9719cf3be02fc225f733e1697ba6c8b082e03db8a31c091b366e76f488b"
export WINEDEBUG=-all

paso() { echo; say "==> $1" "==> ${2:-$1}"; }
bajar() { # url (o varias, separadas por espacios: se prueba cada una) archivo sha
  # (si la conexión se corta o se queda casi quieta 30 s, sigue desde donde quedó: hasta 8 intentos)
  local i u status prev="" bad=0
  # Recuperar una descarga interrumpida si el origen y el hash siguen siendo los mismos.
  local marker="$2.source"
  if [ -s "$2" ] && [ -f "$marker" ] && [ "$(head -1 "$marker")" = "$3" ]; then
    if echo "$3  $2" | shasum -a 256 -c - >/dev/null 2>&1; then rm -f "$marker"; return 0; fi
    prev=$(sed -n '2p' "$marker")
  else
    rm -f "$2"
  fi
  for i in 1 2 3 4 5 6 7 8; do
    for u in $1; do
      # Nunca mezclar rangos de dos servidores, aunque publiquen el mismo archivo.
      if [ "$prev" != "$u" ]; then rm -f "$2"; fi
      prev="$u"
      printf '%s\n%s\n' "$3" "$u" > "$marker"
      if curl -fL --progress-bar --connect-timeout 20 --speed-limit 10000 --speed-time 30 -C - -o "$2" "$u"; then
        if echo "$3  $2" | shasum -a 256 -c -; then rm -f "$marker"; return 0; fi
        bad=1
        rm -f "$2"
      else
        status=$?
        case "$status" in 22|33|36) rm -f "$2";; esac
        # Si se cortó a mitad, intentar reanudar antes de cambiar de servidor.
        if [ -s "$2" ] && [ "$i" -lt 8 ] && [ $((i % 2)) = 1 ]; then break; fi
      fi
    done
    if [ "$i" -lt 8 ]; then
      say "Reintentando la descarga (intento $((i + 1)) de 8)…" "Retrying download (attempt $((i + 1)) of 8)…"
      sleep 3
    fi
  done
  [ -s "$2" ] || rm -f "$marker" "$2"
  if [ "$bad" = 1 ]; then
    say "La descarga no coincide. Probá de nuevo." "The download doesn't match. Try again."
  else
    say "No se pudo bajar $(basename "${1%% *}"). Revisá la conexión y probá de nuevo." \
        "Couldn't download $(basename "${1%% *}"). Check the connection and try again."
  fi
  exit 1
}

paso "Comprobando el sistema" "Checking the system"
sw_vers -productVersion
MAJ=$(sw_vers -productVersion | cut -d. -f1)
[ "$MAJ" -ge 14 ] || { say "Hace falta macOS 14 (Sonoma) o más nuevo." "macOS 14 (Sonoma) or newer is required."; exit 1; }
# Rosetta 2 (el motor es de Intel): si falta, se instala (macOS pide la contraseña de la Mac en su propia ventana)
arch -x86_64 /usr/bin/true 2>/dev/null || bash "$(dirname "$0")/instalar_rosetta.sh" || exit 1
say "macOS y Rosetta 2: OK · datos en: $P" "macOS and Rosetta 2: OK · data in: $P"

[ -x "$WINESERVER" ] && "$WINESERVER" -k 2>/dev/null || true
rm -rf "$P/wine-dxmt" "$P/Wine Devel.app"
# «Reinstalar el motor» (VRmin Host): Wine y DXMT se bajan de nuevo, y el Windows se actualiza (Steam y los juegos quedan)
if [ "$1" = --reinstalar ]; then
  say "Reinstalando el motor (se conservan Steam y los juegos)" "Reinstalling the engine (Steam and games are kept)"
  rm -rf "$WINEDIR" "$FW" "$DXMT_DIR"
  [ -f "$WINEPREFIX/system.reg" ] && echo "gcenx-11-reinstalar" > "$WINEPREFIX/.wine_usado"
fi
# (un Windows de otro Wine 11 de Gcenx se conserva y se actualiza con wineboot -u: no hay que reinstalar Steam)
USADO="$(cat "$WINEPREFIX/.wine_usado" 2>/dev/null || true)"
if [ -d "$WINEPREFIX" ] && [ "$USADO" != "$MARCA_MOTOR" ] && [ "${USADO#gcenx-11}" = "$USADO" ]; then
  respaldo="$WINEPREFIX.backup-$(date +%Y%m%d-%H%M%S)-$$"
  say "Se conserva el Windows anterior en $respaldo" "Previous Windows prefix kept at $respaldo"
  mv "$WINEPREFIX" "$respaldo"
fi

# Un motor de otra versión (por ejemplo Wine 10): se reemplaza. (Se mira el wine de verdad, no wine.sh: wine.sh siempre
# existe y, sin motor, se borraba «el anterior» y no se bajaba el nuevo)
if [ -x "$WINE_REAL" ] && ! grep -q "$ENGINE" "$WINEDIR/version" 2>/dev/null; then
  say "Reemplazando el motor anterior por Wine 11" "Replacing the previous engine with Wine 11"
  rm -rf "$WINEDIR"
fi
if [ ! -x "$WINE_REAL" ]; then
  paso "Descargando el motor Wine 11 (≈170 MB)" "Downloading the Wine 11 engine (≈170 MB)"
  mkdir -p "$MOTOR"
  bajar "$ENGINE_URL" motor.tar.xz "$ENGINE_SHA"
  rm -rf "$MOTOR/tmp" && mkdir -p "$MOTOR/tmp"
  tar -xJf motor.tar.xz -C "$MOTOR/tmp" && rm motor.tar.xz
  mv "$MOTOR/tmp/$ENGINE_APP/Contents/Resources/wine" "$WINEDIR" && rm -rf "$MOTOR/tmp"
  echo "$ENGINE" > "$WINEDIR/version"
fi
if [ ! -d "$FW" ]; then
  paso "Descargando las bibliotecas del motor (≈90 MB)" "Downloading the engine libraries (≈90 MB)"
  bajar "$TPL_URL" plantilla.tar.xz "$TPL_SHA"
  rm -rf "$MOTOR/tmp" && mkdir -p "$MOTOR/tmp"
  tar -xJf plantilla.tar.xz -C "$MOTOR/tmp" "$TPL.app/Contents/Frameworks"
  mv "$MOTOR/tmp/$TPL.app/Contents/Frameworks" "$FW"
  rm -rf "$MOTOR/tmp" plantilla.tar.xz
fi
xattr -dr com.apple.quarantine "$MOTOR" 2>/dev/null || true
echo "Wine: $("$WINE" --version)"

if [ ! -f "$DXMT_DIR/x86_64-unix/winemetal.so" ]; then
  paso "Descargando DXMT (≈20 MB)" "Downloading DXMT (≈20 MB)"
  bajar "$DXMT_URL" dxmt.tar.gz "$DXMT_SHA"
  mkdir -p "$DXMT_DIR" && tar -xzf dxmt.tar.gz -C "$DXMT_DIR" && rm dxmt.tar.gz
fi
# Espera a que terminen los programas de este Windows, hasta $1 segundos (por defecto 120): si alguno sigue abierto
# (Steam, por ejemplo), se cierra, así la instalación nunca queda esperando para siempre
esperar_wine() {
  "$WINESERVER" -w 2>/dev/null & local w=$!
  for _ in $(seq 1 "${1:-120}"); do kill -0 $w 2>/dev/null || return 0; sleep 1; done
  "$WINESERVER" -k 2>/dev/null || true; sleep 2; kill $w 2>/dev/null || true; return 0
}
# Lo que haya quedado abierto en este Windows con el motor de antes (Steam, un juego) se cierra antes de tocarlo
if [ -f "$WINEPREFIX/system.reg" ] && [ -x "$WINESERVER" ]; then
  "$WINESERVER" -k 2>/dev/null || true
  esperar_wine 15
fi
# msync y los demás parches de Wine de VRmin (mac/wine): lo que cambian, encima del Wine de Gcenx (los originales quedan
# como .sin-msync). Se pone de nuevo si el motor se bajó otra vez o si cambió (.msync guarda cuál está puesto)
if [ "$(cat "$WINEDIR/.msync" 2>/dev/null)" != "$MSYNC_SHA" ]; then
  paso "Instalando msync en el motor" "Installing msync into the engine"
  bajar "$MSYNC_URL" msync.tar.gz "$MSYNC_SHA"
  # (primero vuelven los originales: así no queda nada de un parche que ya no está)
  find "$WINEDIR" -name '*.sin-msync' | while IFS= read -r b; do mv -f "$b" "${b%.sin-msync}"; done
  tar -tzf msync.tar.gz | grep -v '/$' | grep -vx './version' | while IFS= read -r f; do
    f="${f#./}"; if [ -f "$WINEDIR/$f" ]; then cp -p "$WINEDIR/$f" "$WINEDIR/$f.sin-msync"; fi
  done
  tar -xzf msync.tar.gz -C "$WINEDIR" --exclude ./version && rm msync.tar.gz
  xattr -dr com.apple.quarantine "$WINEDIR/bin" "$WINEDIR/lib/wine" 2>/dev/null || true
  echo "$MSYNC_SHA" > "$WINEDIR/.msync"
fi
# El MoltenVK de VRmin en vez del de Gcenx (que queda como .gcenx). Se pone de nuevo si el motor se bajó otra vez o si
# cambió (.moltenvk guarda cuál está puesto)
if [ "$(cat "$WINEDIR/.moltenvk" 2>/dev/null)" != "$MVK_SHA" ]; then
  paso "Instalando MoltenVK en el motor" "Installing MoltenVK into the engine"
  bajar "$MVK_URL" moltenvk.tar.gz "$MVK_SHA"
  L="$WINEDIR/lib/libMoltenVK.dylib"
  [ -f "$L.gcenx" ] || cp -p "$L" "$L.gcenx"
  rm -rf mvk && mkdir mvk && tar -xzf moltenvk.tar.gz -C mvk
  # (a un archivo nuevo y después en su lugar: copiado encima de uno ya usado, macOS lo rechaza al cargarlo)
  cp mvk/lib/libMoltenVK.dylib "$L.nuevo" && mv -f "$L.nuevo" "$L" && rm -rf mvk moltenvk.tar.gz
  xattr -d com.apple.quarantine "$L" 2>/dev/null || true
  echo "$MVK_SHA" > "$WINEDIR/.moltenvk"
fi
paso "Instalando DXMT dentro del motor" "Installing DXMT into the engine"
# (y el de 32 bits: SteamVR, en un juego de 32 bits como Half-Life 2: VR Mod, abre su propio D3D11 en el juego, y
#  con el D3D11 de 32 bits sin su winemetal.dll el juego se cerraba al iniciar VR)
for arq in x86_64-windows i386-windows; do
  [ -f "$DXMT_DIR/$arq/winemetal.dll" ] || continue
  for f in d3d11.dll dxgi.dll d3d10core.dll winemetal.dll; do
    dst="$WINEDIR/lib/wine/$arq/$f"
    [ -f "$dst" ] && [ ! -f "$dst.wine-original" ] && cp "$dst" "$dst.wine-original"
    cp "$DXMT_DIR/$arq/$f" "$dst"
  done
done
# (a un archivo nuevo y después en su lugar: copiado encima del que ya se usó, macOS lo rechaza al cargarlo y Wine no
#  arranca; pasó con win32u.so)
W="$WINEDIR/lib/wine/x86_64-unix/winemetal.so"
cp "$DXMT_DIR/x86_64-unix/winemetal.so" "$W.nuevo" && mv -f "$W.nuevo" "$W"
rm -rf "$P/dxmt/vrmin-1" "$P/dxmt/vrmin-2"   # (los DXMT de VRmin 0.55 a 0.61)

# Piezas sueltas de Windows (mac/wine/piezas/README.md), encima de las de Wine; la original queda como .wine-original
for f in "$RES"/piezas/*/*.dll; do
  [ -f "$f" ] || continue
  dst="$WINEDIR/lib/wine/$(basename "$(dirname "$f")")/$(basename "$f")"
  [ -f "$dst" ] && [ ! -f "$dst.wine-original" ] && cp "$dst" "$dst.wine-original"
  cp "$f" "$dst.nuevo" && mv -f "$dst.nuevo" "$dst"
done

source "$RES/comprobar_windows.sh"
accion=verificar
crear_windows() {
  paso "Creando el Windows de QuestVRBridge (1-2 minutos)" "Creating VRmin's Windows (1-2 minutes)"
  R=0; WINEDEBUG=err+all,warn+module con_limite 420 "$WINE" wineboot -i > "$P/logs/wineboot.log" 2>&1 || R=$?
  esperar_wine 180
  # Un Windows bien creado tiene un registro de varios MB: si quedó casi vacío, wineboot falló aunque no lo diga
  if [ $R -ne 0 ] || [ "$(stat -f %z "$WINEPREFIX/system.reg" 2>/dev/null || echo 0)" -lt 100000 ]; then
    say "Falló la creación del Windows (código $R). Detalle en logs/wineboot.log:" "Creating the Windows failed (code $R). Details in logs/wineboot.log:"
    tail -40 "$P/logs/wineboot.log"
    return 1
  fi
}
if [ ! -f "$WINEPREFIX/system.reg" ]; then
  crear_windows || exit 1
elif [ "${USADO%%+*}" != "${MARCA_MOTOR%%+*}" ]; then
  accion=actualizar   # (solo si cambió Wine: si lo nuevo son las piezas de VRmin, ese Windows sigue igual y alcanza con probarlo)
fi
# El marcador de actualización mantiene este prefijo recuperable al reintentar.
echo "gcenx-11-verificar" > "$WINEPREFIX/.wine_usado"
validado=0
validar_windows "$accion" && validado=1
# (por si la pieza nueva de los programas de 32 bits es la que no anda en esta Mac: se vuelve a la de Wine)
W32="$WINEDIR/lib/wine/x86_64-windows/wow64cpu.dll"
if [ $validado = 0 ] && [ -f "$W32.wine-original" ]; then
  mv -f "$W32.wine-original" "$W32"
  validar_windows actualizar && validado=1
fi
if [ $validado = 0 ]; then
  # Ni reparándolo anda. Sin Steam adentro no hay nada que perder: se aparta (no se borra) y se crea de nuevo
  [ ! -f "$STEAMDIR/steam.exe" ] || exit 1
  respaldo="$WINEPREFIX.roto-$(date +%Y%m%d-%H%M%S)"
  say "El Windows de VRmin quedó mal creado: se guarda en $respaldo y se crea otro." "VRmin's Windows was left incomplete: it's kept at $respaldo and a new one is created."
  "$WINESERVER" -k 2>/dev/null || true
  esperar_wine 15
  mv "$WINEPREFIX" "$respaldo"
  crear_windows || exit 1
  echo "gcenx-11-verificar" > "$WINEPREFIX/.wine_usado"
  validar_windows verificar || exit 1
fi
esperar_wine 30
# (winsqlite3 no existe en Wine 11.8: el Windows que ya estaba no la tiene en su carpeta)
for a in x86_64:system32 i386:syswow64; do
  f="$RES/piezas/${a%%:*}-windows/winsqlite3.dll"; d="$WINEPREFIX/drive_c/windows/${a##*:}"
  if [ -f "$f" ] && [ -d "$d" ]; then cp "$f" "$d/"; fi
done

paso "Registrando el runtime OpenXR de QuestVRBridge" "Registering VRmin's OpenXR runtime"
Q="$WINEPREFIX/drive_c/questvrbridge"
mkdir -p "$Q"
cp "$RES/openxr/questvrbridge_openxr.dll" "$RES/openxr/questvrbridge_openxr.json" "$Q/"
"$WINE" reg add 'HKLM\Software\Khronos\OpenXR\1' /v ActiveRuntime /t REG_SZ /d 'C:\questvrbridge\questvrbridge_openxr.json' /f
# (y el de 32 bits, para juegos de 32 bits; jugar.sh pone OpenComposite de 32 bits la primera vez)
if [ -f "$RES/openxr/questvrbridge_openxr32.dll" ]; then
  cp "$RES/openxr/questvrbridge_openxr32.dll" "$RES/openxr/questvrbridge_openxr32.json" "$Q/"
  "$WINE" reg add 'HKLM\Software\Wow6432Node\Khronos\OpenXR\1' /v ActiveRuntime /t REG_SZ /d 'C:\questvrbridge\questvrbridge_openxr32.json' /f && touch "$Q/.runtime32"
fi
# (el registro quedó en el runtime de VRmin: que el próximo juego ponga el suyo. Con la marca vieja, un juego de SteamVR abría en los dos a la vez)
rm -f "$Q/.runtime" "$Q/.steamxr32"
esperar_wine 60

paso "OpenComposite (para juegos de SteamVR/OpenVR)" "OpenComposite (for SteamVR/OpenVR games)"
# (el que viene con VRmin Host, compilado por VRmin desde el código de GameNative: ver opencomposite/README.md)
OC="$RES/opencomposite/vrclient_x64.dll"
if [ -f "$OC" ]; then
  mkdir -p "$Q/opencomposite/bin"
  cp "$OC" "$Q/opencomposite/bin/vrclient_x64.dll"
  shasum -a 256 "$OC" | cut -d' ' -f1 > "$Q/opencomposite/.version64"
  U="$WINEPREFIX/drive_c/users/$USER/AppData/Local/openvr"
  mkdir -p "$U"
  cat > "$U/openvrpaths.vrpath" <<'JSON'
{
	"config" : [ "C:\\questvrbridge\\openvr\\config" ],
	"external_drivers" : null,
	"jsonid" : "vrpathreg",
	"log" : [ "C:\\questvrbridge\\openvr\\logs" ],
	"runtime" : [ "C:\\questvrbridge\\opencomposite" ],
	"version" : 1
}
JSON
  say "OpenComposite instalado (los juegos de SteamVR lo usan sin modificar sus archivos)" "OpenComposite installed (SteamVR games use it without changing their files)"
else
  say "AVISO: a VRmin Host le falta OpenComposite. Los juegos de OpenXR andan igual; los de SteamVR/OpenVR no." "WARNING: VRmin Host is missing OpenComposite. OpenXR games still work; SteamVR/OpenVR games don't."
fi

echo
echo "$MARCA_MOTOR" > "$WINEPREFIX/.wine_usado"
say "Motor listo." "Engine ready."
