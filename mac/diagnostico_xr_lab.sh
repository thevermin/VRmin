#!/bin/bash
# Only VRmin's compositor events, including startup before Mac pairing.
set -eu
adb="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}/platform-tools/adb"
if [[ -x "$adb" && "$("$adb" -d get-state 2>/dev/null)" == device ]]; then
    echo "===== VRmin Lab · OpenXR ====="
    "$adb" -d logcat -d -v time QVB:I '*:S' | grep -E 'xrEndFrame error|XR recuperación|XR vista Inicio' | tail -35
else
    echo 'Sin visor USB autorizado para leer OpenXR.'
fi
