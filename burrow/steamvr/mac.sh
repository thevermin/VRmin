#!/bin/bash
# The same as linux.sh, in Mac processes, installed as alyx.py does.  mac.sh <work folder> <the programs of burrow/alyx/build.sh>
# (built with SVR_TESTS=1, that also makes the made-up game)
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$1"; cd "$1"; W="$PWD"; bin="$2"; game="$W/alyx/VeRantyx/NativeARM/build/host/svr_game"
mkdir -p app; cp "$here/../../mac/app/recursos/"{*.py,steamvr_editor.js} app/; rm -rf app/alyx; cp -R "$bin" app/alyx
QVB_DATA="$W/datos" python3 - <<'P' || exit 1
import sys; sys.path.insert(0, "app"); import alyx
alyx.BASE.mkdir(parents=True, exist_ok=True)
print(alyx.set_up_steamvr(alyx.get_steamvr(), alyx.get_libraries()))
P
svr="$W/datos/alyx/steamvr"; mine="$W/datos/alyx/steamvr-mio"; du -sh "$svr"
export VRMIN_SVR_TMP=$(mktemp -d /private/tmp/vrmin-alyx-XXXXXXXX) VR_PATHREG_OVERRIDE="$mine/openvrpaths.vrpath" VRMIN_POSES="$W/poses.dat"
python3 "$here/tests/poses.py" poses.dat > poses.log & poses=$!
sleep 1
HOME="$mine/home" "$bin/svr_host" --libdir "$mine/lib" "$svr/bin/linuxarm64/vrserver" --keepalive > server.out 2>&1 & server=$!
ok=1
for app in "" 546560; do
  echo "=== game, as app $app."
  SteamAppId=$app SteamGameId=$app "$game" --libdir "$mine/lib" "$here/tests/actions.json" 1 5 > game.out 2>&1 & g=$!
  [ -n "$app" ] && { sleep 8; "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless --disable-gpu --no-first-run --user-data-dir="$W/chrome" --virtual-time-budget=20000 \
    --dump-dom http://127.0.0.1:27062/dashboard/controllerbinding.html 2>/dev/null | sed -E 's/<(style|script)[^>]*>[^<]*<[^>]*>//g; s/<[^>]+>/|/g; s/[|]+/|/g' | tail -c 1500; echo; }
  for i in $(seq 60); do kill -0 $g 2>/dev/null || break; sleep 1; done; kill $g 2>/dev/null
  ps -o pid,rss,pcpu -p $server; grep -v "\[dl\]\|klepton. DT" game.out | head -c 5000; grep -q "^game: bye" game.out || ok=0
done
echo "=== web"; curl -s -m 5 -o /dev/null -w "%{http_code}\n" http://127.0.0.1:27062/dashboard/controllerbinding.html; lsof -nP -iTCP:27062 -sTCP:LISTEN
kill $server $poses; sleep 2; kill -9 $server 2>/dev/null
grep -q "80.0, 0.5" poses.log || ok=0; cat poses.log | tail -2
if [ $ok = 0 ]; then grep -v "\[dl\]\|klepton. DT" server.out | head -c 9000; for f in "$mine"/log/*.txt; do echo "--- $f"; tail -60 "$f" | cut -c1-230; done; exit 1; fi
echo "bien: SteamVR ARM64 en la Mac"
