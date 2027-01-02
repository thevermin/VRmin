@echo off
rem Starts Titanfall 2 VR (CircuitLord's mod) from VRmin.
rem The EA app has to be running and signed in before the game starts:
rem if the mod's launcher opens the EA app itself, it waits forever.
setlocal
rem (the folder of this file: the game can be on another drive)
for %%d in ("%~dp0.") do set "G=%%~fd"
set "EA=C:\Program Files\Electronic Arts\EA Desktop\EA Desktop\EALauncher.exe"
set "EALOG=C:\ProgramData\EA Desktop\Logs\EADesktop.log"
set "T=%TEMP%\tf2vr"
cd /d "%G%"

tasklist > "%T%-tasks.txt"
find /i "Titanfall2VRLauncher.exe" "%T%-tasks.txt" >nul
if not errorlevel 1 goto already
find /i "EADesktop.exe" "%T%-tasks.txt" >nul
if not errorlevel 1 goto game

echo [tf2vr] Opening the EA app
call :signins before
start "" "%EA%"
set /a N=0
:wait
ping -n 2 127.0.0.1 >nul
set /a N+=1
call :signins now
if not "%now%"=="%before%" if not "%now%"=="0" goto ready
if %N% lss 300 goto wait
echo [tf2vr] The EA app did not sign in within 5 minutes. Sign in there, then start the game again.
exit /b 1

:ready
echo [tf2vr] EA app signed in after about %N% checks
ping -n 4 127.0.0.1 >nul

:game
echo [tf2vr] Starting the game
set "TF2VR_OPENXR=1"
set "SteamAppId=1237970"
set "SteamGameId=1237970"
set "ContentId=Origin.OFR.50.0001456"
rem Microsoft's shader compiler, next to the game: Wine's own draws the laser sight as a white block
set "WINEDLLOVERRIDES=%WINEDLLOVERRIDES%;d3dcompiler_47=n,b"
"%G%\TF2VR\tools\crash_monitor.exe" "%G%\TF2VR" "%G%\Titanfall2VRLauncher.exe" -profile=TF2VR -novid -nominidumps -windowed -w 1280 -h 720 +ns_has_agreed_to_send_token 2 +ns_masterserver_hostname http://127.0.0.1:9 +ns_report_server_to_masterserver 0 +sp_not_focus_pause 0 +not_focus_sleep 0 +sound_without_focus 1 +hud_setting_adsDof 0 +dof_enable 0 +mat_letterbox_aspect_threshold 0 +dvs_enable 0 +mat_viewportscale 1 +mat_vsync_mode 0 +fps_max 0 +fps_max_use_refresh 0
echo [tf2vr] The game closed (code %errorlevel%)
exit /b 0

:already
echo [tf2vr] The game is already running
exit /b 0

rem Puts the size of the list of sign-ins in the EA app's log into the variable named %1
:signins
findstr /c:"onAuthSuccessUpdated" "%EALOG%" > "%T%-signins.txt" 2>nul
for %%f in ("%T%-signins.txt") do set "%1=%%~zf"
exit /b 0
