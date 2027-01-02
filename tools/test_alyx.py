"""alyx.py (Half-Life: Alyx ARM64) without the game: a made-up copy of it and programs that only pretend."""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
ELF = b"\x7fELF\x02\x01" + bytes(12) + b"\xb7\x00" + bytes(40)
ACF = '"AppState"\n{\n"StateFlags" "4"\n"installdir" "Half-Life Alyx"\n"InstalledDepots"\n{\n"546561"\n{\n"manifest" "%s"\n}\n}\n}'
SERVER = """#!/usr/bin/env python3
import json, os, sys, time
open(%r, "w").write(json.dumps([sys.argv[1:], dict(os.environ)]))
time.sleep(60)
"""
GAME = """#!/usr/bin/env python3
import json, os, sys, time
open(os.environ["ALYX_PREWARM_PROGRESS"], "w").write(json.dumps({"state": 1, "done": 50, "total": 100}))
json.dump([sys.argv[1:], dict(os.environ)], open(%r, "w"))
while not os.path.exists(os.environ["VERANTYX_NATIVE_QUIT_FILE"]): time.sleep(.02)
"""
BRIDGE = """#!/usr/bin/env python3
import sys, time
open(sys.argv[2] + "/pantalla", "w").write("1440 1400 72\\n")
open(sys.argv[2] + "/visor", "w").write("1")
open(sys.argv[2] + "/carga", "w").write("1")
time.sleep(60)
"""


class Alyx(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        t = Path(self.tmp.name).resolve()
        env = patch.dict(os.environ, {"QVB_DATA": str(t / "datos"), "HOME": str(t / "casa")})
        env.start()
        self.addCleanup(env.stop)
        sys.modules.pop("vrchat", None)
        spec = importlib.util.spec_from_file_location("alyx", ROOT / "mac/app/recursos/alyx.py")
        self.a = a = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(a)
        self.addCleanup(sys.modules.pop, "prepare_native_ui", None)
        a.RES = t / "app"
        # our programs
        ours = a.RES / "alyx"
        (ours / "preparation").mkdir(parents=True)
        self.seen = t / "visto.json"
        (ours / "alyx_host").write_text(GAME % str(self.seen))
        (ours / "puente").write_text(BRIDGE)
        self.served = t / "servidor.json"
        (ours / "svr_host").write_text(SERVER % str(self.served))
        (ours / "libalyxloading.dylib").touch()
        (ours / "Half-Life Alyx").write_text("#!/bin/sh\nexec sleep 60\n")
        (ours / "unzstd").write_text("#!/bin/sh\nexec cat\n")
        (ours / "unzstd").chmod(0o755)
        (a.RES / "steamvr_editor.js").write_text("x")
        (ours / "prepare_native_ui.py").write_text("def prepare(game, root): (root / 'menu').write_text('x')")
        (ours / "vr_fidelity_levels_override.csv").write_text("x")
        for name in ("install_cache.py", "manage_cache.py", "merge_recordings.py"):
            (ours / "preparation" / name).write_text("")
        # the game, on another drive
        self.library = t / "disco/steamapps"
        self.game = self.library / "common/Half-Life Alyx"
        for f in ("core/pak01_dir.vpk", "hlvr/pak01_dir.vpk", "hlvr/gameinfo.gi", "hlvr/maps/a1.vpk", "hlvr/cfg/video.txt", "hlvr/SAVE/s0/uno.sav",
                  "bin/win64/engine2.dll", "hlvr/bin/win64/client.dll"):
            (self.game / "game" / f).parent.mkdir(parents=True, exist_ok=True)
            (self.game / "game" / f).write_text(f)
        self.acf = self.library / "appmanifest_546560.acf"
        self.acf.write_text(ACF % a.CONTENT[1])
        main = a.DATA / "prefijo/drive_c/Program Files (x86)/Steam/steamapps"
        main.mkdir(parents=True)
        (main / "libraryfolders.vdf").write_text('"path" "Z:' + str(self.library.parent).replace("/", "\\\\") + '"')
        self.depot, self.libraries = a.BASE / "depot", t / "debian"
        for f in ("libengine2.so", "libSDL2.so", "libmimalloc.so"):
            (self.depot / a.BINS[0]).mkdir(parents=True, exist_ok=True)
            (self.depot / a.BINS[0] / f).write_bytes(ELF)
        (self.depot / a.BINS[1]).mkdir(parents=True)
        self.libraries.mkdir()
        (self.libraries / "libz.so.1.3.1").write_bytes(ELF)
        (self.libraries / "libno.so").write_bytes(b"x86")

    def test_find_game(self):
        self.assertEqual(self.a.find_game(), self.game)
        self.acf.write_text(ACF % "1")   # (Steam updated it)
        with self.assertRaises(RuntimeError):
            self.a.find_game()
        self.acf.unlink()
        with self.assertRaises(RuntimeError):
            self.a.find_game()

    def test_build(self):
        a = self.a
        before = sorted(str(p) for p in self.game.rglob("*"))
        runtime = a.build(self.game, self.depot, self.libraries)
        root = runtime / "native-game/game"
        self.assertEqual({p.name for p in (runtime / "guest-lib").iterdir()},
                         {"libengine2.so", "libSDL2.so", "libSDL2-2.0.so.0", "libz.so", "libz.so.1", "libz.so.1.3.1"})
        for f in ("hlvr/maps/a1.vpk", "core/pak01_dir.vpk", "bin/win64/engine2.dll", "bin/linuxsteamrtarm64/libengine2.so", "hlvr/cfg/video.txt",
                  "hlvr/save/s0/uno.sav", "hlvr/vr_fidelity_levels_override.csv"):
            self.assertTrue((root / f).is_file(), f)
        # Playing writes on our side, but for the saves, which are the same ones
        (root / "hlvr/cfg/video.txt").write_text("bajo")
        self.assertEqual((self.game / "game/hlvr/cfg/video.txt").read_text(), "hlvr/cfg/video.txt")
        (root / "hlvr/gameinfo.gi").write_text("cambiado")
        (root / "hlvr/save/s0/uno.sav").write_text("nueva")
        self.assertEqual((self.game / "game/hlvr/SAVE/s0/uno.sav").read_text(), "nueva")
        self.assertEqual((self.game / "game/hlvr/gameinfo.gi").read_text(), "hlvr/gameinfo.gi")
        self.assertEqual(sorted(str(p) for p in self.game.rglob("*")), before)
        # A new version of our programs: everything again, but for settings, saves and what it learned
        (runtime / "preparation/cache").mkdir()
        (runtime / "preparation/cache/native.bin").write_text("sombras")
        (a.RES / "alyx/puente").write_text(BRIDGE + "\n")
        runtime = a.build(self.game, self.depot, self.libraries)
        self.assertEqual((runtime / "native-game/game/hlvr/save/s0/uno.sav").read_text(), "nueva")
        self.assertEqual((runtime / "native-game/game/hlvr/cfg/video.txt").read_text(), "bajo")
        self.assertEqual((runtime / "preparation/cache/native.bin").read_text(), "sombras")
        self.assertEqual((runtime / "native-game/game/hlvr/gameinfo.gi").read_text(), "hlvr/gameinfo.gi")

    def test_back_up(self):
        a, save = self.a, self.game / "game/hlvr/SAVE/s0/uno.sav"
        copies = lambda: sorted((a.BASE / "partidas").iterdir())
        dates = (f"20270102-07000{n}" for n in range(9))
        with patch.object(a.time, "strftime", side_effect=dates):
            a.back_up(self.game)
            a.back_up(self.game)   # (nothing new)
            self.assertEqual(len(copies()), 1)
            for n in range(4):
                save.write_text("x" * n)
                a.back_up(self.game)
        self.assertEqual([(d / "s0/uno.sav").read_text() for d in copies()], ["x", "xx", "xxx"])
        self.assertEqual(save.read_text(), "xxx")

    def test_deb(self):
        inside = io.BytesIO()
        with tarfile.open(fileobj=inside, mode="w:xz") as tar:
            info = tarfile.TarInfo("./usr/lib/x.so")
            info.size = 3
            tar.addfile(info, io.BytesIO(b"abc"))
        member = lambda name, data: f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n".encode() + data + b"\n" * (len(data) % 2)
        deb = b"!<arch>\n" + member("debian-binary", b"2.0\n") + member("control.tar.xz", b"xxx") + member("data.tar.xz", inside.getvalue())
        place = self.a.BASE / "deb"
        place.mkdir(parents=True)
        self.a.unpack_deb(deb, place)
        self.assertEqual((place / "usr/lib/x.so").read_bytes(), b"abc")
        with self.assertRaises(RuntimeError):
            self.a.unpack_deb(deb[:80], place)

    def steamvr(self, broken=False):
        """Valve's package, with a plain tar in the place of Zstandard."""
        a, file = self.a, io.BytesIO()
        with tarfile.open(fileobj=file, mode="w") as tar:
            for name in ("bin/linuxarm64/vrserver", "bin/linuxarm64/vrclient.so", "bin/linuxarm64/vrcompositor", "bin/linux64/vrserver",
                         "drivers/oculus/resources/input/touch_profile.json", "drivers/cv/bin/linuxarm64/driver_cv.so",
                         "resources/webinterface/dashboard/controllerbinding.html", "resources/rendermodels/vr_glove/x.obj",
                         "resources/rendermodels/oculus_quest2_controller_left/x.json"):
                info = tarfile.TarInfo("opt/steamvr/" + name)
                info.size = 64 if name.endswith("vrserver") or name.endswith(".so") else 6
                tar.addfile(info, io.BytesIO((ELF + bytes(64))[:64] if info.size == 64 else b"<head>"))
        data = file.getvalue()
        answer = io.BytesIO(data[:-2000] if broken else data)
        answer.headers = {"Content-Length": str(len(data))}
        with patch.object(a, "STEAMVR", ("x", hashlib.sha256(data).hexdigest())), patch.object(a, "open_url", return_value=answer):
            place = a.get_steamvr()
            with patch.object(a, "open_url", side_effect=AssertionError):   # (only once)
                self.assertEqual(a.get_steamvr(), place)
        return place

    def test_steamvr(self):
        with self.assertRaises(RuntimeError):
            self.steamvr(broken=True)
        with patch.object(self.a, "wanted", side_effect=KeyError("x")), self.assertRaises(RuntimeError):   # (and doesn't wait forever)
            self.steamvr()
        self.assertFalse((self.a.BASE / "steamvr").exists())
        place = self.steamvr()
        self.assertEqual({str(p.relative_to(place)) for p in place.rglob("*") if p.is_file()},
                         {"bin/linuxarm64/vrserver", "bin/linuxarm64/vrclient.so", "drivers/oculus/resources/input/touch_profile.json", "version.txt",
                          "resources/webinterface/dashboard/controllerbinding.html", "resources/rendermodels/oculus_quest2_controller_left/x.json"})
        page = place / "resources/webinterface/dashboard/controllerbinding.html"
        page.write_text("<html><head><title>x")
        mine = self.a.set_up_steamvr(place, self.libraries)
        settings = mine / "config/steamvr.vrsettings"
        settings.write_text(json.dumps({"steamvr": {"forcedDriver": "otro", "mine": 1}, "input": {"x": 2}}))
        self.a.set_up_steamvr(place, self.libraries)   # (what the player changed stays)
        self.assertEqual(page.read_text(), '<html><head><script src="vrmin.js"></script><title>x')
        now = json.loads(settings.read_text())
        self.assertEqual((now["steamvr"]["forcedDriver"], now["steamvr"]["mine"], now["input"]), ("vrmin", 1, {"x": 2}))
        self.assertEqual({p.name for p in (mine / "lib").iterdir()}, {"vrserver", "vrclient.so", "libz.so", "libz.so.1", "libz.so.1.3.1"})

    def play(self, then):
        a = self.a
        runtime, steamvr = a.build(self.game, self.depot, self.libraries), self.steamvr()
        said = []
        with patch.object(a, "prepare", return_value=(self.game, runtime, steamvr, self.libraries)), patch.object(a, "event", side_effect=said.append), \
                patch.object(a, "show_progress", side_effect=lambda f, last, real=a.show_progress: (real(f, last), then())[0]), \
                open(os.devnull, "wb") as log:
            try:
                a.play(log, ["-language", "spanish"])
            except SystemExit:
                pass
        return said

    def test_play(self):
        def close():   # («Cerrar», once the game is there)
            if self.seen.exists() and self.seen.stat().st_size:
                time.sleep(.1)
                sys.exit(0)
        said = self.play(close)
        arguments, env = json.loads(self.seen.read_text())
        self.assertEqual(arguments[-2:], ["-language", "spanish"])
        self.assertEqual((env["VERANTYX_OUTPUT_EYE_WIDTH"], env["VERANTYX_OUTPUT_EYE_HEIGHT"], env["VERANTYX_DISPLAY_HZ"]), ("1440", "1400", "72"))
        self.assertTrue(any("50 %" in s for s in said), said)
        arguments, server = json.loads(self.served.read_text())
        self.assertTrue(arguments[2].endswith("steamvr/bin/linuxarm64/vrserver"), arguments)
        self.assertTrue(env["VRMIN_STEAMVR"].endswith("steamvr/bin/linuxarm64/vrclient.so"))
        self.assertEqual((env["VRMIN_SVR_TMP"], env["VR_PATHREG_OVERRIDE"]), (server["VRMIN_SVR_TMP"], server["VR_PATHREG_OVERRIDE"]))
        self.assertTrue(server["VRMIN_POSES"].endswith("cuadros.dat"))
        self.assertTrue(env["VRMIN_FINGERS"] and env["VERANTYX_NATIVE_LOADING_FILE"] and env["VERANTYX_NATIVE_STAGE_FILE"])

    def test_close(self):
        """A game that is stuck, and «Cerrar» pressed twice: nothing stays open."""
        a = self.a; file = a.DATA / "imagen"; a.BASE.mkdir(parents=True, exist_ok=True)
        with file.open("wb") as f:
            f.truncate(64 + 88 + 4096 * 4096 * 8 + 4)
        frames = a.Frames(file)
        frames.still(); time.sleep(.1)
        self.assertGreater(frames.still(), .09)
        with file.open("r+b") as f:
            f.seek(64 + 88 + 4096 * 4096 * 8); f.write(b"1")
        self.assertLess(frames.still(), .05)
        code = f"""if 1:
            import signal, subprocess as sp, sys, time, pathlib
            sys.path.insert(0, {str(ROOT / "mac/app/recursos")!r})
            import alyx
            def play(log, arguments):
                game = sp.Popen([sys.executable, "-c", "import signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); print(1, flush=True); time.sleep(60)"], stdout=sp.PIPE)
                game.stdout.read(1)
                try: print(game.pid, flush=True); time.sleep(60)
                finally: alyx.stop(game, pathlib.Path({str(a.DATA)!r}) / "salir", .5)
            alyx.play = play
            real = sp.Popen.wait; sp.Popen.wait = lambda p, t=None: real(p, t and min(t, .5))
            alyx.main("play")"""
        p = subprocess.Popen([sys.executable, "-c", code], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        pid = next(int(l) for l in p.stdout if l.strip().isdigit())
        p.terminate(); time.sleep(.2); p.terminate()
        p.stdout.read(); p.wait(10)
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)

    def test_main(self):
        a = self.a
        def play(log, arguments):
            self.assertTrue((a.BASE / "opening").exists())
            self.assertTrue((a.BASE / "progress").read_text())
            if arguments:
                raise arguments[0]
        with patch.object(a, "play", side_effect=play):
            a.main("play")
            self.assertFalse((a.BASE / "progress").exists())
            with self.assertRaises(SystemExit):
                a.main("play", SystemExit(0))
            self.assertFalse((a.BASE / "progress").exists())
            with self.assertRaises(RuntimeError):
                a.main("play", RuntimeError("algo"))
        self.assertEqual((a.BASE / "progress").read_text(), "Couldn't open Alyx: algo")
        self.assertFalse((a.BASE / "opening").exists())

    def test_textures(self):
        self.assertEqual(self.a.textures(8192)[1::2], ["1024", "1024"])
        self.assertEqual(self.a.textures(65536), [])

    def test_depot(self):
        a = self.a
        self.assertEqual(a.get_depot(), self.depot)
        (self.depot / a.BINS[0] / "libengine2.so").unlink()
        steam = a.MAC_STEAM
        binary = steam / "Steam.AppBundle/Steam/Contents/MacOS/steam_osx"
        binary.parent.mkdir(parents=True)
        binary.touch()
        (steam / "logs").mkdir()
        log = steam / "logs/console_log.txt"
        log.write_text('Depot download complete : "…/depot_546564" (old)\n')
        def download():
            time.sleep(.3)
            new = binary.parent / "steamapps/content/app_546560/depot_546564"
            for folder in a.BINS:
                (new / folder).mkdir(parents=True)
            (new / a.BINS[0] / "libengine2.so").write_bytes(ELF)
            with log.open("a") as f:
                f.write(f'Depot download complete : "{new}" (manifest 1)\n')
        with patch.object(a.sp, "Popen") as steam_osx:
            threading.Thread(target=download).start()
            self.assertEqual(a.get_depot(), self.depot)
        self.assertEqual(steam_osx.call_args.args[0][1:], ["-console", "+download_depot", "546560", *a.DEPOT])
        self.assertTrue(a.arm64(self.depot / a.BINS[0] / "libengine2.so"))


unittest.main()
