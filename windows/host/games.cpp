// Juegos de Steam instalados en la PC: lista, abrir y cerrar
#include "host.h"
#include "game_target.h"
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <ctime>
#include <map>
#include <set>
#include <thread>

static std::mutex gLock;
static std::vector<GameEntry> games;
static std::map<std::string, bool> vrCache;     // appid -> es VR (se guarda en juegos_vr.json)
static std::string status, selectedDir;
static bool busy = false;
static Json launching;                           // juego que se está abriendo (pantalla de carga del visor)
static uint64_t launchingAt = 0, lastScan = 0;
// (no son juegos: Steamworks, SteamVR, herramientas)
static const std::set<std::string> NOT_GAMES = {"228980", "250820", "1070560", "1391110", "1628350", "1826330", "1493710"};

static std::wstring steamPath() {
    wchar_t buf[MAX_PATH];
    DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) {
        std::wstring p = buf;
        for (auto &c : p) if (c == L'/') c = L'\\';
        return p;
    }
    return L"C:\\Program Files (x86)\\Steam";
}

/// Los valores "clave" "valor" de un archivo de Steam (.acf / .vdf), en orden
static std::vector<std::pair<std::string, std::string>> vdfPairs(const std::string &t) {
    std::vector<std::pair<std::string, std::string>> out;
    std::vector<std::string> toks;
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] != '"') {
            if (t[i] == '{' || t[i] == '}') toks.push_back(std::string(1, t[i]));
            continue;
        }
        std::string s;
        for (i++; i < t.size() && t[i] != '"'; i++) {
            if (t[i] == '\\' && i + 1 < t.size()) { i++; s += t[i] == '\\' ? '\\' : t[i]; } else s += t[i];
        }
        toks.push_back("\x01" + s);
    }
    for (size_t i = 0; i + 1 < toks.size(); i++)
        if (toks[i][0] == '\x01' && toks[i + 1][0] == '\x01') { out.push_back({toks[i].substr(1), toks[i + 1].substr(1)}); i++; }
    return out;
}

static std::vector<std::wstring> libraries() {
    std::vector<std::wstring> libs = {steamPath() + L"\\steamapps"};
    for (auto &kv : vdfPairs(readFile(steamPath() + L"\\steamapps\\libraryfolders.vdf")))
        if (kv.first == "path") {
            std::wstring p = wide(kv.second) + L"\\steamapps";
            bool dup = false;
            for (auto &l : libs) if (_wcsicmp(l.c_str(), p.c_str()) == 0) dup = true;
            if (!dup) libs.push_back(p);
        }
    return libs;
}

std::wstring steamVRRoot() {
    for (auto &lib : libraries()) {
        auto dir = lib + L"\\common\\SteamVR";
        if (GetFileAttributesW((dir + L"\\bin\\win64\\vrpathreg.exe").c_str()) != INVALID_FILE_ATTRIBUTES) return dir;
    }
    return {};
}

/// ¿Es un juego de VR? Si en su carpeta está la biblioteca de OpenVR o de OpenXR (o el plugin de Oculus), sí
static bool looksVR(const std::wstring &dir, int depth = 0) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool vr = false;
    std::vector<std::wstring> sub;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 4) sub.push_back(dir + L"\\" + n); continue; }
        if (_wcsicmp(n.c_str(), L"openvr_api.dll") == 0 || _wcsicmp(n.c_str(), L"openxr_loader.dll") == 0 || _wcsicmp(n.c_str(), L"OVRPlugin.dll") == 0 ||
            _wcsicmp(n.c_str(), L"OVRPlugin.dll") == 0) { vr = true; break; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (size_t i = 0; !vr && i < sub.size() && i < 200; i++) vr = looksVR(sub[i], depth + 1);
    return vr;
}

void gamesScan() {
    {
        std::lock_guard<std::mutex> g(gLock);
        if (vrCache.empty()) {
            Json c = Json::parse(readFile(dataDir() + L"\\vr_games.json"));
            for (auto &kv : c.o) vrCache[kv.first] = kv.second.boolean(true);
        }
    }
    std::vector<GameEntry> out;
    bool cacheChanged = false;
    for (auto &lib : libraries()) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((lib + L"\\appmanifest_*.acf").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            std::map<std::string, std::string> d;
            for (auto &kv : vdfPairs(readFile(lib + L"\\" + fd.cFileName))) if (!d.count(kv.first)) d[kv.first] = kv.second;
            std::string id = d["appid"], dir = d["installdir"];
            if (id.empty() || id.find_first_not_of("0123456789")!=std::string::npos || dir.empty() || NOT_GAMES.count(id)) continue;
            std::wstring full = lib + L"\\common\\" + wide(dir);
            if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            GameEntry e;
            e.id = id; e.dir = dir; e.name = d.count("name") ? d["name"] : dir;
            bool known;
            { std::lock_guard<std::mutex> g(gLock); known = vrCache.count(id) > 0; if (known) e.vr = vrCache[id]; }
            if (!known) {
                e.vr = looksVR(full);
                std::lock_guard<std::mutex> g(gLock);
                vrCache[id] = e.vr;
                cacheChanged = true;
            }
            // VRChat and the HL2 VR mods may load OpenVR from a launcher or plugin.
            if (id=="438100" || id=="658920" || id=="2177750" || id=="2177760") e.vr=true;
            out.push_back(e);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const GameEntry &a, const GameEntry &b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
    std::lock_guard<std::mutex> g(gLock);
    games = out;
    if (cacheChanged) {
        Json c = Json::object();
        for (auto &kv : vrCache) c.set(kv.first, kv.second);
        writeFile(dataDir() + L"\\vr_games.json", c.dump());
    }
}

std::vector<GameEntry> gamesList() {
    uint64_t now = nowNs();
    bool rescan;
    {
        std::lock_guard<std::mutex> g(gLock);
        rescan = now - lastScan > (gameActive() ? 30000000000ull : 5000000000ull) || (games.empty() && now - lastScan > 1000000000ull);
        if (rescan) lastScan = now;
    }
    if (rescan) std::thread(gamesScan).detach();
    std::lock_guard<std::mutex> g(gLock);
    return games;
}

static void setStatus(const std::string &s) { std::lock_guard<std::mutex> g(gLock); status = s; }
std::string gamesStatus() { std::lock_guard<std::mutex> g(gLock); return status; }
bool gamesBusy() { std::lock_guard<std::mutex> g(gLock); return busy; }

Json gamesLaunchingInfo(bool active) {
    std::lock_guard<std::mutex> g(gLock);
    if (active || (launching.t == Json::Obj && nowNs() - launchingAt > 240000000000ull)) launching = Json();
    if (active) return Json();
    return launching;
}

/// Procesos de juegos de Steam abiertos (los que corren desde steamapps\common\...)
static void forEachGameProcess(const std::function<void(DWORD pid, const std::string &folder)> &fn) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == self) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(p, 0, path, &n)) {
            std::wstring s(path, n), low = s;
            for (auto &c : low) c = towlower(c);
            size_t k = low.find(L"\\steamapps\\common\\");
            if (k != std::wstring::npos) {
                std::wstring rest = s.substr(k + 18);
                size_t e = rest.find(L'\\');
                fn(pe.th32ProcessID, utf8(e == std::wstring::npos ? rest : rest.substr(0, e)));
            }
        }
        CloseHandle(p);
    }
    CloseHandle(snap);
}

/// Las carpetas (en minúsculas) de los juegos abiertos ahora
std::set<std::string> gamesOpenDirs() {
    std::set<std::string> out;
    forEachGameProcess([&](DWORD, const std::string &f) {
        std::string low = f;
        for (auto &c : low) c = (char)tolower((unsigned char)c);
        out.insert(low);
    });
    return out;
}

// ---------- Si cada juego funciona (lo marca el usuario; queda en game_status.json) ----------
static std::mutex stLock;
static Json g_status;
static bool stLoaded = false;
std::string gameStatusOf(const std::string &id) {
    std::lock_guard<std::mutex> g(stLock);
    if (!stLoaded) { stLoaded = true; g_status = Json::parse(readFile(dataDir() + L"\\game_status.json")); if (g_status.t != Json::Obj) g_status = Json::object(); }
    return g_status[id].str();
}
void gameStatusSet(const std::string &id, const std::string &st) {
    gameStatusOf(id);
    std::lock_guard<std::mutex> g(stLock);
    if (st == "sin probar" || st.empty()) g_status.o.erase(id); else g_status.set(id, st);
    writeFile(dataDir() + L"\\game_status.json", g_status.dump());
}

// ---------- Steam ----------
bool steamInstalled() { return GetFileAttributesW((steamPath() + L"\\steam.exe").c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool processRunning(const wchar_t* name) {
    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) found = _wcsicmp(pe.szExeFile, name) == 0;
    CloseHandle(snap);
    return found;
}
bool steamRunning() { return processRunning(L"steam.exe"); }
void steamOpen() { ShellExecuteW(nullptr, L"open", L"steam://open/main", nullptr, nullptr, SW_SHOWNORMAL); }
void steamClose() {
    std::wstring exe = steamPath() + L"\\steam.exe";
    ShellExecuteW(nullptr, L"open", exe.c_str(), L"-shutdown", nullptr, SW_HIDE);
    logmsg("[steam] Closing Steam");
}

static std::string gameTarget() {
    auto open=gamesOpenDirs();
    std::lock_guard<std::mutex> lock(gLock);
    std::set<std::string> valid;
    for (auto &ge:games) {
        auto name=folded(ge.dir);
        if (open.count(name) && (ge.vr || name==folded(selectedDir))) valid.insert(name);
    }
    auto chosen=chooseGame(valid,selectedDir);
    for (auto &ge:games) if (!chosen.empty() && folded(ge.dir)==chosen) return ge.dir;
    return {};
}
std::string pendingGameDir() {
    std::lock_guard<std::mutex> g(gLock);
    return busy ? selectedDir : "";
}
std::string gamesRunningName() { return gameTarget(); }

static BOOL CALLBACK requestClose(HWND w,LPARAM pid) {
    DWORD owner=0;
    GetWindowThreadProcessId(w,&owner);
    if (owner==DWORD(pid) && IsWindowVisible(w)) PostMessageW(w,WM_CLOSE,0,0);
    return TRUE;
}
void gamesQuit() {
    auto chosen=gameTarget();
    if (!chosen.empty()) {
        forEachGameProcess([&](DWORD pid,const std::string &dir) {
            if (folded(chosen)==folded(dir)) EnumWindows(requestClose,LPARAM(pid));
        });
        for(int i=0;i<20 && gamesOpenDirs().count(folded(chosen));i++) Sleep(250);
        if (gamesOpenDirs().count(folded(chosen))) {
            setStatus(tr("El juego sigue abierto. Revisá si pide confirmación en la PC.","The game is still open. Check for a confirmation on the PC."));
            return;
        }
    }
    auto open=gamesOpenDirs();
    {
        std::lock_guard<std::mutex> lock(gLock);
        for (auto &ge:games) if (ge.vr && open.count(folded(ge.dir))) {
            status=tr("Hay otro juego VR abierto","Another VR game is open"); return;
        }
        selectedDir.clear();
    }
    HANDLE event=OpenEventW(EVENT_MODIFY_STATE,FALSE,L"Local\\VRminSteamVRExit");
    if (event) { SetEvent(event); CloseHandle(event); }
}

void gamesLaunch(const std::string &id) {
    GameEntry ge;
    bool found = false;
    {
        std::lock_guard<std::mutex> g(gLock);
        if (busy) return;
        for (auto &x : games) if (x.id == id) { ge = x; found = true; }
        if (!found) return;
        selectedDir=ge.dir;
        busy = true;
        status = std::string(tr("Abriendo ", "Opening ")) + ge.name + "…";
        launching = Json::object().set("id", ge.id).set("name", ge.name).set("t", (long long)time(nullptr));
        launchingAt = nowNs();
    }
    logmsg("[room] Opening %s from the headset%s", ge.name.c_str(), ge.vr ? "" : " (flat game)");
    std::thread([ge] {
        auto fail=[](std::string reason) {
            logmsg("[room] %s",reason.c_str());
            std::lock_guard<std::mutex> lock(gLock);
            busy=false; launching=Json(); selectedDir.clear(); status=reason;
        };
        if (ge.vr) {
            if (!questConnected()) return fail(tr("Conectá el Quest primero", "Connect your Quest first"));
            if (!setupActivate()) return fail(tr("Revisá la instalación de SteamVR y el registro del driver", "Check SteamVR installation and driver registration"));
        }
        // Steam abre el juego (y Steam mismo, si estaba cerrado)
        std::wstring url = L"steam://rungameid/" + wide(ge.id);
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)<=32)
            return fail(tr("Steam no pudo abrir el juego", "Steam could not launch the game"));
        if (ge.vr && gameActive()) profilesBegin(ge.dir);
        setStatus(ge.vr ? std::string(tr("Abriendo ", "Opening ")) + ge.name + tr("… (si Steam pregunta, elegí VR en la PC)", "… (if Steam asks, choose VR on the PC)")
                        : std::string(tr("Abriendo ", "Opening ")) + ge.name + tr("… aparece en el escritorio", "… it shows up on the desktop"));
        bool started=false, seen=false, streaming=false;
        uint64_t firstSeen=0;
        for (int i=0;i<(ge.vr?60:20);i++) {
            if(ge.vr && !questConnected()) return fail(tr("Se desconectó el Quest al iniciar","Quest disconnected during launch"));
            started=gamesOpenDirs().count(folded(ge.dir))>0;
            if(started) {
                seen=true;
                if(!ge.vr) break;
                if(!firstSeen) firstSeen=nowNs();
                // Loading frames repeated by the Host cannot confirm a successful launch.
                streaming=latestRealFrame()>firstSeen && latestEncodedFrame()>firstSeen && latestSentFrame()>firstSeen;
                if(streaming) break;
            } else firstSeen=0;
            Sleep(1000);
        }
        if (!started && seen) return fail(tr("El juego se abrió y se cerró durante el inicio. Revisá los registros del juego en la PC.",
                                            "The game exited during launch. Check its log on the PC."));
        if (!started) return fail(tr("Steam no inició el juego. Revisá la PC.","Steam did not start the game. Check the PC."));
        if (ge.vr && !streaming) {
            if(latestRealFrame()<=firstSeen) {
                if(!processRunning(L"vrserver.exe")) return fail(tr("El juego abrió sin SteamVR. Revisá el modo de inicio en Steam.",
                                                                    "The game opened without SteamVR. Check Steam launch mode."));
                if(!steamDriverConnected()) return fail(tr("SteamVR no conectó el driver VRmin. Revisá Complementos en SteamVR.",
                                                            "SteamVR did not connect the VRmin driver. Check SteamVR Add-ons."));
                return fail(tr("El driver está conectado pero no recibe cuadros nuevos.","Driver connected but no fresh frames arrived."));
            }
            if(latestEncodedFrame()<=firstSeen) return fail(tr("Llegó imagen pero falló la codificación. Probá la GPU en Ajustes.",
                                                               "Frames arrived but encoding failed. Run Test GPU in Settings."));
            return fail(tr("Hay video codificado pero no se completó el envío al Quest.","Video encoded but delivery to Quest stalled."));
        }
        std::lock_guard<std::mutex> g(gLock);
        busy = false;
        launching = Json();
        if (status.rfind(tr("Abriendo", "Opening"), 0) == 0 || status.rfind(tr("Preparando", "Setting"), 0) == 0) status.clear();
    }).detach();
}
