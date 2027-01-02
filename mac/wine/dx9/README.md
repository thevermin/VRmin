# DirectX 8 y 9 directo a Metal, y cuentas x87 rápidas

Lo que VRmin usa para los juegos de DirectX 8 y 9, y para todos los de 32 bits. `crear_app.sh` lo copia adentro de la app
y `dx9_metal` (`mac/app/recursos/entorno.sh`) lo pone en el Windows de VRmin.

| Archivo | Qué es |
|---|---|
| `x86/`, `x64/` | [dxmt9](https://github.com/dfdgsdfg/dxmt9) 0.3.0 (LGPL 2.1) con `dxmt9.patch` |
| `winemetal_dxmt9.so` | El del paquete oficial `dxmt9-v0.3.0-x86_64-wine.tar.gz` (SHA-256 `9aed8635…c24090d5`), con `parche_ventana.py` |
| `x87sidecar` | [x87sidecar](https://github.com/athei/x87sidecar) 1.9.1 (MIT), el del paquete oficial `x87sidecar.tar.xz` (SHA-256 `e18d1c24…22106615`), sin cambios. Lo engancha `mac/app/recursos/arreglo_x87.c` |

## Qué cambia VRmin en dxmt9 (`dxmt9.patch`)

- **Los videos Bink se veían verdes**: el juego toma «solo para leer» la imagen en la que se escribe el video. En Windows
  llega igual a la placa; dxmt9 lo descartaba (ya lo había arreglado para otro tipo de imágenes).
- **En pantalla completa el mouse apuntaba a otro lado**: dxmt9 no cambia la resolución de la pantalla, y Windows sí.
- **Un medidor** (`VRMIN_PROFILE=<archivo>`): en qué archivo y función se le va el procesador al juego.

`parche_ventana.py`: dxmt9 lee una estructura interna de la ventana de Wine que en Wine 11.8 tiene otro orden, y se caía.
Cambia una letra de un nombre para que use su otro camino, el de los Wine que no la exportan, y rehace la firma.

## Compilar los .dll

Con [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), meson y ninja, en el código de dxmt9 `v0.3.0` con el parche:

```
meson setup b86 --cross-file cross/i686-windows.ini --buildtype=release -Db_lto=true -Db_lto_mode=thin \
  -Ddxmt9_bridge_perf_counters=false -Dwine_builtin_dll=false -Dcpp_args=-Wno-error -Dcpp_link_args=-static
meson compile -C b86          # y lo mismo en b64 con cross/x86_64-windows.ini
```

## Probarlo

`bash mac/probar_dx.sh`: dibuja con cada DirectX, comprueba los colores y mide, sin ningún juego.
