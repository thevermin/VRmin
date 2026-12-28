# Ciudad de neón

Una terraza a 210 m sobre una avenida del futuro. Todo es original y se genera con código: no usa fotos, modelos ni marcas. Las nubes son las mismas de Siroco (`siroco_arena`).

## Cómo está hecha

- `tools/ciudad/ciudad.c` levanta la ciudad y la terraza con unas 100 mil cajas (cornisas, balcones, caños, equipos de aire). Desde nueve lugares de la terraza mira qué caras se ven y borra el resto: de 300 mil quedan unas 18 mil. Lo que tapa otro edificio no llega al visor.
- **Luz a cualquier hora** (`horno.h`). Para cada punto se guarda de qué hora a qué hora le da el sol, cuánto cielo ve y qué carteles lo alumbran, con su color. El visor mezcla esas cuentas.
- Las ventanas (muebles, persianas, cuántas quedan prendidas según la hora), las pantallas, el tránsito, los autos voladores y el koi se calculan al dibujar, sin archivos. Todo cierra un ciclo de 96 segundos.
- **Reflejos.** El piso mojado, la baranda y los vidrios reflejan un cubo con la ciudad misma, que se rehace de a una cara (`updateCiudad`). Las pantallas de la Mac se reflejan aparte, exactas, como en Aurora y la Cueva (`SCREEN_ECHO`).
- **Materiales** (`materia.py`): hormigón, chapa, madera, piedra y tela, cada uno con relieve, aspereza y tono. El brillo sale de la aspereza y del metal, y el ambiente que reflejan es la ciudad misma. Los cantos se redondean en el shader.
- **Las tiras de luz** se reflejan como tubos en el lugar exacto (`TUBE_A`).
- **Sin pasadas extra**, que en el visor son caras: el resplandor sale de las copias chicas del cubo (`bloom`), y el color de cine se aplica al dibujar. Tampoco MSAA: costaba cuadros. No lleva desenfoque de movimiento ni TAA: en VR marean o dejan fantasmas.
- La terraza y la ciudad usan shaders separados (`NEAR_PASS`), con cuentas de 16 bits (`mediump`) donde alcanza: la placa del visor hace el doble por vez. Mesa también las hace de 16 bits, así que `vista.py` muestra el resultado real.
- **Autos**: cinco modelos 3D (`autos.py`: sedán, deportivo, furgón, taxi y colectivo). `traffic` los ubica una vez por cuadro. A más de 260 m son siluetas.
- `carteles.py` dibuja los carteles.
- El sol se pone al fondo de la avenida a las 19:10. De entrada son las 20:35, con todo prendido.

## Volver a generarla

Desde la raíz del repositorio:

```bash
mkdir -p /tmp/ciudad && pip install astc-encoder-py && python3 tools/ciudad/carteles.py /tmp/ciudad && python3 tools/ciudad/materia.py /tmp/ciudad && python3 tools/ciudad/autos.py /tmp/ciudad
cc -O3 -march=native -ffast-math -o /tmp/ciudad/horno tools/ciudad/ciudad.c -lm -lpthread && /tmp/ciudad/horno /tmp/ciudad   # con «b» al final: borrador
cp /tmp/ciudad/ciudad.malla /tmp/ciudad/ciudad_* quest-app/app/src/main/assets/panos/
python3 tools/ciudad/vista.py quest-app/app/src/main/assets/panos /tmp/ciudad/vista 20.6 18.9,0,4,95   # hora[,giro,inclinación,campo]
```
