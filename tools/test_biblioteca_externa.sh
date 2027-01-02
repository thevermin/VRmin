#!/bin/bash
# Instalar en otro disco: la carpeta queda en las dos listas de Steam con su número, y si Steam la saca, se avisa
cd "$(dirname "$0")/.."
T=$(mktemp -d); T=$(cd "$T" && pwd -P); trap 'rm -rf "$T"' EXIT; export QVB_DATA="$T/d" MAC_FUENTES="$T/nada" PASO="$T/abierto"
source mac/app/recursos/entorno.sh
mkdir -p "$STEAMDIR/config" "$STEAMLIB" "$STEAMDIR/userdata/1/config" "$STEAMDIR/bin" "$WINEPREFIX/dosdevices" "$WINEDIR/bin" "$WINEDIR/lib/wine/x86_64-unix" "$FW" "$T/Mi disco"
ln -s ../drive_c "$WINEPREFIX/dosdevices/c:"; ln -s / "$WINEPREFIX/dosdevices/z:"
touch "$WINEDIR/lib/wine/x86_64-unix/winemetal.so" "$STEAMDIR/steam.exe"; echo "$MARCA_MOTOR" > "$WINEPREFIX/.wine_usado"
printf '"apps"\n{\n\t"77"\n\t{\n\t}\n}\n' > "$STEAMDIR/userdata/1/config/localconfig.vdf"
lista() { printf '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"C:\\\\Program Files (x86)\\\\Steam"\n\t\t"contentid"\t\t"5"\n\t\t"apps"\n\t\t{\n\t\t\t"228980"\t\t"1"\n\t\t}\n\t}\n}\n'; }
L1="$STEAMDIR/config/libraryfolders.vdf"; L2="$STEAMLIB/libraryfolders.vdf"; lista > "$L1"; lista > "$L2"
# Un Steam de mentira: al abrirse reescribe su lista; con $T/rechaza saca las que no son suyas
cat > "$WINE" <<W
#!/bin/bash
case "\$1" in *steam.exe) sleep 1.2; if [ -f "$T/rechaza" ]; then cp "$T/sola" "$L2"; else touch "$L2"; fi;; esac
W
chmod +x "$WINE"; lista > "$T/sola"
mal=0; ver() { if [ "$2" = "$3" ]; then echo "bien  $1"; else echo "MAL   $1: $2"; mal=1; fi; }
numero() { sed -n 's/.*"contentid"[^"]*"\([0-9]*\)".*/\1/p' "$1" | tail -1; }
instalar() { bash mac/app/recursos/instalar_juego.sh 77 Juego install "$T/Mi disco" > "$T/salida" 2>&1; }
touch "$T/rechaza"; instalar; ver "si Steam la saca, termina con error" $? 1
ver "y lo dice" "$(grep -c "couldn't use" "$T/salida")" 1
ver "sin dejar el juego a medias" "$(ls "$T/Mi disco/steamapps" | grep -c acf)" 0
N=$(numero "$T/Mi disco/libraryfolder.vdf"); rm "$T/rechaza"; lista > "$L1"; lista > "$L2"
instalar; ver "si la acepta, sigue" $? 0
ver "el juego queda por bajar ahí" "$(ls "$T/Mi disco/steamapps" | grep acf)" appmanifest_77.acf
ver "las dos listas iguales" "$(cmp "$L1" "$L2" && echo si)" si
ver "con el mismo número que la carpeta, que no cambia" "$(numero "$L1")/$(numero "$T/Mi disco/libraryfolder.vdf")" "$N/$N"
ver "la de VRmin sigue" "$(grep -c '"228980"' "$L1")/$(grep -c '"path"' "$L1")" 1/2
exit $mal
