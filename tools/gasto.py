#!/usr/bin/env python3
"""Consumo del visor por situación, según las líneas «Batería» de servidor.log.
Uso: python3 tools/gasto.py registro.log [otro.log]   (con dos, los compara: antes y después)"""
import re, sys
from collections import defaultdict

def leer(ruta):
    g = defaultdict(list)
    for l in open(ruta, errors='replace'):
        m = re.search(r'\[visor\] Batería: \d+ % · (-?[\d.]+) A · batería ([\d.]+) °C · ritmo OpenXR (\d+) Hz', l)
        if not m: continue
        if 'juego sí' in l: que = 'Juego'
        else:
            desk = int((re.search(r'escritorio (\d+) cuadros/s', l) or [0, 0])[1])
            que = 'OS, ' + ('Mac moviéndose' if desk > 20 else 'Mac casi quieta' if desk else 'sin imagen de la Mac')
            if 'passthrough sí' in l or not re.search(r'cámaras activas 0', l): que += ', con cámaras'
        g[que].append((abs(float(m[1])), float(m[2])))
    return g

def procesador(ruta):
    """Promedio de cada programa de la Mac en las líneas «Procesador» (100 % = un núcleo)"""
    suma, n = defaultdict(float), 0
    for l in open(ruta, errors='replace'):
        if '[mac] Procesador,' not in l: continue
        n += 1
        for nombre, v in re.findall(r' · (.+?) (\d+) %(?= ·|$)', l.strip()): suma[nombre] += int(v)
    return sorted(((v / n, k) for k, v in suma.items()), reverse=True)[:8]

def mitad(v): return sorted(v)[len(v) // 2]

def main(rutas):
    datos = [leer(r) for r in rutas]
    for que in sorted(set().union(*datos)):
        partes = []
        for d in datos:
            v = d.get(que)
            partes.append(f'{mitad([a for a, _ in v]):.2f} A · máx. {max(t for _, t in v):.0f} °C · {len(v)} muestras' if v else 'sin muestras')
        print(f'{que}: ' + '  →  '.join(partes))
    for r in rutas:
        mac = procesador(r)
        if mac: print(f'Procesador de la Mac ({r}): ' + ' · '.join(f'{k} {v:.0f} %' for v, k in mac))

if __name__ == '__main__':
    if not 2 <= len(sys.argv) <= 3: sys.exit(__doc__)
    main(sys.argv[1:])
