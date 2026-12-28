# Estudio con lluvia

Un altillo de madera con el frente vidriado, sobre un jardín, a cualquier hora. Llueve al mediodía (9:30 a 13:20) y a la noche (19:10 a 23:45); el resto del día está despejado y los vidrios, limpios. Está pensado para quedarse horas: cálido, tranquilo y liviano. Todo es original y se genera con código: no usa fotos, modelos ni marcas.

![De frente](frente.jpg)

![De día](dia.jpg)

![De noche](noche.jpg)

![La biblioteca](biblioteca.jpg)

![La salamandra](fondo.jpg)

## Cómo está hecho

- **El cuarto** (`tools/estudio/estudio.c` y `cuarto.h`): techo a dos aguas con dos ventanas, biblioteca con unos 700 libros, sillón de cuero, escritorio, salamandra, y un banco a lo largo del ventanal. El vidrio está a 2,4 m.
- **La luz** (`horno.h`) se hornea con rayos y cinco rebotes, en tres mapas de 2048: `estudio_cielo` (lo que entra por los vidrios), `estudio_lamparas` (en el alfa, qué tan encerrado está cada punto) y `estudio_rumbo` (de dónde viene la mayor parte: con eso se notan la veta, las costuras y los ladrillos). «Lámparas» prende y apaga el segundo.
- **La hora** (`ESTUDIO_LIGHT`): colores del cielo, del aire y del sol, y cuánto llueve, calculados una vez cuando cambia. `updateEstudio` rehace entonces la sombra del cuarto visto desde el sol (o la luna) y las capas del jardín, una por cuadro. Con la hora quieta no cuesta nada: se leen las mismas cuatro imágenes de siempre.
- **El sol** entra de verdad por los vidrios, con la sombra de los montantes, las plantas y las lámparas. `glazed` descarta el que no pasa por un vidrio.
- **El jardín** (`jardin.c`): cuatro capas a 6,5, 15 y 34 metros, más el fondo. Cada árbol son ramas y miles de hojas dibujadas una por una. El shader busca dónde corta la mirada a cada capa, así que al moverte lo cercano se corre sobre lo lejano, con profundidad de verdad.
- **Las gotas** (`water` en `estudio_glsl.h`): las quietas salen de una textura y las que corren se calculan. Sin lluvia, el shader ni las busca. Se frenan, juntan agua, siguen y dejan un camino limpio. Lo que se ve detrás se dobla con ellas.
- **Materiales** (`materia.py`): revoque, metal, tela, madera, cuero, lana y ladrillo. Las tablas, los lomos de los libros, la guarda de la alfombra y los cuadros los dibuja el shader encima.
- **El fuego** se calcula al dibujar; la luz que da está en el mapa de las lámparas y no parpadea.

Comparte con [Órbita](../orbita/README.md) las formas y los rayos (`tools/laminas.h`, `tools/rayos.h`) y todo lo que lo dibuja en el visor (`sala.h`).

La forma del cuarto está en `estudio.c` (`HW`, `FZ`, `BZ`, `EAVE`, `TOP`) y en `estudio_glsl.h` (`ROOM`, `ROOF`): si cambia una, cambia la otra y hay que volver a hornear.

## Volver a generarlo

Desde la raíz del repositorio. El horneado tarda cerca de media hora con dos núcleos:

```bash
mkdir -p /tmp/estudio && pip install astc-encoder-py && for x in jardin estudio; do cc -O3 -march=native -ffast-math -o /tmp/estudio/$x-bin tools/estudio/$x.c -lm -lpthread; done
/tmp/estudio/jardin-bin /tmp/estudio && /tmp/estudio/estudio-bin /tmp/estudio   # con «borrador» al final: un minuto y medio
python3 tools/estudio/materia.py /tmp/estudio quest-app/app/src/main/assets/panos
python3 tools/estudio/vista.py quest-app/app/src/main/assets/panos /tmp/estudio/vista 0,0,95 180,-5,95   # giro,inclinación,campo[,vuelta,lámparas]
```

Después, `tools/espacios/empaquetar.py` y anotar la versión nueva en `Panos.java`.
