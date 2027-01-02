#!/usr/bin/env python3
"""Arma los espacios que se bajan aparte (la app publicada no los trae; la de Lab sí).

  python3 tools/espacios/empaquetar.py CARPETA

Deja un .zip por espacio en CARPETA. Van a la rama «espacios» del repositorio público, y las líneas que imprime, en Panos.java
(tools/test_espacios.py avisa si no coinciden). El nombre lleva la versión: una app vieja sigue encontrando el suyo.
"""
import hashlib,sys,zipfile
from pathlib import Path
ASSETS=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/assets/panos'
SPACES={'cueva':('cueva',),'siroco':('siroco.','siroco_cerca','siroco_horizonte','siroco_lejos'),'ciudad':('ciudad',),'orbita':('orbita',),'estudio':('estudio',),'tren':('tren',)}   # (siroco_arena la usan tres: viene en la app)
def files(space): return sorted(f for f in ASSETS.iterdir() if f.name.startswith(SPACES[space]))
def digest(space):   # nombre, tamaño y contenido de cada uno, en orden
    h=hashlib.sha256()
    for f in files(space): h.update(f'{f.name}\n{f.stat().st_size}\n'.encode()); h.update(f.read_bytes())
    return h.hexdigest()
if __name__=='__main__':
    out=Path(sys.argv[1]); out.mkdir(parents=True,exist_ok=True)
    for space in SPACES:
        d=digest(space); z=out/f'{space}-{d[:8]}.zip'
        with zipfile.ZipFile(z,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as f:
            for x in files(space): f.write(x,x.name)
        print(f'{space}: {round(z.stat().st_size/1e6)} MB · "{d}"')
