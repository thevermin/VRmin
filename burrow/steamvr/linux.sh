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
play() {   # play <seconds>: the game, as Alyx; and, last, how its «fire» ended: active/state
  SteamAppId=546560 SteamGameId=546560 timeout 90 ./game "$here/tests/actions.json" 1 "$1" > game.out 2>&1 & g=$!
  [ $# -gt 1 ] && { sleep 6; (cd web && LD_LIBRARY_PATH= timeout 60 node editor.mjs "http://127.0.0.1:27062/dashboard/controllerbinding.html" "${SHOTS:-}" "${@:2}"); }
  wait $g; grep "game:.*update" game.out | grep -v events | awk '{print $6}' | tail -1
}
fails=0; is() { if [ "$2" = "$3" ]; then echo "bien: $1"; else echo "MAL: $1: $2"; fails=1; fi; }
before="$(play 3)"; grep "game:" game.out | head -12
is "the game has its buttons" "${before:0:3}" 0/1
play 40 edit fire @1552,437 delete | tee editor.out; is "a button without its action, in the editor" "$(tail -1 editor.out | cut -c1-3)" 0/0
is "and in the next session" "$(play 3 | cut -c1-3)" 0/0
kill -9 $server; sleep 1; LD_PRELOAD="$PWD/none.so" "$bin/vrserver" --keepalive > server2.out 2>&1 & server=$!; sleep 6
is "and with SteamVR opened again" "$(play 3 | cut -c1-3)" 0/0
grep -q "80.0, 0.5" poses.log; is "vibration" $? 0
find home/config -type f -exec sh -c 'echo "-- $1"; head -c 700 "$1"' _ {} \;
kill $server $poses 2>/dev/null
if [ $fails = 1 ]; then head -40 server.out; for f in home/log/*.txt; do echo "--- $f"; tail -80 "$f" | cut -c1-260; done; fi
exit $fails
