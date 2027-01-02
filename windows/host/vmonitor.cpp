// Monitor virtual: una pantalla más de la PC que solo se ve en el Quest. Windows necesita un driver firmado para eso: se
// usa Virtual Display Driver (MIT, firmado por SignPath Foundation), que VRmin Host instala con un botón la primera vez
// (Windows pide permiso de administrador). Queda instalado pero fuera del escritorio: VRmin lo agrega al escritorio
// cuando el Quest abre el monitor virtual y lo saca al cerrarlo (eso no necesita permisos).
#include "host.h"
#include <shellapi.h>
#include <urlmon.h>
#include <bcrypt.h>
#include <thread>
#include <cmath>

static const wchar_t *VDD_URL = L"https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/25.7.23/VirtualDisplayDriver-x86.Driver.Only.zip";
static const char *VDD_SHA256 = "e24210692b442b39af763536330ce78b423f19342b7a7792c26de3944e418b3a";
static const wchar_t *NEFCON_URL = L"https://github.com/nefarius/nefcon/releases/download/v1.14.0/nefcon_v1.14.0.zip";
static const char *NEFCON_SHA256 = "a15557da24a9efca203158de3b43b0eaf982db231f0194031f1ed428bc13e669";
static const uint32_t DISPLAY_BIT = 0x40000000;

static std::mutex vLock;
static std::recursive_mutex topology;
static std::atomic<double> g_primaryAspect{0};
static uint32_t previous=0;
static std::string wideErr;
double wideAspect() { return g_primaryAspect.load(); }
std::string wideError() { std::lock_guard<std::recursive_mutex> guard(topology); return wideErr; }
static bool g_on = false;
static std::string g_err, g_busy;

/// El monitor del driver (\\.\DISPLAYn), esté o no en el escritorio ("" si el driver no está)
static std::wstring vddDevice(bool *attached = nullptr) {
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof dd;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++, dd.cb = sizeof dd)
        if (wcsstr(dd.DeviceString, L"Virtual Display Driver")) {
            if (attached) *attached = (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
            return dd.DeviceName;
        }
    return L"";
}
bool vmonInstalled() { return !vddDevice().empty(); }

/// El número de pantalla del monitor virtual (como los demás monitores) mientras está abierto; 0 si no
uint32_t vmonDisplayId() {
    { std::lock_guard<std::mutex> g(vLock); if (!g_on) return 0; }
    bool att = false;
    std::wstring d = vddDevice(&att);
    const wchar_t *p = att ? wcsstr(d.c_str(), L"DISPLAY") : nullptr;
    return p ? DISPLAY_BIT | (uint32_t)_wtoi(p + 7) : 0;
}

static double g_aspect = 16.0 / 9;   // la forma que pidió el visor (normal, wide o ultrawide)
static std::string g_side = "r";     // de qué lado de la pantalla principal está en el visor, y cuánto corrido
static double g_off = 0;

/// Lo pone en el escritorio o lo saca. La resolución: la que ofrezca el driver con la forma más parecida a la pedida
/// (1920×1080 en la normal); el lugar: pegado a la pantalla principal del visor del mismo lado que en el visor
static bool attach(const std::wstring &dev, bool on) {
    if (dev.empty()) return false;
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    dm.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    if (on) {
        double aspect, off;
        std::string side;
        { std::lock_guard<std::mutex> g(vLock); aspect = g_aspect; side = g_side; off = g_off; }
        DWORD bw = 0, bh = 0;
        double best = 1e9;
        DEVMODEW m{};
        m.dmSize = sizeof m;
        for (DWORD i = 0; EnumDisplaySettingsW(dev.c_str(), i, &m); i++) {
            if (aspect>2 && m.dmPelsHeight && std::fabs(double(m.dmPelsWidth)/m.dmPelsHeight/aspect-1)>0.06) continue;
            if (m.dmPelsWidth > 5120 || m.dmPelsHeight < 720) continue;
            // (la forma manda; entre las de la misma forma, la de altura más cerca de 1080)
            double cost = std::fabs(std::log((double)m.dmPelsWidth / m.dmPelsHeight / aspect)) * 10 + std::fabs((double)m.dmPelsHeight - 1080) / 1080;
            if (cost < best - 1e-6) { best = cost; bw = m.dmPelsWidth; bh = m.dmPelsHeight; }
        }
        if (aspect>2 && !bw) return false;
        dm.dmPelsWidth = bw ? bw : 1920;
        dm.dmPelsHeight = bh ? bh : 1080;
        const RECT mb = deskBoundsNow();
        const long w = dm.dmPelsWidth, h = dm.dmPelsHeight, mw = mb.right - mb.left, mh = mb.bottom - mb.top;
        long x = mb.right, y = mb.top + mh / 2 + (long)(off * mh) - h / 2;
        if (side == "l") x = mb.left - w;
        if (side == "u" || side == "d") { x = mb.left + mw / 2 + (long)(off * mw) - w / 2; y = side == "u" ? mb.top - h : mb.bottom; }
        // (que se toquen aunque esté muy corrido: Windows pide que las pantallas compartan algo de borde)
        if (side == "u" || side == "d") x = std::min(std::max(x, mb.left - w + 100), mb.right - 100);
        else y = std::min(std::max(y, mb.top - h + 100), mb.bottom - 100);
        dm.dmPosition.x = x;
        dm.dmPosition.y = y;
    }
    LONG r = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
    if (r == DISP_CHANGE_SUCCESSFUL) r = ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL) logmsg("[monitor] Windows didn't %s the virtual monitor (code %ld)", on ? "add" : "remove", r);
    else if (on) logmsg("[monitor] Virtual monitor on the desktop: %lux%lu at %ld,%ld", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmPosition.x, dm.dmPosition.y);
    else logmsg("[monitor] Virtual monitor removed from the desktop");
    return r == DISP_CHANGE_SUCCESSFUL;
}

/// El visor cambió la forma del monitor (normal, wide, ultrawide): otra resolución del driver
void vmonFit(double aspect) {
    std::lock_guard<std::recursive_mutex> guard(topology);
    if (g_primaryAspect>0) return;
    {
        std::lock_guard<std::mutex> g(vLock);
        if (std::fabs(aspect - g_aspect) < 0.01) return;
        g_aspect = aspect;
        if (!g_on) return;
    }
    attach(vddDevice(), true);
}

/// El visor movió el monitor a otro lado de la pantalla principal: en la PC también, así el mouse cruza por el mismo borde
void vmonArrange(const std::string &side, double off) {
    std::lock_guard<std::recursive_mutex> guard(topology);
    if (g_primaryAspect>0) return;
    {
        std::lock_guard<std::mutex> g(vLock);
        if (side == g_side && std::fabs(off - g_off) < 0.02) return;
        g_side = side; g_off = off;
        if (!g_on) return;
    }
    attach(vddDevice(), true);
}

static void setOurs(bool v) {
    { std::lock_guard<std::mutex> g(g_setLock); if (g_set.vmonOurs == v) return; g_set.vmonOurs = v; }
    saveSettings();
}

void vmonSet(bool on) {
    std::lock_guard<std::recursive_mutex> guard(topology);
    if (g_primaryAspect>0) {
        if (!on) { wideSet(0); return; }
        std::lock_guard<std::mutex> lock(vLock);
        g_err=tr("Volvé a Normal para liberar el monitor virtual","Switch to Normal to free the virtual monitor");
        return;
    }
    std::wstring dev = vddDevice();
    {
        std::lock_guard<std::mutex> g(vLock);
        if (dev.empty()) {
            g_on = false;
            g_err = on ? tr("Falta instalar el monitor virtual: en VRmin Host, «Monitor virtual» › Instalar", "The virtual monitor isn't installed: in VRmin Host, \"Virtual monitor\" › Install") : "";
            return;
        }
        if (on == g_on) return;
        g_on = on;
        g_err.clear();
    }
    bool ok = attach(dev, on);
    if (!ok) { std::lock_guard<std::mutex> g(vLock); g_on = !on; g_err = tr("Windows no dejó agregar el monitor virtual", "Windows didn't let VRmin add the virtual monitor"); }
    setOurs(ok ? on : !on);
    uiRefresh();
}
bool vmonOn() { std::lock_guard<std::mutex> g(vLock); return g_on; }
std::string vmonError() { std::lock_guard<std::mutex> g(vLock); return g_err; }

/// Al abrir y al cerrar VRmin Host: si quedó en el escritorio por VRmin (se cerró de golpe), se saca
void vmonCleanup() {
    bool ours;
    { std::lock_guard<std::mutex> g(g_setLock); ours = g_set.vmonOurs; }
    bool att = false;
    std::wstring dev = vddDevice(&att);
    if ((ours || vmonOn()) && !dev.empty() && att) attach(dev, false);
    { std::lock_guard<std::mutex> g(vLock); g_on = false; }
    setOurs(false);
}

/// Al abrir VRmin Host: lo que haya quedado, fuera; y si el Quest se desconecta un rato, el monitor se saca (así no
/// quedan ventanas en una pantalla que no se ve)
void vmonStart() {
    std::thread([] {
        vmonCleanup();
        uint64_t away = 0;
        while (true) {
            Sleep(2000);
            if (questConnected() || !vmonOn()) { away = 0; continue; }
            if (!away) away = nowNs();
            else if (nowNs() - away > 15000000000ull) { logmsg("[monitor] The Quest disconnected: removing the virtual monitor"); vmonSet(false); away = 0; }
        }
    }).detach();
}

Json vmonState() {
    std::lock_guard<std::mutex> g(vLock);
    return Json::object().set("installed", !vddDevice().empty()).set("on", g_on).set("busy", g_busy);
}

static std::string sha256File(const std::wstring &path) {
    std::string data = readFile(path);
    BCRYPT_ALG_HANDLE alg;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "";
    uint8_t h[32];
    BCryptHash(alg, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), h, 32);
    BCryptCloseAlgorithmProvider(alg, 0);
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
    return hex;
}

/// Baja el driver y nefcon (el instalador de drivers, MIT), los revisa y los instala con permiso de administrador
bool vmonInstall() {
    {
        std::lock_guard<std::mutex> g(vLock);
        if (!g_busy.empty()) return false;
        g_busy = tr("Bajando el monitor virtual…", "Downloading the virtual monitor…");
    }
    auto done = [](bool ok, const char *msg) {
        if (msg) logmsg("[monitor] %s", msg);
        std::lock_guard<std::mutex> g(vLock);
        g_busy.clear();
        return ok;
    };
    std::wstring dir = dataDir() + L"\\vdd", vz = dir + L"\\vdd.zip", nz = dir + L"\\nefcon.zip", x = dir + L"\\files";
    CreateDirectoryW(dir.c_str(), nullptr);
    logmsg("[monitor] Downloading Virtual Display Driver 25.7.23 and nefcon 1.14.0…");
    if (FAILED(URLDownloadToFileW(nullptr, VDD_URL, vz.c_str(), 0, nullptr)) || FAILED(URLDownloadToFileW(nullptr, NEFCON_URL, nz.c_str(), 0, nullptr)))
        return done(false, "Couldn't download it. Is the PC online?");
    if (sha256File(vz) != VDD_SHA256 || sha256File(nz) != NEFCON_SHA256) return done(false, "The downloaded files aren't the expected ones: not installed");
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring ps = std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    runCapture(ps, L"-NoProfile -NonInteractive -Command \"Remove-Item -LiteralPath '" + x + L"' -Recurse -Force -ErrorAction SilentlyContinue; Expand-Archive -LiteralPath '" + vz +
                       L"' -DestinationPath '" + x + L"' -Force; Expand-Archive -LiteralPath '" + nz + L"' -DestinationPath '" + x + L"' -Force\"", 120000, nullptr);
    std::wstring inf = x + L"\\VirtualDisplayDriver\\MttVDD.inf", nef = x + L"\\x64\\nefconw.exe";
    if (GetFileAttributesW(inf.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(nef.c_str()) == INVALID_FILE_ATTRIBUTES) return done(false, "The downloaded files are damaged");
    { std::lock_guard<std::mutex> g(vLock); g_busy = tr("Instalando (aceptá el permiso de Windows)…", "Installing (accept Windows' permission prompt)…"); }
    logmsg("[monitor] Installing: Windows asks for administrator permission (and may ask to trust \"SignPath Foundation\", the driver's signer)");
    // Con permiso de administrador: los ajustes del driver (sus resoluciones) y el driver. Los .zip se vuelven a
    // revisar ahí mismo, por si algo los cambió en el medio.
    std::wstring script = dir + L"\\install.ps1";
    writeFile(script, "param($vz, $nz, $x)\r\n"
                      "if ((Get-FileHash -Algorithm SHA256 $vz).Hash -ne '" + std::string(VDD_SHA256) + "') { exit 3 }\r\n"
                      "if ((Get-FileHash -Algorithm SHA256 $nz).Hash -ne '" + std::string(NEFCON_SHA256) + "') { exit 3 }\r\n"
                      "Remove-Item -LiteralPath $x -Recurse -Force -ErrorAction SilentlyContinue\r\n"
                      "Expand-Archive -LiteralPath $vz -DestinationPath $x -Force\r\n"
                      "Expand-Archive -LiteralPath $nz -DestinationPath $x -Force\r\n"
                      "New-Item -ItemType Directory -Force 'C:\\VirtualDisplayDriver' | Out-Null\r\n"
                      "if (-not (Test-Path 'C:\\VirtualDisplayDriver\\vdd_settings.xml')) { Copy-Item (Join-Path $x 'VirtualDisplayDriver\\vdd_settings.xml') 'C:\\VirtualDisplayDriver\\' }\r\n"
                      "$p = Start-Process -FilePath (Join-Path $x 'x64\\nefconw.exe') -ArgumentList @('install', (Join-Path $x 'VirtualDisplayDriver\\MttVDD.inf'), 'Root\\MttVDD', '--no-duplicates') -Wait -PassThru\r\n"
                      "exit $p.ExitCode\r\n");
    std::wstring args = L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script + L"\" \"" + vz + L"\" \"" + nz + L"\" \"" + x + L"\"";
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof ei;
    ei.fMask = SEE_MASK_NOCLOSEPROCESS;
    ei.lpVerb = L"runas";
    ei.lpFile = ps.c_str();
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&ei) || !ei.hProcess) return done(false, "Not installed: Windows' permission wasn't given");
    WaitForSingleObject(ei.hProcess, 300000);
    DWORD code = 1;
    GetExitCodeProcess(ei.hProcess, &code);
    CloseHandle(ei.hProcess);
    // Windows lo agrega solo al escritorio al instalarlo: queda fuera hasta que el Quest lo abra
    bool att = false;
    std::wstring dev;
    for (int i = 0; i < 40 && (dev = vddDevice(&att)).empty(); i++) Sleep(500);
    if (dev.empty()) {
        logmsg("[monitor] The installer finished with code %lu", code);
        return done(false, "The virtual monitor didn't show up after installing");
    }
    if (att && !vmonOn()) attach(dev, false);
    return done(true, "Done: the virtual monitor is installed. Open it from the headset (Add monitor)");
}

// Only use an unoccupied Virtual Display Driver output. Never resize the physical monitor.
void wideSet(double aspect) {
    std::lock_guard<std::recursive_mutex> guard(topology);
    wideErr.clear();
    double old=g_primaryAspect.load();
    if (aspect==0) {
        if (old==0) return;
        deskSetDisplay(previous);
        g_primaryAspect=0;
        vmonSet(false);
        if (vmonOn()) { g_primaryAspect=old; deskSetDisplay(vmonDisplayId()); wideErr=tr("No se pudo quitar el monitor","Could not detach the display"); return; }
        vmonFit(16./9);
        return;
    }
    if (!std::isfinite(aspect) || aspect<2 || aspect>4) { wideErr=tr("Formato inválido","Invalid aspect ratio"); return; }
    bool attached=false;
    auto dev=vddDevice(&attached);
    if (dev.empty()) { wideErr=tr("Instalá Virtual Display Driver en el Host","Install Virtual Display Driver in Host"); return; }
    if (!old && (vmonOn() || attached)) { wideErr=tr("El monitor virtual está ocupado","The virtual monitor is in use"); return; }
    if (!old) previous=deskDisplayId();
    else deskSetDisplay(previous);
    { std::lock_guard<std::mutex> g(vLock); g_aspect=aspect; g_err.clear(); }
    bool ok;
    if (old) ok=attach(dev,true);
    else { vmonSet(true); ok=vmonOn(); }
    uint32_t id=vmonDisplayId();
    if (!ok || !id) {
        { std::lock_guard<std::mutex> g(vLock); g_aspect=old?old:16./9; }
        if (old) { attach(dev,true); deskSetDisplay(vmonDisplayId()); }
        else if (vmonOn()) vmonSet(false);
        wideErr=tr("El driver no ofrece esa resolución. Revisá los modos de VDD.","Resolution unavailable. Check VDD display modes.");
        return;
    }
    g_primaryAspect=aspect;
    deskSetDisplay(id);
}
