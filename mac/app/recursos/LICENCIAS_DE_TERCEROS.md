# Third-party notices

VRmin (VRmin Host and the VRmin Quest app) © 2026 thevermin, licensed under the GNU GPL v3.0 with additional terms
(see LICENSE and NOTICE.md at https://github.com/thevermin/vrmin).

VRmin uses or downloads these projects. The ones marked "downloaded separately" are not included inside VRmin: VRmin
Host downloads them when you install the engine, from their official releases or from the unchanged copies that VRmin
keeps in its own releases.

| Project | License | How VRmin uses it |
|---|---|---|
| [Wine](https://www.winehq.org) (macOS build by [Gcenx](https://github.com/Gcenx/macOS_Wine_builds)) | LGPL 2.1 or later | Downloaded separately when installing the engine |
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
