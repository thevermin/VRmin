# Tren al valle

Un coche salón de madera, con ventanales y techo de vidrio, que cruza un valle. Vas sentado en el medio, con tu mesa contra la ventana. Se puede poner a cualquier hora; llueve a media tarde (14:00 a 16:50) y después de la medianoche (0:40 a 2:50). Todo es original y se genera con código: no usa fotos, modelos ni marcas.

![Al atardecer](frente.jpg)

![Hacia la punta del coche](coche.jpg)

![El lago](lago.jpg)

![De noche](noche.jpg)

![Con lluvia](lluvia.jpg)

## Cómo está hecho

- **El coche** (`tools/tren/tren.c` y `vagon.h`): cinco módulos de 1,98 m, cada uno con su ventana y su vidrio en el techo. Sillones enfrentados, un sofá largo, el bar con su samovar, una biblioteca y el portaequipaje. Los muebles que se repiten entre lugares están en `tools/muebles.h`.
- **La luz** se hornea igual que en el [Estudio](../estudio/README.md) (`tools/horno.h`): tres mapas de 2048 y la sombra del sol al dibujar.
- **El paisaje** (`paisaje.c`): matorral y postes a 16 metros, tres filas de árboles a 46, 66 y 90 (y otras tres pintadas detrás de la última, cada vez más chicas y con más aire), el pueblo a 170 y las lomas a 480, sobre un suelo que el shader calcula punto por punto. Como cada tira está a su distancia de verdad, lo cercano corre y lo lejano casi no se mueve. La cordillera gira apenas. Las tiras traen dos versiones que se alternan (matorral o cerco, bosque o campo abierto, pueblo o granja), y durante un kilómetro de cada cuatro hay un lago que refleja las lomas. Más cerca que eso, los dos ojos notan que son láminas.
- **El recorrido** mide 15.360 metros y dura 12 minutos, a 77 km/h; después vuelve a empezar sin que se note, porque cada tira entra un número entero de veces.
- **La hora** (`TREN_LIGHT`, `updateTren`): al cambiar, rehace media tira por cuadro. Lo cercano se guarda además corrido a lo ancho, lo que se mueve en un cuadro; al frenar se vuelve nítido.
- **Frenar**: el botón de pausa del centro de control. Tarda seis segundos, y se callan las ruedas. Con «Movimiento reducido» queda parado.
- **Las gotas** son las del Estudio; con el tren andando corren casi de costado.
- **El coche no se mueve con respecto a vos**: solo se mecen las cortinas, despacio. Un piso que se hamaca marea.
- **La noche**: oscura de verdad. Apagar las lámparas no aclara lo de afuera.
- **Los asientos** (`TRAIN_SEATS`, en `limites.h`): diecisiete, todos los sillones y el sofá. Al apuntar cerca de uno aparecen los círculos, y con un clic pasás a ese; tus ventanas quedan como estaban.
- **Girar** (`turnPlace`): 45° con el joystick derecho o con el botón al lado del de espacios, en el centro de control. Gira el lugar; tus ventanas no. Vale para todos los espacios.
- **El límite** (`keepInside`): la cabeza no pasa las paredes ni los vidrios: queda contra el borde. Vale para todos los espacios.
- **La bocina**: cada casi cinco minutos, solo andando (`bocina_tren`, en `ambiente.h`).

Andando, los dos ojos se dibujan en todos los cuadros (`CalmRoom` no repite). Si uno quedara un cuadro atrás, lo de afuera estaría corrido 24 cm entre un ojo y el otro y se vería doble. Por eso cuesta más que el Estudio y arranca con la imagen más chica. Parado, vuelve a ahorrar.

La forma del coche está en `tren.c` (`XE`, `BW`, `ZC`, `HW`, `EAVE`, `TOP`, `IN_`) y en `tren_glsl.h` (`CAR`, `TILT`): si cambia una, cambia la otra y hay que volver a hornear.

## Volver a generarlo

Desde la raíz del repositorio. El horneado tarda cerca de media hora con dos núcleos:

```bash
mkdir -p /tmp/tren && pip install astc-encoder-py && for x in paisaje tren; do gcc -O3 -march=native -ffast-math -o /tmp/tren/$x-bin tools/tren/$x.c -lm -lpthread; done
/tmp/tren/paisaje-bin /tmp/tren && /tmp/tren/tren-bin /tmp/tren   # con «borrador» al final: un minuto y medio
python3 tools/tren/materia.py /tmp/tren quest-app/app/src/main/assets/panos
python3 tools/tren/vista.py quest-app/app/src/main/assets/panos /tmp/tren/vista 0,0,95 90,-6,100,.1,1,13   # giro,inclinación,campo[,vuelta,lámparas,hora]
```

Después, `tools/espacios/empaquetar.py` y anotar la versión nueva en `Panos.java`.
