"""Exercise VRmin's private Voile launcher without Steam, downloads or a headset."""
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


class VRChat(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="VRmin test ")
        self.addCleanup(tmp.cleanup)
        spec = importlib.util.spec_from_file_location("chat", ROOT / "mac/app/recursos/vrchat.py")
        self.v = v = importlib.util.module_from_spec(spec)
        with patch.dict(os.environ, QVB_DATA=tmp.name):
            spec.loader.exec_module(v)
        v.HOME.mkdir(parents=True)
        v.ENGINE.mkdir(parents=True)

    def test_memory_permission_stops_before_download(self):
        v = self.v
        with patch("_posixshmem.shm_open", side_effect=PermissionError), patch.object(v, "install") as install:
            with self.assertRaisesRegex(RuntimeError, "shm_open"):
                v.main("prepare")
            install.assert_not_called()

    def test_memory_descriptor_cleanup(self):
        with patch("_posixshmem.shm_open",return_value=1024), patch("_posixshmem.shm_unlink") as unlink, \
                patch("os.ftruncate") as resize, patch("os.close") as close:
            self.v.check_shared_memory()
            unlink.assert_called_once()
            resize.assert_called_once_with(1024,16384)
            close.assert_called_once_with(1024)

    def test_no_parallel_or_auto_install(self):
        v = self.v
        with patch.object(v, "install") as install, patch.object(v, "validate"):
            with self.assertRaises(RuntimeError):
                v.main("play")
            with (v.BASE/"session.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                with self.assertRaises(RuntimeError):
                    v.main("prepare")
            install.assert_not_called()

    def test_guest(self):
        v = self.v
        cmd,env = v.guest(["wine", "--version"])
        self.assertIn("/home/user=" + str(v.HOME),env["FEXDARWIN_BIND"])
        self.assertNotIn("prefijo",env["FEXDARWIN_BIND"])
        self.assertIn("/opt/obelisk=" + str(v.ENGINE/"guest") + ":ro",env["FEXDARWIN_BIND"])
        self.assertEqual(env["FEXDARWIN_ROOT_RO"],"1")
        self.assertEqual(env["FEXDARWIN_SUPERVISOR_PID"],str(os.getpid()))
        self.assertIn("WINEPREFIX=/home/user/prefix",cmd)

    def test_finds_the_game_on_any_drive(self):
        v = self.v
        main = v.DATA/"prefijo/drive_c"/v.STEAM.parent/"steamapps"
        disk = v.DATA/"Otro disco/Juegos"
        game = disk/"steamapps/common/VRChat"
        game.mkdir(parents=True)
        main.mkdir(parents=True)
        (main/"libraryfolders.vdf").write_text('"0" { "path" "C:\\\\Steam" }\n"1" { "path"\t\t"Z:' + str(disk).replace("/", "\\\\") + '" }')
        manifest = disk/"steamapps/appmanifest_438100.acf"
        (game/"start_protected_game.exe").touch()
        manifest.write_text('"StateFlags" "1026"')   # (still downloading)
        with self.assertRaisesRegex(RuntimeError, "Library"):
            v.find_game()
        manifest.write_text('"StateFlags"\t\t"4"')
        self.assertEqual(v.find_game(), game)

    def test_steam_for_mac_state(self):
        v = self.v
        v.MAC_STEAM = v.DATA/"mac"
        logs, package = v.MAC_STEAM/"logs", v.MAC_STEAM/"Steam.AppBundle/Steam/Contents/MacOS/package"
        logs.mkdir(parents=True)
        package.mkdir(parents=True)
        self.assertFalse(v.signed_in())
        self.assertEqual(v.steam_build(), "")
        on = "[2027-01-01 18:31:15] [Logged On, 4, 3] [U:1:1] RecvMsgClientLogOnResponse() : processing complete\n"
        off = "[2027-01-01 18:40:00] [Logged Off, 0, 0] [U:1:1] CCMInterface::SetSteamID( [U:1:1] )\n"
        for text,expected in ((off + on, True), (on + off, False), (on + off + on, True)):
            (logs/"connection_log.txt").write_text(text)
            self.assertEqual(v.signed_in(), expected)
        (package/"steam_client_osx.manifest").write_text('"osx"\n{\n\t"version"\t\t"1797911173"\n')
        self.assertEqual(v.steam_build(), "1797911173")

    def test_steam_is_installed_only_after_a_yes(self):
        v = self.v
        with patch.object(v, "ask", return_value=False), patch.object(v.sp, "run") as run:
            with self.assertRaises(RuntimeError):
                v.install_steam()
            run.assert_not_called()

    def test_steam_signed_out_is_reopened(self):
        v = self.v
        v.MAC_STEAM = v.DATA/"mac"
        (v.MAC_STEAM/"config").mkdir(parents=True, exist_ok=True)
        (v.MAC_STEAM/"config/loginusers.vdf").touch()
        state = dict(open=True, signed=False)
        calls = []
        def run(cmd, **_):
            calls.append([str(c) for c in cmd])
            if "steam://exit" in cmd:
                state["open"] = False
            elif "-silent" in cmd:
                state.update(open=True, signed=True)
            return v.sp.CompletedProcess(cmd, 0 if state["open"] else 1)
        with patch.object(v.sp,"run",side_effect=run), patch.object(v.time,"sleep"), patch.object(v,"install_steam",return_value="Steam.app"), \
                patch.object(v,"signed_in",side_effect=lambda: state["signed"]), patch.object(v,"steam_build",return_value="1"):
            v.open_steam()
        self.assertEqual([c for c in calls if "steam://exit" in c or "-silent" in c],
                         [["/usr/bin/open","-g","-b","com.valvesoftware.steam","steam://exit"], ["/usr/bin/open","-a","Steam.app","-g","--args","-silent"]])

    def test_steam_closes_with_the_game(self):
        v = self.v
        (v.HOME/"ready").write_text(v.VERSION)
        for ours in (True, False):   # (one that the person had open stays open)
            with patch.object(v,"validate"), patch.object(v,"fix_engine"), patch.object(v,"provision"), patch.object(v,"launch",side_effect=SystemExit), \
                    patch.object(v,"find_game"), patch.object(v,"end_previous"), patch.object(v,"match_client"), patch.object(v.sp,"run"), \
                    patch.object(v,"open_steam",side_effect=lambda: ours and (v.HOME/"steam_mac").touch()), patch.object(v,"close_steam") as close:
                with self.assertRaises(SystemExit):
                    v.main("flat")
            self.assertEqual(close.called, ours)
            (v.HOME/"steam_mac").unlink(missing_ok=True)

    def test_private_files(self):
        v = self.v
        src = v.DATA / "prefijo/drive_c" / v.STEAM
        src.parent.mkdir(parents=True)
        src.write_bytes(b"test bootstrap")
        (src.parent/"loginusers.vdf").write_bytes(b"not copied")
        for name in ("steamclient.dll","steamclient64.dll"):
            (src.parent/name).write_bytes(name.encode())
        old = v.C/v.STEAM
        old.parent.mkdir(parents=True)
        old.write_bytes(b"an earlier test")
        resolver = v.ENGINE/"root/etc/resolv.conf"
        resolver.parent.mkdir(parents=True)
        resolver.write_text("nameserver 1.1.1.1\n")
        (v.C/"windows/system32").mkdir(parents=True)
        for name in ("windows/d3d11.dll", "windows/d3d12.dll", "windows/dxgi.dll",
                     "wine/lib/wine/x86_64-windows/nptunix.dll", "graphics/bin/virgl_test_server"):
            path = v.ENGINE/name
            path.parent.mkdir(parents=True,exist_ok=True)
            path.touch()
        with self.assertRaises(RuntimeError):
            v.provision(ROOT/"mac")
        for name in ("bin/win64/vrstartup.exe","bin/vrclient_x64.dll","steamxr_win64.json","steamxr_win32.json"):
            path = v.STEAMVR / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        v.provision(ROOT/"mac")
        v.provision(ROOT/"mac")   # (again: the same result)
        self.assertEqual(sorted(p.name for p in old.parent.iterdir()),["steamclient.dll","steamclient64.dll"])
        self.assertEqual(os.readlink(v.HOME/".steam/sdk64"),"/opt/steam/linux64")
        self.assertEqual(resolver.read_text().count("no-aaaa"),1)
        self.assertEqual((v.C/"questvrbridge/driver_vrmin/bin/win64/driver_vrmin.dll").read_bytes(),
                         (ROOT/"mac/steamvr/driver_voile.dll").read_bytes())
        paths = json.loads((v.C/"users/crossover/AppData/Local/openvr/openvrpaths.vrpath").read_text())
        self.assertEqual(paths["runtime"],[r"Z:\opt\steamvr"])
        self.assertEqual(paths["external_drivers"],[r"C:\questvrbridge\driver_vrmin"])
        self.assertFalse((v.C / "questvrbridge/opencomposite").exists())
        settings = json.loads((v.C/"questvrbridge/openvr/config/steamvr.vrsettings").read_text())
        self.assertTrue(settings["steamvr"]["allowDisplayLockedMode"])   # (without it, everything is teal inside Wine)
        d3d, server = v.C/"windows/system32/d3d11.dll", v.ENGINE/"graphics/bin"/v.SERVER[True]
        self.assertEqual(d3d.read_bytes(), (ROOT/"mac/wine/voile/d3d11.dll").read_bytes())
        self.assertTrue(os.access(server, os.X_OK))
        v.provision(ROOT/"mac", False)   # (without SteamVR, Voile's own graphics)
        self.assertEqual(d3d.read_bytes(), b"")
        self.assertEqual((v.ENGINE/"graphics/bin"/v.SERVER[False]).read_bytes(), b"")

    def test_engine_fix(self):
        v = self.v
        blank, fixed = {}, {}
        for name, patches in v.PATCHES.items():
            file = v.ENGINE/name
            file.parent.mkdir(parents=True, exist_ok=True)
            good = bytearray(max(at + len(new) for at,_,new in patches) + 3)
            blank[file] = bytes(good)
            file.write_bytes(good)
            for at,_,new in patches:
                good[at:at + len(new)] = new
            fixed[file] = bytes(good)
        known = {name: [(at, hashlib.sha256(bytes(len(new))).hexdigest(), new) for at,_,new in patches] for name, patches in v.PATCHES.items()}
        with patch.object(v.sp,"run") as sign:
            with self.assertRaises(RuntimeError):   # (another engine is never touched)
                v.fix_engine()
            self.assertEqual({file: file.read_bytes() for file in blank}, blank)
            with patch.object(v,"PATCHES",known):
                v.fix_engine()
                v.fix_engine()
            self.assertEqual(sign.call_count, len(known))
        self.assertEqual({file: file.read_bytes() for file in blank}, fixed)

    def test_quiet_game(self):
        v = self.v
        self.assertFalse(v.stuck())
        log = v.C/"users/crossover/AppData/LocalLow/VRChat/VRChat/output_log_1.txt"
        log.parent.mkdir(parents=True, exist_ok=True)
        log.write_text("x")
        for age, quiet in ((5, False), (30, True), (600, False)):   # (the last one is another day's)
            os.utime(log, (time.time() - age,)*2)
            self.assertEqual(v.stuck(), quiet)

    def test_session(self):
        v = self.v
        cmd,env = v.guest(["/bin/sh", "-c", v.SESSION], "/private/tmp/x", v.DATA/"juego")
        for bind in ("/opt/steamvr=" + str(v.STEAMVR) + ":ro", "/opt/game=" + str(v.DATA/"juego"), "/opt/steam=" + str(v.CLIENT) + ":ro"):
            self.assertIn(bind, env["FEXDARWIN_BIND"])
        self.assertIn("SteamAppId=438100", cmd)
        self.assertIn("vrstartup.exe", v.STEAMVR_SESSION)
        self.assertIn("start_protected_game.exe", v.SESSION)   # (the official way in, through Easy Anti-Cheat)
        for missing in ("grep", "pgrep", " ps "):   # (the guest doesn't have them)
            self.assertNotIn(missing, v.STEAMVR_SESSION + v.SESSION)

    def test_flat(self):
        v = self.v
        cmd,env = v.guest(["/bin/sh", "-c", v.SESSION], "/private/tmp/x", v.DATA/"juego", vr=False)
        self.assertNotIn("steamvr", env["FEXDARWIN_BIND"] + " ".join(map(str, cmd)))   # (nothing of SteamVR, nor asks for it)
        self.assertIn("/opt/game=" + str(v.DATA/"juego"), env["FEXDARWIN_BIND"])
        (v.HOME/"ready").write_text(v.VERSION)
        with patch.object(v,"validate"), patch.object(v,"fix_engine"), patch.object(v,"provision") as provision, patch.object(v,"launch") as launch, \
                patch.object(v,"find_game",return_value="juego"), patch.object(v,"end_previous"), patch.object(v,"open_steam"), \
                patch.object(v,"match_client"), patch.object(v.sp,"run"):
            for action, vr in (("flat", False), ("play", True)):
                v.main(action)
                self.assertEqual(provision.call_args.args[1], vr)
                self.assertEqual(launch.call_args.args[1:], ("juego", vr))

    def test_failure_clears_state(self):
        v = self.v
        ready = v.HOME/"ready"
        ready.write_text(v.VERSION)
        with patch.object(v,"validate"), patch.object(v,"fix_engine"), patch.object(v,"provision"), patch.object(v,"launch",side_effect=RuntimeError), \
                patch.object(v,"find_game"), patch.object(v,"end_previous"), patch.object(v,"open_steam"), \
                patch.object(v,"match_client"), patch.object(v.sp,"run"):
            with self.assertRaises(RuntimeError):
                v.main("play")
            self.assertFalse((v.HOME/"launching").exists())
            self.assertRegex((v.HOME/"progress").read_text(), "^(No se pudo|Couldn't)")   # (what the headset takes as a failure)
            self.assertTrue(ready.exists())
        with patch.object(v,"check_shared_memory"), patch.object(v,"install"), patch.object(v,"validate"), patch.object(v,"fix_engine"), \
                patch.object(v,"probe",side_effect=RuntimeError):
            with self.assertRaises(RuntimeError):
                v.main("prepare")
            self.assertFalse(ready.exists())


if __name__ == "__main__":
    unittest.main()
