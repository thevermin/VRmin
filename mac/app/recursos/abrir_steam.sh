#!/bin/bash
# Abre Steam (Windows). Queda abierto en segundo plano. Con «ventana», muestra su ventana aunque se use la Biblioteca de VRmin.
source "$(dirname "$0")/entorno.sh"
cd "$P"
export WINEDEBUG=-all,err+module
motor_listo || { say "Hay una versión nueva del motor: tocá «Instalar» en «Motor de juegos de Windows» (Steam y los juegos se conservan)." "There's a new engine version: press “Install” on “Windows games engine” (Steam and games are kept)."; exit 1; }
[ -f "$STEAMDIR/steam.exe" ] || { say "Primero instalá Steam." "Install Steam first."; exit 1; }
# (pidieron verla: VRmin no la esconde sola hasta «Ocultar Steam»; ver ocultar_steam.sh)
[ "$1" = ventana ] && touch "$P/.steam_mostrada"
if steam_abierto; then
  # Biblioteca de VRmin: ya está abierto de fondo y su ventana no se muestra (salvo que se pida con «ventana»)
  if [ "$1" != ventana ] && [ ! -f "$P/steam_ventana" ]; then
    say "Steam ya está abierto (de fondo)." "Steam is already open (in the background)."; exit 0
  fi
  # ¿Steam se actualizó después de abrirse (la primera vez siempre) y su navegador nuevo quedó sin el arreglo de la
  # ventana (más abajo)? Entonces su ventana no se ve: se cierra y se abre de nuevo, con el arreglo. Si hay un juego
  # abierto no se toca (se cerraría el juego)
  sin_arreglo=0
  for d in "$STEAMDIR/bin/cef/"cef.win*; do
    [ -f "$d/steamwebhelper.exe" ] && [ "$(stat -f %z "$d/steamwebhelper.exe")" -gt 500000 ] && sin_arreglo=1
  done
  juego=0; ps -axo command= | grep -qi '[s]teamapps.common' && juego=1
  if [ $sin_arreglo = 0 ] || [ $juego = 1 ]; then
    # Ya abierto: traer su ventana adelante
    WINEDEBUG=-all "$WINE" "C:\\Program Files (x86)\\Steam\\steam.exe" "steam://open/main" >/dev/null 2>&1 < /dev/null &
    disown
    if [ $sin_arreglo = 1 ]; then
      say "Steam se actualizó y su ventana puede no verse: cerrá el juego y tocá «Mostrar Steam» otra vez para reiniciarlo." \
          "Steam updated itself and its window may not show: close the game and press “Show Steam” again to restart it."
    else
      say "Steam ya estaba abierto: mostrando su ventana." "Steam was already open: showing its window."
    fi
    exit 0
  fi
  say "Steam se actualizó y su ventana no se ve: reiniciándolo con el arreglo…" "Steam updated itself and its window can't show: restarting it with the fix…"
  bash "$RES/cerrar.sh" > /dev/null
fi
# (copias compartidas de .dll que nadie usó en un mes: de versiones viejas)
find "$VRMIN_DLL_CACHE" -type f -mtime +30 -delete 2>/dev/null
# Delante del navegador de Steam (steamwebhelper.exe) va un intermediario que le agrega --single-process (de
# ramiabih/play-windows-steam-on-mac, MIT; sin su --disable-gpu: la interfaz de Steam se dibuja con la GPU). El
# original queda como steamwebhelper_real.exe. Se revisa cada vez porque las actualizaciones de Steam lo reemplazan.
W="$RES/steam/steamwebhelper.exe"
for d in "$STEAMDIR/bin/cef/"cef.win*; do
  [ -f "$d/steamwebhelper.exe" ] || continue
  cmp -s "$W" "$d/steamwebhelper.exe" && continue
  [ "$(stat -f %z "$d/steamwebhelper.exe")" -gt 500000 ] && cp "$d/steamwebhelper.exe" "$d/steamwebhelper_real.exe"
  [ -f "$d/steamwebhelper_real.exe" ] && cp "$W" "$d/steamwebhelper.exe" && say "Arreglo de la ventana de Steam aplicado ($(basename "$d"))" "Steam window fix applied ($(basename "$d"))"
done
say "Abriendo Steam (tarda ~1 minuto en aparecer; la primera vez se actualiza y pide iniciar sesión)" "Opening Steam (takes ~1 minute to appear; the first time it updates and asks you to sign in)"
# Ojo: sin "nohup" ni "env": son programas protegidos de macOS y borran DYLD_FALLBACK_LIBRARY_PATH,
# que Wine necesita para encontrar sus bibliotecas.
# Menos carga para Steam (su interfaz es un navegador): sin amigos ni chat, salvo que se
# pidan en VRmin Host › Ajustes (archivo «steam_amigos»: con ellos, Steam usa casi un núcleo de la CPU todo el tiempo)
EXTRA=""; [ -f "$P/steam_amigos" ] || EXTRA="-nofriendsui -nochatui"
# -noverifyfiles: si Steam verifica sus archivos al arrancar, vuelve a poner su steamwebhelper.exe y la ventana
# queda negra otra vez. -cef-single-process: el navegador de Steam en un solo proceso (igual que el arreglo).
# (recién instalado, Steam todavía tiene que bajarse a sí mismo: con -noverifyfiles no lo hace y se cierra con «Fatal Error»)
ls "$STEAMDIR/bin/cef/"cef.win*/steamwebhelper.exe >/dev/null 2>&1 && EXTRA="$EXTRA -noverifyfiles"
EXTRA="$EXTRA -cef-single-process"
# Biblioteca de VRmin (Ajustes): Steam de fondo, sin su ventana (-silent), salvo que se pida verla («ventana») o se
# haya elegido la ventana de Steam (archivo «steam_ventana»). Sin una sesión guardada, Steam muestra solo la ventana
# de iniciar sesión, y después de entrar VRmin Host esconde la principal (ocultar_steam.sh).
if [ "$1" != ventana ] && [ ! -f "$P/steam_ventana" ]; then
  EXTRA="$EXTRA -silent"
fi
# Prueba (archivo «steam_gpu»): que las páginas las dibuje la placa. Chromium lo apaga porque no reconoce la de la Mac
# («rasterization: unavailable_off» en Steam/logs/webhelper_gpu.txt): las pinta el procesador, a través de Rosetta.
[ -f "$P/steam_gpu" ] && export VRMIN_STEAM_WEB="--enable-gpu-rasterization"
ajustes_dll
# Steam, al abrirse, busca SteamVR (para su menú en el visor). Con OpenComposite en su lugar (así lo dejan instalar el
# motor y los juegos que lo usan), aparecía «OpenComposite Error: unsupported apptype 6». Cada juego pone el suyo al abrirse
if [ -f "$STEAMLIB/common/SteamVR/bin/win64/vrstartup.exe" ]; then
  source "$RES/runtime.sh"
  preparar_runtime steamvr
fi
# El menú de SteamVR completo: si Steam se cerró de golpe mientras hablaba con SteamVR, lo anota como una falla
# (AttemptingInit, en config.vdf) y no se conecta más con él: en el visor queda el menú simple. Con Steam cerrado se borra
# esa marca. (Si se abrió hace menos de 3 minutos y ya no está, puede que haya fallado de verdad: esa vez no se borra)
if grep -qs '"AttemptingInit"[[:space:]]*"1"' "$STEAMDIR/config/config.vdf" && [ -z "$(find "$P/.steamvr_marca" -mmin -3 2>/dev/null)" ]; then
  "$PY" - "$STEAMDIR/config/config.vdf" <<'PY'
import os, re, sys
p = sys.argv[1]
with open(p, "rb") as f: d = f.read()
with open(p + ".nuevo", "wb") as f: f.write(re.sub(rb'("AttemptingInit"\s*)"1"', rb'\1"0"', d))
os.replace(p + ".nuevo", p)
PY
  touch "$P/.steamvr_marca"
fi
"$WINE" "C:\\Program Files (x86)\\Steam\\steam.exe" -no-cef-sandbox $EXTRA \
  > "$P/logs/steam.log" 2>&1 < /dev/null &
disown
sleep 2
