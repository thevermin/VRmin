# Pantalla principal de Mac en OpenXR

El escritorio de la sala usa una sola superficie de Android por resolución. El decodificador AVC entrega cada cuadro a la superficie de OpenXR. Una pantalla plana y otra curva usan el mismo recurso, y cada ojo puede recortar una región distinta. Los paneles de mensajes, el monitor secundario, las ventanas individuales y el video de juegos tienen ciclos de vida independientes.

En Quest, al cambiar de resolución o salir del estado visible, se frena y elimina el decodificador antes de destruir la superficie. Se renueva el cuadro clave al retomar la sesión. La interfaz espera el primer cuadro liberado antes de marcar el escritorio como visible. Si no se recibe salida al cabo de cuatro segundos, se vuelve a crear la superficie. Si el visor carece de la extensión, se muestra un aviso. No hay un segundo método de presentación del escritorio en VR.

## Protocolo

- El mensaje deskfx incluye brillo, contraste, saturación, nitidez, temperatura de color, intensidad de profundidad, solicitud de miniatura y modo 3D. Se envía al cambiar los valores y se renueva al conectar.
- El paquete 7 conserva el tamaño y los datos AVC. El bit 0 del byte de banderas representa cuadro clave. El bit 1 indica que Host generó dos vistas en paralelo. El visor identifica la disposición del cuadro presentado por la marca de tiempo del decodificador.
- El paquete 75 tiene 96 × 64 píxeles RGBA con la fila inferior primero. Sirve para reflejos, luces y barras negras. Solo se pide cuando hay un consumidor. No se guarda en disco. La tasa máxima es cinco por segundo para luz o reflejos.
- Las películas SBS y arriba/abajo usan las regiones originales. Para 3D generado, Host procesa el mapa de profundidad y envía dos vistas de media anchura en un único cuadro. Los ajustes neutros en 2D entregan el búfer original al codificador. Si Core Image falla durante un efecto, Host puede calcularlo en CPU. El destino del video sigue siendo la misma superficie OpenXR.
- Las esquinas del video AVC son opacas. Un marco de vidrio reutilizable cubre las cuatro puntas. Al agotarse el presupuesto de capas se prioriza el contenido del panel.

## Verificación

Ejecutar desde la raíz con las herramientas de desarrollo de macOS.

```bash
python3 -B tools/test_direct_host.py
python3 -B tools/test_direct_surface.py
python3 -B tools/test_layers.py
c++ -std=c++17 tools/test_desk_region.cpp -o /tmp/vrmin-region && /tmp/vrmin-region
```

Probar con Host y visor de la misma revisión. Verificar la primera imagen, orientación de texto y colores, interacción del puntero en las cuatro esquinas, el cambio entre formatos con el escritorio quieto, la vuelta al quitar y poner el visor, la ventana curva, Cine, filtros, el intercambio de ojos y el zoom. Comprobar que al entrar en un juego desaparece la captura de escritorio y al salir se solicita una imagen nueva. Revisar el registro de primer cuadro y los descartes. Las pruebas sintéticas no miden consumo ni garantizan que el compositor físico acepte las capas.
