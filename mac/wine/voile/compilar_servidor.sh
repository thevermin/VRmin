#!/bin/bash
# Compila en una Mac el servidor gráfico de Voile con compartir.patch (solo cambia virgl_test_server):
#   bash mac/wine/voile/compilar_servidor.sh <carpeta de trabajo> <archivo de salida>
# Hace falta: brew install meson ninja pkg-config, y pip install mako pyyaml packaging
set -euo pipefail
AQUI="$(cd "$(dirname "$0")" && pwd)"; T="$1/neptune"; SALE="$2"
export MACOSX_DEPLOYMENT_TARGET=26.0
[ -d "$T" ] || git clone -q --filter=blob:none https://github.com/Zagrios/neptune.git "$T"
git -C "$T" checkout -qf 852de356ba34320c82798f6a2d1a1719bf8286ef
git -C "$T" apply "$AQUI/compartir.patch"
bash "$T/scripts/build-server.sh"
P="$T/build/prefix"
cp "$P/bin/virgl_test_server" "$SALE"
install_name_tool -change "$P/lib/libvirglrenderer.1.dylib" @rpath/libvirglrenderer.1.dylib -add_rpath @executable_path/../lib "$SALE"
codesign --remove-signature "$SALE" 2>/dev/null || true
strip -S "$SALE"; codesign --sign - "$SALE"
otool -L "$SALE"
