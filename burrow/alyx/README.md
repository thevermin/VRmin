# Half-Life: Alyx for Linux ARM64, on the Mac

In September 2026 Valve made an ARM64 version of Alyx for the Steam Frame. Its programs are for Linux, but the processor is
the Mac's, so nothing has to be translated: they are loaded in a Mac process that answers what they ask of Linux, Vulkan
goes to Metal through MoltenVK, and the loader itself answers OpenVR, but for the controllers.

- **The loader** is [VeRantyx](https://github.com/armax9/VeRantyx)'s native runtime, on [Klepton](https://github.com/shinyquagsire23/Klepton)
  (both MIT), at the commit in `COMMIT`. `build.sh` builds it, and `bin/` is what it leaves.
- **The bridge** (`puente.cpp`) connects it with VRmin: the headset and controllers go to the game, and its frames to VRmin
  Host's renderer, each with the pose it was drawn with. `tests/probar_puente.py` checks it with a made-up game and Host.
- **`mac/app/recursos/alyx.py`** installs and opens it. It uses the Alyx from VRmin's Library, downloads its ARM64 programs
  (180 MB) with Steam for Mac and the owner's account, and Debian's libraries. Nothing of the game is in this repository.

The saves are the same ones as the Windows version's, so Steam Cloud keeps them as always. Before a session, a copy of them
is left in `alyx/partidas` in VRmin's data folder if they changed (the newest three stay).

Its controllers go through Valve's own ARM64 SteamVR (`../steamvr`). Without controllers, while the Quest follows your
hands, the game gets their real fingers.

While it loads, you see the game's own loading room and map, drawn from your copy by VeRantyx's `MoltenVRBridge/loading`.

`build.sh` also changes how the game asks for its renderer's lock, which could leave it still forever (explained there).

Status: it can be played with a headset on an M2 with 8 GB, at about 40 to 50 frames per second in the first chapter.
