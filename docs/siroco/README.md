# Siroco

Un mar de dunas entre monolitos de arenisca. Todo es original y se genera con código: no usa fotos ni modelos de terceros. La referencia son desiertos reales (Wadi Rum, el Rub al-Jali).

## Cómo está hecho

- `tools/siroco/terreno.c` esculpe el terreno: tres familias de dunas (barlovento suave, cresta filosa, sotavento en su ángulo de reposo), la gran cresta que sale de tu lado y los monolitos.
- **Sombras a cualquier hora.** Para cada punto se guarda *desde qué hora y hasta qué hora* le da el sol. El visor compara esos dos números con la hora: las sombras avanzan de forma continua y no cuestan nada. La luna hace el mismo recorrido, así que sus sombras también son correctas.
- Hasta 260 m es una malla (solo alturas: el resto sale del número de vértice). Más lejos, una imagen de 360° con la forma, el material y la distancia de cada punto, que se ilumina con las mismas cuentas. El borde contra el cielo va aparte y se dibuja a la resolución del visor.
- `tools/siroco/rocas.py` modela la repisa donde estás, las rocas cercanas y el farol. `texturas.py`, las ondas de la arena, las nubes y el grano.
- Los shaders están en `siroco_glsl.h`. `vista.py` y `test_siroco.py` usan ese mismo archivo.
- El sol se pone al frente a las 19:10. La luna se ve hasta la 1:10; después quedan las estrellas y la Vía Láctea.

## Volver a generarlo

Desde la raíz del repositorio (unos 15 minutos con dos núcleos):

```bash
mkdir -p /tmp/siroco
python3 tools/siroco/texturas.py /tmp/siroco && python3 tools/siroco/rocas.py /tmp/siroco
cc -O3 -march=native -ffast-math -o /tmp/siroco/terreno tools/siroco/terreno.c -lm -lpthread && /tmp/siroco/terreno /tmp/siroco
cp /tmp/siroco/siroco* quest-app/app/src/main/assets/panos/
python3 tools/siroco/vista.py quest-app/app/src/main/assets/panos /tmp/siroco/vista 18.4 12 23,0,8   # hora[,giro,inclinación,campo]
```
