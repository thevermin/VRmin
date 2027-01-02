# VRmin driver for SteamVR

`driver_vrmin.cpp` is a SteamVR driver (OpenVR driver API): SteamVR sees a headset and two Touch controllers, and
VRmin streams what SteamVR's compositor draws. It's the "SteamVR" choice for a game in VRmin Host: the game runs with
Valve's real SteamVR (its compositor, its per-game controller bindings) instead of OpenComposite.

On the Mac it runs inside VRmin's Windows, with SteamVR for Windows installed in VRmin's Steam.

- `driver_vrmin/`: the driver folder SteamVR loads (`driver.vrdrivermanifest`, `bin/win64/driver_vrmin.dll`, built by
  the «Driver de SteamVR» workflow and kept in the repo like the OpenXR runtime). VRmin installs it in
  `C:\questvrbridge\driver_vrmin` and registers it in `openvrpaths.vrpath` (`runtime.sh`, mode `steamvr`).
- Log: `C:\questvrbridge\driver_vrmin.log`.
- `cliente_gl.c` / `cliente_gl/`: SteamVR client for OpenGL games (Google Earth VR). Wine on the Mac can't share OpenGL
  textures with SteamVR, so it hands them over as Direct3D 11. Build: `x86_64-w64-mingw32-gcc -O2 -shared -static-libgcc
  -o cliente_gl/bin/vrclient_x64.dll cliente_gl.c -ld3d11 -ldxguid -lopengl32`. Test: `prueba_cliente_gl.c`.
  Log: `C:\questvrbridge\cliente_gl.log`.

Status: step 1 (the devices, a fixed pose, the play area; frames are only counted).

### Voile guest build

Run `OPENVR_HEADERS=/path/to/openvr/headers CXX=x86_64-w64-mingw32-clang++ bash build_voile.sh`
with LLVM-MinGW (tested with 20261215). The resulting `driver_voile.dll` is installed as
`driver_vrmin.dll` only in VRChat's private guest. It reads the completed stereo frame from
D3D11 staging textures into the three VRS1 pixel slots. The desktop build keeps DXMT sharing.
