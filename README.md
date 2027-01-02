<div align="center">

# VRmin

**Your Mac, inside your Quest. SteamVR games, on a Mac.**

Free and open source · Apple Silicon Mac + Meta Quest · Windows and Linux PC (beta)

[**Download**](../../releases/latest) · [Trailer](https://youtu.be/t4EddcQJsOc) · [How it works](#how-it-works) · [Install](#install) · [FAQ](#faq) · [☕ Support on Ko-fi](https://ko-fi.com/thevermin)

<a href="https://youtu.be/t4EddcQJsOc"><img src="docs/media/trailer.jpg" alt="Watch the VRmin trailer on YouTube" width="720"></a>

</div>

> [!NOTE]
> **Yes, VRmin is vibe-coded.** It was built by describing what I wanted to an AI (Claude) and testing every
> version on my own Mac and Quest. [More about that below.](#a-note-on-vibe-coding)

---

## What is VRmin?

VRmin brings your Mac into your **Meta Quest**. Your windows float around you, one mouse and keyboard work for
everything, and you choose where you are: a mountain lake, a space station, a neon city, or your own room.

It also does something Macs can't do on their own: **play SteamVR games**. VRmin runs the Windows version of your games on
your Mac (using Wine and a Metal translation layer) and streams them to the headset over Wi‑Fi.

It is two apps that work together:

| | App | What it does |
|---|---|---|
| 💻 | **VRmin Host** (Mac) | Sends your Mac's screen, windows and sound to the headset, and installs and runs Steam for Windows with your VR games. |
| 🥽 | **VRmin** (Quest) | The place you're in: your Mac's windows, VRmin's own apps, the spaces and your games. |

There are also early [**Windows** and **Linux** versions (beta)](#windows-and-linux-beta), which stream the Steam VR games
on your PC.

## Features

### 🖥️ Pull windows out of your Mac
Drag a window past the edge of your Mac's screen and it floats in the headset, with its menu bar and right-click menus.
Snap windows together and move them as one, save a layout for work and another for movies, and undo with ⌘Z. Close a
window and it goes back to your Mac.

<img src="docs/media/windows.gif" alt="Dragging a window out of the Mac's screen and snapping it next to it" width="600">

### ↔️ A screen as big as you want
Normal, wide or ultrawide, flat or curved around you, plus a virtual monitor next to it. Your MacBook's own screen goes
dark while you use it in the headset.

<img src="docs/media/screens.gif" alt="The Mac's screen going from normal to wide and ultrawide" width="600">

### ✋ Your real hands, over every window
You always see your real hands, and your real keyboard shows up when you type. Touch windows directly, pinch from a
distance, or use your Mac's mouse, the controllers, or a mix of everything.

<img src="docs/media/hands.gif" alt="Real hands over the Mac's windows" width="600">

### 🌌 Seven spaces, at any time of day
**Southern Lights**, **Orbit**, **Valley cave**, **Siroco**, **Neon city**, **Rainy studio** and **Valley train**, made for VRmin, each with
its own sound. Move the sun, or let it follow the clock. Your windows reflect on the water and the glass.

<img src="docs/media/spaces.gif" alt="VRmin's spaces, and the light going from night to day" width="600">

### 🚪 Need the real world? Draw a portal
Draw a circle in the air and see through to your real room (and pet your cat). You can also mix the whole space with your
room, as much as you want, with the mouse wheel or the left stick.

<img src="docs/media/portal.gif" alt="Drawing a portal to the real room, with a cat in it" width="600">

### 🎮 And yes, SteamVR games. On a Mac.
Your SteamVR library, on Apple Silicon. Tested with games like **Half-Life: Alyx**, **SUPERHOT VR**, **Beat Saber**, **Aircar** and **Kayak VR:
Mirage** ([full list](../../discussions/6)); not every game works yet. VRmin picks the right way to run each one: OpenXR
straight to VRmin, OpenVR through OpenComposite (lighter), or the **real SteamVR** (beta), with its menu in the headset.

<img src="docs/media/games.gif" alt="Beat Saber running on a MacBook Air, played on a Quest 3" width="600">

### ⚙️ Everything without leaving the game
Hold the left menu button: recenter, record or quit, change the image and the controls, or open your Mac's windows in the
middle of a game.

<img src="docs/media/menu.gif" alt="VRmin's menu inside a game" width="600">

### 🛋️ Sentinel Mode: play without wearing the headset
Put the Quest on your monitor: it tracks you with its cameras while the game shows on your Mac's screen.

<img src="docs/media/sentinel.gif" alt="Sentinel Mode: playing Beat Saber without wearing the headset" width="600">

### And more
- **Its own apps**: Browser, Notes (shared with your Mac's Notes), Files, Photos with spatial photos in 3D, Music and widgets
- **Connect by looking at your Mac**: a Connect button shows up above your MacBook's screen
- **Cinema** dims everything around your screen, and **side‑by‑side 3D videos** pop with one tap
- **Shared clipboard**, your Mac's **notifications**, and sound on the Mac, the headset or both
- **Encrypted connection** between your Mac and your Quest (TLS 1.3)
- **Direct GPU copy** and **foveated encoding**: games go straight to the video encoder, sharper where you look
- **Your microphone in games**: the Quest's own, or any microphone on your Mac
- **Simple quality settings**: Low, Medium, High or Ultra, with the right one for your Mac marked
- **Battery saver**, and a battery history with the temperature and the time left
- English and Spanish

## How it works

```
 Steam VR game (Windows)                                            Meta Quest
        │                                                               ▲
   Wine + DXMT ── DirectX 11 → Metal                                    │ H.265 / H.264 video + sound (Wi‑Fi)
        │                                                               │
 VRmin OpenXR runtime ── frames (shared GPU textures) ──► VRmin renderer (Mac) ── encoder
 (or SteamVR + VRmin's driver)                                          │
        ▲                                                               │
        └──────────────── head & hand tracking ◄────────────────────────┘
```

## Requirements

- A Mac with **Apple Silicon** (M1 or newer), **macOS 14.2** or newer, and Rosetta 2
- A **Meta Quest 3 or 3S** (recommended). **Quest 2** works too (confirmed by testers); **Quest 1** and **Quest Pro**
  are experimental: see [Older headsets](#older-headsets). **Pico 4** and **Pico Neo 3** work too, with their
  controllers and passthrough (thanks to [EugeneVM](https://github.com/EugeneVM)): see [Pico headsets](#pico-headsets)
- The Mac and the Quest on the **same Wi‑Fi** network (5/6 GHz, or the Mac on Ethernet, works best)
- A Steam account with your VR games, and space for them (VRmin installs its own Steam for Windows: games are
  downloaded again there)
- **Windows PC (beta):** 64-bit Windows 10 or 11, an NVIDIA, AMD or Intel graphics card, and Steam with your VR games
- **Linux PC (beta):** Steam with your VR games (with Proton), X11, PulseAudio or PipeWire, WebKitGTK 4.1, and a
  graphics card that can encode video (VA-API on AMD and Intel, or NVENC on NVIDIA with driver 520 or newer)
- **Real SteamVR on the Mac (optional, beta):** install SteamVR from VRmin's Steam (Library › Tools)

### Pico headsets
The same Quest app runs on **Pico 4** and **Pico Neo 3** (install the APK with `adb install`). Their controllers work,
and so does passthrough (your room, the transitions). On Pico you can also play **SteamVR games in mixed reality**: in
Settings › Games, turn on *Play in your room*, pick a background color and set the same color in the game; that color
becomes see-through. Real hands with soft edges and the Quest's camera features aren't available there.

### Older headsets
VRmin runs on Quest 1, Quest 2 and Quest Pro. Quest 2 has been confirmed working by testers; Quest 1 and Pro haven't been
tested yet, so expect some rough edges. These
features need hardware that older headsets don't have, so they probably won't work (or will work differently):

| Feature | Quest 2 / Pro | Quest 1 |
|---|---|---|
| Passthrough (portal, mixed reality room, seeing your room) | Black and white on Quest 2, color on Pro | Not available |
| Real hands with soft edges | Hard edges (needs Quest 3's camera access) | Not available |
| USB-C cable connection | Works with recent system updates | Probably not (old system) |
| Refresh rate | Up to 120 Hz | 72 Hz only |
| Several Mac windows at once | Works | May be limited (old system) |

Older headsets also have weaker video decoders: if the picture stutters, lower the quality in VRmin Host's settings
(this also makes the Mac work less). If you try VRmin on an older headset, please tell us how it went in an
[Issue](../../issues)!

## Install

### 1. On your Mac
1. Download **`VRmin Host <version>.zip`** from [Releases](../../releases/latest) and double‑click it.
2. Drag **VRmin Host** to your **Applications** folder.
3. The first time, **right‑click → Open** (macOS warns because the app isn't from the App Store). On newer macOS
   versions, if it still won't open, go to **System Settings → Privacy & Security** and click **Open Anyway**.
4. In VRmin Host, click **Install** next to *Windows games engine*, then **Install** next to *Steam*.
5. Open Steam from VRmin Host, sign in, and download your VR games.
6. macOS will ask for **Screen Recording** (to show your desktop and windows) and **Accessibility** (for the pointer
   and keyboard) permissions.

### 2. On your Quest
1. Turn on [developer mode](https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/)
   on your Quest.
2. Download **`VRmin-<version>.apk`** from [Releases](../../releases/latest) and install it with
   [SideQuest](https://sidequestvr.com) (or `adb install VRmin-<version>.apk`).
3. Find it in **Library → Unknown sources → VRmin**.

Once VRmin Host is set up, it can also install and update the Quest app for you: turn on **Sentinel Mode**'s tools
in VRmin Host, connect the Quest with a USB-C cable and click **Install** next to *Quest app*.

### 3. Play
Open **VRmin Host** on the Mac and **VRmin** on the Quest. The Quest finds your Mac by itself: pick it and connect.
Choose a game from the **Games** tab, and play.

### Updates
VRmin Host checks for new versions by itself: when there's one, click **Update** at the top. The Quest app updates
from VRmin Host too, over the USB-C cable. On Windows and Linux, VRmin Host updates itself the same way.

### Windows and Linux (beta)
There are also early versions for PCs, from the [Releases](../../releases/latest):
- **Windows:** download **VRmin Windows**, unzip it and open **VRmin Host.exe**. It plays your Steam VR games on the
  Quest and shows the Windows desktop in the headset.
- **Linux:** download **VRmin Linux**, extract it and open `vrmin-host`. Your Steam VR games (with Proton) use VRmin
  while VRmin Host is open; when you close it, your VR settings go back to how they were.

The steps are in the `README.txt` file inside each one.

## FAQ

**Which games work?**
Many SteamVR games that use DirectX 11 work, but not all of them. VRmin Host shows what it detected for each game and
lets you try another way to run it (its menu › **VR system**). If a game doesn't work well with OpenComposite, try the
real SteamVR: it's usually the most stable. If the real SteamVR is slow or won't open, try OpenComposite, which uses
less memory. Games with anti‑cheat or DirectX 12 usually don't work yet. Support for Vulkan games is experimental.

**How much latency is there?**
Around 50–60 ms from your head moving to the picture changing, on a good 5 GHz Wi‑Fi network. The first minutes
of a game are slower while it prepares its graphics.

**Is it safe? Does it touch my games?**
VRmin doesn't modify or redistribute game files. It downloads Wine, DXMT, OpenComposite and the official Steam
installer on your Mac, and it doesn't collect any data.

**Is the connection private?**
Between a Mac and the Quest, yes: everything that travels between them (picture, sound, keyboard, clipboard) is encrypted
with TLS 1.3 since 0.65, and the Quest remembers your Mac and warns you if another computer pretends to be it. The Windows
and Linux versions aren't encrypted yet: use them only on a network you trust.

**Something doesn't work.**
Click **"Something's wrong"** in VRmin Host (it collects the logs into a .zip on your Desktop) and open an
[Issue](../../issues/new/choose) with it.

**Does it work on Windows or Linux?**
Yes, in beta: download **VRmin Windows** or **VRmin Linux** from the [Releases](../../releases/latest) (see
[Windows and Linux (beta)](#windows-and-linux-beta)). They haven't been tested much yet, so please tell us how it goes.
The Mac version is still the main one.

**Where can I ask questions, share ideas or tell you which games work?**
In [Discussions](../../discussions). Compatibility reports (even "it works great!") are very welcome as
[Issues](../../issues/new/choose) too.

## A note on vibe coding

I'll be honest: nobody likes vibe-coded projects, and deep down I'm the first one to hate on them. But sometimes
people need a tool that nobody else is willing to make. Mac users have waited years to play SteamVR games, and no one
was going to build this for us. That's the idea VRmin was born from.

So VRmin was written with AI, and tested for hours on real hardware, one game at a time. It is open source so
anyone can read every line, check what it does, and make it better. If you find something ugly, a pull request is
very welcome.

## Building from source

See [docs/BUILDING.md](docs/BUILDING.md).

## Support

VRmin is free. If you enjoy it, you can buy me a coffee: **[☕ ko-fi.com/thevermin](https://ko-fi.com/thevermin)**

## License

VRmin © 2026 thevermin, licensed under the [GNU GPL v3.0](LICENSE) with additional terms
([NOTICE.md](NOTICE.md)): if you share a modified version, keep it open source under the same license, credit the
original (**"Based on VRmin by thevermin"**, with a link to this repository) and use a different name and logo.

Third‑party software: [third-party notices](mac/app/recursos/LICENCIAS_DE_TERCEROS.md). VRmin is an independent project, not
affiliated with Meta, Valve or Apple.
