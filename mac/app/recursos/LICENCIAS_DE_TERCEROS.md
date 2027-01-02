# Third-party notices

VRmin (VRmin Host and the VRmin Quest app) © 2026 thevermin, licensed under the GNU GPL v3.0 with additional terms
(see LICENSE and NOTICE.md at https://github.com/thevermin/vrmin).

VRmin uses or downloads these projects. The ones marked "downloaded separately" are not included inside VRmin: VRmin
Host downloads them when you install the engine, from their official releases or from the unchanged copies that VRmin
keeps in its own releases.

| Project | License | How VRmin uses it |
|---|---|---|
| [Obelisk FX ALVR Bridge](https://github.com/SpecialOperations/Obelisk/tree/b0e97741c442aecfef42ea2ed9bcb3c9706166ab/crates/alvr-bridge) by SpecialOperations | GPL 3 | Optional Lab helper for ALVR streaming, built with the upstream lockfile |
| [ALVR](https://github.com/alvr-org/ALVR/tree/e3fd448029c795b1b2d5835c84c6588bf01bae0d) | MIT | Protocol libraries in the optional bridge (LICENSE-ALVR.txt) |
| [Wine](https://www.winehq.org) (macOS build by [Gcenx](https://github.com/Gcenx/macOS_Wine_builds)) | LGPL 2.1 or later | Downloaded separately when installing the engine |
| `wow64cpu.dll` (Wine 11.8 with CodeWeavers' Rosetta 2 fix, adapted by [patatties/twofly](https://github.com/patatties/twofly)) and `winsqlite3.dll` (Wine 11.23), `d3d11.dll` (DXMT with VRmin's meter) and `dxgi.dll` (DXMT with a change by TUNA-THE-FIRST, [issue 63](https://github.com/thevermin/vrmin/issues/63)) | LGPL 2.1 or later | Included (`piezas`; patch and build steps in `mac/wine/piezas`) |
| [dxmt9](https://github.com/dfdgsdfg/dxmt9) 0.3.0, with VRmin's changes (`mac/wine/dx9/dxmt9.patch`) | LGPL 2.1 or later | Included (`dx9/`): Direct3D 8 and 9 on Metal; build steps in `mac/wine/dx9` |
| [x87sidecar](https://github.com/athei/x87sidecar) 1.9.1 (Lifeisawful, athei) | MIT (`dx9/LICENSE-x87sidecar.txt`) | Included, unchanged: fast x87 math for 32-bit games |
| [VeRantyx](https://github.com/armax9/VeRantyx) native runtime (Ag3497120, armax9, medved91), with [Klepton](https://github.com/shinyquagsire23/Klepton) (Max Thomas), [Fossilize](https://github.com/ValveSoftware/Fossilize) (Valve), [Glovebox](https://github.com/glovebox-vr/glovebox)'s shader recipe [Zstandard](https://github.com/facebook/zstd) and [MoltenVK](https://github.com/KhronosGroup/MoltenVK) 1.4.2 | MIT and BSD (`alyx/LICENSES.txt`); MoltenVK: Apache 2.0 | Included (`alyx`): opens Half-Life: Alyx for Linux ARM64; build steps in `burrow/alyx`. SteamVR for ARM64 is Valve's and isn't included: it is downloaded from Valve |
| [Neptune](https://github.com/Zagrios/neptune) by Zagrios (from Mesa and virglrenderer, MIT), with VRmin's changes (`mac/wine/voile/compartir.patch`) | GPL 3 | Lab only, included (`wine/voile`): Direct3D 11 for VRChat in VR; build steps in `mac/wine/voile` |
| `Titanfall2VR.bat` by TUNA-THE-FIRST ([issue 63](https://github.com/thevermin/vrmin/issues/63)) | Shared for use in VRmin | Included (`lanzadores`) |
| [DXMT](https://github.com/3Shain/dxmt) ([notpop](https://github.com/notpop/dxmt)'s fork, built by [ramiabih](https://github.com/ramiabih/play-windows-steam-on-mac)) | MIT (the version VRmin uses; current DXMT is LGPL 2.1) | Downloaded separately when installing the engine |
| [Sikarugir](https://github.com/Sikarugir-App) libraries (GStreamer and others) | Various (LGPL and other free licenses) | Downloaded separately when installing the engine |
| [OpenComposite](https://gitlab.com/znixian/OpenOVR) (built by VRmin from [GameNative](https://github.com/GameNative/opencomposite)'s source, see `opencomposite/README.md`) | GPL 3 | Included (`opencomposite/`) |
| [BlackHole](https://github.com/ExistentialAudio/BlackHole) (Existential Audio) | GPL 3 | Included, compiled as the “VRmin Mic” virtual microphone (source in `mac/mic`) |
| steamwebhelper wrapper, from [play-windows-steam-on-mac](https://github.com/ramiabih/play-windows-steam-on-mac) | MIT | Included (steam/steamwebhelper.exe) |
| [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) (headers and loader) | Apache 2.0 | Included in the Quest app and the runtime |
| [Snapdragon Game Super Resolution 1](https://github.com/SnapdragonGameStudios/snapdragon-gsr/tree/d926f074bcb9d714e179f1ce0fcb9ee2eeb5074e/sgsr/v1) | BSD 3-Clause | Adapted GLSL filter in the Quest app (`assets/licenses/snapdragon-gsr.txt` in the APK) |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6.6 | Apache 2.0 (or GPL 2.0 or later) | Included, unchanged: the encrypted connection between the Mac and the headset (`comun/mbedtls`) |
| [stb_vorbis](https://github.com/nothings/stb) 1.25 (Sean Barrett) | Public domain or MIT | Included, unchanged: it opens the sounds of the spaces in the Quest app (`quest-app/app/src/main/cpp/stb`) |
| [ALVR](https://github.com/alvr-org/ALVR) | MIT | The conversion of the Quest's hand joints to SteamVR's hand skeleton, adapted in the SteamVR driver (`mac/steamvr/driver_vrmin.cpp`) |

## MIT (play-windows-steam-on-mac)

Copyright (c) 2026 Daniil Efimenko (play-windows-steam-on-mac)

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## MIT (ALVR)

Copyright (c) 2018-2019 polygraphene
Copyright (c) 2020-2024 alvr-org

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## Python (python-build-standalone)

VRmin Host trae su propio Python 3.12 para su servidor y sus scripts, de [python-build-standalone](https://github.com/astral-sh/python-build-standalone) (licencia BSD de 3 cláusulas). Python está bajo la licencia de la Python Software Foundation (PSF): el texto completo está en `python/lib/python3.12/LICENSE.txt` dentro de la app.
