#!/bin/bash
# Con un juego lento se mira el juego, y no SteamVR ni Steam
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export QVB_DATA="$T/d"; mkdir -p "$T/b"
cat > "$T/b/ps" <<'W'
#!/bin/bash
cat <<'L'
  11  90.0 C:\Program Files (x86)\Steam\steamapps\common\SteamVR\bin\win64\vrcompositor.exe
  12  70.5 Z:\Volumes\Juegos\steamapps\common\Half-Life Alyx\game\bin\win64\hlvr.exe -vr
  13   2.0 Z:\Volumes\Juegos\steamapps\common\Half-Life Alyx\game\bin\win64\crashpad.exe
  14  99.0 C:\Program Files (x86)\Steam\steam.exe
L
W
chmod +x "$T/b/ps"
sed 's|/usr/bin/sample|muestra|' mac/app/recursos/muestra_juego.sh > "$T/m.sh"; cp mac/app/recursos/entorno.sh "$T/"
printf '#!/bin/bash\nprintf "pid $1\n ???  (in ntdll.so)  load address 0x2\n" > "$4"\n' > "$T/b/muestra"; chmod +x "$T/b/muestra"
PATH="$T/b:$PATH" bash "$T/m.sh"
if [ "$(cat "$QVB_DATA/logs/juegos/lento.log" 2>/dev/null)" = "pid 12" ]; then echo "bien  se mira el juego"; else echo "MAL   se miró: $(cat "$QVB_DATA/logs/juegos/lento.log" 2>&1)"; exit 1; fi
