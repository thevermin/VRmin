#!/usr/bin/env python3
"""Revisa que se pueda bajar cada pieza del motor (las NOMBRE_URL de instalar_motor.sh).
   revisar_enlaces.py instalar_motor.sh…   (el primero es el actual; los demás, los de versiones ya publicadas)
Falla si en el actual hay algún enlace caído (aunque quede otro: es el momento de arreglarlo) o si a una versión
publicada le falta una pieza entera (ahí ya nadie nuevo puede instalar el motor)."""
import re, sys, time, urllib.error, urllib.request


def piezas(texto):
    v = {k: x for k, x in re.findall(r'^([A-Z_]+)="([^"\n]*)"', texto, re.M)}
    def poner(x):
        for _ in range(3):
            x = re.sub(r"\$\{?([A-Z_]+)\}?", lambda m: v.get(m.group(1), m.group(0)), x)
        return x
    return {k[:-4]: poner(x).split() for k, x in v.items() if k.endswith("_URL")}


def estado(url):
    for i in range(3):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"Range": "bytes=0-0", "User-Agent": "VRmin"}), timeout=30) as r:
                return r.status
        except urllib.error.HTTPError as e:
            if e.code < 500 and e.code != 429:
                return e.code
            r = e.code
        except OSError as e:
            r = str(e)
        time.sleep(5 * (i + 1))
    return r


def revisar(archivos, estado=estado):
    vistos, mal = {}, []
    for n, (nombre, texto) in enumerate(archivos):
        ps = piezas(texto)
        if not ps:
            mal.append("%s: no encontré ningún enlace" % nombre)
        for pieza, urls in ps.items():
            for u in urls:
                if u not in vistos:
                    vistos[u] = estado(u)
                print("%s %s %s %s" % ("bien" if vistos[u] in (200, 206) else "MAL ", nombre, vistos[u], u))
            caidos = [u for u in urls if vistos[u] not in (200, 206)]
            if len(caidos) == len(urls):
                mal.append("%s: %s no se puede bajar de ningún lado" % (nombre, pieza))
            elif caidos and n == 0:
                mal.append("%s: %s perdió un enlace (queda otro): %s" % (nombre, pieza, " ".join(caidos)))
    return mal


if __name__ == "__main__":
    mal = revisar([(a, open(a, encoding="utf-8").read()) for a in sys.argv[1:]])
    for m in mal:
        print("::error::" + m)
    sys.exit(bool(mal))
