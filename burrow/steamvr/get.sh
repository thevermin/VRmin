#!/bin/bash
# Downloads Valve's ARM64 SteamVR from Valve's own package server and leaves its /opt/steamvr in <folder>/steamvr
set -euo pipefail
base=https://steamdeck-packages.steamos.cloud/archlinux-deckard-hotfixes; mkdir -p "$1"; cd "$1"
[ -d steamvr/bin ] && exit 0
name=$(curl -fsSL "$base/" | grep -oE 'deckard-steamvr-rel-r[0-9]+[^"<>]*-aarch64\.pkg\.tar\.zst' | sort -uV | tail -1)
echo "package: $name"
curl -fsSL "$base/$name" -o pkg.tar.zst; sha256sum pkg.tar.zst 2>/dev/null || shasum -a 256 pkg.tar.zst
zstd -dc pkg.tar.zst | tar xf - ; rm pkg.tar.zst
mv "$(find . -type f -name vrserver -path '*/linuxarm64/*' | head -1 | sed 's#/bin/linuxarm64/vrserver##')" steamvr
