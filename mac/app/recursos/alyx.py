"""VRmin Lab: Half-Life: Alyx for Linux ARM64, natively on the Mac (burrow/alyx): no Windows and no translation.

Valve made this version for the Steam Frame. The content is the one of the Alyx installed from VRmin's Library; only its
ARM64 programs are missing (about 180 MB), and Steam for Mac downloads them with the owner's account. Its controllers go
through the Steam Frame's own SteamVR (burrow/steamvr), from Valve's package server. "prepare" gets what is missing, and "play" does that and opens the game. Everything goes to the "alyx" folder of VRmin's data. Of the game's
own folder only its saves are written: they are the same for both versions, so VRmin's Steam keeps them in Steam Cloud as
always, and a copy is kept from before each session that changed them.
"""
import fcntl
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess as sp
import sys
import tarfile
import tempfile
import threading
import time
import urllib.request
import ssl

sys.path.insert(0, str(Path(__file__).resolve().parent))
import vrchat as v   # (Steam for Mac: opening it, whether it is signed in)
from vrchat import DATA, MAC_STEAM, RES, tr

APP = "546560"
CONTENT = ("546561", "8549600223822564366")   # (depot and version of the content this runtime is known to open)
DEPOT = ("546564", "6315778923541000898")     # (the ARM64 programs of that same version)
BASE = DATA / "alyx"
BINS = ("game/bin/linuxsteamrtarm64", "game/hlvr/bin/linuxsteamrtarm64")
MIRROR = "https://deb.debian.org/debian/"
PACKAGES = ("libstdc++6 libgcc-s1 libogg0 libatomic1 libpcre2-8-0 libffi8 libmount1 libblkid1 libselinux1 libglib2.0-0t64 "
            "libpng16-16t64 libssl3t64 libudev1 libexpat1 libzstd1 libuuid1 libbz2-1.0 libdrm2 libbrotli1 libfribidi0 "
            "libpango-1.0-0 libfontconfig1 zlib1g libicu76").split()
# The Steam Frame's SteamVR, as Valve publishes it (647 MB; 173 MB of it are used)
STEAMVR = ("https://steamdeck-packages.steamos.cloud/archlinux-deckard-hotfixes/deckard-steamvr-rel-r27305959%2B11117191-1-aarch64.pkg.tar.zst",
           "a4244a0f2f6883c44d60ad4a599923032a51cbcebe0b42895a9bebdf53b29661")
# Quest 3, for the game's first start if the headset isn't on yet (tangents: left, right, down and up of each eye)
TANGENTS = "-1.376382 0.839100 -1.428148 0.965689 -0.839100 1.376382 -1.428148 0.965689"


def event(text):
    print("[Alyx] " + text, flush=True)
    if (BASE / "opening").exists():
        (BASE / "progress").write_text(text)   # (the headset shows it in its loading screen)


def arm64(path):
    try:
        with path.open("rb") as f:
            head = f.read(20)
        return head[:6] == b"\x7fELF\x02\x01" and head[18:20] == b"\xb7\x00"
    except OSError:
        return False


def find_game():
    """Alyx installed from VRmin's Library, on any drive, in the version this runtime knows."""
    main_apps = DATA / "prefijo/drive_c" / v.STEAM.parent / "steamapps"
    places = [main_apps]
    try:
        text = (main_apps / "libraryfolders.vdf").read_text(errors="replace")
        places += [Path(p[2:].replace("\\", "/").replace("//", "/")) / "steamapps"
                   for p in re.findall(r'"path"\s+"([^"]+)"', text) if p[:2].upper() == "Z:"]
    except OSError:
        pass
    for place in places:
        try:
            acf = (place / f"appmanifest_{APP}.acf").read_text(errors="replace")
        except OSError:
            continue
        state, folder = re.search(r'"StateFlags"\s+"(\d+)"', acf), re.search(r'"installdir"\s+"([^"/\\]+)"', acf)
        if not (state and folder and int(state[1]) & 4):
            continue
        game = place / "common" / folder[1]
        if not ((game / "game/hlvr/pak01_dir.vpk").is_file() and (game / "game/core/pak01_dir.vpk").is_file()):
            continue
        version = re.search(rf'"{CONTENT[0]}"\s*\{{\s*"manifest"\s+"(\d+)"', acf)
        if version and version[1] != CONTENT[1]:
            raise RuntimeError(tr("Steam actualizó Alyx y todavía no hay una versión ARM64 probada con ella.",
                                  "Steam updated Alyx and there isn't an ARM64 version tested with it yet."))
        return game
    raise RuntimeError(tr("Instalá Half-Life: Alyx desde la Biblioteca de VRmin.", "Install Half-Life: Alyx from VRmin's Library."))


# ---- what is missing ----
def get_depot():
    """The ARM64 programs, from Valve, by Steam for Mac: its console's download_depot, with the account it has."""
    place = BASE / "depot"
    if arm64(place / BINS[0] / "libengine2.so") and (place / BINS[1]).is_dir():
        return place
    binary = next((p for p in (MAC_STEAM / "Steam.AppBundle/Steam/Contents/MacOS/steam_osx",
                               Path("/Applications/Steam.app/Contents/MacOS/steam_osx"),
                               Path.home() / "Applications/Steam.app/Contents/MacOS/steam_osx") if p.is_file()), None)
    if not binary:
        raise RuntimeError(tr("No encontré Steam para Mac.", "Couldn't find Steam for Mac."))
    event(tr("Bajando los programas ARM64 de Alyx con Steam · 180 MB", "Downloading Alyx's ARM64 programs with Steam · 180 MB"))
    log = MAC_STEAM / "logs/console_log.txt"
    at = log.stat().st_size if log.exists() else 0
    sp.Popen([binary, "-console", "+download_depot", APP, *DEPOT], stdout=sp.DEVNULL, stderr=sp.DEVNULL, stdin=sp.DEVNULL)
    end = time.monotonic() + 3600
    done = False
    while not done:
        if time.monotonic() > end:
            raise RuntimeError(tr("Steam no terminó de bajar los programas ARM64.", "Steam didn't finish downloading the ARM64 programs."))
        time.sleep(1)
        if not log.exists():
            continue
        if log.stat().st_size < at:
            at = 0
        with log.open("rb") as f:
            f.seek(at)
            text = f.read()
        text = text[:text.rfind(b"\n") + 1]   # (whole lines)
        at += len(text)
        for line in text.decode(errors="replace").splitlines():
            if re.search("depot download failed|missing license|access denied", line, re.I):
                raise RuntimeError(tr("Steam no pudo bajar los programas ARM64: ", "Steam couldn't download the ARM64 programs: ") + line[-160:])
            done = done or ("depot download complete" in line.lower() and "depot_" + DEPOT[0] in line)
    for root in (MAC_STEAM, binary.parent):
        source = root / f"steamapps/content/app_{APP}/depot_{DEPOT[0]}"
        if arm64(source / BINS[0] / "libengine2.so"):
            shutil.rmtree(place, ignore_errors=True)
            for folder in BINS:
                (place / folder).parent.mkdir(parents=True, exist_ok=True)
                shutil.move(source / folder, place / folder)
            return place
    raise RuntimeError(tr("Steam no dejó los programas ARM64 donde siempre.", "Steam didn't leave the ARM64 programs where it always does."))


def open_url(url):
    certificates = "/etc/ssl/cert.pem"
    context = ssl.create_default_context(cafile=certificates if os.path.exists(certificates) else None)
    return urllib.request.urlopen(url, context=context, timeout=90)


def fetch(url):
    with open_url(url) as answer:
        return answer.read()


def unpack_deb(data, place):
    """A Debian package is an «ar» file, with its files in data.tar.* inside."""
    at = 8
    while data[:8] == b"!<arch>\n" and at + 60 <= len(data):
        name, size = data[at:at + 16].decode().strip().rstrip("/"), int(data[at + 48:at + 58])
        if name.startswith("data.tar"):
            with tarfile.open(fileobj=io.BytesIO(data[at + 60:at + 60 + size])) as tar:
                tar.extractall(place, filter="data")
            return
        at += 60 + size + size % 2
    raise RuntimeError("deb")


def get_libraries():
    """The Linux libraries the game expects from Steam's Linux, from Debian."""
    place = BASE / "debian"
    libraries = place / "usr/lib/aarch64-linux-gnu"
    if (place / "listo").is_file() and arm64(libraries / "libstdc++.so.6"):
        return libraries
    event(tr("Bajando las bibliotecas de Linux", "Downloading the Linux libraries"))
    found = {}
    for block in gzip.decompress(fetch(MIRROR + "dists/trixie/main/binary-arm64/Packages.gz")).decode().split("\n\n"):
        fields = dict(line.split(": ", 1) for line in block.splitlines() if ": " in line and line[0] != " ")
        if fields.get("Package") in PACKAGES:
            found[fields["Package"]] = fields
    if len(found) != len(PACKAGES):
        raise RuntimeError("Debian: " + ", ".join(sorted(set(PACKAGES) - set(found))))
    shutil.rmtree(place, ignore_errors=True)
    place.mkdir(parents=True)
    for name in PACKAGES:
        data = fetch(MIRROR + found[name]["Filename"])
        if hashlib.sha256(data).hexdigest() != found[name]["SHA256"]:
            raise RuntimeError("SHA-256: " + name)
        unpack_deb(data, place)
    (place / "listo").write_text("\n".join(f"{n} {found[n]['Version']}" for n in PACKAGES))
    return libraries


def wanted(name):
    """Of SteamVR, what its server uses: the program, what it knows of each controller, and its page to change them."""
    if re.match(r"bin/linuxarm64/(vrserver|vrclient\.so|libsteam_api\.so)$", name):
        return True
    if name.startswith("resources/"):
        if name.startswith("resources/rendermodels/"):
            return name.startswith("resources/rendermodels/oculus_quest")
        return not name.startswith(("resources/anims/", "resources/backgrounds/", "resources/reflections/"))
    return bool(re.match(r"drivers/[^/]+/(driver\.vrdrivermanifest$|resources/(input|localization|icons|settings)/)", name))


def get_steamvr():
    """SteamVR for ARM64, from Valve. It goes from the network to its folder, without a copy of the whole package."""
    place = BASE / "steamvr"
    version = place / "version.txt"
    if version.is_file() and version.read_text() == STEAMVR[1]:
        return place
    event(tr("Bajando SteamVR", "Downloading SteamVR"))
    new = BASE / "steamvr.new"
    shutil.rmtree(new, ignore_errors=True)
    new.mkdir(parents=True)
    unzstd = sp.Popen([RES / "alyx/unzstd"], stdin=sp.PIPE, stdout=sp.PIPE)
    failed = []

    def unpack():
        try:
            with tarfile.open(fileobj=unzstd.stdout, mode="r|") as tar:
                for item in tar:
                    name = item.name.partition("opt/steamvr/")[2]
                    if item.isfile() and name and wanted(name):
                        item.name = name
                        tar.extract(item, new, filter="data")
            while unzstd.stdout.read(1 << 20):
                pass
        except Exception as error:   # (whatever it is: with nobody reading, the download would wait forever)
            failed.append(error)
            unzstd.kill()

    worker = threading.Thread(target=unpack)
    worker.start()
    digest, done, last = hashlib.sha256(), 0, -1
    try:
        with open_url(STEAMVR[0]) as answer:
            size = int(answer.headers.get("Content-Length") or 0)
            while data := answer.read(1 << 20):
                digest.update(data)
                unzstd.stdin.write(data)
                done += len(data)
                if size and (now := 20 * done // size) != last:
                    last = now
                    event(tr("Bajando SteamVR", "Downloading SteamVR") + f" · {now * 5} %")
        unzstd.stdin.close()
    except BrokenPipeError:   # (unpacking failed: the reason is in «failed»)
        pass
    except BaseException:
        unzstd.kill()
        raise
    finally:
        worker.join()
    if unzstd.wait() or failed or digest.hexdigest() != STEAMVR[1] or not arm64(new / "bin/linuxarm64/vrserver"):
        raise RuntimeError(tr("SteamVR no se bajó entero.", "SteamVR didn't download whole.") + (f" {failed[0]}" if failed else ""))
    (new / "version.txt").write_text(STEAMVR[1])
    shutil.rmtree(place, ignore_errors=True)
    new.rename(place)
    return place


def set_up_steamvr(steamvr, libraries):
    """BASE/steamvr-mio: what is ours and stays when SteamVR changes: its settings, the player's bindings, VRmin's driver."""
    mine = BASE / "steamvr-mio"
    page = steamvr / "resources/webinterface/dashboard/controllerbinding.html"   # (so that it opens in any browser)
    shutil.copyfile(RES / "steamvr_editor.js", page.with_name("vrmin.js"))
    text = page.read_text()
    if "vrmin.js" not in text:
        page.write_text(text.replace("<head>", '<head><script src="vrmin.js"></script>', 1))
    for folder in ("config", "log", "home", "vrmin/bin/linuxarm64"):
        (mine / folder).mkdir(parents=True, exist_ok=True)
    (mine / "vrmin/driver.vrdrivermanifest").write_text(json.dumps(
        {"alwaysActivate": True, "name": "vrmin", "directory": "", "resourceOnly": False, "hmd_presence": ["*.*"]}))
    (mine / "vrmin/bin/linuxarm64/driver_vrmin.so").touch()   # (the real one is inside svr_host)
    (mine / "openvrpaths.vrpath").write_text(json.dumps(
        {"config": [str(mine / "config")], "log": [str(mine / "log")], "runtime": [str(steamvr)], "version": 1, "jsonid": "vrpathreg",
         "external_drivers": [str(mine / "vrmin")]}))
    file = mine / "config/steamvr.vrsettings"
    try:
        settings = json.loads(file.read_text())
    except (OSError, ValueError):
        settings = {}
    # (only its server: VRmin takes the image from the game, and there are no other programs for Linux here)
    settings.setdefault("steamvr", {}).update(
        forcedDriver="vrmin", activateMultipleDrivers=False, enableHomeApp=False, startMonitorFromAppLaunch=False,
        startCompositorFromAppLaunch=False, startDashboardFromAppLaunch=False)
    file.write_text(json.dumps(settings, indent=1))
    shutil.rmtree(mine / "lib", ignore_errors=True)
    link_libraries(mine / "lib", (steamvr / "bin/linuxarm64", libraries))
    (mine / "lib/vrserver").symlink_to(steamvr / "bin/linuxarm64/vrserver")
    return mine


def link(source, target, skip=()):
    target.mkdir(parents=True, exist_ok=True)
    for item in source.iterdir():
        if item.name.lower() not in skip and not item.name.startswith("."):
            (target / item.name).symlink_to(item)


def link_libraries(guest, folders):
    guest.mkdir()
    for folder in folders:
        for f in sorted(folder.glob("*.so*")):
            if f.name.startswith(("libvulkan_freedreno", "libmimalloc")) or not arm64(f):
                continue
            # (as the game asks for them: libz.so.1.3.1 is also libz.so.1 and libz.so)
            names = {f.name, f.name.split(".so")[0] + ".so"} | {m[0] for m in [re.match(r".*\.so\.\d+", f.name)] if m}
            for name in names:
                if not os.path.lexists(guest / name):
                    (guest / name).symlink_to(f.resolve())
    if not (guest / "libSDL2-2.0.so.0").exists() and (guest / "libSDL2.so").exists():
        (guest / "libSDL2-2.0.so.0").symlink_to("libSDL2.so")


def saves(game):
    folder = game / "game/hlvr"
    found = next((d for d in folder.iterdir() if d.name.lower() == "save"), folder / "save")
    found.mkdir(exist_ok=True)
    return found


def back_up(game):
    """A copy of the saves as they are now, if they changed since the last one. The newest three stay."""
    source, place = saves(game), BASE / "partidas"
    place.mkdir(parents=True, exist_ok=True)
    look = lambda d: sorted((str(f.relative_to(d)), f.stat().st_size, int(f.stat().st_mtime)) for f in d.rglob("*") if f.is_file())
    copies = sorted(d for d in place.iterdir() if re.fullmatch(r"\d{8}-\d{6}", d.name))
    now = look(source)
    if not now or (copies and look(copies[-1]) == now):
        return
    new = place / "nueva"
    shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(source, new)   # (with their dates)
    copies.append(new.rename(place / time.strftime("%Y%m%d-%H%M%S")))
    for old in copies[:-3]:
        shutil.rmtree(old)


def build(game, depot, libraries):
    """BASE/runtime: our programs, and a folder with the shape of the game made of links to the real one."""
    ours = RES / "alyx"
    stamp = json.dumps([str(game), DEPOT[1], [hashlib.sha256((ours / f).read_bytes()).hexdigest() for f in ("alyx_host", "svr_host", "puente", "ventana", "libalyxloading.dylib", "vr_fidelity_levels_override.csv")]])
    runtime = BASE / "runtime"
    try:
        if (runtime / "version.json").read_text() == stamp:
            return runtime
    except OSError:
        pass
    event(tr("Preparando Alyx ARM64", "Preparing Alyx ARM64"))
    new = BASE / "runtime.new"
    shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(ours, new)
    (new / "ventana").rename(new / "Half-Life Alyx")   # (the name it has in the Dock)
    for program in ("alyx_host", "svr_host", "puente", "Half-Life Alyx"):
        (new / program).chmod(0o755)
    link_libraries(new / "guest-lib", (depot / BINS[0], depot / BINS[1], libraries))
    root = new / "native-game"
    link(game / "game", root / "game", ("bin", "hlvr"))
    link(game / "game/bin", root / "game/bin", ("linuxsteamrtarm64",))
    link(game / "game/hlvr", root / "game/hlvr", ("bin", "cfg", "save", "shadercache", "gameinfo.gi", "vr_fidelity_levels_override.csv"))
    link(game / "game/hlvr/bin", root / "game/hlvr/bin", ("linuxsteamrtarm64",))
    for folder in BINS:
        (root / folder).symlink_to(depot / folder)
    (root / "game/hlvr/vr_fidelity_levels_override.csv").symlink_to("../../../vr_fidelity_levels_override.csv")
    (root / "steam_appid.txt").write_text(APP + "\n")
    shutil.copyfile(game / "game/hlvr/gameinfo.gi", root / "game/hlvr/gameinfo.gi")
    (root / "game/hlvr/shadercache/vulkan").mkdir(parents=True)
    # Its settings are its own (it starts with a copy of the Windows ones); the saves, the same
    mine = BASE / "cfg"
    if not mine.is_dir():
        shutil.rmtree(BASE / "cfg.new", ignore_errors=True)
        shutil.copytree(game / "game/hlvr/cfg", BASE / "cfg.new")
        (BASE / "cfg.new").rename(mine)
    (root / "game/hlvr/cfg").symlink_to(mine)
    (root / "game/hlvr/save").symlink_to(saves(game))
    sys.path.insert(0, str(new))
    from prepare_native_ui import prepare   # (hides, in a copy of two menu files, an option this version can't draw)
    prepare(game, root)
    # What it already learned (compiled shaders) stays if it is still good: manage_cache.py checks it
    for name in ("preparation/cache", "preparation/recorded.foz", "native-vr-settings.txt"):
        old = runtime / name
        if old.is_dir():
            shutil.copytree(old, new / name, dirs_exist_ok=True)
        elif old.is_file():
            shutil.copyfile(old, new / name)
    sp.run([sys.executable, new / "preparation/install_cache.py", new], check=True)
    (new / "version.json").write_text(stamp)
    shutil.rmtree(runtime, ignore_errors=True)
    new.rename(runtime)
    return runtime


def prepare():
    game = find_game()
    sp.run(["/bin/bash", RES / "cerrar.sh"], env=dict(os.environ, VRMIN_VOILE_SIGUE="1"), stdout=sp.DEVNULL, stderr=sp.DEVNULL)
    v.HOME.mkdir(parents=True, exist_ok=True)
    v.open_steam()   # (the game asks it whose it is, as on Linux)
    libraries = get_libraries()
    return game, build(game, get_depot(), libraries), get_steamvr(), libraries


# ---- playing ----
def memory():
    """This Mac's, in MB."""
    return int(sp.run(["/usr/sbin/sysctl", "-n", "hw.memsize"], stdout=sp.PIPE, stderr=sp.DEVNULL, text=True).stdout or 8 << 30) >> 20


def textures(megabytes):
    """The game takes as its own for textures two thirds of the Mac's memory, which the Mac shares with everything else. With
    8 GB it reached 6.5, and macOS moved it to the disk and back while playing. Up to 24 GB, an eighth."""
    size = str(megabytes // 8)
    return ["+r_texture_pool_size", size, "+r_max_texture_pool_size", size] if megabytes <= 24576 else []


def environment(runtime, session, eye, fps):
    here = runtime / "preparation"
    replay = [here / "alyx.foz"] + ([here / "recorded.foz"] if (here / "recorded.foz").is_file() else [])
    clean = {k: x for k, x in os.environ.items() if not k.startswith(("VERANTYX_", "KL_", "MVK_", "ALYX_", "DYLD_"))}
    for folder in ("workers", "tmp", "xdg"):
        (here / "cache" / folder).mkdir(parents=True, exist_ok=True)
    return dict(
        clean, KL_MVK_DIR=str(runtime / "moltenvk-game"),
        VERANTYX_SHADER_DIR=str(runtime), VERANTYX_SETTINGS_FILE=str(runtime / "native-vr-settings.txt"),
        VERANTYX_SHARED_FRAME=str(BASE / "cuadros.dat"), VERANTYX_NATIVE_QUIT_FILE=str(session / "salir"),
        VERANTYX_NATIVE_GAME_DIR=str(runtime / "native-game/game/hlvr"), VERANTYX_NATIVE_EXPOSURE_EV="0",   # (the image as the game makes it: VeRantyx halves its light, and here it was too dark)
        VERANTYX_OUTPUT_EYE_WIDTH=str(eye[0]), VERANTYX_OUTPUT_EYE_HEIGHT=str(eye[1]), VERANTYX_DISPLAY_HZ=str(fps),
        VERANTYX_SYNC_TRACKING="1", VERANTYX_SHARED_FRUSTUM="1", VERANTYX_BENCH="0", VERANTYX_ASYNC_PIPELINES="1",
        KL_VK_ASYNC_PIPELINES="1", KL_VK_ASYNC_CACHE_DIR=str(here / "cache/workers"), KL_VK_PIPELINE_ARCHIVE=str(here / "cache/native.bin"),
        KL_VK_PRIVATE_CACHE="1", KL_VK_ALYX_STATIC_COLOR_WRITE="1", MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS="0", MVK_CONFIG_LOG_LEVEL="1",
        KL_VK_FOZ_REPLAY=":".join(map(str, replay)), KL_VK_FOZ_RECORD=str(here / "recorded.next.foz"), KL_VK_FOZ_DIR=str(here),
        KL_VK_FOZ_RECORD_SYNC="0", KL_VK_FOZ_REPLAY_BLOCK="1", KL_VK_FOZ_THREADS="3", KL_VK_ASYNC_THREADS="3", KL_VK_ASYNC_GAME_THREADS="3",
        KL_VK_FOZ_REBUILD_CACHE="1", KL_VK_FOZ_SLOW_MS="0", KL_MEM_TOTAL_MB=str(memory()), ALYX_PREWARM_PROGRESS=str(session / "progreso.json"),
        XDG_CACHE_HOME=str(here / "cache/xdg"), TMPDIR=str(here / "cache/tmp") + "/")


def merge_recordings(runtime):
    """The shaders met while playing join the list to prepare the next time."""
    here = runtime / "preparation"
    if (here / "recorded.next.foz").is_file() and (here / "recorded.next.foz").stat().st_size:
        sp.run([sys.executable, here / "merge_recordings.py", here / "recorded.foz", here / "recorded.next.foz"])


def wait_for(file, process, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end and process.poll() is None:
        if file.is_file():
            return True
        time.sleep(.2)
    return file.is_file()


def play(log, arguments):
    game, runtime, steamvr, libraries = prepare()
    vr = set_up_steamvr(steamvr, libraries)
    here = runtime / "preparation"
    back_up(game)
    merge_recordings(runtime)
    with tempfile.TemporaryDirectory(dir="/private/tmp" if Path("/private/tmp").is_dir() else None, prefix="vrmin-alyx-") as tmp:
        session = Path(tmp)
        (BASE / "cuadros.dat").unlink(missing_ok=True)
        fingers = dict(VRMIN_FINGERS=str(session / "dedos"))
        loading = dict(VERANTYX_NATIVE_LOADING_FILE=str(session / "cargando.json"), VERANTYX_NATIVE_STAGE_FILE=str(session / "sala.json"))
        bridge = sp.Popen([runtime / "puente", BASE / "cuadros.dat", session], stdout=log, stderr=log, stdin=sp.DEVNULL,
                          env=dict(os.environ, **fingers, **loading, VRMIN_LOADING=str(runtime / "libalyxloading.dylib"), VRMIN_LOADING_GAME=str(game / "game/hlvr")))
        host = server = window = None
        frames = Frames(BASE / "cuadros.dat")
        try:
            if not wait_for(session / "pantalla", bridge, 40):
                raise RuntimeError(tr("El servidor de VRmin no respondió: encendelo desde VRmin Host.", "VRmin's server didn't answer: turn it on in VRmin Host."))
            width, height, fps = map(int, (session / "pantalla").read_text().split())
            tangents = BASE / "vr_verantyx_tangents.txt"
            if not (session / "visor").is_file():
                event(tr("Esperando al visor", "Waiting for the headset"))
            if not wait_for(session / "visor", bridge, 5 if tangents.is_file() else 90) and not tangents.is_file():
                tangents.write_text(TANGENTS + "\n")
            shared = dict(VR_PATHREG_OVERRIDE=str(vr / "openvrpaths.vrpath"), VRMIN_SVR_TMP=str(session))
            server = sp.Popen([runtime / "svr_host", "--libdir", vr / "lib", steamvr / "bin/linuxarm64/vrserver", "--keepalive"], cwd=steamvr,
                              env=dict(os.environ, **shared, HOME=str(vr / "home"), VRMIN_POSES=str(BASE / "cuadros.dat")), stdout=log, stderr=log, stdin=sp.DEVNULL)
            sp.run([sys.executable, here / "manage_cache.py", "verify"], stdout=log, stderr=log, check=True)
            event(tr("Preparando los gráficos", "Preparing the graphics"))
            host = sp.Popen([runtime / "alyx_host", "--libdir", runtime / "guest-lib", "--game", runtime / "native-game", "--", "-vr", "-steam", "-novid",
                             "-net_no_parallel_build", "-noasserts", "-nopassiveasserts", "-vulkan", "-nowindow", "+vr_fidelity_level_auto", "1",
                             *textures(memory()), "+map", "startup", *arguments],
                            cwd=runtime / "native-game", env=dict(environment(runtime, session, (width, height), fps), **shared, VRMIN_STEAMVR=str(steamvr / "bin/linuxarm64/vrclient.so"), **fingers,
                                     # (without who draws the loading room, the game would wait for it)
                                     **(loading if (session / "carga").is_file() else {})), stdout=log, stderr=log, stdin=sp.DEVNULL)
            window = sp.Popen([runtime / "Half-Life Alyx", BASE / "cuadros.dat"], stdout=log, stderr=log, stdin=sp.DEVNULL)
            last = None
            while host.poll() is None:
                if bridge.poll() is not None:
                    raise RuntimeError(tr("Se cortó la conexión con VRmin.", "The connection to VRmin was lost."))
                last = show_progress(session / "progreso.json", last)
                frames.still()
                time.sleep(.5)
            if host.returncode:
                raise RuntimeError(f"Alyx · {host.returncode}")
        finally:
            stop(host, session / "salir", 10 if frames.still() > 5 else 40)   # (stuck, it wouldn't hear it)
            if window:
                window.kill()
                window.wait()
            if server:   # (each change of the controllers is saved as it is made)
                server.kill()
                server.wait()
            bridge.terminate()
            bridge.wait()
            merge_recordings(runtime)
            (BASE / "cuadros.dat").unlink(missing_ok=True)


def show_progress(file, last):
    try:
        p = json.loads(file.read_text())
    except (OSError, ValueError):
        return last
    now = p.get("state"), 100 * p.get("done", 0) // (p.get("total") or 1) // 5
    if now != last and now[0] == 1 and p.get("total"):
        event(tr(f"Preparando los gráficos · {now[1] * 5} %", f"Preparing the graphics · {now[1] * 5} %"))
    elif now != last and now[0] in (2, 3):
        event(tr("Gráficos listos", "Graphics ready"))
    return now


class Frames:
    """For how long the game hasn't drawn anything, in seconds."""
    def __init__(self, file):
        self.file, self.last, self.since = file, None, time.monotonic()

    def still(self):
        try:
            with self.file.open("rb") as f:
                now = f.read(68)[64:]   # (the numbers of its two images: see puente.cpp)
                f.seek(64 + 88 + 4096 * 4096 * 8)
                now += f.read(4)
        except OSError:
            now = None
        if now != self.last:
            self.last, self.since = now, time.monotonic()
        return time.monotonic() - self.since


def stop(host, quit_file, patience):
    """As from its own menu, so it saves; if it doesn't answer, by force."""
    if not host or host.poll() is not None:
        return
    quit_file.with_suffix(".new").write_text("quit\n")
    quit_file.with_suffix(".new").rename(quit_file)
    for seconds, end in ((patience, host.terminate), (5, host.kill)):
        try:
            return host.wait(seconds)
        except sp.TimeoutExpired:
            end()
    host.wait()


def main(action, *arguments):
    if action not in ("prepare", "play"):
        raise ValueError(action)
    BASE.mkdir(parents=True, exist_ok=True)
    (DATA / "logs").mkdir(exist_ok=True)
    def close(*_):   # («Cerrar»: through the finally blocks, where a second one can't cut them short)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        sys.exit(0)
    signal.signal(signal.SIGTERM, close)
    with (BASE / "session.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError(tr("Alyx ARM64 ya está abierto o preparándose.", "Alyx ARM64 is already open or getting ready."))
        sp.run(["/usr/bin/pkill", "-9", "-f", str(BASE / "runtime") + "/"])   # (a game left behind)
        if action == "prepare":
            prepare()
            return event(tr("Alyx ARM64 está listo", "Alyx ARM64 is ready"))
        try:
            (BASE / "opening").touch()
            event(tr("Abriendo Alyx", "Opening Alyx"))
            with (DATA / "logs/alyx.log").open("wb", buffering=0) as log:
                play(log, arguments)
            (BASE / "progress").unlink(missing_ok=True)
        except SystemExit:
            (BASE / "progress").unlink(missing_ok=True)
            raise
        except Exception as error:   # (the headset shows it for a while)
            (BASE / "progress").write_text(tr("No se pudo abrir Alyx: ", "Couldn't open Alyx: ") + str(error)[:160])
            raise
        finally:
            (BASE / "opening").unlink(missing_ok=True)
            if (v.HOME / "steam_mac").exists():   # (opened by VRmin)
                v.close_steam()
        event(tr("Alyx se cerró", "Alyx closed"))


if __name__ == "__main__":
    try:
        main(*sys.argv[1:])
    except (OSError, RuntimeError, ValueError, TypeError, sp.SubprocessError, KeyError) as error:
        try:
            with (DATA / "logs/alyx.log").open("a") as log:
                log.write(f"\n[Alyx] {error}\n")
        except OSError:
            pass
        event(tr("No se pudo abrir Alyx: ", "Couldn't open Alyx: ") + str(error)[:200] + " · logs/alyx.log")
        sys.exit(1)
