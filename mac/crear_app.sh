#!/bin/bash
# VRmin: arma «VRmin Host.app» (VRmin OS: su apodo; reemplaza al VRmin Host de antes, con los mismos datos y el mismo motor de juegos).
# Arma «VRmin Host.app» con todo adentro (scripts, servidor, renderizador, runtime) y la abre.
#   bash crear_app.sh            en tu Mac: firma con el certificado local fijo (macOS recuerda los permisos) y la abre
#   bash crear_app.sh --paquete  para distribuir: firma «ad hoc» (sin llavero), no la abre, y deja «VRmin Host <versión>.zip»
cd "$(dirname "$0")"
PAQUETE=0; [ "$1" = "--paquete" ] && PAQUETE=1
APP="VRmin Host.app"
NUEVA="VRmin Host.nueva.app"
VIEJA="QuestVRBridge.app"   # nombre anterior de la app
R="$NUEVA/Contents/Resources/qvb"
falla() { cat "$1"; echo ""; echo ">>> Falló la compilación (detalle en $1). Abrí un Issue en GitHub con este detalle."; rm -rf "$NUEVA"; exit 1; }

# Compila con Swift; si las herramientas de línea de comandos son más nuevas que su propio SwiftUI (pasa con las de
# macOS 27: «plugin for module 'SwiftUIMacros' not found»), prueba con el SDK anterior que vienen con ellas
# (-target: que corra desde macOS 14.2, aunque esta Mac tenga un macOS más nuevo; si no, en Macs más viejas
#  la app aparece tachada y el renderizador no arranca)
MIN_MACOS=14.2
swc() {
  local log=$1; shift
  set -- -target arm64-apple-macos$MIN_MACOS "$@"
  xcrun swiftc "$@" 2> "$log" && return 0
  grep -q "plugin for module 'SwiftUIMacros'" "$log" || return 1
  local sdk; sdk=$(ls -d /Library/Developer/CommandLineTools/SDKs/MacOSX26*.sdk 2>/dev/null | sort | tail -1)
  [ -n "$sdk" ] || return 1
  echo "   (las herramientas de Apple no traen el SwiftUI nuevo completo: compilando con $(basename "$sdk"))"
  xcrun swiftc -sdk "$sdk" "$@" 2> "$log"
}

rm -rf "$NUEVA"
mkdir -p "$NUEVA/Contents/MacOS" "$R/web" "$R/openxr"
cp app/Info.plist "$NUEVA/Contents/Info.plist"
echo "1/3 Compilando la app..."
swc app/compilacion.log -O -parse-as-library app/VRminHostApp.swift app/Biblioteca.swift app/Idioma.swift app/Tutoriales.swift app/LogEn.swift app/CarpetaDatos.swift -o "$NUEVA/Contents/MacOS/VRminHost" || falla app/compilacion.log
echo "2/3 Compilando el renderizador..."
# (la conexión cifrada con el Quest: ../comun, el mismo código que usa la app del visor)
RED=$(mktemp -d); C="$(cd ../comun && pwd)"
( cd "$RED" && xcrun clang -c -O2 -w -target arm64-apple-macos$MIN_MACOS -I"$C" -I"$C/mbedtls/include" -I"$C/mbedtls/library" \
    '-DMBEDTLS_CONFIG_FILE="red_mbedtls.h"' "$C/red.c" "$C"/mbedtls/library/*.c && xcrun ar rcs libred.a *.o ) 2> renderer/compilacion.log || falla renderer/compilacion.log
swc renderer/compilacion.log -O -import-objc-header ../comun/red.h renderer/main.swift "$RED/libred.a" -o "$R/QuestRenderer" || falla renderer/compilacion.log
rm -rf "$RED"
echo "3/3 Copiando archivos..."
xcrun clang -arch x86_64 -arch arm64 -mmacosx-version-min=$MIN_MACOS -O2 -dynamiclib app/recursos/arreglo_errores.c app/recursos/arreglo_x87.c -o "$R/arreglo_errores.dylib" 2> app/compilacion_arreglo.log || falla app/compilacion_arreglo.log
# Micrófono virtual «VRmin Mic» (BlackHole, ver mic/README.md): entrada visible de 1 canal y una salida oculta
# donde VRmin Host pone lo que llega del micrófono del visor
D="$R/VRminMic.driver/Contents"; mkdir -p "$D/MacOS" "$D/Resources"
xcrun clang -bundle -arch x86_64 -arch arm64 -mmacosx-version-min=$MIN_MACOS -O2 -w \
  -DkDriver_Name='"VRminMic"' -DkPlugIn_BundleID='"com.thevermin.vrmin.mic"' -DkPlugIn_Icon='"VRminMic.icns"' \
  -DkHas_Driver_Name_Format=0 -DkDevice_Name='"VRmin Mic"' -DkDevice2_Name='"VRmin Mic (Quest)"' -DkManufacturer_Name='"VRmin"' \
  -DkDevice_HasInput=1 -DkDevice_HasOutput=0 -DkDevice2_HasInput=0 -DkDevice2_HasOutput=1 -DkDevice2_IsHidden=1 \
  -DkNumber_Of_Channels=1 -DkCanBeDefaultSystemDevice=0 \
  mic/BlackHole.c -framework CoreAudio -framework CoreFoundation -framework Accelerate -o "$D/MacOS/VRminMic" 2> app/compilacion_mic.log || falla app/compilacion_mic.log
cp mic/Info.plist "$D/Info.plist"
cp app/recursos/*.sh app/recursos/*.py app/recursos/*.json "$R/"
cp app/recursos/juegos_por_ojo.txt app/recursos/steamvr_editor.js "$R/"
cp app/recursos/LICENCIAS_DE_TERCEROS.md "$R/"
mkdir -p "$R/steam" && cp app/recursos/steam/steamwebhelper.exe app/recursos/steam/ocultar_steam.exe "$R/steam/"
mkdir -p "$R/piezas" "$R/lanzadores" && cp -R wine/piezas/x86_64-windows wine/piezas/i386-windows "$R/piezas/" && cp app/recursos/lanzadores/* "$R/lanzadores/"
mkdir -p "$R/dx9" && cp -R wine/dx9/x86 wine/dx9/x64 wine/dx9/winemetal_dxmt9.so wine/dx9/LICENSE-*.txt "$R/dx9/" && install -m 755 wine/dx9/x87sidecar "$R/x87sidecar"
cp server.py "$R/"
cp web/index.html "$R/web/"
cp openxr/questvrbridge_openxr.dll openxr/questvrbridge_openxr.json "$R/openxr/"
[ -f openxr/questvrbridge_openxr32.dll ] && cp openxr/questvrbridge_openxr32.dll openxr/questvrbridge_openxr32.json "$R/openxr/"
# Lab only. Release packaging needs upstream license bundle and review.
if [ -x alvr/VRminALVR ] && [ "${VRMIN_LAB_ALVR:-0}" = 1 ]; then
  cp alvr/LICENSE-ALVR.txt "$R/" || exit 1
  install -m 755 alvr/VRminALVR "$R/VRminALVR" || exit 1
  codesign --force --sign - "$R/VRminALVR" || exit 1
fi
mkdir -p "$R/steamvr" && cp -R steamvr/driver_vrmin steamvr/cliente_gl "$R/steamvr/"
cp -R ../burrow/alyx/bin "$R/alyx"   # (Half-Life: Alyx de Linux ARM64)
if [ "${VRMIN_LAB_ALVR:-0}" = 1 ]; then   # (VRChat por Voile, sin terminar: solo en el Lab)
  cp steamvr/driver_voile.dll "$R/steamvr/"
  mkdir -p "$R/wine/voile" && cp wine/voile/{d3d11,dxgi,d3d12}.dll wine/voile/virgl_test_server "$R/wine/voile/"
fi
# GPTK 3 engine (mac/gptk/build_engine.sh), optional: without it the app is built with DXMT only.
# Its OpenXR runtime keeps the name the JSON points to.
if [ -f gptk/lib/vrmin_openxr.dll ]; then
  mkdir -p "$R/gptk" && cp gptk/lib/vrmin_openxr.dll "$R/gptk/questvrbridge_openxr.dll" && cp openxr/questvrbridge_openxr.json "$R/gptk/"
  # (only the GPTK 3 Wine loads this one: see entorno.sh)
  xcrun clang -arch x86_64 -arch arm64 -mmacosx-version-min=$MIN_MACOS -O2 -dynamiclib app/recursos/arreglo_gptk3.c -o "$R/arreglo_gptk3.dylib" 2> app/compilacion_arreglo_gptk3.log || falla app/compilacion_arreglo_gptk3.log
else
  echo ">>> Aviso: sin motor GPTK 3 (falta mac/gptk/lib; build_engine.sh lo compila). La app se arma solo con DXMT."
fi
# GPTK 3 Wine (mac/wine/gptk3/build_wine_gptk3.sh): the app installs it on top of the engine when GPTK 3 is picked (checked by its SHA256)
if [ -n "${VRMIN_GPTK3_OVERLAY:-}" ] && [ -f "$VRMIN_GPTK3_OVERLAY" ]; then
  mkdir -p "$R/gptk" && cp "$VRMIN_GPTK3_OVERLAY" "$R/gptk/wine-gptk3-11.8.tar.gz" && cp "$VRMIN_GPTK3_OVERLAY.sha256" "$R/gptk/wine-gptk3-11.8.tar.gz.sha256"
fi
# Python propio (python-build-standalone, licencia PSF): VRmin lo usa para su servidor y sus scripts. El de /usr/bin
# pide instalar las herramientas de desarrollo de Apple, y nadie tendría que necesitarlas para jugar. Se baja una vez
# (queda en ~/Library/Caches/VRmin) y se le sacan las partes que VRmin no usa (Tk, IDLE, pip, pruebas): unos 30 MB.
PY_VER=3.12.12; PY_FECHA=20251014
PY_SHA=84cb7acbf75264982c8bdd818bfa1ff0f1eb76007b48a5f3e01d28633b46afdf
PY_TGZ="$HOME/Library/Caches/VRmin/python-$PY_VER-$PY_FECHA-arm64.tar.gz"
mkdir -p "$(dirname "$PY_TGZ")"
if [ "$(shasum -a 256 "$PY_TGZ" 2>/dev/null | cut -d' ' -f1)" != "$PY_SHA" ]; then
  echo "   Bajando Python $PY_VER (una sola vez)..."
  curl -fL --retry 4 -o "$PY_TGZ.parte" "https://github.com/astral-sh/python-build-standalone/releases/download/$PY_FECHA/cpython-$PY_VER%2B$PY_FECHA-aarch64-apple-darwin-install_only_stripped.tar.gz" \
    && [ "$(shasum -a 256 "$PY_TGZ.parte" | cut -d' ' -f1)" = "$PY_SHA" ] && mv -f "$PY_TGZ.parte" "$PY_TGZ" \
    || { rm -f "$PY_TGZ.parte"; echo ">>> No se pudo bajar Python (¿sin internet?). Probá de nuevo."; rm -rf "$NUEVA"; exit 1; }
fi
tar -xzf "$PY_TGZ" -C "$R" || { echo ">>> No se pudo descomprimir Python"; rm -rf "$NUEVA"; exit 1; }
L="$R/python/lib/python3.12"
rm -rf "${R:?}/python/include" "${R:?}/python/lib/pkgconfig" "${R:?}/python/lib/"{libtcl,libtk}* \
  "${R:?}/python/lib/"{tcl,tk,itcl,thread}* "${L:?}/"{test,idlelib,tkinter,turtledemo,ensurepip,lib2to3,site-packages,config-3.12-darwin} \
  "${L:?}/lib-dynload/_tkinter"* "${R:?}/python/bin/"{idle3*,pip*,2to3*,python3*-config}
find "${R:?}/python" -name __pycache__ -type d -prune -exec rm -rf {} +
# (cada binario de Python con firma propia: la de la app no los cubre, están en Resources)
find "$R/python" -type f \( -name '*.so' -o -name '*.dylib' -o -path '*/bin/python3.12' \) -exec codesign --force --sign - {} + \
  || { echo "Falló la firma de Python"; exit 1; }
"$R/python/bin/python3" -c 'import ssl, json, asyncio, uuid, urllib.request' || { echo ">>> El Python de la app no arranca"; rm -rf "$NUEVA"; exit 1; }
mkdir -p "$R/opencomposite" && cp opencomposite/vrclient_x64.dll opencomposite/vrclient.dll opencomposite/README.md opencomposite/LICENSE-OpenComposite.txt "$R/opencomposite/"
chmod +x "$R"/*.sh "$R/QuestRenderer" "$R/alyx/unzstd"
# Ícono (a partir de app/AppIcon.png)
iconTemp="$(mktemp -d)" || exit 1
I="$iconTemp/AppIcon.iconset"; mkdir -p "$I" || exit 1
for s in 16 32 128 256 512; do
  sips -z $s $s app/AppIcon.png --out "$I/icon_${s}x${s}.png" >/dev/null
  sips -z $((s*2)) $((s*2)) app/AppIcon.png --out "$I/icon_${s}x${s}@2x.png" >/dev/null
done
if ! iconutil -c icns "$I" -o "$NUEVA/Contents/Resources/AppIcon.icns"; then
  cp "$APP/Contents/Resources/AppIcon.icns" "$NUEVA/Contents/Resources/" 2>/dev/null || echo "Aviso: no se pudo armar el ícono"
fi
rm -rf "$I"
rmdir "$iconTemp" 2>/dev/null || true
cp "$NUEVA/Contents/Resources/AppIcon.icns" "$R/VRminMic.driver/Contents/Resources/VRminMic.icns" 2>/dev/null || true
codesign --force --sign - "$R/VRminMic.driver" || { echo "Falló la firma del micrófono"; exit 1; }
if [ $PAQUETE = 1 ]; then
  # Sin cuenta de desarrollador de Apple: quien la baje la abre con clic derecho → Abrir.
  codesign --force --sign - "$R/arreglo_errores.dylib" || { echo "Falló la firma"; exit 1; }
  [ -f "$R/arreglo_gptk3.dylib" ] && codesign --force --sign - "$R/arreglo_gptk3.dylib"
  if [ "$VRMIN_ADHOC" = 1 ]; then
    # (GitHub Actions: firma «ad hoc», solo para probar que compila)
    codesign --force --sign - "$R/QuestRenderer" && codesign --force --deep --sign - "$NUEVA" || { echo "Falló la firma"; exit 1; }
  else
    # Con el certificado fijo de VRmin (el mismo de cada versión): así macOS conserva los permisos al actualizar
    bash app/firmar.sh "$NUEVA" "$R/QuestRenderer"
    codesign -dvv "$NUEVA" 2>&1 | grep -q "Authority=QuestVRBridge Local" || { echo "Falló la firma con el certificado de VRmin"; exit 1; }
  fi
  # (en una carpeta aparte: la app instalada en esta Mac, con firma local, queda igual y conserva sus permisos)
  T=$(mktemp -d); mv "$NUEVA" "$T/$APP"
  V=$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$T/$APP/Contents/Info.plist")
  # Keep the zip clean: AppleDouble (._*) entries become real files after unzip and break the code signature.
  find "$T/$APP" \( -name '._*' -o -name '.__*' \) -delete
  ditto --norsrc --noextattr --noqtn -c -k --keepParent "$T/$APP" "VRmin Host $V.zip"; rm -rf "$T"
  echo "Paquete listo: $(pwd)/VRmin Host $V.zip"
  exit 0
fi
# Firma local fija (sin cuenta de desarrollador) para que macOS recuerde los permisos entre compilaciones
bash app/firmar.sh "$NUEVA" "$R/QuestRenderer"
# Cerrar la app anterior (con cualquiera de los dos nombres) antes de reemplazarla
osascript -e 'quit app id "local.questvrbridge.app"' >/dev/null 2>&1; sleep 1   # (si estaba abierta, se cierra antes de reemplazarla)
rm -rf "$APP"
mv "$NUEVA" "$APP"
echo "Listo: $(pwd)/$APP  (pesa $(du -sh "$APP" | cut -f1); los datos van aparte)"
open "$APP"
