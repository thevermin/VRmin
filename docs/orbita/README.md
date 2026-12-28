# Órbita

La cúpula de una estación frente a un planeta con anillos. Todo es original y se genera con código: no usa fotos, modelos ni marcas.

![De frente](frente.jpg)

![Adentro](adentro.jpg)

## Cómo está hecha

- **La cúpula** (`tools/orbita/orbita.c`): unas 5400 láminas curvas, 49 mil triángulos. El vidrio pasa a 2,5 m de donde te sentás (antes, a 3,7). Adentro hay una consola con dos pantallas, una huerta, un telescopio, un sillón, una puerta a un pasillo iluminado y cosas en el alféizar. Afuera, los paneles solares, un módulo con su cápsula acoplada y una antena.
- **La luz** (`horno.h`, con `tools/rayos.h`) se hornea con rayos y cuatro rebotes, en dos mapas de 2048: `orbita_sol` (el sol y lo que devuelve el planeta; en el alfa, si a ese punto le da el sol) y `orbita_cabina` (las lámparas; en el alfa, qué tan encerrado está). «Luces de cabina» mezcla el segundo.
- **El planeta** (`planeta.c`): sus nubes salen de arrastrar bandas de color con vientos y remolinos, no de una foto. Las lunas, los anillos, sus sombras y las estrellas se calculan al dibujar (`space` en `orbita_glsl.h`), con la nitidez de la pantalla. El planeta da la vuelta en 12 minutos; «Movimiento» lo pausa.
- **Materiales** (`materia.py`): pintura, metal cepillado, tela, piso de goma, lámina dorada y celdas solares.
- **Reflejos**: lo pulido y el vidrio reflejan un cubo con la estación misma (`updateSala`, en `sala.h`). Se rehace solo al llegar y al tocar las luces.

`SUN`, `PLAN`, `PR` y `SUNC` están en `horno.h` y en `orbita_glsl.h`: si cambia uno, cambia el otro y hay que volver a hornear.

## Volver a generarla

Desde la raíz del repositorio. El horneado tarda cerca de media hora con dos núcleos:

```bash
mkdir -p /tmp/orbita && pip install astc-encoder-py && for x in planeta orbita; do cc -O3 -march=native -ffast-math -o /tmp/orbita/$x-bin tools/orbita/$x.c -lm -lpthread; done
/tmp/orbita/planeta-bin /tmp/orbita && /tmp/orbita/orbita-bin /tmp/orbita   # con «borrador» al final: medio minuto
python3 tools/orbita/materia.py /tmp/orbita quest-app/app/src/main/assets/panos
python3 tools/orbita/vista.py quest-app/app/src/main/assets/panos /tmp/orbita/vista 0,0,95 180,-5,95   # giro,inclinación,campo[,vuelta,luces]
```

Después, `tools/espacios/empaquetar.py` y anotar la versión nueva en `Panos.java`.
