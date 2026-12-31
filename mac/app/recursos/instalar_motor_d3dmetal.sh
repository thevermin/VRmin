#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Installs GPTK 3 (D3DMetal, from Apple) from a DMG the user picks, for VRmin's D3DMetal engine.
# Everything goes in motor/gptk/gptk3 (never in wswine.bundle, which is the DXMT engine). Its Wine is ours: a copy of the
# engine with GPTK 3's D3D DLLs and the wine-gptk3 archive the app ships on top (see mac/wine/gptk3/build_wine_gptk3.sh).
set -e
export QVB_MOTOR_INSTALL=1   # (the DXMT engine, not GPTK 3's, while this installs; see entorno.sh)
source "$(dirname "$0")/entorno.sh"
cd "$P"
exec > >(tee -a "$P/logs/instalar_motor_d3dmetal.log") 2>&1
echo "======== $(date '+%Y-%m-%d %H:%M:%S') · instalar_motor_d3dmetal.sh"

MNT=""
EXTRA_MNTS=()
PKGTMP=""
cleanup() {
  c=$?
  local m
  for m in "${EXTRA_MNTS[@]}" "$MNT"; do
    [ -n "$m" ] && hdiutil detach "$m" -force >/dev/null 2>&1 || true
  done
  [ -n "$PKGTMP" ] && rm -rf "$PKGTMP" || true
  if [ $c -ne 0 ]; then
    say "ERROR: terminó con código $c en la línea $LINENO" "ERROR: exited with code $c at line $LINENO"
    exit $c
  fi
}
trap cleanup EXIT
step() { echo; say "==> $1" "==> ${2:-$1}"; }
fail() { say "$1" "$2"; exit 1; }

REINSTALL=0
DMG=""
for a in "$@"; do
  case "$a" in
    --reinstalar) REINSTALL=1 ;;
    -*) ;;
    *) [ -z "$DMG" ] && DMG="$a" ;;
  esac
done

choose_dmg() {
  osascript -e 'tell application "System Events" to activate' \
    -e "set f to choose file of type {\"com.apple.disk-image-udif\"} with prompt \"$1\"" \
    -e 'POSIX path of f' 2>/dev/null || true
}

# The DMG must be GPTK 3.0: its name, or the name of a DMG inside it, says "3.0" (not 4.0 beta)
is_gptk_dmg() {
  local a line v
  v=$(printf '%s' "$GPTK_VERSION" | tr '_.-' '   ')
  for a in "$@"; do
    while IFS= read -r line; do
      [ -z "$line" ] && continue
      if printf '%s\n' "$line" | tr '[:upper:]' '[:lower:]' | tr '_-.' '   ' | tr -s ' ' \
          | grep -Eq "(^| )$v( |\$)"; then
        return 0
      fi
    done <<< "$a"
  done
  return 1
}

G="$P/motor/gptk"
LOCAL="$G/gptk3/external"
GWINE="$G/gptk3/wine"
NW="$G/gptk3/wswine.bundle"
OVERLAY="$RES/gptk/wine-gptk3-11.8.tar.gz"
# (the marker includes the SHA256 of the app's Wine: another version of the archive installs again)
MARKER="gptk3 $GPTK_VERSION $(cut -d' ' -f1 "$OVERLAY.sha256" 2>/dev/null | cut -c1-12)"
CURRENT_MARKER=$(cat "$G/gptk3/.version" 2>/dev/null | tr -d '\r' || true)

if [ "$REINSTALL" != 1 ] && [ "$CURRENT_MARKER" = "$MARKER" ] \
    && [ -f "$LOCAL/libd3dshared.dylib" ] && [ -x "$NW/bin/wine" ]; then
  say "GPTK 3 $GPTK_VERSION ya está instalado: $LOCAL" "GPTK 3 $GPTK_VERSION is already installed: $LOCAL"
  exit 0
fi

[ -f "$RES/gptk/questvrbridge_openxr.dll" ] \
  || fail "VRmin Host le falta el OpenXR de GPTK 3 (gptk/questvrbridge_openxr.dll)." \
      "VRmin Host is missing the GPTK 3 OpenXR runtime (gptk/questvrbridge_openxr.dll)."
[ -f "$RES/gptk/questvrbridge_openxr32.dll" ] \
  || fail "VRmin Host le falta el OpenXR de GPTK 3 de 32 bits (gptk/questvrbridge_openxr32.dll)." \
      "VRmin Host is missing the 32-bit GPTK 3 OpenXR runtime (gptk/questvrbridge_openxr32.dll)."
[ -f "$RES/gptk/vrmin_interposer.dylib" ] \
  || fail "VRmin Host le falta el interposer de GPTK 3 (gptk/vrmin_interposer.dylib)." \
      "VRmin Host is missing the GPTK 3 interposer (gptk/vrmin_interposer.dylib)."
[ -f "$OVERLAY" ] || fail "VRmin Host le falta el Wine de GPTK 3 (gptk/wine-gptk3-11.8.tar.gz)." \
  "VRmin Host is missing the GPTK 3 Wine (gptk/wine-gptk3-11.8.tar.gz)."
[ "$(shasum -a 256 "$OVERLAY" | cut -d' ' -f1)" = "$(cut -d' ' -f1 "$OVERLAY.sha256")" ] \
  || fail "El Wine de GPTK 3 de la app no coincide con su SHA256." "The GPTK 3 Wine in the app doesn't match its SHA256."

while :; do
  if [ -z "$DMG" ]; then
    DMG=$(choose_dmg "Elegí el DMG de GPTK $GPTK_VERSION (Apple Game Porting Toolkit)")
  fi
  [ -n "$DMG" ] || fail "No elegiste ningún DMG de GPTK 3." "No GPTK 3 DMG was chosen."
  if [ ! -f "$DMG" ]; then
    say "No se encontró el DMG: $DMG" "DMG not found: $DMG"
    DMG=""
    continue
  fi

  ATTACH=$(hdiutil attach -nobrowse -noverify -noautoopen "$DMG" 2>&1) || {
    say "No se pudo abrir el DMG: $ATTACH" "Couldn't open the DMG: $ATTACH"
    DMG=""
    continue
  }
  MNT=$(printf '%s\n' "$ATTACH" | awk -F '\t' '$3 ~ /^\/Volumes\// { print $3; exit }')
  if [ -z "$MNT" ]; then
    say "No se encontró el punto de montaje del DMG." "Couldn't find the DMG mount point."
    DMG=""
    continue
  fi

  NESTED=$(find "$MNT" -type f -name '*.dmg' -print 2>/dev/null || true)
  NESTED_NAMES=""
  while IFS= read -r d; do
    [ -z "$d" ] && continue
    NESTED_NAMES="$NESTED_NAMES$(basename "$d")\n"
  done <<< "$NESTED"

  if is_gptk_dmg "$(basename "$DMG")" "$(printf '%b' "$NESTED_NAMES")"; then
    break
  fi
  say "Ese DMG no es GPTK $GPTK_VERSION. Elegí el DMG correcto; no se instaló nada." \
      "That DMG isn't GPTK $GPTK_VERSION. Choose the right DMG; nothing was installed."
  hdiutil detach "$MNT" -force >/dev/null 2>&1 || true
  MNT=""
  EXTRA_MNTS=()
  DMG=""
done

step "Instalando el motor DXMT/Wine" "Installing the DXMT/Wine engine"
if [ "$REINSTALL" = 1 ]; then
  bash "$RES/instalar_motor.sh" --reinstalar
else
  bash "$RES/instalar_motor.sh"
fi

# GPTK 3 ships libd3dshared.dylib and D3DMetal in a DMG inside the DMG (redist/lib/external)
LIB=$(find "$MNT" -type f -name libd3dshared.dylib -print -quit 2>/dev/null || true)
if [ -z "$LIB" ]; then
  while IFS= read -r d; do
    A=$(hdiutil attach -nobrowse -noverify -noautoopen "$d" 2>&1) || continue
    N=$(printf '%s\n' "$A" | awk -F '\t' '$3 ~ /^\/Volumes\// { print $3; exit }')
    [ -n "$N" ] && EXTRA_MNTS+=("$N")
    LIB=$(find "$N" -type f -name libd3dshared.dylib -print -quit 2>/dev/null || true)
    [ -n "$LIB" ] && break
  done <<< "$NESTED"
fi
if [ -z "$LIB" ]; then
  PKGTMP=$(mktemp -d "$P/logs/gptk3-pkg.XXXXXX")
  for p in "$MNT"/*.pkg "$MNT"/*/*.pkg; do
    [ -e "$p" ] || continue
    pkgutil --expand-full "$p" "$PKGTMP" >/dev/null 2>&1 || xar -xf "$p" -C "$PKGTMP" >/dev/null 2>&1 || true
    LIB=$(find "$PKGTMP" -type f -name libd3dshared.dylib -print -quit 2>/dev/null || true)
    [ -n "$LIB" ] && break
  done
fi
[ -n "$LIB" ] || fail "En ese DMG no apareció libd3dshared.dylib de GPTK 3." "That DMG doesn't contain GPTK 3's libd3dshared.dylib."

SRC=$(dirname "$LIB")
step "Instalando GPTK 3 en $LOCAL" "Installing GPTK 3 into $LOCAL"
rm -rf "$LOCAL.nuevo" && mkdir -p "$LOCAL.nuevo"
cp -R "$SRC/." "$LOCAL.nuevo/"
FW2=""
if [ -n "$PKGTMP" ]; then
  FW2=$(find "$MNT" "$PKGTMP" -type d -name D3DMetal.framework -print -quit 2>/dev/null || true)
else
  FW2=$(find "$MNT" "${EXTRA_MNTS[@]}" -type d -name D3DMetal.framework -print -quit 2>/dev/null || true)
fi
if [ -n "$FW2" ] && [ ! -d "$LOCAL.nuevo/D3DMetal.framework" ]; then
  cp -R "$FW2" "$LOCAL.nuevo/"
fi
rm -rf "$LOCAL" && mv "$LOCAL.nuevo" "$LOCAL"

WSRC=""
for base in "$(dirname "$(dirname "$LIB")")" "$MNT" "${EXTRA_MNTS[@]}" "$PKGTMP"; do
  [ -d "$base/wine/x86_64-windows" ] && { WSRC="$base/wine"; break; }
done
[ -n "$WSRC" ] || fail "Al DMG le faltan las librerías Wine de GPTK 3." "The DMG is missing GPTK 3's Wine libraries."
step "Instalando las DLL D3D de GPTK 3 en $GWINE" "Installing GPTK 3's D3D DLLs into $GWINE"
rm -rf "$GWINE.nuevo" && mkdir -p "$GWINE.nuevo"
cp -R "$WSRC/x86_64-windows" "$GWINE.nuevo/"
rm -rf "$GWINE" && mv "$GWINE.nuevo" "$GWINE"

step "Preparando el Wine de D3DMetal (copia del motor con GPTK 3 y nuestro Wine)" \
     "Preparing the D3DMetal Wine (copy of the engine with GPTK 3 and our Wine)"
rm -rf "$NW.nuevo"
cp -cR "$MOTOR/wswine.bundle" "$NW.nuevo" 2>/dev/null || { rm -rf "$NW.nuevo"; cp -R "$MOTOR/wswine.bundle" "$NW.nuevo"; }
for f in "$GWINE"/x86_64-windows/*.dll; do
  [ -f "$f" ] && cp -p "$f" "$NW.nuevo/lib/wine/x86_64-windows/"
done
for f in d3d10 d3d11 d3d12 d3d12core dxgi nvapi64 nvngx-on-metalfx; do
  ln -sf "$LOCAL/libd3dshared.dylib" "$NW.nuevo/lib/wine/x86_64-unix/$f.so"
done
ln -sfn "$LOCAL/D3DMetal.framework" "$NW.nuevo/lib/wine/x86_64-unix/D3DMetal.framework"
tar -xzf "$OVERLAY" -C "$NW.nuevo" || fail "No se pudo aplicar el Wine de GPTK 3." "Couldn't apply the GPTK 3 Wine."
rm -rf "$NW" && mv "$NW.nuevo" "$NW"

xattr -dr com.apple.quarantine "$G" 2>/dev/null || true
printf '%s\n' "$MARKER" > "$G/gptk3/.version"
say "GPTK 3 listo. Elegí D3DMetal en el motor de la pantalla principal." \
    "GPTK 3 ready. Choose D3DMetal in the main screen engine switch."
