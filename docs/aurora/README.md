# Aurora · primer plano 3D

[Vista del lago](lake.jpg) · [Proa](bow.jpg) · [Farol](lantern.jpg) · [Isla al amanecer](islet.jpg)

Estas cuatro vistas usan las texturas, la geometría y los shaders de la aplicación en Mesa EGL. Se generaron con una cámara virtual a 1,56 m. El resultado en el visor depende del campo de visión, la escala de renderizado y la iluminación.

## Abrir en macOS

Desde la carpeta del proyecto, ejecutá `bash mac/aurora_lab.sh abrir`. Abre una copia de Aurora.blend en ~/VRminOS-Arte. La copia se conserva cuando actualizás el repositorio. Para ver la iluminación del estudio usá F12. Las cámaras A, B y C apuntan a la proa, al islote y al lago. Las texturas de estudio están empacadas en el archivo.

El lago de Blender y la imagen del entorno sirven para encuadrar. VRmin dibuja el agua, el cielo, la orilla distante, las montañas y la hora del día en el visor. En el archivo se pueden editar el bote y los islotes cercanos. La escena se creó con Blender 4.3.2.

## Exportar ediciones propias

Guardá la copia antes de ejecutar `bash mac/aurora_lab.sh exportar`. Ese paso opcional reemplaza el archivo aurora_boat.mesh del clon local. Para instalarlo hay que volver a generar el APK. Las dos texturas de estudio permanecen fuera del APK.

Los objetos de malla visibles para render usan sus transformaciones y modificadores evaluados. Reutilizá los materiales con propiedades kind y pigment. La propiedad reflect añade el reflejo del islote y studio_only excluye elementos de referencia. Las copas usan UV y tone. El agua queda 22 cm debajo del piso. Un metro equivale a una unidad. El límite del cargador es 100.000 vértices tras triangular y duplicar los reflejos.

## Regeneración del original

Desde la raíz, con Python, NumPy, Pillow, ModernGL y EGL en Linux. Estos comandos de desarrollo regeneran los originales versionados. Para editar a mano usá la copia de macOS.

```bash
python3 tools/blender/grain.py
python3 tools/blender/studio.py
blender -b --factory-startup -t 3 --python-exit-code 1 -P tools/blender/aurora.py
blender -b docs/aurora/Aurora.blend -t 3 --python-exit-code 1 -P tools/blender/export_aurora.py
python3 tools/test_aurora_boat.py --preview
```

La escena añade un dibujo por ojo. Los últimos 6.672 triángulos forman el reflejo de las islas y se omiten con ahorro o calor intenso. Si falla la carga de los archivos, Aurora conserva el bote analítico. En el Quest revisá la estabilidad del piso y las bancas, los bordes de los pinos al girar, la iluminación nocturna y la visibilidad de las ventanas al cerrar Inicio.

## Luz y profundidad en Lab

La franja de montañas conserva los detalles de la textura original de 6144 × 320. Durante la generación, la ladera visible de cada montaña aporta una distancia y dos pendientes. El archivo aurora_light.rgba contiene siete mapas de 2048 × 256. En la mitad inferior de cada mapa se guarda la iluminación de la roca en RGB y la distancia inversa en A. La mitad superior contiene la luz del cielo. Las horas son 00:00, 04:30, 06:07, 08:30, 12:00, 17:40 y 19:15. La última se funde con la primera al pasar por medianoche.

El atlas ocupa 14 MiB sin comprimir. El visor interpola dos muestras por dirección. El reflejo usa la altura del ojo invertida respecto del agua. La posición de la luna, las estrellas y el sol se evalúan por ojo. El cielo lejano animado tiene una caché de 2048 × 512 compartida por ambos ojos. Se actualiza como máximo diez veces por segundo cuando la hora está fija. Al arrastrar la hora, el cielo vuelve a evaluarse en cada cuadro hasta que termina el movimiento. El agua, la orilla y los reflejos mantienen el movimiento continuo.

Para regenerar la iluminación y las sombras de contacto en macOS desde la raíz del proyecto, con Blender instalado en Aplicaciones, ejecutá ambos comandos. El segundo trabaja con el archivo original del repositorio y reemplaza la malla binaria. Si estás editando una copia, indicá su ruta en lugar del original.

```bash
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup -t 3 --python-exit-code 1 -P tools/blender/aurora_light.py
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --disable-autoexec docs/aurora/Aurora.blend -t 4 --python-exit-code 1 -P tools/blender/export_aurora.py
```

El exportador traza 16 rayos cortos por posición y normal para sombrear las uniones del bote y las islas. Las tarjetas de follaje y los objetos de estudio quedan excluidos del cálculo de oclusión. Los atributos de material se conservan en el archivo editable.

## Nieve

Nieva un poco de 15 a 17 y de 22 a 24, con la hora del paisaje (`nieve.h`; empieza y termina en 20 minutos). Los copos se dibujan en `nieve_visor.h`, después del lago: 1600 puntos que calcula la placa, sin nada guardado. Con «Reducir movimiento» no nieva. Prueba e imágenes: `python3 tools/test_nieve.py <carpeta>`.
