#!/bin/bash
# Instala Steam para Windows (oficial de Valve) dentro del Windows de QuestVRBridge.
set -e
source "$(dirname "$0")/entorno.sh"
cd "$P"
export WINEDEBUG=-all
motor_listo || { say "Primero instalá el motor." "Install the engine first."; exit 1; }
if [ -f "$STEAMDIR/steam.exe" ]; then say "Steam ya está instalado." "Steam is already installed."; exit 0; fi
source "$RES/comprobar_windows.sh"
reparado=0
if ! comprobar_windows; then
  # (si reparándolo tampoco anda, el instalador del motor lo crea de nuevo; el motor ya bajado no se baja otra vez)
  if ! validar_windows actualizar; then
    echo "gcenx-11-verificar" > "$WINEPREFIX/.wine_usado"
    bash "$RES/instalar_motor.sh" || exit 1
  fi
  reparado=1
fi
say "==> Descargando el instalador oficial de Steam" "==> Downloading the official Steam installer"
curl -fL --progress-bar -o SteamSetup.exe "https://cdn.cloudflare.steamstatic.com/client/installer/SteamSetup.exe"
[ "$(head -c 2 SteamSetup.exe)" = "MZ" ] && [ "$(stat -f%z SteamSetup.exe)" -gt 1000000 ] || { say "La descarga no parece válida" "The download doesn't look valid"; exit 1; }
say "==> Instalando Steam" "==> Installing Steam"
log="$P/logs/steam_instalacion.log"
instalar_steam() {
  rc=0
  "$WINE" SteamSetup.exe /S >> "$log" 2>&1 || rc=$?
  # El instalador puede terminar antes que el proceso que deja steam.exe.
  if [ "$rc" = 0 ] && [ ! -f "$STEAMDIR/steam.exe" ]; then
    for _ in {1..30}; do [ ! -f "$STEAMDIR/steam.exe" ] || break; sleep 1; done
  fi
  printf '\nSteamSetup.exe exit=%s\n' "$rc" >> "$log"
}
: > "$log"
instalar_steam
# Si solo falló el cargador de SteamSetup, conservar el primer intento y reparar una sola vez.
if [ "$reparado" = 0 ] && [ ! -f "$STEAMDIR/steam.exe" ] && grep -qi 'could not load kernel32.dll.*c0000135' "$log"; then
  validar_windows actualizar || exit 1
  mv -f "$log" "$P/logs/steam_instalacion_anterior.log"
  instalar_steam
fi
if [ "$rc" != 0 ] || [ ! -f "$STEAMDIR/steam.exe" ]; then
  if grep -qi 'could not load kernel32.dll.*c0000135' "$log"; then
    say "Steam no pudo cargar kernel32.dll. Revisá logs/windows_check.log y logs/steam_instalacion.log." \
        "Steam could not load kernel32.dll. See logs/windows_check.log and logs/steam_instalacion.log."
  else
    say "Falló SteamSetup.exe ($rc). Revisá logs/steam_instalacion.log." "SteamSetup.exe failed ($rc). See logs/steam_instalacion.log."
  fi
  exit 1
fi
rm -f SteamSetup.exe
say "Steam instalado. La primera vez que lo abras se actualiza solo (varios minutos)." "Steam installed. The first time you open it, it updates itself (several minutes)."
