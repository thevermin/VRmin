# La imagen suave

Cómo se ven todos los espacios: siempre prendida, al 20 % (se probó entera en el visor y era demasiado). Está en `soft_look.h` y en los shaders, con la constante `suave`.

## De dónde sale

Se midieron capturas de los espacios nuevos de Meta (los que reemplazaron a los antiguos en la v81, de octubre de 2025: Horizon Central, Midnight, Valley y Oceanarium; el paisaje de nubes y el cine «Theater», vistos en noviembre de 2026) contra los nuestros, a 480 píxeles de ancho. *Detalle*: cuánto cambia el brillo de un píxel al de al lado.

| | Detalle | Lo más oscuro (1 %) | Lo más claro (99 %) | Color |
|---|---|---|---|---|
| Meta, de día | 0,004 a 0,017 | 0,09 a 0,37 | 0,77 a 0,90 | 0,16 a 0,90 |
| Meta, de noche y el cine | 0,003 a 0,006 | 0 a 0,03 | 0,17 a 0,87 | 0,67 a 0,79 |
| Tren, Estudio, Órbita, Ciudad | 0,020 a 0,035 | 0,04 a 0,06 | 0,86 a 0,91 | 0,17 a 0,50 |
| Cueva | 0,018 | 0,20 | 0,88 | 0,51 |
| Siroco, Aurora | 0,005 y 0,012 | 0,20 a 0,23 | 0,87 a 0,89 | 0,43 a 0,53 |

Son capturas de video y de pantalla, comprimidas: sirven para comparar, no como medida exacta.

- **En común**: poco detalle chico, el aire que se come lo lejano, la sombra clara de día y la luz que casi no llega al blanco.
- **No en común**: el color (va de casi gris a muy saturado) y la sombra fría (afuera toma el color del cielo; adentro es cálida). Por eso acá no hay ningún filtro de color.
- **Lo que no se copia con esto**: la luz horneada ya la tenemos; sus modelos y texturas están más trabajados.

## Qué hace

Los números son con `suave` en 1; con 0,2, un quinto.

| | Aire | Texturas | Sombra y luz |
|---|---|---|---|
| Cueva | más del doble, con la luz del sol | la roca y el valle | sí |
| Ciudad | 60 % más | fachadas y terraza | sí |
| Siroco | 45 % más | — | sí |
| Tren, Estudio | más en cada tira y capa | materiales y paisaje | sí |
| Órbita | — | materiales | sí |
| Aurora | — | — | sí |

**Cuánto cuesta**: en el visor no se notó diferencia (1/1: Tren 5,0 ms por cuadro con la imagen suave entera y 4,3 sin ella, con variaciones de 2 ms en los dos casos; Cueva 2,9 y 2,9; Órbita 3,1 y 3,6). Ahora es una constante, y la Cueva ya no lee cuatro veces de más el valle. Para comparar sin visor: `SUAVE=0 python3 tools/tren/vista.py …` (o 1).
