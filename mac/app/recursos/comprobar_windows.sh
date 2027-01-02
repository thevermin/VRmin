# Corre un programa de Windows hasta $1 segundos. Si no terminó, anota qué quedó abierto, cierra este Windows y devuelve 124: antes,
# si uno se trababa, la instalación esperaba para siempre.
con_limite() {
  local max=$1 pid i; shift
  "$@" & pid=$!
  for ((i=0; i<max; i++)); do kill -0 $pid 2>/dev/null || { wait $pid; return $?; }; sleep 1; done
  { echo "sin terminar a los $max s: ${*:2}"; ps -axo pid,stat,etime,%cpu,command | grep -iE 'windows\\|wineboot|rundll32' | grep -v grep | cut -c1-200; } >> "$P/logs/windows_check.log"
  "$WINESERVER" -k 2>/dev/null || true
  kill -9 $pid 2>/dev/null || true; wait $pid 2>/dev/null || true
  return 124
}

# Se usa al instalar el motor o Steam, nunca al abrir un juego.
# Un registro válido y «wine reg» solo prueban el lado de 64 bits.
# SteamSetup.exe es PE32 y necesita también el Windows de SysWOW64.
comprobar_windows() {
  local dir out rc
  for dir in system32 syswow64; do
    rc=0
    out=$(WINEDEBUG=err+all con_limite 90 "$WINE" "$WINEPREFIX/drive_c/windows/$dir/cmd.exe" /d /c echo VRMIN_CMD_OK 2>&1) || rc=$?
    printf '%s exit=%s\n%s\n' "$dir" "$rc" "$out" >> "$P/logs/windows_check.log"
    if [ "$rc" != 0 ] || ! printf '%s\n' "$out" | tr -d '\r' | grep -qx VRMIN_CMD_OK; then
      say "Wine no pudo ejecutar $dir/cmd.exe. Revisá logs/windows_check.log." \
          "Wine couldn't run $dir/cmd.exe. See logs/windows_check.log."
      return 1
    fi
  done
}

# Si falta el propio cargador, wineboot tampoco puede arrancar. Reponer solo
# archivos ausentes desde el Wine instalado, sin sustituir DLL existentes.
reponer_cargador() {
  local dir arch file src dst
  for dir in system32 syswow64; do
    arch=x86_64-windows
    [ "$dir" != syswow64 ] || arch=i386-windows
    dst="$WINEPREFIX/drive_c/windows/$dir"
    src="$WINEDIR/lib/wine/$arch"
    [ -d "$dst" ] && [ ! -L "$dst" ] || continue
    for file in ntdll.dll kernelbase.dll kernel32.dll cmd.exe; do
      if [ ! -e "$dst/$file" ] && [ ! -L "$dst/$file" ] && [ -s "$src/$file" ]; then
        cp -n "$src/$file" "$dst/$file" || return 1
        printf 'restored %s/%s from %s\n' "$dir" "$file" "$arch" >> "$P/logs/windows_check.log"
      elif [ ! -s "$dst/$file" ]; then
        printf 'missing or empty: %s/%s\n' "$dir" "$file" >> "$P/logs/windows_check.log"
      fi
    done
  done
}

actualizar_windows() {
  local rc=0
  say "Reparando Windows con Wine. Se conservan Steam y los juegos." \
      "Repairing Windows with Wine. Steam and games are kept."
  reponer_cargador || return 1
  WINEDEBUG=err+all,warn+module con_limite 420 "$WINE" wineboot -u >> "$P/logs/wineboot.log" 2>&1 || rc=$?
  printf 'wineboot -u exit=%s\n' "$rc" >> "$P/logs/windows_check.log"
  # (si no terminó a tiempo, las pruebas de después dicen si ese Windows anda: puede haberse trabado al final)
  if [ "$rc" != 0 ] && [ "$rc" != 124 ]; then
    say "Falló wineboot ($rc). Revisá logs/wineboot.log." "Wineboot failed ($rc). See logs/wineboot.log."
    return 1
  fi
}

validar_windows() {
  printf '\n=== %s ===\n' "$(date)" >> "$P/logs/windows_check.log"
  if [ "$1" = verificar ] && comprobar_windows; then return 0; fi
  actualizar_windows || return 1
  comprobar_windows
}
