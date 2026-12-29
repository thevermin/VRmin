#!/bin/bash
# Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
# Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
# Builds the Wine 11.8 overlay of the GPTK 3 (D3DMetal) backend on this Mac.
# The overlay holds only the files this build changes (archivos.txt). The app installs the
# Gcenx Wine 11.8 build first and then unpacks this overlay on top of it, checked by SHA256.
#
# Needs: Rosetta 2, the Xcode command line tools, Homebrew bison and freetype, the mingw-w64
# GCC compilers for x86_64 and i686 in /usr/local/bin, and these inputs:
#   WINE_TARBALL  wine-11.8.tar.xz (winehq.org), checked against WINE_SHA256 below
#   GCENX_LIB     lib folder of a Gcenx Wine 11.8 build (libinotify and MoltenVK come from it)
#   INOTIFY_DIR   libinotify-kqueue prefix with include/ and lib/, used to link wineserver
# Optional:
#   BUILD_DIR     work folder, outside the project (default: $TMPDIR/vrmin-gptk3-build)
#   OUT_DIR       archive folder (default: $BUILD_DIR/out)
#   MINGW_GCC     mingw-w64 x86_64 GCC (default: /usr/local/bin/x86_64-w64-mingw32-gcc)
set -euo pipefail

WINE_VERSION=11.8
WINE_SHA256=53aa85995d4b97f0116a1c56b8a6a1417730ef59a277819d2d3d31364ea556b0
PATCH_DIR="$(cd "$(dirname "$0")" && pwd)"
SHARED_DIR="$(dirname "$PATCH_DIR")"
# msync and vulkan-metal are shared with the DXMT build (mac/wine); the rest are GPTK 3 only (this folder).
PATCHES=(msync vulkan-metal macdrv-functions ntdll-unix-call wine-tsd-macos wine-tsd-pe-gs zz-wine-tls-mirror vrmin-d3dmetal)

: "${WINE_TARBALL:?set WINE_TARBALL to wine-$WINE_VERSION.tar.xz}"
: "${GCENX_LIB:?set GCENX_LIB to the lib folder of a Gcenx Wine $WINE_VERSION build}"
: "${INOTIFY_DIR:?set INOTIFY_DIR to the libinotify-kqueue prefix}"
BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/vrmin-gptk3-build}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/out}"
MINGW_GCC="${MINGW_GCC:-/usr/local/bin/x86_64-w64-mingw32-gcc}"
SRC="$BUILD_DIR/src/wine"
STAGE="$BUILD_DIR/stage"

echo "$WINE_SHA256  $WINE_TARBALL" | shasum -a 256 -c -
[ -f "$GCENX_LIB/libinotify.0.dylib" ] || { echo "GCENX_LIB has no libinotify.0.dylib"; exit 1; }

# On external drives Finder can recreate a .DS_Store while a folder is removed, so retry once.
rm -rf "$BUILD_DIR/src" "$STAGE" 2>/dev/null || { sleep 2; rm -rf "$BUILD_DIR/src" "$STAGE"; }
mkdir -p "$BUILD_DIR/src" "$STAGE" "$OUT_DIR"
tar -xJf "$WINE_TARBALL" -C "$BUILD_DIR/src"
mv "$BUILD_DIR/src/wine-$WINE_VERSION" "$SRC"

cd "$SRC"
for p in "${PATCHES[@]}"; do
  case "$p" in
    msync|vulkan-metal) patch_file="$SHARED_DIR/$p.patch" ;;
    *) patch_file="$PATCH_DIR/$p.patch" ;;
  esac
  patch -p1 --no-backup-if-mismatch < "$patch_file"
done

BISON_BIN="$(brew --prefix bison)/bin"
BREW_PREFIX="$(brew --prefix)"
FREETYPE_PREFIX="$(brew --prefix freetype)"
export PATH="$BISON_BIN:/usr/local/bin:$PATH"
export MACOSX_DEPLOYMENT_TARGET=10.15

arch -x86_64 ./configure --build=x86_64-apple-darwin --enable-archs=i386,x86_64 --disable-tests \
  --disable-winebth_sys --with-mingw="$MINGW_GCC" --with-inotify --with-pthread \
  --without-alsa --without-capi --without-coreaudio --without-cups --without-dbus --without-ffmpeg \
  --without-gettext --without-gettextpo --without-gphoto --without-gnutls --without-gssapi \
  --without-gstreamer --without-krb5 --without-netapi --without-opencl --without-opengl --without-oss \
  --without-pcap --without-pcsclite --without-pulse --without-sane --without-sdl --without-udev \
  --without-usb --without-v4l2 --without-wayland --without-x \
  CC="clang -arch x86_64 -m64" CPPFLAGS="-I$INOTIFY_DIR/include" \
  LDFLAGS="-L$INOTIFY_DIR/lib -L$BREW_PREFIX/lib" \
  FREETYPE_CFLAGS="-I$FREETYPE_PREFIX/include/freetype2" FREETYPE_LIBS="-L$FREETYPE_PREFIX/lib -lfreetype" \
  ac_cv_cflags__fvisibility_hidden=no > "$BUILD_DIR/configure.log" 2>&1 \
  || { tail -n 60 "$BUILD_DIR/configure.log"; exit 1; }

# Library names as the app's Gcenx bundle provides them.
sed -i '' 's|^#define SONAME_LIBVULKAN .*|#define SONAME_LIBVULKAN "libMoltenVK.dylib"|' include/config.h
sed -i '' 's|^#define SONAME_LIBFREETYPE .*|#define SONAME_LIBFREETYPE "libfreetype.6.dylib"|' include/config.h

TARGETS=$(grep -v '^#' "$PATCH_DIR/archivos.txt" | grep . | awk '{print $1}')
arch -x86_64 make -j"$(sysctl -n hw.ncpu)" $TARGETS > "$BUILD_DIR/make.log" 2>&1 \
  || { grep -E 'error:|Error ' "$BUILD_DIR/make.log" | head -n 40; exit 1; }

while read -r src dst; do
  mkdir -p "$STAGE/$(dirname "$dst")"
  cp "$src" "$STAGE/$dst"
done < <(grep -v '^#' "$PATCH_DIR/archivos.txt" | grep .)

# wineserver loads libinotify from the Gcenx lib folder next to bin/.
install_name_tool -change libinotify.dylib @rpath/libinotify.0.dylib "$STAGE/bin/wineserver"
otool -l "$STAGE/bin/wineserver" | grep -q "@loader_path/../lib" \
  || install_name_tool -add_rpath @loader_path/../lib "$STAGE/bin/wineserver"
# win32u opens MoltenVK and FreeType by bare name. The Gcenx build lets it find them in the bundle's lib folder through
# its own rpath; without it they depend on DYLD_FALLBACK_LIBRARY_PATH, which the app's wine.sh wrapper drops.
otool -l "$STAGE/lib/wine/x86_64-unix/win32u.so" | grep -q "@loader_path/../../" \
  || install_name_tool -add_rpath @loader_path/../../ "$STAGE/lib/wine/x86_64-unix/win32u.so"
find "$STAGE" -type f \( -name '*.so' -o -path '*/bin/*' \) -exec codesign --force --sign - {} +

# Check that the overlay runs on top of the Gcenx lib folder.
CHECK="$BUILD_DIR/check"
rm -rf "$CHECK" && mkdir -p "$CHECK" && cp -R "$STAGE/bin" "$CHECK/" && ln -s "$GCENX_LIB" "$CHECK/lib"
"$CHECK/bin/wineserver" -v

echo "wine $WINE_VERSION + GPTK 3 patches: ${PATCHES[*]}" > "$STAGE/version"
ARCHIVE="$OUT_DIR/wine-gptk3-$WINE_VERSION.tar.gz"
tar -czf "$ARCHIVE" -C "$STAGE" .
shasum -a 256 "$ARCHIVE" | tee "$ARCHIVE.sha256"
