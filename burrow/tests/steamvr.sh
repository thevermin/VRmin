#!/bin/bash
# SteamVR para Linux ARM64 (el de Steam Frame): ¿ya viene en la versión de Linux de SteamVR? Baja solo sus programas y
# bibliotecas (no los paisajes ni los sonidos) y dice cuáles son ARM64 y qué necesita cada uno, para saber qué le falta
# a Burrow para abrirlo (y si el driver de VRmin puede ir ahí, como en la Mac va el de Windows).
#   steamvr.sh <DepotDownloader> <usuario de Steam> [carpeta]   (la contraseña la escribís vos; o -qr en lugar del usuario)
# Necesita GNU objdump («brew install binutils»). Deja el informe en <carpeta>/steamvr-informe.txt
set -euo pipefail
DD="$1"; USUARIO="$2"; DIR="${3:-$PWD/steamvr-linux}"
mkdir -p "$DIR"
LISTA="$DIR/.lista"
# (sus programas, drivers y bibliotecas, y los .json que dicen cómo se arma)
printf '%s\n' 'regex:^bin/' 'regex:^drivers/[^/]+/bin/' 'regex:\.so(\.[0-9.]+)?$' 'regex:\.json$' 'regex:\.sh$' > "$LISTA"
if [ "$USUARIO" = "-qr" ]; then LOGIN=(-qr); else LOGIN=(-username "$USUARIO" -remember-password); fi
"$DD" -app 250820 -os linux -osarch 64 "${LOGIN[@]}" -filelist "$LISTA" -dir "$DIR"
for d in /opt/homebrew/opt/binutils/bin /usr/local/opt/binutils/bin; do [ -d "$d" ] && PATH="$d:$PATH"; done
OBJ=$(command -v gobjdump || command -v objdump)
INF="$DIR/steamvr-informe.txt"
{
  echo "== Programas y bibliotecas ARM64 (aarch64) de SteamVR para Linux"
  find "$DIR" -type f ! -path '*/.DepotDownloader/*' | while IFS= read -r f; do
    head -c 20 "$f" 2>/dev/null | od -An -tx1 | tr -d ' \n' | grep -q '^7f454c46' || continue   # (solo ELF)
    arq=$("$OBJ" -f "$f" 2>/dev/null | sed -n 's/.*file format //p' | head -1)
    [ "$arq" = "elf64-littleaarch64" ] || continue
    echo "-- ${f#$DIR/}"
    "$OBJ" -p "$f" 2>/dev/null | awk '/NEEDED/ { print "   necesita: " $2 }'
  done
  echo
  echo "== Bibliotecas que piden y no vienen con SteamVR (las tiene que dar el Linux de Burrow)"
} > "$INF.tmp"
find "$DIR" -type f -name '*.so*' -exec basename {} \; | sort -u > "$DIR/.trae"
grep 'necesita:' "$INF.tmp" | awk '{ print $2 }' | sort -u | comm -23 - "$DIR/.trae" | sed 's/^/   /' >> "$INF.tmp"
mv "$INF.tmp" "$INF"
cat "$INF"
