#!/bin/bash
# DirectX 8 y 9 a Metal: se pone en el Windows de VRmin en macOS 26 o más nuevo, se repone si Wine lo pisa, y se puede sacar.
# Y las cuentas x87: solo los programas de 32 bits que no son de Steam se abren con x87sidecar.
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export QVB_DATA="$T/datos con espacios"; B="$QVB_DATA/motor/wswine.bundle/bin"; W="$QVB_DATA/prefijo/drive_c/windows"
mkdir -p "$B" "$W/system32" "$W/syswow64" "$T/b" "$T/r/dx9"
cp mac/app/recursos/*.sh "$T/r/"; cp -R mac/wine/dx9/{x86,x64,winemetal_dxmt9.so} "$T/r/dx9/"
printf '#!/bin/bash\n[ "$1" = regedit ] && { echo x >> "$QVB_DATA/veces"; cp "$QVB_DATA/prefijo/drive_c/windows/temp/vrmin_dx9.reg" "$QVB_DATA/reg"; }\nexit 0\n' > "$B/wine"
printf '#!/bin/bash\ncat "$QVB_DATA/macos"\n' > "$T/b/sw_vers"; chmod +x "$B/wine" "$T/b/sw_vers"
correr() { PATH="$T/b:$PATH" bash -c "source '$T/r/entorno.sh'; dx9_metal"; }
mal=0; ver() { if "${@:2}"; then echo "bien  $1"; else echo "MAL   $1"; mal=1; fi; }; no() { ! "$@"; }
veces() { [ "$(wc -l < "$QVB_DATA/veces" 2>/dev/null || echo 0)" -eq "$1" ]; }
echo viejo > "$W/syswow64/d3d9.dll"
echo 15.5 > "$QVB_DATA/macos"; correr
ver "en macOS 15 no cambia nada" grep -q viejo "$W/syswow64/d3d9.dll"; ver "ni los ajustes" veces 0
echo 27.0 > "$QVB_DATA/macos"; correr
ver "en macOS 27 pone los de 32 bits" cmp -s mac/wine/dx9/x86/d3d9.dll "$W/syswow64/d3d9.dll"
ver "y los de 64" cmp -s mac/wine/dx9/x64/d3d9.dll "$W/system32/d3d9.dll"
ver "con su parte de la Mac al lado" cmp -s mac/wine/dx9/winemetal_dxmt9.so "$W/syswow64/winemetal_dxmt9.so"
ver "los prefiere" grep -q '^"d3d9"="native,builtin"' "$QVB_DATA/reg"
ver "Steam sigue con el de Wine" grep -qF '[HKEY_CURRENT_USER\Software\Wine\AppDefaults\steam.exe\DllOverrides]' "$QVB_DATA/reg"
correr; ver "la segunda vez no hace nada" veces 1
echo wine > "$W/syswow64/d3d9.dll"; correr; ver "si Wine lo pisa, vuelve" cmp -s mac/wine/dx9/x86/d3d9.dll "$W/syswow64/d3d9.dll"
touch "$QVB_DATA/dx9_de_wine"; correr; ver "se puede volver al de Wine" grep -q '^"d3d9"="builtin"' "$QVB_DATA/reg"
rm "$QVB_DATA/dx9_de_wine"; correr; ver "y de nuevo a Metal" grep -q '^"d3d9"="native,builtin"' "$QVB_DATA/reg"

{ printf '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n'
  sed -n '/^static int es_de_steam/,/^}/p;/^static int vrmin_execv/,/^}/p' mac/app/recursos/arreglo_x87.c
  printf 'int main(int c,char**v){char*a[]={v[1],v[2],0};if(c>3)vrmin_execv(v[3],a);vrmin_execv(v[1],a);return 9;}\n'; } > "$T/p.c"
cc -w "$T/p.c" -o "$T/p" || exit 1
printf '#!/bin/sh\necho "x87 $*"\n' > "$T/x87"; printf '#!/bin/sh\necho "normal $*"\n' > "$T/wine"; chmod +x "$T/x87" "$T/wine"
abrir() { VRMIN_X87="$T/x87" WINEPRELOADRESERVE=$1 "$T/p" "$T/wine" "$2" $3; }
con() { abrir "$@" | grep -q "^x87 --cooperative"; }
J='Z:\Volumes\Juegos\steamapps\common\Alan Wake\AlanWake.exe'; S='C:\Program Files (x86)\Steam'
ver "un juego de 32 bits, con x87sidecar" con 000400000-000777000 "$J"
ver "uno en la carpeta de Steam, también" con 000400000-000777000 "$S\\steamapps\\common\\Juego\\j.exe"
ver "aunque Wine pruebe antes con uno que no existe" con 000400000-000777000 "$J" "$T/no/wine"
ver "uno de 64 bits, no" no con 140000000-140777000 "$J"
ver "los propios de Wine, no" no con 000000000-000000000 'C:\windows\system32\explorer.exe'
ver "Steam, no" no con 000400000-000777000 "$S\\steam.exe"
ver "SteamVR, no" no con 000400000-000777000 "$S\\steamapps\\common\\SteamVR\\bin\\x.exe"
exit $mal
