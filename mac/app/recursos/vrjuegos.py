#!/usr/bin/env python3
"""
VRmin Host · juegos VR: detección, perfiles y elección del runtime de cada juego.

Cada juego de PC VR habla con el visor a través de una "API" de VR. Las que existen:
  - OpenXR   : la estándar. Va directo a nuestro runtime (C:\\questvrbridge\\questvrbridge_openxr.dll).
  - OpenVR   : la de SteamVR. La traduce OpenComposite a OpenXR (sin SteamVR real y sin tocar el juego).
  - SteamVR  : el SteamVR real de Valve con el driver de VRmin (mac/steamvr; experimental).
  - Oculus   : el SDK de Oculus (LibOVR). Haría falta ReVive (todavía no está incluido).
  - Sin VR   : abrir el juego en una pantalla plana (útil para probar o para juegos con modo plano).

Este script decide qué usar en cada juego combinando, en este orden:
  1. lo que elegiste vos para ese juego      ($DATOS/perfiles/<appid>.json)
  2. lo conocido de ese juego                (perfiles.json, viene con la app)
  3. lo que se detecta mirando sus archivos  ($DATOS/perfiles/detectado/<appid>.json, en caché)

Uso:
  vrjuegos.py detectar APPID           detecta y muestra (JSON)
  vrjuegos.py resolver APPID           variables para bash (las usa jugar.sh)
  vrjuegos.py poner APPID CLAVE VALOR  guarda una elección (runtime, lanzar, estado, nota, args, exe, diagnostico, vulkan)
  vrjuegos.py listar                   todos los juegos con su detección y perfil (JSON, lo usa la app)
  vrjuegos.py intento APPID RUNTIME    se abrió con ese runtime (todavía sin imagen)
  vrjuegos.py exito APPID              el juego mandó imagen: ese runtime anda
  vrjuegos.py agregar RUTA_EXE [NOMBRE] agrega un juego de fuera de Steam (muestra su id, «p-…»)
  vrjuegos.py quitar ID                saca de la lista un juego de fuera de Steam (sus archivos quedan)

Funciona con el python3 que trae macOS (3.9): sin sintaxis nueva.
"""
from pathlib import Path
import functools
import json
import os
import platform
import re
import shlex
import struct
import sys
import time
import urllib.request

RES = os.path.dirname(os.path.abspath(__file__))
DATOS = os.environ.get("QVB_DATA") or os.path.expanduser("~/Library/Application Support/QuestVRBridge")
PREFIJO = os.path.join(DATOS, "prefijo")
C = os.path.join(PREFIJO, "drive_c")
STEAMAPPS = os.path.join(C, "Program Files (x86)", "Steam", "steamapps")
PERFILES = os.path.join(DATOS, "perfiles")
PROPIOS = os.path.join(DATOS, "juegos_propios.json")   # juegos de fuera de Steam: [{id, nombre, exe (ruta en la Mac)}]
DETECTADO = os.path.join(PERFILES, "detectado")

RUNTIMES = ["auto", "openxr", "openvr", "steamvr", "oculus", "plano"]
NOMBRES = {
    "auto": "Automático",
    "openxr": "OpenXR",
    "openvr": "OpenVR (OpenComposite)",
    "steamvr": "SteamVR real",
    "oculus": "Oculus (ReVive)",
    "plano": "Sin VR",
}
# Idioma de los mensajes: inglés (por defecto) o español; lo pasa VRmin Host en VRMIN_LANG
IDIOMA = "es" if os.environ.get("VRMIN_LANG") == "es" else "en"
EN = {
    "VRChat necesita Steam y Easy Anti-Cheat. El motor Wine de VRmin todavía no tiene compatibilidad confirmada.": "VRChat requires Steam and Easy Anti-Cheat. Compatibility with VRmin's Wine engine is unconfirmed.",
    "No es un .exe ni un .bat: %s": "That isn't an .exe or a .bat: %s",
    "Automático": "Automatic",
    "OpenVR (OpenComposite)": "OpenVR (OpenComposite)",
    "SteamVR real": "Real SteamVR",
    "Sin VR": "No VR",
    "Puede usar %s y nuestro runtime OpenXR solo tiene DirectX 11: si no arranca, probá OpenVR o el argumento %s":
        "It may use %s and our OpenXR runtime only supports DirectX 11: if it doesn't start, try OpenVR or the %s argument",
    "Solo trae el SDK de Oculus: necesita ReVive (todavía no está incluido)":
        "It only ships the Oculus SDK: it needs ReVive (not included yet)",
    "OVRPlugin de Unity a veces también habla OpenXR: vale la pena probar «OpenXR»":
        "Unity's OVRPlugin sometimes speaks OpenXR too: worth trying “OpenXR”",
    "No encontré archivos de VR conocidos: puede estar dentro del motor. Se prueba con OpenVR primero":
        "No known VR files found: it may be built into the engine. Trying OpenVR first",
    "Oculus (ReVive) todavía no está incluido: se usa OpenVR": "Oculus (ReVive) isn't included yet: using OpenVR",
    "el driver de VRmin para SteamVR": "the VRmin driver for SteamVR",
    "SteamVR (instalalo desde Steam) y el driver de VRmin": "SteamVR (install it from Steam) and the VRmin driver",
    "SteamVR real: falta %s. Se usa OpenVR": "Real SteamVR: missing %s. Using OpenVR",
    "SteamVR real todavía no anda con juegos que usan Vulkan: se usa %s": "Real SteamVR doesn't work with Vulkan games yet: using %s",
    "Falta OpenComposite: reinstalá el motor desde la app": "OpenComposite is missing: reinstall the engine from the app",
    "El juego %s no está instalado en el Steam de VRmin\n": "Game %s isn't installed in VRmin's Steam\n",
    "APIs: %s · motor: %s%s": "APIs: %s · engine: %s%s",
    "ninguna conocida": "none known",
    " · gráficos: ": " · graphics: ",
    "otro": "other",
    "Controles de Touch para OpenComposite: el grip agarra (%d botones arreglados)":
        "Touch controls for OpenComposite: the grip grabs (%d buttons fixed)",
    "La vez anterior no arrancó con %s: ahora pruebo %s": "Last time it didn't start with %s: now trying %s",
    "The Lab: Robot Repair y otras salas se hicieron para los controles de Vive (SteamVR real los adapta a los del Quest)":
        "The Lab: Robot Repair and other rooms were made for Vive controllers (real SteamVR adapts them to the Quest's)",
    "DOOM VFR se hizo para los controles de Vive (SteamVR real los adapta a los del Quest)":
        "DOOM VFR was made for Vive controllers (real SteamVR adapts them to the Quest's)",
    "Hecho para otros controles (Vive o Index): anda mejor con SteamVR real, que los adapta a los del Quest":
        "Made for other controllers (Vive or Index): works better with real SteamVR, which adapts them to the Quest's",
    "KosmicKrisp necesita macOS 26 o más nuevo: se usa MoltenVK": "KosmicKrisp needs macOS 26 or newer: using MoltenVK",
    "KosmicKrisp no está instalado: se usa MoltenVK": "KosmicKrisp isn't installed: using MoltenVK",
    "KosmicKrisp solo anda con el juego abierto directo: se usa MoltenVK": "KosmicKrisp only works with the game opened directly: using MoltenVK",
    "Este juego se hizo para otros controles: anda mejor con SteamVR real (instalalo desde Steam, en Herramientas)":
        "This game was made for other controllers: it works better with real SteamVR (install it from Steam, under Tools)",
    "Gráficos: se pide DirectX 11 (%s), lo único que entiende nuestro runtime": "Graphics: asking for DirectX 11 (%s), the only one our runtime understands",
    "Se abre directo (sin el lanzador hlvr.bat) con Vulkan y algunos efectos bajados para que ande fluido":
        "Opens directly (without the hlvr.bat launcher) with Vulkan and a few effects lowered so it runs smoothly",
}


def T(es):
    """Texto en el idioma elegido (el código está en español)."""
    return es if IDIOMA == "es" else EN.get(es, es)


ESTADOS = ["sin probar", "funciona", "con problemas", "no funciona"]
NO_JUEGOS = {"228980", "250820", "1070560", "1391110", "1628350"}   # redistribuibles, SteamVR, Proton…

# Archivos que delatan qué usa un juego (en minúsculas)
SENALES = {
    "openxr": {"openxr_loader.dll", "unityopenxr.dll", "awvr_readme.md", "uninstall_alanwakevr.exe",
               "titanfall2vrlauncher.exe"},
    "openvr": {"openvr_api.dll", "xrsdkopenvr.dll"},
    "oculus": {"ovrplugin.dll", "libovrrt64_1.dll", "libovrrt32_1.dll", "oculusxrplugin.dll"},
}
# Mods de VR para juegos planos (dejan estos archivos en la carpeta del juego): al instalarlos, el juego pasa a ser de VR
MODS_VR = {"awvr_readme.md": "openxr", "uninstall_alanwakevr.exe": "openxr",   # Alan Wake VR (fholger)
           "titanfall2vrlauncher.exe": "openxr"}   # Titanfall 2 VR (CircuitLord)
# (versión de lo que guarda la detección: al cambiar, los juegos se vuelven a detectar)
DETECCION_V = 3
EXE_DESCARTAR = re.compile(r"(crash|unins|setup|redist|vc_?redist|dxsetup|prereq|launcher_helper|easyanticheat|be?service|cefprocess|ue4prereq|ue5prereq)", re.I)


# ---------------------------------------------------------------- utilidades
def leer_json(ruta, defecto):
    try:
        with open(ruta, encoding="utf-8") as f:
            return json.load(f)
    except Exception:
        return defecto


def guardar_json(ruta, datos):
    os.makedirs(os.path.dirname(ruta), exist_ok=True)
    tmp = ruta + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(datos, f, ensure_ascii=False, indent=2)
    os.replace(tmp, ruta)


def leer_acf(ruta):
    """appmanifest_*.acf de Steam: devuelve las claves de primer nivel del juego."""
    d = {}
    try:
        with open(ruta, encoding="utf-8", errors="replace") as f:
            for linea in f:
                m = re.match(r'^\s*"(\w+)"\s+"([^"]*)"', linea)
                if m and m.group(1) not in d:
                    d[m.group(1)] = m.group(2)
    except Exception:
        pass
    return d


def ruta_mac(win):
    """Una ruta de Windows del prefijo en la Mac: C: es drive_c, y cada letra lo que dice dosdevices (Z: es «/»)"""
    if len(win) < 2 or win[1] != ":":
        return None
    raiz = os.path.realpath(os.path.join(PREFIJO, "dosdevices", win[0].lower() + ":"))
    resto = [x for x in win[2:].split("\\") if x]
    return os.path.join(raiz, *resto)


def ruta_windows(mac):
    """Al revés: la del prefijo con C:, cualquier otra con Z: (toda la Mac)"""
    mac = os.path.realpath(mac)
    c = os.path.realpath(C)
    if mac == c or mac.startswith(c + os.sep):
        return "C:\\" + os.path.relpath(mac, c).replace(os.sep, "\\").lstrip(".")
    return "Z:" + mac.replace(os.sep, "\\")


def bibliotecas():
    """Las carpetas «steamapps» de las bibliotecas de Steam: la de VRmin primero y las que se agregaron
    (steamapps/libraryfolders.vdf). Solo las que existen."""
    out = [STEAMAPPS]
    try:
        with open(os.path.join(STEAMAPPS, "libraryfolders.vdf"), encoding="utf-8", errors="replace") as f:
            texto = f.read()
    except Exception:
        texto = ""
    for m in re.finditer(r'"path"\s+"([^"]+)"', texto):
        mac = ruta_mac(m.group(1).replace("\\\\", "\\"))
        if not mac:
            continue
        sa = os.path.join(mac, "steamapps")
        if os.path.isdir(sa) and all(os.path.realpath(sa).lower() != os.path.realpath(x).lower() for x in out):
            out.append(sa)
    return out


def leer_vdf(b, i, claves):
    """Un bloque de VDF binario desde la posición i (claves: sus nombres, si están aparte): (diccionario, dónde termina)"""
    def texto(i):
        j = b.index(b"\0", i)
        return b[i:j].decode("utf-8", "replace"), j + 1
    d = {}
    while b[i] != 8:
        tipo, i = b[i], i + 1
        if claves is not None:
            k, i = claves[struct.unpack_from("<I", b, i)[0]].decode("utf-8", "replace"), i + 4
        else:
            k, i = texto(i)
        if tipo == 0:
            v, i = leer_vdf(b, i, claves)
        elif tipo == 1:
            v, i = texto(i)
        elif tipo == 2:
            v, i = str(struct.unpack_from("<i", b, i)[0]), i + 4
        elif tipo in (7, 10):
            v, i = str(struct.unpack_from("<q", b, i)[0]), i + 8
        else:
            raise ValueError("VDF: tipo %d" % tipo)
        d[k.lower()] = v
    return d, i + 1


@functools.lru_cache(maxsize=None)
def catalogo_steam(carpeta):
    """Las partes del catálogo de Steam (se leen una sola vez: la biblioteca pregunta por todos los juegos)"""
    partes = []
    for n in sorted(os.listdir(carpeta)) if os.path.isdir(carpeta) else []:
        try:
            with open(os.path.join(carpeta, n), "rb") as f:
                b = f.read()
        except OSError:
            continue
        if b[:4] == b"\x2aDV\x07":
            partes.append(b)
    return partes


def ficha_steam(appid):
    """Lo que Steam sabe de un juego (el catálogo que guarda en appcache), o {}. Desde fines de 2026 está repartido en
    appinfo/appinfo_00…ff.vdf; antes era un solo appinfo.vdf."""
    cache = os.path.join(os.path.dirname(STEAMAPPS), "appcache")
    for b in catalogo_steam(os.path.join(cache, "appinfo")):
        try:
            # Encabezado: marca, universo, parte, partes, juegos, largo de la tabla, cuántas claves, su largo, largo de las
            # fichas y 8 bytes de control. La tabla: 80 bytes por juego (número, posición y largo de su ficha…). Cada
            # ficha empieza con 20 bytes de control
            juegos, tabla, _, nombres = struct.unpack_from("<4I", b, 16)
            for k in range(juegos):
                app, donde = struct.unpack_from("<2I", b, 44 + k * (tabla // juegos))
                if str(app) == appid:
                    base = 44 + tabla
                    d = leer_vdf(b, base + nombres + donde + 20, b[base:base + nombres].split(b"\0"))[0]
                    return d.get("appinfo", d)
        except Exception:
            continue
    try:
        with open(os.path.join(cache, "appinfo.vdf"), "rb") as f:
            b = f.read()
        version = b[0]
        if b[1:4] != b"DV\x07" or version not in (0x27, 0x28, 0x29):
            return {}
        claves, i = None, 8
        if version == 0x29:   # (desde 2024 los nombres de las claves están aparte, al final)
            i = 16
            p = struct.unpack_from("<q", b, 8)[0]
            claves = b[p + 4:].split(b"\0", struct.unpack_from("<I", b, p)[0])
        while True:
            app, largo = struct.unpack_from("<II", b, i)
            if app == 0:
                return {}
            if str(app) == appid:
                return leer_vdf(b, i + (48 if version == 0x27 else 68), claves)[0].get("appinfo", {})
            i += 8 + largo
    except Exception:
        return {}


def lanzamiento_steam(juego, plano=False):
    """Qué ejecutable abre Steam para este juego y con qué argumentos: (exe, [argumentos]), o None si no se sabe.
    Al abrir un juego directo hay que pasarle lo mismo que le pasa Steam: Half-Life: Alyx sin «-vr +map startup» arranca
    sin mapa y queda en la consola de Valve."""
    if juego.get("propio"):
        return None
    mejor = None
    for n, l in sorted(((n, l) for n, l in ficha_steam(juego["id"]).get("config", {}).get("launch", {}).items() if isinstance(l, dict)),
                       key=lambda x: int(x[0]) if x[0].isdigit() else 999):
        c = l.get("config") if isinstance(l.get("config"), dict) else {}
        exe, tipo = l.get("executable", "").replace("\\", "/").lstrip("/"), l.get("type", "").lower()
        if "windows" not in (c.get("oslist") or "windows") or c.get("betakey") or c.get("ownsdlc") \
                or not re.search(r"\.(exe|bat)$", exe, re.I) or tipo in ("editor", "server", "config", "manual", "none"):
            continue
        exe = archivo_en(juego["carpeta"], exe)
        if not exe:
            continue
        # (la de VR, o la común; la de Oculus, solo si no hay otra. Con las mismas, la primera, como Steam)
        orden = 2 if tipo == "othervr" else int((tipo in ("vr", "openxr")) == plano)
        if mejor is None or orden < mejor[0]:
            mejor = (orden, exe, partir_argumentos(l.get("arguments", "")))
    return mejor and mejor[1:]


def archivo_en(raiz, relativa):
    """La ruta tal como está en el disco (Windows no distingue mayúsculas), o None si no existe"""
    partes = []
    for p in relativa.split("/"):
        if p in ("", "."):
            continue
        try:
            esta = [x for x in os.listdir(os.path.join(raiz, *partes)) if x.lower() == p.lower()]
        except OSError:
            return None
        if p == ".." or not esta:
            return None
        partes.append(p if p in esta else esta[0])
    return "/".join(partes) if os.path.isfile(os.path.join(raiz, *partes)) else None


def partir_argumentos(texto):
    """Como los parte Windows: por espacios, y lo que está entre comillas queda junto (la barra invertida es una más)"""
    return [a.replace('"', "") for a in re.findall(r'(?:[^\s"]|"[^"]*"?)+', texto)]


def opciones_de_inicio(appid):
    """Las opciones de inicio que se escribieron en Steam (Propiedades del juego): Steam se las pasa solo si lo abre él"""
    rutas = []
    ud = os.path.join(os.path.dirname(STEAMAPPS), "userdata")
    for u in os.listdir(ud) if os.path.isdir(ud) else []:
        ruta = os.path.join(ud, u, "config", "localconfig.vdf")
        if os.path.isfile(ruta):
            rutas.append((os.path.getmtime(ruta), ruta))
    if not rutas:
        return []
    camino, clave = [], ""
    try:
        with open(max(rutas)[1], encoding="utf-8", errors="replace") as f:   # (la última cuenta que se usó)
            for linea in f:
                t = re.findall(r'"((?:[^"\\]|\\.)*)"', linea)
                if linea.strip() == "{":
                    camino.append(clave)
                elif linea.strip() == "}":
                    camino = camino[:-1]
                elif len(t) == 1:
                    clave = t[0].lower()
                elif len(t) == 2 and t[0].lower() == "launchoptions" and camino[-2:] == ["apps", appid]:
                    v = re.sub(r"\\(.)", r"\1", t[1])
                    # (con «%command%», lo que va antes es para Linux: acá no hay nada que lo entienda)
                    return partir_argumentos(re.split(r"%command%", v, flags=re.I)[-1])
    except OSError:
        pass
    return []


def juegos_instalados():
    out = {}
    for sa in bibliotecas():
        try:
            archivos = os.listdir(sa)
        except Exception:
            archivos = []
        for f in archivos:
            if not (f.startswith("appmanifest_") and f.endswith(".acf")):
                continue
            d = leer_acf(os.path.join(sa, f))
            appid, carpeta = d.get("appid"), d.get("installdir")
            if not appid or not carpeta or appid in NO_JUEGOS or appid in out:
                continue
            ruta = os.path.join(sa, "common", carpeta)
            if os.path.isdir(ruta):
                out[appid] = {"id": appid, "nombre": d.get("name", carpeta), "carpeta": ruta,
                              "actualizado": d.get("LastUpdated", d.get("buildid", ""))}
    out.update(juegos_propios())
    return out


def juegos_propios():
    """Los juegos de fuera de Steam que se agregaron (los que todavía existen)"""
    out = {}
    for j in leer_json(PROPIOS, {}).get("juegos", []):
        exe = j.get("exe", "")
        if j.get("id") and os.path.isfile(exe):
            out[j["id"]] = {"id": j["id"], "nombre": j.get("nombre") or os.path.basename(exe), "carpeta": os.path.dirname(exe),
                            "exe": os.path.basename(exe), "propio": True, "actualizado": str(int(os.path.getmtime(exe)))}
    return out


def a_windows(ruta_unix):
    """/…/prefijo/drive_c/Program Files/x → C:\\Program Files\\x"""
    rel = os.path.relpath(ruta_unix, C)
    return "C:\\" + rel.replace("/", "\\")


# ---------------------------------------------------------------- detección
def solo_vulkan(ruta):
    """¿El ejecutable usa Vulkan y ningún DirectX? (busca los nombres de las DLL en el archivo, por partes)"""
    vistos, cola = set(), b""
    try:
        with open(ruta, "rb") as f:
            while True:
                parte = f.read(8 << 20)
                if not parte:
                    break
                t = (cola + parte).lower()
                vistos |= {n for n in (b"vulkan-1.dll", b"d3d11.dll", b"d3d12.dll", b"dxgi.dll", b"d3d9.dll") if n in t}
                cola = t[-16:]
    except OSError:
        return False
    return vistos == {b"vulkan-1.dll"}


def detectar(juego):
    raiz = juego["carpeta"]
    nombres, carpetas, exes, jsons = set(), set(), [], []
    vistos = 0
    base = raiz.rstrip("/").count("/")
    for dirpath, dirnames, filenames in os.walk(raiz):
        prof = dirpath.count("/") - base
        if prof >= 6:
            dirnames[:] = []
        for d in dirnames:
            carpetas.add(d.lower())
        for f in filenames:
            vistos += 1
            fl = f.lower()
            nombres.add(fl)
            # (manifiestos de acciones y controles de SteamVR Input: actions.json, bindings_*.json)
            if fl.endswith(".json") and ("action" in fl or "binding" in fl) and len(jsons) < 80:
                jsons.append(os.path.join(dirpath, f))
            if fl.endswith(".exe") and prof <= 4 and not EXE_DESCARTAR.search(fl):
                ruta = os.path.join(dirpath, f)
                try:
                    tam = os.path.getsize(ruta)
                except OSError:
                    tam = 0
                exes.append((ruta, tam, prof))
        if vistos > 60000:   # juegos enormes: alcanza con lo visto
            break

    apis = [api for api, senal in SENALES.items() if nombres & senal]
    motor = "otro"
    if "unityplayer.dll" in nombres:
        motor = "unity"
    elif any(n.endswith("-win64-shipping.exe") for n in nombres) or "engine" in carpetas and "binaries" in carpetas:
        motor = "unreal"
    graficos = []
    if "vulkan-1.dll" in nombres:
        graficos.append("vulkan")
    if "d3d12core.dll" in nombres or "d3d12" in carpetas:
        graficos.append("d3d12")

    # Ejecutable principal: el «-Shipping» de Unreal; si no, el más grande cerca de la raíz
    exe, vk = "", False
    if exes:
        ship = [e for e in exes if e[0].lower().endswith("-win64-shipping.exe")]
        # (uno que se llame como la carpeta del juego: en The Lab, TheLab.exe y no SecretShop.exe, que es más grande)
        clave = lambda n: re.sub(r"[^a-z0-9]", "", n.lower())
        mismo = [e for e in exes if clave(os.path.basename(e[0])[:-4]) == clave(os.path.basename(raiz))]
        elegido = ship[0] if ship else mismo[0] if mismo else sorted(exes, key=lambda e: (e[2] > 1, -e[1]))[0]
        exe = os.path.relpath(elegido[0], raiz)
        # (los que dibujan solo con Vulkan, como DOOM VFR, sin traer vulkan-1.dll: su ejecutable lo pide y no nombra
        #  ningún DirectX)
        vk = solo_vulkan(elegido[0])
        if vk and "vulkan" not in graficos:
            graficos.append("vulkan")

    # Recomendación: lo más directo que el juego entienda
    if "openxr" in apis:
        rec = "openxr"
    elif "openvr" in apis:
        rec = "openvr"
    elif "oculus" in apis:
        rec = "oculus"
    else:
        rec = "openvr"   # muchos juegos viejos de SteamVR traen OpenVR dentro de su motor

    # Controles: un juego OpenVR hecho para otros controles (los de Vive o Index) anda mejor con SteamVR real, que se los
    # adapta a los del Quest como en Windows. Sin controles del Quest en su SteamVR Input, o sin SteamVR Input (los
    # juegos viejos de SteamVR, pensados para los de Vive)
    controles = ""
    if rec == "openvr" and ("openvr" in apis or not apis):
        tipos, manifiesto = set(), False
        for ruta in jsons:
            d = leer_json(ruta, None)
            if not isinstance(d, dict):
                continue
            if isinstance(d.get("default_bindings"), list):
                manifiesto = True
                tipos |= {str(b.get("controller_type", "")).lower() for b in d["default_bindings"] if isinstance(b, dict)}
            elif d.get("controller_type"):
                manifiesto = True
                tipos.add(str(d["controller_type"]).lower())
        quest = any(t.startswith("oculus") or t.startswith("rift") or "touch" in t for t in tipos)
        # (en Unreal el manifiesto lo arma el juego al abrir: sin él no se sabe)
        if (manifiesto and not quest) or (not manifiesto and motor != "unreal"):
            controles = "steamvr"

    sugerencias = []
    if controles:
        sugerencias.append(T("Hecho para otros controles (Vive o Index): anda mejor con SteamVR real, que los adapta a los del Quest"))
    if rec == "openxr" and graficos:
        sugerencias.append(T("Puede usar %s y nuestro runtime OpenXR solo tiene DirectX 11: si no arranca, probá OpenVR o el argumento %s")
                           % (" / ".join(graficos), "-force-d3d11" if motor == "unity" else "-dx11"))
    if "oculus" in apis and len(apis) == 1:
        sugerencias.append(T("Solo trae el SDK de Oculus: necesita ReVive (todavía no está incluido)"))
    if "oculus" in apis and motor == "unity" and "openxr" not in apis:
        sugerencias.append(T("OVRPlugin de Unity a veces también habla OpenXR: vale la pena probar «OpenXR»"))
    if not apis:
        sugerencias.append(T("No encontré archivos de VR conocidos: puede estar dentro del motor. Se prueba con OpenVR primero"))

    return {"apis": apis, "motor": motor, "graficos": graficos, "exe": exe, "recomendado": rec, "controles": controles, "solo_vulkan": vk, "v": DETECCION_V,
            "sugerencias": sugerencias, "idioma": IDIOMA, "actualizado": juego.get("actualizado", ""), "fecha": int(time.time())}


def vr_en_steam(appid):
    """¿El juego es de VR? Lo dice la tienda de Steam (categorías «VR Support», «VR Supported», «VR Only»).
    None si no se pudo preguntar (sin internet): se vuelve a probar la próxima vez."""
    try:
        url = "https://store.steampowered.com/api/appdetails?appids=%s&filters=categories" % appid
        with urllib.request.urlopen(url, timeout=4) as r:
            info = json.loads(r.read().decode("utf-8")).get(appid, {})
        if not info.get("success"):
            return None
        cats = (info.get("data") or {}).get("categories", [])
        return any(c.get("id") in (31, 53, 54) or " VR" in " " + str(c.get("description", "")) for c in cats)
    except Exception:
        return None


def deteccion(juego, forzar=False):
    ruta = os.path.join(DETECTADO, juego["id"] + ".json")
    d = leer_json(ruta, None)
    # (un mod de VR recién instalado no cambia la versión del juego en Steam: se mira si está y se vuelve a detectar)
    if d and not forzar:
        try:
            raiz = set(f.lower() for f in os.listdir(juego["carpeta"]))
        except OSError:
            raiz = set()
        if any(m in raiz and api not in d.get("apis", []) for m, api in MODS_VR.items()):
            forzar = True
    if forzar or not d or d.get("actualizado") != juego.get("actualizado", "") or d.get("idioma") != IDIOMA \
            or d.get("v") != DETECCION_V:
        vr = d.get("vr") if d else None
        d = detectar(juego)
        if vr is not None:
            d["vr"] = vr
        guardar_json(ruta, d)
    if juego.get("propio"):
        d["vr"] = True   # (se agregó como juego de VR; no está en la tienda de Steam)
    if d.get("vr") is None:
        vr = vr_en_steam(juego["id"])
        if vr is not None:
            d["vr"] = vr
            guardar_json(ruta, d)
    return d


def es_vr(det):
    """VR según Steam, o si se encontraron archivos de VR (la tienda no marca como VR algunos programas, como Google Earth VR)"""
    return det.get("vr") is True or bool(det.get("apis"))


# ---------------------------------------------------------------- perfiles
def incluidos():
    return leer_json(os.path.join(RES, "perfiles.json"), {}).get("juegos", {})


def perfil_usuario(appid):
    return leer_json(os.path.join(PERFILES, appid + ".json"), {})


def driver_steamvr_listo():
    # (el que viene con VRmin Host; se copia al motor al abrir el juego)
    return any(os.path.isfile(os.path.join(d, "steamvr", "driver_vrmin", "bin", "win64", "driver_vrmin.dll"))
               for d in (RES, os.path.join(RES, "..", "..")))


def steamvr_instalado():
    return os.path.isfile(os.path.join(STEAMAPPS, "common", "SteamVR", "bin", "win64", "vrserver.exe"))


def vulkan_steamvr_listo():
    # (el Wine de VRmin que le pasa a SteamVR las imágenes de Vulkan: abre las texturas compartidas de DXMT)
    try:
        with open(os.path.join(DATOS, "motor", "wswine.bundle", "lib", "wine", "x86_64-unix", "win32u.so"), "rb") as f:
            return b"DXMT_shared_resource_" in f.read()
    except OSError:
        return False


def opencomposite_instalado():
    return os.path.isfile(os.path.join(C, "questvrbridge", "opencomposite", "bin", "vrclient_x64.dll"))


INTENTOS = os.path.join(PERFILES, "intentos.json")


def alternativa(det, runtime):
    """El otro camino que tiene sentido probar si este no arrancó (None si no hay otro)"""
    apis = det.get("apis", [])
    otro = {"openxr": "openvr", "openvr": "openxr"}.get(runtime)
    if not otro:
        return None
    # solo si el juego también trae esa API, o si no se encontró ninguna (puede estar dentro del motor)
    return otro if (otro in apis or not apis) else None


def workshop_faltante(appid):
    root = Path(STEAMAPPS) / "workshop"
    try:
        manifest = (root / f"appworkshop_{appid}.acf").read_text(errors="replace")
    except OSError:
        return []
    installed = manifest.partition('"WorkshopItemsInstalled"')[2].partition('"WorkshopItemDetails"')[0]
    warnings = []
    for item, fields in re.findall(r'"([0-9]+)"\s*\{([^{}]*)\}', installed):
        folder = root / "content" / appid / item
        try:
            if any(folder.iterdir()):
                continue
        except FileNotFoundError:
            pass
        except OSError:
            continue
        size = re.search(r'"size"\s*"([0-9]{1,18})"', fields)
        label = item + (f" ({int(size[1])/1e9:.2f} GB)" if size else "")
        warning = ("Steam marca como instalado un mod sin archivos. Revisá Workshop" if IDIOMA == "es"
                   else "Steam lists a mod with missing files as installed. Check Workshop")
        warnings.append(f"{warning} · {label} · https://steamcommunity.com/sharedfiles/filedetails/?id={item}")
    return warnings


def resolver_juego(juego, det=None):
    appid = juego["id"]
    det = det or deteccion(juego)
    inc = incluidos().get(appid, {})
    # («mod»: el perfil es para el juego con ese mod de VR puesto; sin él, el juego es plano y va como siempre)
    if inc.get("mod") and not os.path.isfile(os.path.join(juego["carpeta"], inc["mod"])):
        inc = {}
    usr = perfil_usuario(appid)

    pedido = usr.get("runtime") or "auto"
    if appid in ("658920", "438100") and pedido not in ("auto", "plano"):
        pedido = "steamvr"
    if pedido not in RUNTIMES:
        pedido = "auto"
    runtime = pedido if pedido != "auto" else (inc.get("runtime") or det.get("recomendado") or "openvr")
    avisos = []
    # Automático, en un juego hecho para otros controles: siempre SteamVR real (si está instalado)
    otros_controles = pedido == "auto" and runtime == "openvr" and (inc.get("controles") or det.get("controles")) == "steamvr"
    if otros_controles:
        if driver_steamvr_listo() and steamvr_instalado():
            runtime = "steamvr"
        else:
            avisos.append(T("Este juego se hizo para otros controles: anda mejor con SteamVR real (instalalo desde Steam, en Herramientas)"))
    # Automático: los juegos OpenVR van siempre con SteamVR real (si está instalado), como en una PC con Windows (su
    # menú, sus perfiles de controles). OpenComposite, solo si se elige o si falta SteamVR.
    svr = driver_steamvr_listo() and steamvr_instalado()
    if pedido == "auto" and runtime == "openvr" and svr:
        runtime = "steamvr"
    # Automático: si la vez anterior no llegó ninguna imagen con este runtime, probar otro; si uno ya anduvo, ese
    # (menos OpenComposite, que ya no le gana a SteamVR real). Si SteamVR real no arrancó, no se cambia por
    # OpenComposite: eso tapaba el error en vez de arreglarlo
    if pedido == "auto" and not inc.get("runtime"):
        prev = leer_json(INTENTOS, {}).get(appid)
        if prev and prev.get("runtime") in ("openxr", "openvr", "steamvr"):
            antes = prev["runtime"]
            if prev.get("ok"):
                if not (antes == "openvr" and svr):
                    runtime = antes
            else:
                nuevo = None
                if antes == "openvr" and runtime in ("openvr", "steamvr"):
                    nuevo = alternativa(det, "openvr") or ("steamvr" if runtime == "steamvr" else None)
                elif antes == runtime:
                    nuevo = alternativa(det, runtime)
                    if nuevo == "openvr" and svr:
                        nuevo = "steamvr"
                if nuevo and nuevo != antes:
                    avisos.append(T("La vez anterior no arrancó con %s: ahora pruebo %s") % (NOMBRES[antes], NOMBRES[nuevo]))
                    runtime = nuevo
    if appid == "658920":
        avisos.extend(workshop_faltante(appid))
    strict = appid in ("658920", "438100") or pedido == "steamvr"
    if strict and pedido == "auto":
        runtime = "steamvr"
    # Lo que todavía no está: se usa lo más parecido, y se avisa
    if runtime == "oculus":
        avisos.append(T("Oculus (ReVive) todavía no está incluido: se usa OpenVR"))
        runtime = "openvr"
    if runtime == "steamvr" and not (driver_steamvr_listo() and steamvr_instalado()):
        falta = T("el driver de VRmin para SteamVR") if steamvr_instalado() else T("SteamVR (instalalo desde Steam) y el driver de VRmin")
        if strict:
            avisos.append(("Falta " if IDIOMA == "es" else "Missing ") + falta)
        else:
            avisos.append(T("SteamVR real: falta %s. Se usa OpenVR") % falta)
            runtime = "openvr"
    # Los juegos que dibujan con Vulkan (DOOM VFR, Half-Life 2: VR Mod) le pasan sus imágenes a SteamVR real como
    # texturas compartidas de Windows: hace falta el Wine de VRmin que las abre en Metal. Con un motor anterior, OpenVR.
    if runtime == "steamvr" and not strict and not vulkan_steamvr_listo() and (det.get("solo_vulkan")
                                 or any(str(a).lower() in ("-vulkan", "-force-vulkan") for a in list(inc.get("args", [])) + list(usr.get("args", [])))):
        avisos.append(T("SteamVR real todavía no anda con juegos que usan Vulkan: se usa %s") % NOMBRES[inc.get("runtime") or "openvr"])
        runtime = inc.get("runtime") or "openvr"
    if os.environ.get("VRMIN_EN_LA_MAC"):   # («Jugar en la Mac»: esta vez sin VR, en una ventana de la Mac)
        runtime = "plano"
    if runtime == "openvr" and not opencomposite_instalado():
        avisos.append(T("Falta OpenComposite: reinstalá el motor desde la app"))

    args = list(inc.get("args", [])) + list(usr.get("args", []))
    if runtime == "plano":
        if det.get("motor") == "unity":
            args += ["-vrmode", "None"]
        elif det.get("motor") == "unreal":
            args += ["-nohmd"]
    elif usr.get("dx11", inc.get("dx11", True)):
        # Nuestro runtime (y OpenComposite encima de él) solo recibe imágenes de DirectX 11: a los motores que pueden
        # elegir se les pide DirectX 11 (si ya lo usan, no cambia nada). «dx11: false» en el perfil lo apaga.
        forzar = {"unity": "-force-d3d11", "unreal": "-dx11"}.get(det.get("motor"))
        if forzar and forzar not in args and not any(a.lower() in ("-dx12", "-d3d12", "-vulkan", "-force-vulkan", "-force-d3d12") for a in args):
            args.append(forzar)
            if det.get("graficos"):
                avisos.append(T("Gráficos: se pide DirectX 11 (%s), lo único que entiende nuestro runtime") % forzar)

    env = dict(inc.get("env", {}))
    env.update(usr.get("env", {}))
    lanzar = usr.get("lanzar") or inc.get("lanzar") or "steam"
    exe = usr.get("exe") or inc.get("exe") or det.get("exe", "")
    if juego.get("propio"):   # de fuera de Steam: siempre directo, con el .exe que se eligió
        lanzar, exe = "directo", juego["exe"]
    # SteamVR real: directo. Pedido a Steam con SteamVR abierto, Steam le avisa a SteamVR qué juego arranca, se queda
    # esperando la respuesta dentro de Wine y se cuelga (y el juego, sin Steam, se cierra)
    # Keep Steam's original launch chain for VRChat, including its official EAC launcher.
    if appid == "438100":
        lanzar = "steam"
        avisos.append(T(inc.get("nota", "")))
    elif runtime == "steamvr" and exe:
        lanzar = "directo"
        # (juegos de OpenGL: con el cliente de SteamVR de VRmin, mac/steamvr/cliente_gl.c)
        if inc.get("cliente_gl"):
            env["VR_OVERRIDE"] = "C:\\questvrbridge\\cliente_gl"
            env["VRMIN_STEAMVR"] = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\SteamVR"
    # Directo: el mismo ejecutable y los mismos argumentos con que lo abre Steam, y las opciones de inicio que se
    # escribieron ahí. (El «-Shipping» de Unreal se abre sin pasar por el que lo lanza, con sus argumentos)
    if lanzar == "directo" and not juego.get("propio"):
        if not usr.get("exe") and not inc.get("exe"):
            de_steam = lanzamiento_steam(juego, runtime == "plano")
            if de_steam:
                if not exe.lower().endswith("-shipping.exe"):
                    exe = de_steam[0]
                args = de_steam[1] + args
        args = args + opciones_de_inicio(appid)
    # Vulkan con KosmicKrisp (el driver de Vulkan de Mesa para Metal) en vez de MoltenVK, para este juego: el Wine de
    # VRmin lo carga con VRMIN_VULKAN_LIB (mac/kosmickrisp/vulkan_kk.c). Necesita macOS 26, y la variable solo le llega
    # al juego abierto directo
    if usr.get("vulkan") == "kosmickrisp":
        kk = os.path.join(DATOS, "kosmickrisp", "lib", "libvulkan_kk.dylib")
        if int((platform.mac_ver()[0] or "0").split(".")[0]) < 26:
            avisos.append(T("KosmicKrisp necesita macOS 26 o más nuevo: se usa MoltenVK"))
        elif not os.path.isfile(kk):
            avisos.append(T("KosmicKrisp no está instalado: se usa MoltenVK"))
        elif lanzar != "directo" or not exe:
            avisos.append(T("KosmicKrisp solo anda con el juego abierto directo: se usa MoltenVK"))
        else:
            env["VRMIN_VULKAN_LIB"] = kk
    return {
        "id": appid, "nombre": juego["nombre"], "carpeta": juego["carpeta"],
        "pedido": pedido, "runtime": runtime, "avisos": avisos,
        "args": args, "argsIncluidos": list(inc.get("args", [])), "argsUsuario": list(usr.get("args", [])),
        "env": env, "lanzar": lanzar if lanzar in ("steam", "directo") else "steam",
        "exe": exe, "diagnostico": bool(usr.get("diagnostico", False)),
        "estado": usr.get("estado", inc.get("estado", "sin probar")), "nota": usr.get("nota", T(inc.get("nota", ""))),
    }


# ---------------------------------------------------------------- comandos
def buscar(appid):
    j = juegos_instalados().get(appid)
    if not j:
        sys.stderr.write(T("El juego %s no está instalado en el Steam de VRmin\n") % appid)
        sys.exit(2)
    return j


def cmd_detectar(appid):
    print(json.dumps(deteccion(buscar(appid), forzar=True), ensure_ascii=False, indent=2))


def cmd_resolver(appid):
    j = buscar(appid)
    det = deteccion(j)
    r = resolver_juego(j, det)
    q = shlex.quote
    print("NOMBRE=%s" % q(r["nombre"]))
    print("CARPETA=%s" % q(r["carpeta"]))
    print("PEDIDO=%s" % q(r["pedido"]))
    print("RUNTIME=%s" % q(r["runtime"]))
    print("RUNTIME_NOMBRE=%s" % q(T(NOMBRES.get(r["runtime"], r["runtime"]))))
    print("AVISO=%s" % q(" · ".join(r["avisos"])))
    print("LANZAR=%s" % q(r["lanzar"]))
    print("EXE=%s" % q(r["exe"]))
    print("DIAGNOSTICO=%s" % ("1" if r["diagnostico"] else "0"))
    print("DETECTADO=%s" % q(T("APIs: %s · motor: %s%s") % (", ".join(det["apis"]) or T("ninguna conocida"), T(det["motor"]),
                                                           (T(" · gráficos: ") + ", ".join(det["graficos"])) if det["graficos"] else "")))
    print("SUGERENCIAS=%s" % q(" · ".join(det.get("sugerencias", []))))
    print("ARGS=(%s)" % " ".join(q(a) for a in r["args"]))
    print("ENVS=(%s)" % " ".join(q("%s=%s" % (k, v)) for k, v in r["env"].items()))


def cmd_poner(appid, clave, valor):
    usr = perfil_usuario(appid)
    if clave == "runtime":
        if valor not in RUNTIMES:
            sys.exit("Runtime desconocido: %s (opciones: %s)" % (valor, ", ".join(RUNTIMES)))
        usr["runtime"] = valor
    elif clave == "lanzar":
        if valor not in ("steam", "directo"):
            sys.exit("lanzar: steam o directo")
        usr["lanzar"] = valor
    elif clave == "estado":
        if valor not in ESTADOS:
            sys.exit("estado: " + ", ".join(ESTADOS))
        usr["estado"] = valor
    elif clave == "args":
        usr["args"] = json.loads(valor) if valor.strip().startswith("[") else shlex.split(valor)
    elif clave == "env":
        usr["env"] = json.loads(valor)
    elif clave == "vulkan":
        if valor not in ("moltenvk", "kosmickrisp"):
            sys.exit("vulkan: moltenvk o kosmickrisp")
        usr["vulkan"] = valor
    elif clave in ("nota", "exe"):
        usr[clave] = valor
    elif clave in ("diagnostico", "dx11"):
        usr[clave] = valor in ("1", "true", "si", "sí")
    else:
        sys.exit("Clave desconocida: " + clave)
    usr["modificado"] = int(time.time())
    guardar_json(os.path.join(PERFILES, appid + ".json"), usr)
    print("ok")


def cmd_intento(appid, runtime):
    d = leer_json(INTENTOS, {})
    prev = d.get(appid, {})
    # (si ese runtime ya anduvo antes, sigue contando como bueno: un juego que se cerró rápido no lo cambia)
    d[appid] = {"runtime": runtime, "ok": bool(prev.get("ok") and prev.get("runtime") == runtime), "t": int(time.time())}
    guardar_json(INTENTOS, d)
    print("ok")


def cmd_exito(appid):
    d = leer_json(INTENTOS, {})
    if appid in d:
        d[appid]["ok"] = True
        guardar_json(INTENTOS, d)
    print("ok")


def cmd_listar():
    out = []
    for appid, j in sorted(juegos_instalados().items(), key=lambda kv: kv[1]["nombre"].lower()):
        det = deteccion(j)
        r = resolver_juego(j, det)
        if r["pedido"] == "auto" and r["runtime"] == "steamvr":
            det = dict(det, recomendado="steamvr")   # (lo que muestra «Automático (…)» en VRmin Host)
        out.append({"id": appid, "nombre": j["nombre"], "deteccion": det, "perfil": r, "vr": es_vr(det),
                    "runtimeNombre": T(NOMBRES.get(r["runtime"], r["runtime"]))})
    print(json.dumps({"juegos": out, "steamvr": steamvr_instalado(), "driverSteamvr": driver_steamvr_listo(),
                      "opencomposite": opencomposite_instalado()}, ensure_ascii=False))


def cmd_agregar(exe, nombre):
    exe = os.path.abspath(exe)
    # (o un .bat que lo abre: algunos ports traen uno con lo que el juego necesita)
    if not (os.path.isfile(exe) and exe.lower().endswith((".exe", ".bat"))):
        sys.exit(T("No es un .exe ni un .bat: %s") % exe)
    datos = leer_json(PROPIOS, {})
    lista = datos.get("juegos", [])
    for j in lista:
        if j.get("exe") == exe:
            print(j["id"])
            return
    if not nombre:   # el nombre de la carpeta del juego, salvo que sea una genérica
        carpeta = os.path.basename(os.path.dirname(exe))
        nombre = carpeta if carpeta.lower() not in ("bin", "binaries", "win64", "x64", "game", "downloads", "descargas") \
            else os.path.splitext(os.path.basename(exe))[0]
    nuevo = "p-%d" % int(time.time() * 1000)
    lista.append({"id": nuevo, "nombre": nombre, "exe": exe})
    datos["juegos"] = lista
    guardar_json(PROPIOS, datos)
    print(nuevo)


def cmd_quitar(id_):
    datos = leer_json(PROPIOS, {})
    datos["juegos"] = [j for j in datos.get("juegos", []) if j.get("id") != id_]
    guardar_json(PROPIOS, datos)


def cmd_controles_oc(carpeta, *destinos):
    """OpenComposite no entiende el modo «grab» de los controles de Touch (agarrar con el grip): ese botón quedaba sin
    nada (en Half-Life 2: VR Mod no se podía agarrar). Se arma, a partir de los controles de Touch del propio juego, una
    copia con el grip como botón común, donde OpenComposite busca controles propios (carpeta del juego/OpenComposite).
    Si el usuario ya puso los suyos ahí (sin nuestra marca), no se tocan."""
    origen = None
    for raiz, dirs, archivos in os.walk(carpeta):
        if raiz[len(carpeta):].count(os.sep) >= 4:
            dirs[:] = []
            continue
        if "actions.json" in archivos:
            m = leer_json(os.path.join(raiz, "actions.json"), {})
            for b in m.get("default_bindings", []) if isinstance(m, dict) else []:
                if b.get("controller_type") == "oculus_touch" and b.get("binding_url"):
                    origen = os.path.join(raiz, b["binding_url"])
                    break
        if origen:
            break
    if not origen or not os.path.isfile(origen):
        return
    datos = leer_json(origen, None)
    if not isinstance(datos, dict):
        return
    cambios = 0
    for conjunto in (datos.get("bindings") or {}).values():
        for src in conjunto.get("sources", []):
            ins = src.get("inputs", {})
            # (el modo «grab», o un botón con la entrada «grab»: OpenComposite arma …/squeeze/grab, que no existe)
            if src.get("mode") == "grab" or "grab" in ins:
                src["mode"] = "button"
                if "grab" in ins:
                    ins["click"] = ins.pop("grab")
                ins.pop("held", None)
                cambios += 1
    if not cambios:
        return
    datos["vrmin"] = "armado por VRmin a partir de %s (agarrar con el grip)" % os.path.basename(origen)
    for d in set(os.path.normpath(x) for x in (destinos or (carpeta,))):
        ruta = os.path.join(d, "OpenComposite", "oculus_touch.json")
        actual = leer_json(ruta, None)
        if actual is not None and not (isinstance(actual, dict) and "vrmin" in actual):
            continue
        guardar_json(ruta, datos)
        print(T("Controles de Touch para OpenComposite: el grip agarra (%d botones arreglados)") % cambios)


def cmd_agregar_biblioteca(carpeta):
    """Suma una carpeta como biblioteca de Steam (con Steam cerrado: al cerrarse reescribe sus listas). Steam tiene dos,
    config/libraryfolders.vdf (la principal) y steamapps/libraryfolders.vdf, y a cada biblioteca le da un número
    («contentid») que también queda en ella (libraryfolder.vdf): con solo una lista, o sin el número, Steam la sacaba al
    abrirse y el juego no bajaba nunca"""
    sa = os.path.join(carpeta, "steamapps")
    os.makedirs(os.path.join(sa, "common"), exist_ok=True)
    if any(os.path.realpath(sa).lower() == os.path.realpath(x).lower() for x in bibliotecas()):
        return
    ficha = os.path.join(carpeta, "libraryfolder.vdf")
    try:
        with open(ficha, encoding="utf-8", errors="replace") as f:
            m = re.search(r'"contentid"\s+"([1-9]\d*)"', f.read())
    except OSError:
        m = None
    numero = m.group(1) if m else str(int.from_bytes(os.urandom(8), "big") >> 1 | 1)
    if not m:
        with open(ficha, "w", encoding="utf-8") as f:
            f.write('"libraryfolder"\n{\n\t"contentid"\t\t"%s"\n\t"label"\t\t""\n}\n' % numero)
    listas = [os.path.join(os.path.dirname(STEAMAPPS), "config", "libraryfolders.vdf"),
              os.path.join(STEAMAPPS, "libraryfolders.vdf")]
    texto = '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"apps"\n\t\t{\n\t\t}\n\t}\n}\n' % \
        ruta_windows(os.path.dirname(STEAMAPPS)).replace("\\", "\\\\")
    for vdf in listas:
        if os.path.isfile(vdf):
            with open(vdf, encoding="utf-8", errors="replace") as f:
                texto = f.read()
            break
    usados = [int(n) for n in re.findall(r'^\t"(\d+)"\s*$', texto, re.M)]
    n = max(usados) + 1 if usados else 1
    nueva = '\t"%d"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"label"\t\t""\n\t\t"contentid"\t\t"%s"\n\t\t"totalsize"\t\t"0"\n\t\t"apps"\n\t\t{\n\t\t}\n\t}\n' % \
        (n, ruta_windows(carpeta).replace("\\", "\\\\"), numero)
    i = texto.rstrip().rfind("}")
    texto = texto[:i] + nueva + "}\n"
    for vdf in listas:
        os.makedirs(os.path.dirname(vdf), exist_ok=True)
        with open(vdf + ".nuevo", "w", encoding="utf-8") as f:
            f.write(texto)
        os.replace(vdf + ".nuevo", vdf)


def main(a):
    if a and a[0] == "bibliotecas":
        print("\n".join(bibliotecas()))
    elif len(a) >= 2 and a[0] == "agregar_biblioteca":
        cmd_agregar_biblioteca(a[1])
    elif len(a) >= 2 and a[0] == "detectar":
        cmd_detectar(a[1])
    elif len(a) >= 2 and a[0] == "resolver":
        cmd_resolver(a[1])
    elif len(a) >= 4 and a[0] == "poner":
        cmd_poner(a[1], a[2], a[3])
    elif a and a[0] == "listar":
        cmd_listar()
    elif len(a) >= 3 and a[0] == "intento":
        cmd_intento(a[1], a[2])
    elif len(a) >= 2 and a[0] == "exito":
        cmd_exito(a[1])
    elif len(a) >= 2 and a[0] == "agregar":
        cmd_agregar(a[1], a[2] if len(a) > 2 else "")
    elif len(a) >= 2 and a[0] == "quitar":
        cmd_quitar(a[1])
    elif len(a) >= 2 and a[0] == "controles_oc":
        cmd_controles_oc(*a[1:])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
