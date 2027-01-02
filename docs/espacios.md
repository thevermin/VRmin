# Los espacios

Aurora, [Órbita](orbita/README.md), [Cueva del valle](cueva/README.md), [Siroco](siroco/README.md), [Ciudad de neón](ciudad/README.md), [Estudio con lluvia](estudio/README.md), [Tren al valle](tren/README.md) y los que escanees con [VRtice](VRtice.md).

## Cuáles vienen y cuáles se bajan

La app publicada trae Aurora. Cueva (25 MB), Siroco (14 MB), Ciudad (25 MB), Órbita (26 MB), el Estudio con lluvia (19 MB) y el Tren (20 MB) se bajan la primera vez que los elegís. La app de pruebas (`-PvrminLab=true`) los trae todos.

En Inicio → Espacios, «Eliminar espacios» marca los que se pueden sacar; siempre pregunta antes. Los de la app se pueden volver a poner. Los de VRtice se borran para siempre. Tu cuarto y Aurora no se eliminan.

`Panos.java` baja un .zip por espacio de la rama `espacios` del repositorio público, controla que sea el esperado (SHA-256) y lo deja en `files/panos`. `space_files.h` lee cada archivo de la app o de ahí.

## Antes de publicar

```bash
python3 tools/espacios/empaquetar.py ~/Desktop/espacios
```

Subir los seis .zip a la rama `espacios` del repositorio público. Si cambió algún archivo de un espacio, copiar la versión nueva a `Panos.java`: `tools/test_espacios.py` avisa si no coincide.

## Sonido

`tools/sonido/ambiente.py` hace los sonidos y `ambiente.h` dice de dónde sale cada uno.
