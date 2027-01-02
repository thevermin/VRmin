#!/bin/bash
# probar_lab.sh encuentra el visor por cable y, sin cable, por Wi-Fi
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export HOME="$T" ANDROID_HOME="$T/sdk"
mkdir -p "$T/sdk/platform-tools" "$T/sdk/build-tools/34.0.0" "$T/sdk/platforms/android-34"; touch "$T/sdk/build-tools/34.0.0/aapt"; chmod +x "$T/sdk/build-tools/34.0.0/aapt"
cat > "$T/sdk/platform-tools/adb" <<W
#!/bin/bash
case "\$*" in
  "-d get-state") [ -f "$T/cable" ] && echo device || exit 1 ;;
  "-s 10.0.0.7:5555 get-state") [ -f "$T/red" ] && echo device || exit 1 ;;
  *"show wlan0") echo "    inet 10.0.0.7/24 brd 10.0.0.255 scope global wlan0" ;;
  "-d tcpip 5555") touch "$T/red" ;;
esac
W
chmod +x "$T/sdk/platform-tools/adb"
# (hasta donde elige el visor: lo que sigue es compilar)
sed '/^# Gradle 8.9 no puede/,$d' mac/probar_lab.sh > "$T/p.sh"; echo 'echo "visor ${visor[*]}"' >> "$T/p.sh"; mkdir "$T/x"; mv "$T/p.sh" "$T/x/"
mal=0; ver() { if [ "$2" = "$3" ]; then echo "bien  $1"; else echo "MAL   $1: $2"; mal=1; fi; }
p() { bash "$T/x/p.sh" "$1" 2>&1 | tail -1; }
ver "sin cable ni Wi-Fi, lo pide" "$(bash "$T/x/p.sh" apk 2>&1 | grep -c 'Conectá un solo visor')" 1
touch "$T/cable"; ver "con cable" "$(p apk)" "visor -d"
p wifi > /dev/null; ver "anota la dirección" "$(cat "$T/Library/Caches/VRminOS/visor-wifi")" 10.0.0.7:5555
rm "$T/cable"; ver "sin cable, por Wi-Fi" "$(p apk)" "visor -s 10.0.0.7:5555"
rm "$T/red"; ver "reiniciado, dice qué hacer" "$(bash "$T/x/p.sh" apk 2>&1 | grep -c 'probar_lab.sh wifi')" 1
exit $mal
