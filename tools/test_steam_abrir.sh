#!/bin/bash
# Antes de abrir Steam: se borra la marca de «SteamVR falló» (y solo eso), y el Windows de VRmin tiene las letras de Windows
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export QVB_DATA="$T/d" MAC_FUENTES="$T/letras"
source mac/app/recursos/entorno.sh
mkdir -p "$STEAMDIR/config" "$WINEPREFIX/drive_c/windows/Fonts" "$WINEDIR/bin" "$WINEDIR/lib/wine/x86_64-unix" "$FW" "$MAC_FUENTES"
printf '#!/bin/bash\nexit 0\n' > "$WINE"; chmod +x "$WINE"; touch "$WINEDIR/lib/wine/x86_64-unix/winemetal.so" "$STEAMDIR/steam.exe" "$WINEPREFIX/system.reg"
echo "$MARCA_MOTOR" > "$WINEPREFIX/.wine_usado"; echo x > "$MAC_FUENTES/Arial Unicode.ttf"; echo x > "$MAC_FUENTES/Otra.ttf"
V="$STEAMDIR/config/config.vdf"; poner() { printf '"VR"\n{\n\t"AttemptingInit"\t\t"%s"\n\t"Otro"\t\t"1"\n}\n' "$1" > "$V"; }
mal=0; ver() { if [ "$2" = "$3" ]; then echo "bien  $1"; else echo "MAL   $1: $2"; mal=1; fi; }
marca() { sed -n 's/.*AttemptingInit"[^"]*"\(.\)".*/\1/p' "$V"; }
abrir() { bash mac/app/recursos/abrir_steam.sh > "$T/salida" 2>&1; }
poner 1; abrir; ver "se borra la marca" "$(marca)" 0; ver "lo demás no cambia" "$(grep -c '"Otro"		"1"' "$V")" 1
poner 1; abrir; ver "si volvió a fallar enseguida, queda" "$(marca)" 1
touch -t 202001010000 "$P/.steamvr_marca"; abrir; ver "más tarde se borra otra vez" "$(marca)" 0
ver "Arial está" "$(cat "$WINEPREFIX/drive_c/windows/Fonts/Arial Unicode.ttf" 2>/dev/null)" x
ver "solo las de Windows" "$(ls "$WINEPREFIX/drive_c/windows/Fonts" | wc -l | tr -d ' ')" 1
# Con SteamVR instalado, Steam nunca encuentra OpenComposite en su lugar (mostraba «unsupported apptype 6»)
VR="$WINEPREFIX/drive_c/users/$USER/AppData/Local/openvr/openvrpaths.vrpath"; mkdir -p "$(dirname "$VR")"
viejo='"runtime" : [ "C:\\questvrbridge\\opencomposite" ],'; echo "$viejo" > "$VR"
abrir; ver "sin SteamVR no se toca" "$(cat "$VR")" "$viejo"
mkdir -p "$STEAMLIB/common/SteamVR/bin/win64"; touch "$STEAMLIB/common/SteamVR/bin/win64/vrstartup.exe"
abrir; ver "con SteamVR, Steam encuentra SteamVR" "$(grep -c 'common.*SteamVR' "$VR")/$(grep -c opencomposite "$VR")" 1/0
exit $mal
