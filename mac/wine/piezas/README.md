# Piezas sueltas del motor

Archivos de Windows que `instalar_motor.sh` pone encima del Wine 11.8 y del DXMT del motor (el original de Wine queda como `.wine-original`).

| Archivo | De dónde sale | Para qué |
|---|---|---|
| `x86_64-windows/wow64cpu.dll` | Wine 11.8 (`71e7a2e8`) con `wow64cpu-rosetta2.patch` | Los programas de 32 bits se trababan o se cerraban al azar bajo Rosetta 2 (WineHQ 60034, 60281, 60494) |
| `*/winsqlite3.dll` | Wine 11.23 (`6a4bd25b`), sin cambios | La trae Windows 10 y a Wine 11.8 le falta (la pide Titanfall 2 VR) |
| `x86_64-windows/dxgi.dll` | DXMT `e94c312` con los parches de `mac/dxmt` (los mismos que `dxmt.yml`) y `dxgi-swapchain-entry-points.patch` | `Present` y `ResizeBuffers` quedan en `dxgi.dll`, como en Windows: algunos mods y capas se cierran si no |
| `x86_64-windows/d3d11.dll` | La misma versión de DXMT, con `d3d11-meter.patch` | Cada 10 segundos anota en el registro del juego («VRmin meter») cuánto trabajó la placa, cuánto el hilo que arma las órdenes y cuánto esperó el juego; con `VRMIN_PROFILE`, también en qué funciones de qué archivo están sus tres hilos más ocupados («VRmin profile», una vez por minuto) y qué tamaños de imagen dibuja («VRmin passes»). Dibuja igual que la de DXMT |

El parche y el script de `dxgi` son de TUNA-THE-FIRST ([issue 63](https://github.com/thevermin/vrmin/issues/63)).
El parche de `wow64cpu` es el arreglo de CodeWeavers (CW HACK 20760, LGPL 2.1), adaptado por patatties/twofly; acá, con la
variable leída de forma relativa (`%rip`).

## Compilarlas (en Linux, con [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261215 en el PATH)

En el código de cada versión de Wine (en la 11.8, primero `patch -p1 < wow64cpu-rosetta2.patch`):

```
./configure --enable-win64 --enable-archs=i386,x86_64 --disable-tests --with-mingw=clang --without-x --without-freetype
make dlls/wow64cpu/x86_64-windows/wow64cpu.dll                                                          # 11.8
make dlls/winsqlite3/x86_64-windows/winsqlite3.dll dlls/winsqlite3/i386-windows/winsqlite3.dll          # 11.23
llvm-strip -S <los .dll>
```

`dxgi.dll`: `bash build-dxgi.sh <código de DXMT> <salida> <llvm-mingw/bin> <winemetal.dll de dxmt-vrmin-3, 64 bits>`

`d3d11.dll`: `bash build-d3d11.sh <código de DXMT> <salida> <llvm-mingw/bin> <carpeta x86_64-windows de dxmt-vrmin-3>`
