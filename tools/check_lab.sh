#!/usr/bin/env bash
# Linux con Mesa EGL, C++17, Java 17+, Python 3, numpy y moderngl.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -f "$tmp/test_group_resize" "$tmp/test_solar_clock" "$tmp/test_workspace_focus" "$tmp/test_aurora_budget" "$tmp/test_vrtice"; rmdir "$tmp"' EXIT
for name in test_group_resize test_solar_clock test_workspace_focus test_vrtice test_aurora_budget; do
  echo "== $name =="
  c++ -std=c++17 "tools/$name.cpp" -o "$tmp/$name"
  "$tmp/$name"
done
for name in control_anchor layers decoder diagnostics install espacios aurora nieve aurora_boat siroco cueva ciudad vrtice_view orbita estudio tren; do
  echo "== $name =="
  python3 "tools/test_$name.py"
done
bash -n mac/probar_lab.sh
bash -n mac/bateria_lab.sh
bash -n mac/aurora_lab.sh
