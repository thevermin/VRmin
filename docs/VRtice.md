# VRtice · experimental

Escanea un lugar de un juego de RV y lo convierte en un espacio en 3D: al mover la cabeza ves los costados de las cosas y lo que tapaban.

En el juego, mantené el botón de menú izquierdo y elegí VRtice. Usá una escena que tengas permiso de capturar. Desactivá Centinela, realidad mixta y generación de cuadros.

1. Quedate en un punto con espacio libre y mirá al frente. Elegí iniciar ahora o en 8 segundos. Lo mejor es que el juego esté quieto pero siga dejando mirar alrededor. Si ves su menú o indicadores, también pueden aparecer en el resultado.
2. Aparecen 38 puntos ámbar alrededor. Llevá el aro a cada uno y quedate quieto un tercio de segundo: suena y el punto se va. Nada de eso sale en la captura.
3. Después el cartel te pide correr la cabeza unos 28 cm: a la derecha, a la izquierda y adelante. En cada lugar hay 16 puntos. Movete vos, sin usar los sticks.
4. Volvé a abrir el menú para pausar, revisar o guardar. Se puede guardar desde la primera foto; con los cuatro lugares es cuando se ve lo que estaba tapado. Guardá antes de salir del juego.
5. Al guardar arma el lugar en 3D. Puede tardar un par de minutos; el menú muestra cuánto lleva.
6. Abrí Espacios y elegilo. Para borrarlo cambiá primero a otro espacio y entrá en Ajustes → Juegos.

## Cómo funciona

- Cada foto se guarda con el lugar exacto del ojo que la sacó (`vrtice.h`). Al girar la cabeza los ojos se corren hasta 10 cm: pegar las fotos como si salieran del mismo punto era lo que hacía los cortes.
- `vrtice_scene.h` prueba 128 distancias para cada punto y se queda con la que hace coincidir las fotos de los distintos lugares. Lo que otro lugar atraviesa con la vista se descarta. Con eso arma una malla: la del centro, y pedazos de las otras para lo que estaba tapado.
- Al continuar después de una pausa pide otra vez la foto del frente. Si el juego se movió, avisa: las dos tandas no encajarían.
- `tools/vrtice_prueba.cpp` y `tools/vrtice_vista.py` hacen todo el recorrido sin el visor, en una calle inventada, y lo comparan con lo que se vería de verdad.

## Alcance

- Funciona hasta unos 45 cm del centro. No es para caminar.
- Lo que se mueve (agua, gente, humo), los reflejos y lo muy cercano pueden dejar bordes sucios.
- Necesita 700 MB libres mientras escanea; las fotos se borran solas. Cada espacio guardado ocupa unos 90 MB, privados y sin copia de seguridad. Hay lugar para tres.
- Los guardados con versiones anteriores se siguen viendo como eran, con el efecto viejo. Para tenerlos en 3D hay que escanearlos de nuevo.
