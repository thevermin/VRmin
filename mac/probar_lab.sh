#!/bin/bash
# Ejecutar desde el clon separado de VRminOS en macOS.
set -euo pipefail
cd "$(dirname "$0")/.."
case "${1:-}" in
  todo)
    echo "===== INSTALANDO VRminOS Lab EN EL VISOR ====="
    bash mac/probar_lab.sh apk
    echo "===== COMPILANDO Y ABRIENDO VRmin Host ====="
    bash mac/probar_lab.sh host
    echo "===== VISOR Y HOST LISTOS ====="
    exit 0 ;;
  host) export VRMIN_LAB_ALVR="${VRMIN_LAB_ALVR:-1}"
        exec bash mac/crear_app.sh ;;
  apk|compilar|wifi) ;;
  *) echo 'Usá bash mac/probar_lab.sh todo, host, compilar, apk o wifi.'; exit 2 ;;
esac
export ANDROID_HOME="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
ADB="$ANDROID_HOME/platform-tools/adb"
AAPT="$ANDROID_HOME/build-tools/34.0.0/aapt"
if [[ ! -x "$AAPT" || ! -d "$ANDROID_HOME/platforms/android-34" ]]; then
  echo 'En el SDK Manager de Android Studio instalá Android SDK Platform 34 y Build-Tools 34.0.0.'
  exit 1
fi
if [[ "$1" != compilar && ! -x "$ADB" ]]; then
  echo 'Instalá Android SDK Platform-Tools desde Android Studio.'
  exit 1
fi
# El visor: por cable si está (-d) y, si no, por Wi-Fi. «wifi», con el cable puesto una vez, le abre al visor la instalación
# por la red (solo para esta Mac, que ya autorizaste) y anota su dirección; dura hasta que el visor se reinicia
VISOR_WIFI="$HOME/Library/Caches/VRminOS/visor-wifi"
visor=(-d)
if [[ "$1" != compilar ]]; then
  estado="$("$ADB" -d get-state 2>/dev/null || true)"
  if [[ "$estado" != device && "$1" == apk && -s "$VISOR_WIFI" ]]; then
    visor=(-s "$(cat "$VISOR_WIFI")")
    "$ADB" connect "${visor[1]}" >/dev/null 2>&1 || true
    estado="$("$ADB" "${visor[@]}" get-state 2>/dev/null || true)"
    [[ "$estado" == device ]] && echo "Visor por Wi-Fi (${visor[1]})"
  fi
  if [[ "$estado" != device ]]; then
    echo 'Conectá un solo visor por USB, aceptá la depuración dentro del visor y volvé a ejecutar el comando.'
    [[ -s "$VISOR_WIFI" ]] && echo 'Por Wi-Fi no contestó: prendelo (en la misma red que la Mac). Si lo reiniciaste, conectá el cable y ejecutá: bash mac/probar_lab.sh wifi'
    "$ADB" devices || true
    exit 1
  fi
fi
if [[ "$1" == wifi ]]; then
  ip="$("$ADB" -d shell ip -f inet addr show wlan0 | sed -n 's/.*inet \([0-9.]*\).*/\1/p' | head -1)"
  [[ -n "$ip" ]] || { echo 'El visor no está en una red Wi-Fi.'; exit 1; }
  "$ADB" -d tcpip 5555
  mkdir -p "$(dirname "$VISOR_WIFI")"; echo "$ip:5555" > "$VISOR_WIFI"
  sleep 3; "$ADB" connect "$ip:5555"
  echo 'Listo: ya podés desconectar el cable. Las próximas instalaciones van por Wi-Fi, hasta que el visor se reinicie.'
  exit 0
fi
# Gradle 8.9 no puede ejecutarse con Java 25. Verificar el JDK real,
# incluso cuando java_home devuelve la versión predeterminada.
usar_jdk() {
  local ruta="$1" version
  [[ -n "$ruta" && -x "$ruta/bin/java" && -x "$ruta/bin/javac" ]] || return 1
  version="$("$ruta/bin/javac" -version 2>&1)" || return 1
  [[ "$version" =~ javac[[:space:]]+(17|21)([.]|$) ]] || return 1
  export JAVA_HOME="$ruta"
  export PATH="$JAVA_HOME/bin:$PATH"
  echo "VRminOS usa $version en $JAVA_HOME"
}
buscar_jdk() {
  usar_jdk "${JAVA_HOME:-}" && return 0
  local v
  for v in 17 21; do
    usar_jdk "$(/usr/libexec/java_home -F -v "$v" 2>/dev/null || true)" && return 0
    if command -v brew >/dev/null; then
      usar_jdk "$(brew --prefix)/opt/openjdk@$v/libexec/openjdk.jdk/Contents/Home" && return 0
    fi
  done
  usar_jdk "/Applications/Android Studio.app/Contents/jbr/Contents/Home"
}
if ! buscar_jdk; then
  if [[ "${VRMIN_INSTALAR_JDK:-0}" == 1 ]] && command -v brew >/dev/null; then
    brew install openjdk@17
    usar_jdk "$(brew --prefix openjdk@17)/libexec/openjdk.jdk/Contents/Home"
  else
    echo 'Falta un JDK compatible. Instalá OpenJDK 17 con brew install openjdk@17.'
    exit 1
  fi
fi
cache="$HOME/Library/Caches/VRminOS"
gradle="$cache/gradle-8.9/bin/gradle"
if [[ ! -x "$gradle" ]]; then
  mkdir -p "$cache"
  tmp="$(mktemp -d "$cache/descarga.XXXXXXXX")"
  curl -fL --retry 2 https://services.gradle.org/distributions/gradle-8.9-bin.zip -o "$tmp/gradle.zip"
  (cd "$tmp" && echo 'd725d707bfabd4dfdc958c624003b3c80accc03f7037b5122c4b1d0ef15cecab  gradle.zip' | shasum -a 256 -c -)
  unzip -q "$tmp/gradle.zip" -d "$tmp"
  mv "$tmp/gradle-8.9" "$cache/"
  rm "$tmp/gradle.zip"
  rmdir "$tmp"
fi
# (--no-daemon: si no, Gradle queda abierto horas después de compilar, con ~800 MB de memoria)
"$gradle" --no-daemon "-Dorg.gradle.java.home=$JAVA_HOME" -p quest-app -PvrminLab=true :app:assembleRelease
apks=(quest-app/app/build/outputs/apk/release/VRmin-*.apk)
[[ ${#apks[@]} == 1 && -f "${apks[0]}" ]] || { echo 'No hay un único APK. Revisá la carpeta de compilación.'; exit 1; }
apk="${apks[0]}"
datos="$("$AAPT" dump badging "$apk")"
[[ "$datos" == "package: name='com.vrmin.app.lab'"* ]] || { echo 'El paquete no es VRminOS Lab. Instalación cancelada.'; exit 1; }
echo "APK verificado en $PWD/$apk"
if [[ "$1" == apk ]]; then
  "$ADB" "${visor[@]}" get-state
  "$ADB" "${visor[@]}" install -r "$apk"
fi
