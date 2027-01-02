"""VRmin Lab: VRChat with one click.

Easy Anti-Cheat has no Mac version, but it has one for Linux, so VRChat runs in Voile's Linux engine (its own Wine). The
game is the one installed from VRmin's Library. Inside the engine there is no second Steam: Valve's Linux steamclient
talks to Steam for Mac, which has to be open and signed in (the way Passport does it). "play" does everything that is
missing: gets the engine, installs and opens Steam for Mac, closes VRmin's Windows Steam to free memory, opens SteamVR
and then the game. "flat" does the same without SteamVR or the headset: VRChat in a window of the Mac.
"""
import base64
import fcntl
import hashlib
import json
import os
import re
from pathlib import Path
import resource
import shutil
import signal
import subprocess as sp
import sys
import tempfile
import time
import zipfile

VERSION = "v26.3.0-28"
DIGEST = "c78a0422e153bece1366054dd9c0882d3de838b86a276fb0a47f232c39cc4ae5"
ARCHIVE = f"voile-{VERSION}"
URL = f"https://github.com/Zagrios/Voile/releases/download/{VERSION}/{ARCHIVE}.tar.xz"
RES = Path(__file__).resolve().parent
sys.path.insert(0, str(RES))
sys.dont_write_bytecode = True   # (nothing new inside the signed app)
from ajustes_steamvr import ajustar
DATA = Path(os.environ.get("QVB_DATA", Path.home() / "Library/Application Support/QuestVRBridge")).resolve()
BASE = DATA / "voile"
ENGINE = BASE / VERSION / "linux"
HOME = BASE / "VRChat"
PREFIX = HOME / "prefix"
C = PREFIX / "drive_c"
STEAM = Path("Program Files (x86)/Steam/steam.exe")
XR = r"C:\questvrbridge"
STEAMVR = DATA / "prefijo/drive_c" / STEAM.parent / "steamapps/common/SteamVR"
STEAMVR_WIN = r"Z:\opt\steamvr"
SERVER = {False: "virgl_test_server", True: "virgl_test_server_vrmin"}   # (by vr: see provision_graphics)
APP = "438100"
CLIENT = BASE / "steamclient"
MAC_STEAM = Path.home() / "Library/Application Support/Steam"
CDN = "https://client-update.steamstatic.com"
LANG = os.getenv("VRMIN_LANG") == "es"
# The engine repeated a "pop" when a signal arrived between two that it translates as one, and the game crashed while
# opening. Source and explanation: mac/wine/voile/senales.s
PATCHES = {"engine/fexdarwin-run": [(0xa45d4, "3211e595ab103615b6b42a21d830d01f020d429abe87c25602633befa7406d59", base64.b64decode(
    "DwCA0igAQPkIAUD5KAYAtAkBQLkKAQmLTAAIy0kBQPmfAQnrYgUAVAAAgFJLGUC5CwUANEkFQPlMHUC5SgEMi00BQDntADg3rn0E"
    "U6wNftOMEQCRzQUAES4AgFIQAAAUvwEDccIAAFRMBYA5jPV+060VQJNOAIBSCQAAFKEAAFRMEYC4TVGAuC4BgFIEAAAUTBFA+E2R"
    "QPguAoBSqQEJi4gBCItKAQ6LHwEC6ygBAFRpAAD57wMIqp8BAPEAAJ8apAlA+gAEnxprBQBxofv/VP8BAusACEB64BefGsADX9Y=")),
    # Where the engine puts memory when the program lets it choose ("fit", in LKD's mm.c): always whole 16 KiB pages of the
    # Mac, as it already did for shared memory. Something else could start in the middle of one, and then Wine couldn't put
    # a small shared section next to it: SteamVR's menu crashed again and again. "cbz w9" becomes "nop".
    (0x21b70, "99ebf653018652eac3dc079dda6faa2388f9a818199c904be5feffacaff885ac", bytes.fromhex("1f2003d5"))],
    # The graphics server gives each program's process one end of a socket, for the notices that the GPU finished, and closed
    # its own copy right away: macOS takes a socket that is only inside a message for a lost one and can cut it there. That
    # program then never heard from the GPU again, and froze. Now the copy stays open: "bl close" becomes "nop".
    "graphics/lib/libvirglrenderer.1.dylib": [(0x176a24, "afe4c7a4008800e0afb1e4e7c862dba8de9dc88569114a33a0df65587f85c864",
                                              bytes.fromhex("1f2003d5"))]}


def tr(es, en):
    return es if LANG else en


def event(text):
    print("[VRChat] " + text, flush=True)
    if (HOME / "launching").exists():
        (HOME / "progress").write_text(text)   # (the headset shows it in its loading screen)


def validate(folder):
    if json.loads((folder / "runtime.json").read_text())["version"] != VERSION:
        raise ValueError("Voile version")
    for name in ("engine/fexdarwin-run", "engine/wsd", "wine/bin/wine", "wine/bin/wineserver",
                 "graphics/bin/virgl_test_server", "graphics/libexec/virgl_render_server",
                 "graphics/dxmt-native.framework/Versions/A/dxmt-native", "guest/steam-hostpid.so", "root/usr/bin/dash"):
        if not (folder / "linux" / name).is_file():
            raise FileNotFoundError(name)


def check_shared_memory():
    # LKD transfers pipe metadata through a 16 KiB POSIX shm object before
    # Wine can start. Report a denied operation before downloading the engine.
    import _posixshmem
    name = "/vrm-" + os.urandom(8).hex()
    try:
        fd = _posixshmem.shm_open(name, os.O_CREAT | os.O_EXCL | os.O_RDWR, 0o600)
        try:
            _posixshmem.shm_unlink(name)
            os.ftruncate(fd, 16384)
        finally:
            os.close(fd)
    except PermissionError as error:
        raise RuntimeError(tr("macOS bloqueó la memoria compartida (shm_open).",
                              "macOS denied shared memory (shm_open).")) from error


def install():
    if ENGINE.parent.exists():
        validate(ENGINE.parent)
        return
    if shutil.disk_usage(BASE).free < 4_000_000_000:
        raise RuntimeError(tr("Liberá 4 GB para preparar Voile.", "Free 4 GB to prepare Voile."))
    event(tr("Descargando Voile · 605 MB", "Downloading Voile · 605 MB"))
    with tempfile.TemporaryDirectory(dir=BASE) as tmp:
        archive = Path(tmp) / "release.tar.xz"
        sp.run(["/usr/bin/curl", "--proto", "=https", "--proto-redir", "=https", "-fsSL",
                "--max-time", "1200", "--retry", "2", "-o", archive, URL], check=True)
        sha = hashlib.sha256()
        with archive.open("rb") as f:
            for chunk in iter(lambda: f.read(1024 * 1024), b""):
                sha.update(chunk)
        if sha.hexdigest() != DIGEST:
            raise RuntimeError("Voile SHA-256 mismatch")
        event(tr("Verificando el motor", "Checking engine"))
        sp.run(["/usr/bin/tar", "-xf", archive, "-C", tmp, ARCHIVE + "/linux",
                ARCHIVE + "/runtime.json", ARCHIVE + "/licenses"], check=True)
        validate(Path(tmp) / ARCHIVE)
        (Path(tmp) / ARCHIVE).rename(ENGINE.parent)


def fix_engine():
    for name, patches in PATCHES.items():
        file = ENGINE / name
        code = bytearray(file.read_bytes())
        before = bytes(code)
        for at, old, new in patches:
            end = at + len(new)
            if code[at:end] == new:
                continue
            if hashlib.sha256(code[at:end]).hexdigest() != old:
                raise RuntimeError(tr("El motor no es el esperado.", "Unexpected engine."))
            code[at:end] = new
        if code == before:
            continue
        fixed = file.with_name(file.name + ".new")
        fixed.write_bytes(code)
        fixed.chmod(0o755)
        sp.run(["/usr/bin/codesign", "--force", "--sign", "-", "--identifier", file.name, fixed], check=True)
        fixed.replace(file)


def crashes():
    return set(C.glob("users/*/AppData/Local/Temp/VRChat/VRChat/Crashes/*/crash.dmp"))


def guest(args, sockets=None, game=None, vr=True):
    bindings = {"/home/user": str(HOME), "/opt/wine": str(ENGINE / "wine") + ":ro",
                # Preloaded in every guest process: gives Steam the real pid of the game.
                "/opt/obelisk": str(ENGINE / "guest") + ":ro"}
    settings = dict(HOME="/home/user", USER="user", LOGNAME="user", LANG="en_US.UTF-8",
                    PATH="/opt/wine/bin:/usr/bin:/bin", WINEPREFIX="/home/user/prefix",
                    WINEARCH="win64", WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d")
    zone = Path("/etc/localtime")
    if zone.exists():   # (the rule that ends the Mac's zone file: the guest has none and everything ran in UTC)
        rule = zone.read_bytes().rstrip(b"\n").rsplit(b"\n", 1)[-1]
        if re.fullmatch(rb"[\w<>+:,./-]{3,60}", rule):
            settings["TZ"] = rule.decode()
    if sockets:
        # These are ABI paths inside the Voile guest, not macOS applications.
        # Expose only the installed SteamVR runtime from the desktop prefix.
        # Its settings and logs stay in the guest's private drive.
        if vr:
            bindings["/opt/steamvr"] = str(STEAMVR) + ":ro"
            settings["XR_RUNTIME_JSON"] = STEAMVR_WIN + r"\steamxr_win64.json"
        bindings["/opt/steam"] = str(CLIENT) + ":ro"
        bindings["/opt/game"] = str(game)
        bindings["/run/obelisk"] = str(sockets)
        settings.update(VTEST_SOCKET_NAME="/run/obelisk/vtest.sock", NPT_DEBUG="force_vtest",
                        NPT_PRESENT_QUEUE="3",
                        SteamAppId=APP, SteamGameId=APP,
                        # where Steam for Mac listens (what it gives to the games it opens itself)
                        Steam3Master="127.0.0.1:57343", SteamClientService="127.0.0.1:57344")
        settings["WINEDLLOVERRIDES"] += ";d3d11,dxgi,d3d12=n"
    if any(";" in v or "\n" in v or v.endswith(":ro") and k == "/home/user" for k,v in bindings.items()):
        raise ValueError("Invalid Voile data path")
    env = dict(PATH="/usr/bin:/bin", FEXDARWIN_LKD="1", FEXDARWIN_ROOT=str(ENGINE / "root"),
               FEXDARWIN_ROOT_RO="1", FEXDARWIN_SUPERVISOR_PID=str(os.getpid()),
               FEXDARWIN_BIND=";".join(f"{k}={v}" for k,v in bindings.items()))
    cmd = [ENGINE / "engine/fexdarwin-run", "--cwd", "/home/user"]
    for key,value in settings.items():
        cmd += ["--env", f"{key}={value}"]
    return cmd + args, env


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()


def probe(log, boot=True):
    HOME.mkdir(exist_ok=True)
    command = "uname -m && /opt/wine/bin/wine --version"
    if boot:
        command += " && wine wineboot -u && wine cmd.exe /c ver && wineserver -w"
    cmd,env = guest(["/bin/sh", "-c", command])
    event(tr("Probando Linux y Wine", "Testing Linux and Wine"))
    deadline = time.monotonic() + 420   # (the first prefix takes a minute or more on a base M1 or M2)
    proc = sp.Popen(cmd, env=env, stdout=log, stderr=log, stdin=sp.DEVNULL)
    try:
        with (DATA / "logs/vrchat.log").open("rb") as reader:
            tail = b""
            while True:
                status = proc.poll()
                tail += reader.read(65536)
                if b"sendmsg: Operation not permitted" in tail:
                    raise RuntimeError(tr("macOS rechazó sendmsg durante el inicio de Wine.",
                                          "macOS denied sendmsg during Wine startup."))
                tail = tail[-80:]
                if status is not None:
                    if status:
                        raise RuntimeError(f"Wine · {status}")
                    break
                if time.monotonic() >= deadline:
                    raise RuntimeError(tr("Wine tardó más de 7 minutos.", "Wine took over 7 minutes."))
                time.sleep(.25)
    finally:
        stop(proc)
    if boot and not (PREFIX / "system.reg").is_file():
        raise RuntimeError(tr("Wine no pudo crear el prefijo.", "Wine could not create the prefix."))


def provision_steamvr(resources):
    bridge = C / "questvrbridge"
    for name in ("bin/win64/vrstartup.exe", "bin/vrclient_x64.dll", "steamxr_win64.json", "steamxr_win32.json"):
        if not (STEAMVR / name).is_file():
            raise RuntimeError(tr("Instalá SteamVR en VRmin primero.", "Install SteamVR in VRmin first."))
    for folder in ("openvr/config", "openvr/logs"):
        (bridge / folder).mkdir(parents=True, exist_ok=True)
    shutil.copytree(resources / "steamvr/driver_vrmin", bridge / "driver_vrmin", dirs_exist_ok=True)
    # Keep the native DXMT driver untouched. Only the isolated guest uses VRS1 pixels.
    shutil.copyfile(resources / "steamvr/driver_voile.dll",
                    bridge / "driver_vrmin/bin/win64/driver_vrmin.dll")
    ajustar(bridge / "openvr/config/steamvr.vrsettings", "", STEAMVR)
    paths = C / "users/crossover/AppData/Local/openvr"   # (the name this Wine gives to its user)
    paths.mkdir(parents=True, exist_ok=True)
    (paths / "openvrpaths.vrpath").write_text(json.dumps(dict(
        jsonid="vrpathreg", version=1, runtime=[STEAMVR_WIN],
        config=[XR + r"\openvr\config"], log=[XR + r"\openvr\logs"], external_drivers=[XR + r"\driver_vrmin"])))


def place(source, target):
    """Copies a program or library next to its place and moves it there: never written over while something runs it."""
    new = target.with_suffix(".vrmin-new")
    shutil.copyfile(source, new)
    new.chmod(0o755)
    new.replace(target)


def provision_graphics(resources, vr):
    # SteamVR shares textures between programs (the game, its compositor and VRmin's driver), which Voile's graphics don't
    # do: for VR, the same ones with that added (mac/wine/voile/compartir.patch). Without SteamVR, Voile's own.
    ours = resources / "wine/voile"
    for dll in ("dxgi.dll", "d3d11.dll", "d3d12.dll"):
        place((ours if vr else ENGINE / "windows") / dll, C / "windows/system32" / dll)
    place(ENGINE / "wine/lib/wine/x86_64-windows/nptunix.dll", C / "windows/system32/nptunix.dll")
    if vr:
        place(ours / "virgl_test_server", ENGINE / "graphics/bin" / SERVER[True])


def provision(resources, vr=True):
    if vr:
        provision_steamvr(resources)
    provision_graphics(resources, vr)
    # No Steam in here: only Valve's two libraries where the registry points, which Wine hands over to the Linux one.
    source, target = DATA / "prefijo/drive_c" / STEAM.parent, C / STEAM.parent
    if (target / "steam.exe").exists():
        shutil.rmtree(target)   # (an earlier test installed a whole Steam here)
    target.mkdir(parents=True, exist_ok=True)
    for dll in ("steamclient.dll", "steamclient64.dll"):
        if not (source / dll).is_file():
            raise RuntimeError(tr("Instalá Steam en VRmin primero.", "Install Steam in VRmin first."))
        shutil.copyfile(source / dll, target / dll)
    (HOME / ".steam").mkdir(exist_ok=True)
    link = HOME / ".steam/sdk64"
    if not link.is_symlink():
        link.symlink_to("/opt/steam/linux64")
    # Without an IPv6 route the game waits 20 s for each IPv6 address before trying IPv4: ask only for IPv4
    resolver = ENGINE / "root/etc/resolv.conf"
    if "no-aaaa" not in resolver.read_text():
        with resolver.open("a") as f:
            f.write("options no-aaaa\n")


def find_game():
    """VRChat installed from VRmin's Library, on any drive."""
    main_apps = DATA / "prefijo/drive_c" / STEAM.parent / "steamapps"
    places = [main_apps]
    try:
        text = (main_apps / "libraryfolders.vdf").read_text(errors="replace")
        places += [Path(p[2:].replace("\\", "/").replace("//", "/")) / "steamapps"
                   for p in re.findall(r'"path"\s+"([^"]+)"', text) if p[:2].upper() == "Z:"]
    except OSError:
        pass
    for place in places:
        try:
            state = re.search(r'"StateFlags"\s+"(\d+)"', (place / f"appmanifest_{APP}.acf").read_text(errors="replace"))
        except OSError:
            continue
        game = place / "common/VRChat"
        if state and int(state[1]) & 4 and (game / "start_protected_game.exe").is_file():
            return game
    raise RuntimeError(tr("Instalá VRChat desde la Biblioteca de VRmin.", "Install VRChat from VRmin's Library."))


def ask(text, button):
    """A question on the Mac's screen; anything but the button is a no."""
    script = 'on run a\nbutton returned of (display dialog (item 1 of a) with title "VRmin" buttons {item 2 of a, item 3 of a} default button 2)\nend run'
    answer = sp.run(["/usr/bin/osascript", "-e", script, text, tr("Ahora no", "Not now"), button],
                    stdout=sp.PIPE, stderr=sp.DEVNULL, text=True)
    return answer.stdout.strip() == button


def install_steam():
    """Steam for Mac, from Valve, only after asking, and only if it is signed by Valve."""
    if not ask(tr("VRChat se conecta con Steam para Mac, que es gratis y no está en esta Mac. ¿Lo instalo? "
                  "Se baja de Valve y después entrás con tu cuenta, una sola vez.",
                  "VRChat connects to Steam for Mac, which is free and isn't on this Mac. Install it? "
                  "It comes from Valve, and then you sign in with your account, only once."), tr("Instalar", "Install")):
        raise RuntimeError(tr("VRChat necesita Steam para Mac.", "VRChat needs Steam for Mac."))
    event(tr("Instalando Steam para Mac", "Installing Steam for Mac"))
    with tempfile.TemporaryDirectory(dir=BASE) as tmp:
        image, volume = Path(tmp) / "steam.dmg", Path(tmp) / "volume"
        sp.run(["/usr/bin/curl", "--proto", "=https", "--proto-redir", "=https", "-fsSL", "--max-time", "600", "--retry", "2",
                "-o", image, "https://cdn.cloudflare.steamstatic.com/client/installer/steam.dmg"], check=True)
        volume.mkdir()
        sp.run(["/usr/bin/hdiutil", "attach", "-nobrowse", "-readonly", "-noautoopen", "-mountpoint", volume, image],
               check=True, stdin=sp.DEVNULL, stdout=sp.DEVNULL)
        try:
            app = volume / "Steam.app"
            valve = 'anchor apple generic and certificate leaf[subject.OU] = "MXGJJ98X76"'
            if sp.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", "-R=" + valve, app]).returncode:
                raise RuntimeError(tr("La descarga de Steam no está firmada por Valve.", "The Steam download isn't signed by Valve."))
            for folder in (Path("/Applications"), Path.home() / "Applications"):
                folder.mkdir(exist_ok=True)
                if os.access(folder, os.W_OK):
                    sp.run(["/usr/bin/ditto", app, folder / "Steam.app"], check=True)
                    return folder / "Steam.app"
            raise RuntimeError(tr("No se pudo copiar Steam a Aplicaciones.", "Couldn't copy Steam to Applications."))
        finally:
            sp.run(["/usr/bin/hdiutil", "detach", "-force", volume], stdout=sp.DEVNULL, stderr=sp.DEVNULL)


def signed_in():
    """The state in the last line of Steam's connection log: [date] [Logged On, 4, 3] …"""
    try:
        with (MAC_STEAM / "logs/connection_log.txt").open("rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 65536))
            states = re.findall(rb"^\[[^\]]+\] \[([A-Za-z ]+),", f.read(), re.M)
        return bool(states) and states[-1] == b"Logged On"
    except OSError:
        return False


def steam_build():
    """The newest build among the manifests of the installed Steam for Mac."""
    found = []
    for manifest in (MAC_STEAM / "Steam.AppBundle/Steam/Contents/MacOS/package").glob("steam_client*osx*.manifest"):
        found += re.findall(r'"version"\s+"(\d+)"', manifest.read_text(errors="replace"))
    return max(found, key=int, default="")


def running():
    return not sp.run(["/usr/bin/pgrep", "-x", "steam_osx"], stdout=sp.DEVNULL).returncode


def close_steam():
    sp.run(["/usr/bin/open", "-g", "-b", "com.valvesoftware.steam", "steam://exit"])
    for second in range(30):
        if not running():
            break
        if second == 20:
            sp.run(["/usr/bin/pkill", "-x", "steam_osx"])
        time.sleep(1)
    (HOME / "steam_mac").unlink(missing_ok=True)


def open_steam():
    if running() and signed_in():
        return
    places = (Path("/Applications/Steam.app"), Path.home() / "Applications/Steam.app")
    app = next((a for a in places if a.is_dir()), None) or install_steam()
    known = (MAC_STEAM / "config/loginusers.vdf").is_file()   # (signed in before: it opens without its window)
    if running() and known:
        # Opening the Windows Steam with the same account signs this one out, and it stays like that until it is opened
        # again, with its window still showing the account. (If it was only starting, a while is enough.)
        for _ in range(20):
            if signed_in():
                return
            time.sleep(1)
        event(tr("Reconectando Steam para Mac", "Reconnecting Steam for Mac"))
        close_steam()
    event(tr("Abriendo Steam para Mac", "Opening Steam for Mac"))
    if not running():
        (HOME / "steam_mac").touch()   # (opened by VRmin: it is closed with the game. One that was already open stays)
        sp.run(["/usr/bin/open", "-a", app] + (["-g", "--args", "-silent"] if known else []), check=True)
    start = time.monotonic()
    told = False
    while not (running() and signed_in() and steam_build()):
        waited = time.monotonic() - start
        if not told and waited > (90 if known else 20):
            event(tr("Entrá con tu cuenta en la ventana de Steam. Es una sola vez; VRChat se abre solo después.",
                     "Sign in to your account in the Steam window. Only once; VRChat opens by itself after that."))
            sp.run(["/usr/bin/open", "-a", app])   # (brings its window forward)
            told = True
        if waited > 1200:
            raise RuntimeError(tr("Steam para Mac no llegó a conectarse.", "Steam for Mac didn't connect."))
        time.sleep(2)


def match_client(build):
    """Valve's Linux steamclient of the same build as Steam for Mac: with another one the game crashes."""
    try:
        if (CLIENT / "version").read_text() == build:
            return
    except OSError:
        pass
    get = ["/usr/bin/curl", "--proto", "=https", "--proto-redir", "=https", "-fsSL", "--max-time", "300", "--retry", "2"]
    # (since October 2026 Steam for Linux is 64-bit and its manifest is steamrt64; ubuntu12 stayed at an old build)
    for channel in ("steam_client_steamrt64", "steam_client_publicbeta_steamrt64"):
        manifest = sp.run(get + [f"{CDN}/{channel}"], check=True, stdout=sp.PIPE).stdout.decode(errors="replace")
        version = re.search(r'"version"\s+"(\d+)"', manifest)
        if version and version[1] == build:
            break
    else:
        raise RuntimeError(tr(f"Valve todavía no publicó la parte de Linux de este Steam ({build}). Probá más tarde.",
                              f"Valve hasn't published the Linux part of this Steam yet ({build}). Try again later."))
    block = re.search(r'"bins_sdk_\w+"\s*\{([^}]*)\}', manifest)[1]
    name, sha = (re.search(rf'"{key}"\s+"([^"]+)"', block)[1] for key in ("file", "sha2"))
    if not re.fullmatch(r"[\w.-]+", name):
        raise ValueError(name)
    event(tr("Ajustando VRChat a tu versión de Steam", "Matching VRChat to your Steam version"))
    with tempfile.TemporaryDirectory(dir=BASE) as tmp:
        archive, new = Path(tmp) / "sdk.zip", Path(tmp) / "steamclient"
        sp.run(get + ["-o", archive, f"{CDN}/{name}"], check=True)
        if hashlib.sha256(archive.read_bytes()).hexdigest() != sha:
            raise RuntimeError("steamclient SHA-256 mismatch")
        (new / "linux64").mkdir(parents=True)
        with zipfile.ZipFile(archive) as z:
            for member in z.namelist():   # (Valve's zips use either slash)
                if member.replace("\\", "/") in ("linux64/steamclient.so", "linux64/crashhandler.so"):
                    (new / "linux64" / member.replace("\\", "/").split("/")[1]).write_bytes(z.read(member))
        if not (new / "linux64/steamclient.so").is_file():
            raise RuntimeError("steamclient.so")
        (new / "version").write_text(build)
        shutil.rmtree(CLIENT, ignore_errors=True)
        new.rename(CLIENT)


def end_previous():
    """A session that stayed (or got stuck) keeps the engine's Windows busy: end it before a new one."""
    me = {os.getpid(), os.getppid()}
    def others(pattern):
        out = sp.run(["/usr/bin/pgrep", "-f", pattern], stdout=sp.PIPE, text=True).stdout.split()
        return [int(p) for p in out if int(p) not in me]
    for pattern in (re.escape(str(RES / "vrchat.py")), re.escape(str(ENGINE.parent)) + "/"):
        for sig in (signal.SIGTERM, signal.SIGKILL):
            for pid in others(pattern):
                try:
                    os.kill(pid, sig)
                except OSError:
                    pass
            for _ in range(20):
                if not others(pattern):
                    break
                time.sleep(.2)


def stuck():
    """The game writes its log all the time: 20 s without a line in VR, and it's worth knowing what each process was doing."""
    logs = list(C.glob("users/*/AppData/LocalLow/VRChat/VRChat/output_log_*.txt"))
    return bool(logs) and 20 < time.time() - max(f.stat().st_mtime for f in logs) < 60


def take_samples():
    # (from outside, with macOS's own tool: nothing enters the game)
    folder = DATA / "logs/vrchat_quieto"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    for pid in sp.run(["/usr/bin/pgrep", "virgl_"], stdout=sp.PIPE, text=True).stdout.split():
        sp.Popen(["/usr/bin/sample", pid, "1", "-file", folder / f"{pid}.txt"], stdout=sp.DEVNULL, stderr=sp.DEVNULL)


# The guest has no grep or ps: what to wait for is decided here, outside, and told to it with a file (go).
STEAMVR_SESSION = r"""wine reg add 'HKLM\Software\Khronos\OpenXR\1' /v ActiveRuntime /t REG_SZ /d 'Z:\opt\steamvr\steamxr_win64.json' /f
wine reg add 'HKLM\Software\Wow6432Node\Khronos\OpenXR\1' /v ActiveRuntime /t REG_SZ /d 'Z:\opt\steamvr\steamxr_win32.json' /f
wine /opt/steamvr/bin/win64/vrstartup.exe &
while [ ! -e /home/user/go ]; do sleep 1; done
"""
SESSION = r"""cd /opt/game
wine 'C:\windows\system32\steam.exe' /opt/game/start_protected_game.exe "$@"
echo "[VRChat] start_protected_game: $?"
# Easy Anti-Cheat's starter ends once the game is open: the session lasts as long as the game
away=0; wait=30
while [ $away -lt $wait ]; do
    sleep 5
    case "$(wine tasklist 2>/dev/null)" in
        *VRChat.exe*) away=0; wait=3 ;;
        *) away=$((away+1)) ;;
    esac
done
wineserver -k
[ $wait = 3 ] || exit 71"""


def launch(log, game, vr=True):
    log_file = C / "questvrbridge/driver_vrmin.log"
    go = HOME / "go"
    children = []
    before = crashes()
    with tempfile.TemporaryDirectory(dir="/private/tmp", prefix="vrmin-") as tmp:
        sock = Path(tmp)
        gfx = ENGINE / "graphics"
        dxmt = str(gfx / "dxmt-native.framework/Versions/A/dxmt-native")
        render_env = dict(os.environ, NPT_BACKEND="dxmt",
                          RENDER_SERVER_EXEC_PATH=str(gfx / "libexec/virgl_render_server"),
                          NPT_D3D11_LIBRARY_PATH=dxmt, NPT_DXGI_LIBRARY_PATH=dxmt, NPT_D3D12_LIBRARY_PATH=dxmt)

        def start(cmd, env):
            child = sp.Popen(cmd, env=env, stdout=log, stderr=log, stdin=sp.DEVNULL)
            children.append(child)
            return child

        try:
            # (half the pixels per side on a Retina screen: a full window was drawn at 2940x1782 and the GPU gave 10 to 30 fps)
            window = start([ENGINE / "engine/wsd", "--dir", sock, "--render-percent", "50"], os.environ)
            video = start([gfx / "bin" / SERVER[vr], "--no-virgl", "--no-fork", "--multi-clients",
                           "--socket-path", sock / "vtest.sock"], render_env)
            deadline = time.monotonic() + 15
            while not all((sock / file).is_socket() for file in ("wsd.sock", "vtest.sock")):
                if window.poll() is not None or video.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError(tr("No arrancó el servidor gráfico.", "Graphics server failed to start."))
                time.sleep(.1)
            go.unlink(missing_ok=True)
            log_file.unlink(missing_ok=True)
            if vr:   # (a small window on the Mac: what matters is the headset)
                event(tr("Abriendo SteamVR", "Opening SteamVR"))
                script, options = STEAMVR_SESSION + SESSION, ["-screen-width", "854", "-screen-height", "480"]
            else:
                event(tr("Abriendo VRChat", "Opening VRChat"))
                script, options = SESSION, ["--no-vr", "-screen-width", "1280", "-screen-height", "720"]
            cmd,env = guest(["/bin/sh", "-c", script, "vrmin", *options, "-screen-fullscreen", "0"], sock, game, vr)
            session = start(cmd, env)
            deadline = time.monotonic() + 180
            samples, quiet = 3 if vr else 0, False
            while session.poll() is None:
                if samples and quiet < (quiet := go.exists() and stuck()):   # (it went quiet just now)
                    samples -= 1
                    take_samples()
                if crashes() - before:
                    time.sleep(3)   # (the report is still being written)
                    raise RuntimeError(tr("VRChat se cerró por un error.", "VRChat crashed."))
                if window.poll() == 0:   # (quit from the Dock or with Cmd-Q)
                    return
                if window.poll() is not None or video.poll() is not None:
                    raise RuntimeError("Voile graphics stopped")
                if vr and not go.exists():
                    ready = log_file.is_file() and "Right controller activated" in log_file.read_text(errors="replace")
                    if ready:
                        event(tr("Abriendo VRChat", "Opening VRChat"))
                        go.touch()
                    elif time.monotonic() > deadline:
                        raise RuntimeError(tr("SteamVR no activó el driver de VRmin.",
                                              "SteamVR did not activate the VRmin driver."))
                time.sleep(1)
            if session.returncode == 71:
                raise RuntimeError(tr("VRChat no llegó a abrirse.", "VRChat didn't open."))
            if session.returncode:
                raise RuntimeError(f"VRChat · {session.returncode}")
        finally:
            for child in reversed(children):
                stop(child)
            go.unlink(missing_ok=True)


def main(action):
    if action not in ("prepare", "play", "flat", "probe", "close-steam"):
        raise ValueError(action)
    if action == "close-steam":   # (from cerrar.sh, when VRmin Host quits and there was no time here)
        return close_steam()
    BASE.mkdir(parents=True, exist_ok=True)
    (DATA / "logs").mkdir(exist_ok=True)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))   # («Cerrar»: through the finally blocks, nothing stays behind)
    soft,hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    for most in (65536, 10240):   # (each mapped resource is an open file, and an app gets 256)
        try:
            resource.setrlimit(resource.RLIMIT_NOFILE, (most if hard == resource.RLIM_INFINITY else min(most, hard), hard))
            break
        except (OSError, ValueError):
            pass
    playing = action in ("play", "flat")
    if playing:
        game = find_game()
        end_previous()
    marker, progress = HOME / "launching", HOME / "progress"
    with (BASE / "session.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError(tr("Ya hay una sesión de Voile.", "A Voile session is already active."))
        ready = HOME / "ready"
        prepared = ready.is_file() and ready.read_text() == VERSION
        with (DATA / "logs/vrchat.log").open("wb", buffering=0) as log:
            progress.unlink(missing_ok=True)
            if action == "play":   # (since when it is opening, for the headset)
                marker.touch()
            try:
                if not playing or not prepared:
                    if action != "probe":
                        check_shared_memory()
                        install()
                        ready.unlink(missing_ok=True)
                    validate(ENGINE.parent)
                    fix_engine()
                    probe(log, boot=action != "probe")
                    if action != "probe":
                        ready.write_text(VERSION)
                    event(tr("Prueba del motor completada", "Engine test completed"))
                if not playing:
                    return
                validate(ENGINE.parent)
                fix_engine()
                event(tr("Cerrando el Steam de Windows para liberar memoria", "Closing the Windows Steam to free memory"))
                sp.run(["/bin/bash", RES / "cerrar.sh"], env=dict(os.environ, VRMIN_VOILE_SIGUE="1"), stdout=log, stderr=log)
                open_steam()
                match_client(steam_build())
                provision(RES if (RES / "steamvr").exists() else RES.parents[1], action == "play")
                launch(log, game, action == "play")
                progress.unlink(missing_ok=True)
            except SystemExit:
                progress.unlink(missing_ok=True)
                raise
            except Exception as error:   # (the headset shows it for a while)
                if marker.exists():
                    progress.write_text(tr("No se pudo abrir VRChat: ", "Couldn't open VRChat: ") + str(error)[:160])
                raise
            finally:
                marker.unlink(missing_ok=True)
                if (HOME / "steam_mac").exists():
                    event(tr("Cerrando Steam para Mac", "Closing Steam for Mac"))
                    close_steam()
            event(tr("VRChat se cerró", "VRChat closed"))


if __name__ == "__main__":
    try:
        main(sys.argv[1])
    except (OSError, RuntimeError, ValueError, sp.SubprocessError, KeyError) as error:
        try:
            with (DATA / "logs/vrchat.log").open("a") as log:
                log.write(f"\n[VRChat] {error}\n")
        except OSError:
            pass
        event(tr("Falló la operación", "Operation failed") + f" · {str(error)[:160]} · logs/vrchat.log")
        sys.exit(1)
