# Valve's ARM64 SteamVR, on the Mac

The Steam Frame has a SteamVR for ARM64 Linux, that Valve publishes on its package server. Its server is the part that knows
about controllers: each game's bindings, the community's and the player's own, its editor (a web page), and vibration. Here
it runs in a Mac process, without a virtual machine and without Windows: 32 MB of memory and under 2 % of a processor.

- **`svr_host`** loads `vrserver` with the loader of `../alyx` (Klepton, with VeRantyx's glibc layer). `linux.c` answers what
  SteamVR's processes ask of Linux to find each other (abstract sockets, shared memory, futexes between processes), and
  `none.h` what has no use here (sound, D-Bus).
- **`driver.cpp`** is VRmin's driver: the headset and two Touch controllers, from the file the bridge keeps for the game.
- **`input.cpp`** goes inside `alyx_host`: the game's actions and vibration go to SteamVR through Valve's own `vrclient.so`.
  Where the hands are and their fingers still come from the loader, tied to the frame being drawn.
- The image doesn't go through SteamVR (its compositor is made for the Steam Frame's screen), so its menu isn't in the headset.

The editor of controllers is SteamVR's own page, which the Host opens in the browser. `mac/app/recursos/steamvr_editor.js`
gives it what it expects from SteamVR's browser, and keeps each change in a file instead of on Steam's Workshop. Without
Steam, the community's bindings aren't there.

Nothing of Valve's is in this repository: `mac/app/recursos/alyx.py` downloads the package from Valve and keeps what the
server uses.

`linux.sh` runs the server with the driver and a made-up game on ARM64 Linux, and `mac.sh` the same on a Mac (both run on
GitHub). Asking SteamVR for the controllers takes the game 0.1 ms per frame.
