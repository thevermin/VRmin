VRmin for Windows (beta)
========================

Play the Steam VR games on your Windows PC on the Quest, and use the Windows desktop from the headset.

What you need
- 64-bit Windows 10 (1809 or newer) or Windows 11.
- An NVIDIA, AMD or Intel graphics card (the PC uses it to compress the picture).
- The Quest and the PC on the same Wi-Fi network (better if the PC is wired to the router).
- The VRmin app on the Quest (the same one used with the Mac).

How to use it
1. Unzip this folder anywhere (for example in Documents) and open "VRmin Host.exe". Its window shows the connection,
   your Steam games and the settings (it uses WebView2, which comes with Windows 10 and 11).
   Verify your download and its checksum before opening it.
2. When Windows Firewall asks, allow access on private networks.
3. Keep the entire extracted folder together.
4. Connect Quest using USB debugging. In Host, under Headset over USB-C cable, install the cable tools if needed.
   In the Lab package, click Install Lab to install the matching APK. It uses its own package and keeps the public app.
   Install SteamVR from Steam, run it once, then close it.
5. Click Set up in Host. For OpenXR games select SteamVR as the active OpenXR runtime in SteamVR settings.
6. Open VRmin Lab on the Quest and enter the pairing code shown on your PC before starting SteamVR. Pick a game. If prompted, enable VRmin in SteamVR Add-ons and restart SteamVR.
Use Remove driver before moving this folder or uninstalling. Other headsets keep their drivers.

Quality
- Pick Low, Medium, High or Ultra in the headset (Settings, or the in-game menu). The one for your graphics card is
  marked as recommended. Each game can also have its own quality.

Headset microphone in games
- Games normally use the PC's microphone. To use the Quest's microphone instead, install VB-CABLE (free,
  https://vb-audio.com/Cable/), then click "Use the headset's microphone" in VRmin Host.
- While you play, Windows' microphone becomes "CABLE Output" (the headset's microphone). When you stop playing, the
  microphone you had comes back.

Virtual monitor
- One more PC screen that only shows in the headset. Windows needs a driver for that: VRmin uses Virtual Display
  Driver (free, MIT, https://github.com/VirtualDrivers/Virtual-Display-Driver). Click "Install" in "Virtual monitor"
  once (Windows asks for administrator permission). Then open it from the headset with "Add monitor".
- VRmin only adds it to the desktop while the headset shows it. To remove the driver: Device Manager, Display
  adapters, Virtual Display Driver, Uninstall device.

SteamVR uses the bundled native VRmin driver (OpenVR SDK license in licenses).
3D with AI uses ONNX Runtime (MIT) and DirectML (Microsoft), in the "ai" folder, and downloads the Depth Anything V2
small model (Apache 2.0) the first time. Licenses are in the "licenses" folder.

If something goes wrong: click "Something's wrong". It saves a report on the Desktop and opens the GitHub page to
send it in an Issue.
https://github.com/thevermin/VRmin/issues

Sentinel camera (optional)
- Start Sentinel Mode. In Host, choose Camera and Start camera. Allow camera access only if you want tracking.
- Face the game and click Recenter. Stop or close the panel to end camera capture.
- Head translation and wrist estimates run locally using MediaPipe Pose Landmarker Lite. No audio or camera frames
  are sent to the headset. The tracking panel needs WebView2. See licenses/MediaPipe.txt.

Desktop
- Wide and Ultrawide use one free Virtual Display Driver output and a matching mode, such as 2560x1080 or 3840x1080.
  Return to Normal before using it as an extra display. Windows treats this screen as an extended desktop.
- Drop up to 16 local files into Host or use Settings > Send file to Quest. Files sent from Quest arrive in Downloads/VRmin with the Quest- prefix.
- Open Photos folder and add JPEG or PNG files. Find notes.json via Settings > Show data.
- Music uses the current Windows media session on Windows 10 1809 or newer. Seeking depends on the player.
- Drag a window title bar through the edge of the desktop to open its view in VR. The PC keeps the source window.
- During a game, only the windows selected as overlays continue streaming. Open the in-game window list to refresh it.
- This is a Lab build. Use the matching Quest Lab APK. Keep the driver, camera, AI and licenses folders beside Host.

Windows Lab diagnostics
- Before playing, run Settings > This PC > Test GPU. This checks shared textures, stereo color
  and the selected hardware encoder using synthetic images. It does not benchmark a game.
- During SteamVR, D3D11 means shared textures. CPU means system-memory transfer. HW or SW
  identifies the separate video encoder. Sentinel uses system memory for its preview.
- Adaptive bitrate never exceeds your setting. Automatic scale is opt-in per profile and
  uses stable samples to adjust the next launch. Queue time is estimated from queued bytes.
