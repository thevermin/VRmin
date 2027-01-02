#!/usr/bin/env python3
# Un juego plano en la tienda de Steam pero con un mod de VR instalado es de VR en los dos lados: para abrirlo (es_vr) y
# para el cartel del visor (scanGames, que lee el mismo archivo)
import importlib.util, os, sys
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
spec = importlib.util.spec_from_file_location('v', 'mac/app/recursos/vrjuegos.py'); v = importlib.util.module_from_spec(spec); spec.loader.exec_module(v)
casos = [({'vr': False, 'apis': ['openxr']}, True), ({'vr': True, 'apis': []}, True), ({'vr': False, 'apis': []}, False), ({'vr': None, 'apis': ['openvr']}, True)]
s = open('mac/renderer/main.swift').read()
regla = 'vr = (o["vr"] as? Bool) == true || !((o["apis"] as? [Any]) ?? [1]).isEmpty'
mal = [d for d, e in casos if v.es_vr(d) != e] + ([] if s.count(regla) == 1 else ['el visor no usa la misma regla'])
print('MAL', mal) if mal else print('bien: los dos dicen lo mismo')
sys.exit(bool(mal))
