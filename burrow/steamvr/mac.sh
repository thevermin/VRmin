#!/bin/bash
# The same as linux.sh, in Mac processes: mac.sh <work folder> (burrow/alyx/build.sh has been run in <work folder>/alyx)
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; work="$1"; bash "$here/get.sh" "$work" || exit 1; cd "$work"; W="$PWD"; svr="$W/steamvr"
native="$W/alyx/VeRantyx/NativeARM"
python3 - "$native/build/Klepton/runtime/kl_image.c" <<'P'
# (a program, not a library, has its thread variables at fixed distances: see svr_host.c)
import sys
p = sys.argv[1]; s = open(p).read(); a = "        int fixed = 0;\n"; b = "        for (int j = 0; j < phnum; j++) if (ph[j].p_type == 3) fixed = 1;\n"
if b not in s:
    assert s.count(a) == 1; open(p, "w").write(s.replace(a, a + b))
P
[ -d openvr ] || git clone -q --depth 1 https://github.com/ValveSoftware/openvr openvr
make -C "$native/host" -j4 MVK_DIR=./moltenvk-game -f Makefile -f "$here/svr.mk" SVR="$here" OPENVR="$W/openvr" ../build/host/svr_host ../build/host/svr_game ../build/host/alyx_svr > make.log 2>&1 || grep -vE "^(cd .* && )?clang" make.log | tail -40; H="$native/build/host"; [ -x "$H/svr_host" ] && [ -x "$H/svr_game" ] || exit 1
QVB_DATA="$W/datos" python3 - "$here/../../mac/app/recursos" "$svr/bin/linuxarm64" "$W/lib" <<'P'
import sys; from pathlib import Path
sys.path.insert(0, sys.argv[1]); import alyx
alyx.BASE.mkdir(parents=True, exist_ok=True)
skip=("libSDL2","libpulse","libsystemd","libX11","libdbus","libGL","libEGL")
d=alyx.get_libraries(); alyx.link_libraries(Path(sys.argv[3]), [Path(sys.argv[2]), d])
Path(sys.argv[3], "vrserver").symlink_to(Path(sys.argv[2], "vrserver"))
for f in Path(sys.argv[3]).iterdir():
    if f.name.startswith(skip): f.unlink()
P
mkdir -p home/config home/log vrmin/bin/linuxarm64; cp "$here/vrmin/driver.vrdrivermanifest" vrmin/; : > vrmin/bin/linuxarm64/driver_vrmin.so
export VRMIN_SVR_TMP=$(mktemp -d /tmp/svrXXXX) VR_PATHREG_OVERRIDE="$W/home/openvrpaths.vrpath" VRMIN_POSES="$W/poses.dat"
echo "{\"config\":[\"$W/home/config\"],\"external_drivers\":[\"$W/vrmin\"],\"jsonid\":\"vrpathreg\",\"log\":[\"$W/home/log\"],\"runtime\":[\"$svr\"],\"version\":1}" > "$VR_PATHREG_OVERRIDE"
cat > home/config/steamvr.vrsettings <<S
{"steamvr":{"forcedDriver":"vrmin","activateMultipleDrivers":false,"enableHomeApp":false,"startMonitorFromAppLaunch":false,"startCompositorFromAppLaunch":false,"startDashboardFromAppLaunch":false}}
S
python3 "$here/tests/poses.py" poses.dat > poses.log & poses=$!
sleep 1
HOME="$W/home" "$H/svr_host" --libdir lib "$svr/bin/linuxarm64/vrserver" --keepalive > server.out 2>&1 & server=$!
sleep 8
for app in "" 546560; do echo "=== game, as app «$app»"; SteamAppId=$app SteamGameId=$app HOME="$W/home" "$H/svr_game" --libdir lib "$here/tests/actions.json" 1 4 > game.out 2>&1 & g=$!
  sleep 12; ps -o pid,rss,pcpu,args -p $server -p $g; sample $server 1 2>/dev/null | head -60 > sample.txt; kill $g 2>/dev/null; grep -v "\[dl\]\|klepton. DT" game.out | head -c 9000; done
echo "=== web"; curl -s -m 5 -i http://127.0.0.1:27062/dashboard/controllerbinding.html | head -4
kill -INT $server $poses 2>/dev/null; sleep 3; kill -9 $server 2>/dev/null
ls "$VRMIN_SVR_TMP" | wc -l; /usr/bin/tar --version; cat poses.log; echo "=== server"; grep -v "\[dl\]\|klepton. DT" server.out | head -c 14000; for f in home/log/*.txt; do [ -f "$f" ] && { echo "--- $f"; grep -v "Checking input\|Controller Setup\|Remapping\|irmware\|RendermodelManager\|Rtkit\|=====" "$f" | head -90 | cut -c1-230; }; done; cat sample.txt
