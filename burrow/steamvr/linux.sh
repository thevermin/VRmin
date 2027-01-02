#!/bin/bash
# SteamVR with VRmin's driver and a made-up game, on ARM64 Linux: how it has to behave on the Mac too.  linux.sh <folder>
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; bash "$here/get.sh" "$1"; cd "$1"; svr="$PWD/steamvr"; bin="$svr/bin/linuxarm64"
ls "$svr/drivers" "$svr/drivers/"*/ "$svr/resources" "$svr/tools" | head -90; ls "$svr/resources/webinterface/dashboard" 2>/dev/null | head -30; find "$svr" -name "*touch*" | head -20
[ -d openvr ] || git clone -q --depth 1 https://github.com/ValveSoftware/openvr openvr
drv="$PWD/vrmin"; cp -R "$here/vrmin" "$drv"; mkdir -p "$drv/bin/linuxarm64"
g++ -std=c++17 -O2 -Wall -Wextra -fPIC -shared -I openvr/headers "$here/driver.cpp" -o "$drv/bin/linuxarm64/driver_vrmin.so" -lpthread || exit 1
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
strace -f -c -o strace.txt "$bin/vrserver" --keepalive > server.out 2>&1 & server=$!
sleep 6
for kind in 3 2 1; do echo "=== game, kind $kind"; timeout 25 ./game "$here/tests/actions.json" $kind 6 2>&1 | head -60; done
echo "=== web"; curl -s -m 5 -i http://127.0.0.1:27062/dashboard/controllerbinding.html | head -20; (ss -ltnp; ss -lxp) | grep -i "vr\|2706"
ps -eo pid,ppid,rss,pcpu,args | grep -i "vr" | grep -v grep | head; ls -la /dev/shm /tmp | head -30
cat poses.log; echo "=== server"; cat server.out | head -40; for f in home/log/*.txt home/.steam/steam/logs/vr*.txt; do [ -f "$f" ] && { echo "--- $f"; head -150 "$f" | cut -c1-260; }; done
kill -INT $server $poses 2>/dev/null; pkill -INT vrserver; sleep 3; cat strace.txt | head -70
echo "=== tls"; objdump -d "$bin/vrserver" | grep -A4 "tpidr_el0" | head -60; objdump -d "$bin/vrserver" | grep -c tpidr_el0
