# Cueva del valle

Una gruta abierta a un lago entre montañas. Todo es original y se genera con código: no usa fotos ni modelos de terceros. Las nubes son las mismas de Siroco (`siroco_arena`).

## Cómo está hecha

- `tools/cueva/cueva.c` esculpe la gruta (paredes, coladas, estalactitas, columnas, la pileta, el hueco del techo), la convierte en malla y agrega el farol, los helechos y las lianas (`cosas.h`).
- **Luz a cualquier hora.** Para cada punto se guarda en qué dos ratos del día le da el sol (por el hueco del techo y por la boca), y cómo rebota adentro la luz del cielo, del farol y del sol a cuatro horas distintas, calculada siguiendo rayos. El visor solo mezcla esas cuentas. La luna hace el recorrido del sol y usa los mismos números.
- **Rayos en el aire.** `cueva_aire` es una grilla 3D con los mismos dos ratos para cada lugar de la gruta; con ella `updateCueva` arma otra grilla chica con cuánta luz hay entre tus ojos y cada lugar. Se rehace solo cuando te movés o cambia la hora.
- **Para que ande a 90 Hz** (`aligerar.py`): la roca lisa y pareja de luz queda con triángulos grandes, y los filos y bordes de sombra con los chicos. De 354 a 134 mil triángulos. La textura de la roca va comprimida para la placa (`tools/astc.py`).
- `tools/cueva/valle.c` hace el valle: lago, paredones, torres de piedra, cada pino y las montañas. Es una imagen de 168° con la forma, el color, la distancia y las horas de sol de cada punto. El agua refleja el valle de verdad.
- La pileta refleja la boca con el valle y la gruta (`cueva_espejo`), y las pantallas de la Mac en espejo exacto (`SCREEN_ECHO`). Es agua en 3D; la del lago está dibujada en la imagen del valle.
- Los shaders están en `cueva_glsl.h`. `vista.py` y `test_cueva.py` usan ese mismo archivo.
- El sol se pone sobre el lago a las 19:10. A las 12:05 entra por el techo y cae en la pileta. De noche se prenden las luciérnagas del techo.

## Volver a generarla

Desde la raíz del repositorio (unos 20 minutos con dos núcleos):

```bash
mkdir -p /tmp/cueva && python3 tools/cueva/roca.py /tmp/cueva
cc -O3 -march=native -ffast-math -o /tmp/cueva/gruta tools/cueva/cueva.c -lm -lpthread && /tmp/cueva/gruta /tmp/cueva   # con «b» al final: borrador
pip install meshoptimizer astc-encoder-py && python3 tools/cueva/aligerar.py /tmp/cueva   # cueva.cruda → cueva.malla
cc -O3 -march=native -ffast-math -o /tmp/cueva/valle tools/cueva/valle.c -lm -lpthread && /tmp/cueva/valle /tmp/cueva
cp /tmp/cueva/cueva.malla /tmp/cueva/cueva_* quest-app/app/src/main/assets/panos/
python3 tools/cueva/vista.py quest-app/app/src/main/assets/panos /tmp/cueva/vista 18.5 12.1,42,-12,95   # hora[,giro,inclinación,campo]
```

Los dos programas imprimen dónde quedaron el farol y las cascadas: esos números van en `cueva_glsl.h`.
