#!/bin/bash
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; bash "$here/get.sh" "$1"; cd "$1/steamvr"
cat .PKGINFO ../.PKGINFO 2>/dev/null | grep -E "pkgver|depend" ; cat bin/version.txt; du -sh . bin/* drivers/* resources 2>/dev/null; ls; ls -la bin/linuxarm64 | head -120
for f in vrserver vrclient.so vrcompositor vrpathreg vrcmd; do p=bin/linuxarm64/$f; [ -f $p ] || continue; echo "== $p"; file $p | cut -c1-200; readelf -d $p | grep -E "NEEDED|RUNPATH|FLAGS"; readelf -lW $p | grep -E "LOAD|TLS|INTERP"; done
echo "== vrserver imports"; nm -D --undefined-only bin/linuxarm64/vrserver | awk '{print $NF}' | sort | tr '\n' ' ' | fold -w 3000
echo; echo "== vrclient imports"; nm -D --undefined-only bin/linuxarm64/vrclient.so | awk '{print $NF}' | sort | tr '\n' ' ' | fold -w 3000
echo; echo "== strings"; strings -n 5 bin/linuxarm64/vrserver | grep -E "^/(proc|dev|sys|tmp|var|run|etc)|27062|controllerbinding|abstract|/dev/shm" | sort -u | head -80
