#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Read-only guard: DXMT sources and runtime must stay identical to the v0.64 baseline.
# Usage: tools/dxmt/guard.sh   (exit 0 = unchanged)
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BASE=v0.65   # the release this branch starts from
DATA="${QVB_DATA:-$HOME/Library/Application Support/QuestVRBridge}"
rc=0
REPORT="$(mktemp)"
if git -C "$ROOT" diff --quiet "$BASE" -- mac/dxmt; then
  echo "OK: mac/dxmt matches $BASE"
else
  echo "FAIL: DXMT sources changed"; rc=1
fi
# Manifest paths are relative to the data folder. Before the first install there is nothing to compare yet.
if [ ! -d "$DATA/dxmt/vrmin-3" ]; then
  echo "SKIP: DXMT runtime is not installed yet ($DATA)"
elif (cd "$DATA" && shasum -a 256 -c "$ROOT/tools/dxmt/MANIFEST.sha256") > "$REPORT" 2>&1; then
  echo "OK: $(grep -c ': OK$' "$REPORT") DXMT runtime files match manifest"
else
  echo "FAIL: DXMT runtime differs from manifest:"; grep -v ': OK$' "$REPORT"; rc=1
fi
rm -f "$REPORT"
exit $rc
