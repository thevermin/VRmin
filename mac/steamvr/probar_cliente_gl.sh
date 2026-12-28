#!/bin/bash
# Compila cliente_gl.c y lo prueba en Wine con un juego y un SteamVR de mentira (prueba_cliente_gl.c). Linux, con
# mingw-w64, wine64 y xvfb.
set -e
S="$(cd "$(dirname "$0")" && pwd)"; T=$(mktemp -d); cd "$T"
CC=x86_64-w64-mingw32-gcc
$CC -O2 -shared -static-libgcc -o cliente.dll "$S/cliente_gl.c" -ld3d11 -ldxguid -lopengl32
mkdir -p c/falso/bin c/questvrbridge
$CC -w -DSTEAMVR -shared -o c/falso/bin/vrclient_x64.dll "$S/prueba_cliente_gl.c" -ld3d11 -ldxguid
$CC -w -o Earth.exe "$S/prueba_cliente_gl.c" -lopengl32 -lgdi32
W=$(command -v wine64 || echo /usr/lib/wine/wine64)
cat > correr <<C
#!/bin/bash
c() { env -i HOME="$T" PATH="$PATH" DISPLAY="\$DISPLAY" XAUTHORITY="\$XAUTHORITY" WINEPREFIX="$T/px" WINEDEBUG=-all LIBGL_ALWAYS_SOFTWARE=1 "\$@"; }
c "$W" wineboot -i > /dev/null 2>&1
cp -r c/* px/drive_c/
c VRMIN_STEAMVR='C:\falso' VR_OVERRIDE=x "$W" Earth.exe cliente.dll; r=\$?
cat px/drive_c/questvrbridge/cliente_gl.log; exit \$r
C
xvfb-run -a -s "-screen 0 800x600x24" bash correr
