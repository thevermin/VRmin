#!/bin/bash
# SteamVR with VRmin's driver and a made-up game, on ARM64 Linux: how it has to behave on the Mac too.  linux.sh <folder>
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; bash "$here/get.sh" "$1"; cd "$1"; svr="$PWD/steamvr"; bin="$svr/bin/linuxarm64"
sudo apt-get install -y -qq --no-install-recommends gdb libsdl2-2.0-0 libpulse0 libgl1 libegl1 >/dev/null 2>&1   # (its libraries have to exist, but none.sh answers)
[ -d openvr ] || git clone -q --depth 1 https://github.com/ValveSoftware/openvr openvr
drv="$PWD/vrmin"; cp -R "$here/vrmin" "$drv"; mkdir -p "$drv/bin/linuxarm64"
g++ -std=c++17 -O2 -Wall -fPIC -shared -I openvr/headers "$here/driver.cpp" -o "$drv/bin/linuxarm64/driver_vrmin.so" -lpthread || exit 1
g++ -std=c++17 -O2 -I openvr/headers "$here/tests/game.cpp" -o game "$bin/libopenvr_api.so" -Wl,-rpath,"$bin" || exit 1
ldd "$bin/vrserver" "$bin/vrclient.so" | grep "not found"
export HOME="$PWD/home" VR_PATHREG_OVERRIDE="$PWD/home/openvrpaths.vrpath" VRMIN_POSES="$PWD/poses.dat" SDL_VIDEODRIVER=dummy LD_LIBRARY_PATH="$bin"
mkdir -p home/config home/log
echo "{\"config\":[\"$PWD/home/config\"],\"external_drivers\":[\"$drv\"],\"jsonid\":\"vrpathreg\",\"log\":[\"$PWD/home/log\"],\"runtime\":[\"$svr\"],\"version\":1}" > "$VR_PATHREG_OVERRIDE"
cat > home/config/steamvr.vrsettings <<S
{"steamvr":{"forcedDriver":"vrmin","activateMultipleDrivers":false,"enableHomeApp":false,"startMonitorFromAppLaunch":false,"startCompositorFromAppLaunch":false,"startDashboardFromAppLaunch":false,"startOverlayAppsFromDashboard":false,"allowSupersampleFiltering":false}}
S
python3 "$here/tests/poses.py" poses.dat > poses.log & poses=$!
sleep 1
bash "$here/tests/none.sh" "$bin/vrserver" "$PWD/none.so" || exit 1
LD_PRELOAD="$PWD/none.so" "$bin/vrserver" --keepalive > server.out 2>&1 & server=$!
sleep 6
if ! kill -0 $server; then
  kill $poses; echo "=== it fell"; gdb -q -batch -ex "set env LD_PRELOAD=$PWD/none.so" -ex run -ex bt -ex "x/12i \$pc-32" -ex "info registers" "$bin/vrserver" 2>&1 | tail -70 | cut -c1-200; tail -5 home/log/vrserver.txt; exit 1
fi
(mkdir -p web && cd web && cp "$here/tests/editor.mjs" . && npm i --silent playwright >/dev/null 2>&1 && npx playwright install --with-deps --only-shell chromium >/dev/null 2>&1)
page="$svr/resources/webinterface/dashboard"; cp "$here/../../mac/app/recursos/steamvr_editor.js" "$page/vrmin.js"   # (as alyx.py does)
grep -q vrmin.js "$page/controllerbinding.html" || sed -i 's#<head>#<head><script src="vrmin.js"></script>#' "$page/controllerbinding.html"
for app in "" 546560; do for SAVE in ${app:+as_it_is again} ${app:-none}; do export SAVE; [ "$SAVE" = 546560 ] && continue
  echo "=== game, as app «$app»"; SteamAppId=$app SteamGameId=$app timeout 60 ./game "$here/tests/actions.json" 1 40 > game.out 2>&1 & g=$!
  sleep 6; [ -n "$app" ] && (cd web && LD_LIBRARY_PATH= timeout 60 node editor.mjs "http://127.0.0.1:27062/dashboard/controllerbinding.html" "${SHOTS:-}" "edit" "fire" "@1552,437" "delete" "save personal binding" "save"); wait $g; grep "game:" game.out | head -5; grep "game:.*update" game.out | awk "{print \$2,\$6}" | tail -5 | tr "\n" ";"; echo
done; done
python3 - "$page" <<'P'
import re, sys
t = open(sys.argv[1] + "/controllerbindingui.js", errors="replace").read()
i = t.index("/input/selectconfig.action"); print("js:", t[i - 700:i + 40])
for m in list(re.finditer("workshop_upload_complete", t))[:2]: print("js:", t[m.start() - 200:m.end() + 300])
for m in list(re.finditer(r"OnWorkshopUploadComplete|m_OutstandingSaveBindingCalls\.", t))[:6]: print("js:", t[m.start() - 100:m.end() + 300])
P
echo "=== changed"; grep -h "" home/config/vrappconfig/* 2>/dev/null | head -30; grep -i "workshop\|overwr\|binding.*\(sav\|writ\|fail\)" home/log/vrserver.txt | tail -25 | cut -c26-330; find . -name "*.json" -newer poses.dat -not -path "./web/*" -not -path "./openvr/*" 2>/dev/null | head; find home/config -type f | head -20; (find home/config -name "*touch*.json" -o -name "*binding*.json") | head -3 | xargs -r head -c 900
echo "=== web"; curl -s -m 5 -i http://127.0.0.1:27062/dashboard/controllerbinding.html | head -1; (ss -ltnp; ss -lxp) | grep -i "vr\|2706"
ps -eo pid,rss,pcpu,args | grep vrserver | grep -v grep; find home/config -type f | head -40; du -sh "$svr"/* "$svr"/resources/* | sort -h | tail -30; cat poses.log; echo "=== server"; cat server.out | head -40; for f in home/log/*.txt home/.steam/steam/logs/vr*.txt; do [ -f "$f" ] && { echo "--- $f"; head -150 "$f" | cut -c1-260; }; done
kill -INT $server $poses 2>/dev/null; pkill -INT vrserver
