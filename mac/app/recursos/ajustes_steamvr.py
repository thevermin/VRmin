"""Los ajustes de SteamVR que usa VRmin (qué hace cada uno: runtime.sh, antes de poner_driver_steamvr).

Los usan SteamVR en el motor de VRmin (runtime.sh) y en el de Voile (vrchat.py).
    python3 ajustes_steamvr.py <steamvr.vrsettings> <«steamvr» si SteamVR elige la resolución> <carpeta de SteamVR>
"""
import json
from pathlib import Path
import sys


def ajustar(f, resolucion, steamvr):
    # Lo nuestro se escribe siempre (también la resolución: 100 %, la de VRmin, salvo que SteamVR la elija); lo demás que
    # guarda SteamVR se conserva
    try:
        s = json.load(open(f))
    except Exception:
        s = {}
    fijo = {
        "driver_null": {"enable": False},
        # (drivers de otros visores: SteamVR los carga igual aunque use solo el de VRmin, y el de Lighthouse le agrega una
        #  ventana oculta para emparejar controles de Valve, con su propio proceso de navegador de ~400 MB)
        "driver_lighthouse": {"enable": False}, "driver_oculus": {"enable": False},
        "driver_oculus_legacy": {"enable": False}, "driver_vrlink": {"enable": False},
        "dashboard": {"useNewDesktop": False, "showDesktop": False},
        "collisionBounds": {"CollisionBoundsColorGammaA": 0, "CollisionBoundsFadeDistance": 0},
        "steamvr": {"requireHmd": True, "forcedDriver": "vrmin", "activateMultipleDrivers": False, "enableHomeApp": False,
                    "showMirrorView": False, "startMonitorFromAppLaunch": False, "startOverlayAppsFromDashboard": False,
                    "allowDisplayLockedMode": True, "enableSafeMode": False},
    }
    # Si SteamVR se cerró de golpe, la vez siguiente bloquea los drivers («modo seguro»: «Debido a un cierre inesperado,
    # algunos complementos se bloquearon») y su botón para volver a activarlos abre una ventana que en VRmin no se usa:
    # sin el de VRmin no hay visor. Se vuelve a activar siempre, y el modo seguro queda apagado (enableSafeMode): si no, lo
    # bloqueaba de nuevo al arrancar, después de esto, y el juego siguiente (AirCar después de Google Earth) no encontraba visor.
    s.setdefault("driver_vrmin", {}).update({"enable": True, "blocked_by_safe_mode": False})
    # (de versiones anteriores de VRmin)
    s.get("dashboard", {}).pop("enableDashboard", None)
    s.get("dashboard", {}).pop("cefMaxFrameRate", None)   # (era 30: las animaciones del menú se veían trabadas)
    s.get("dashboard", {}).pop("allowDashboardAutoLaunchWithSteamVRHome", None)
    s.get("steamvr", {}).pop("forceCEFMode", None)
    s.get("steamvr", {}).pop("allowDashboardAutoLaunchWithSteamVRHome", None)
    s.pop("VRWebHelper", None)
    for sec, v in fijo.items():
        s.setdefault(sec, {}).update(v)
    # (la resolución es la de VRmin para cada juego, que el driver le da a SteamVR como la del visor: SteamVR la dibuja al
    #  100 %. Con «SteamVR elige la resolución» en VRmin Host, la suya: arranca en 25 % y después se conserva)
    #  («resolucionVRmin»: el 100 % lo puso VRmin, no vos: al pasar a la de SteamVR se vuelve a 25 %)
    if resolucion == "steamvr":
        if s["driver_vrmin"].pop("resolucionVRmin", False):
            s["steamvr"].pop("supersampleScale", None)
        for k, v in {"supersampleManualOverride": True, "supersampleScale": 0.25}.items():
            s["steamvr"].setdefault(k, v)
    else:
        s["steamvr"].update({"supersampleManualOverride": True, "supersampleScale": 1.0})
        s["driver_vrmin"]["resolucionVRmin"] = True
    json.dump(s, open(f, "w"), indent=3)
    # Las ventanas de escritorio que en VRmin no se usan —los ajustes de SteamVR, y emparejar controles de Valve, que aparece
    # aunque su driver esté apagado— se crean al abrirlas y no al arrancar, ocultas: cada una es otro proceso de navegador de
    # ~400 MB. Se revisa cada vez porque las actualizaciones de SteamVR lo vuelven a poner
    for f in (Path(steamvr) / "resources/webhelperoverlays.json", Path(steamvr) / "drivers/lighthouse/resources/webhelperoverlays.json"):
        try:
            s = json.load(open(f))
        except Exception:
            continue
        w = [s[k] for k in ("settings_desktop", "pairing") if s.get(k, {}).get("preload")]
        for v in w:
            v["preload"] = False
        if w:
            json.dump(s, open(f, "w"), indent="\t")


if __name__ == "__main__":
    ajustar(*sys.argv[1:4])
