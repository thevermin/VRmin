// La ventana de VRmin Host: una página (ui.html, dentro del .exe) en WebView2, el navegador de Windows. La página pide
// el estado cada segundo y llama a las acciones con window.vrmin(acción, dato). Sin WebView2, queda la ventana chica.
#include "host.h"
#include <shellapi.h>
#include <tlhelp32.h>
#include <set>
#include <thread>
#include "webview/webview.h"
#include <algorithm>
#include <wrl/client.h>
#include <cmath>
#include "drop.h"

static std::atomic<HWND> trackingWindow{nullptr};
static std::atomic<bool> openingTracking{false};
void closeTracking() {
    HWND hwnd=trackingWindow.load();
    if (hwnd) PostMessageW(hwnd,WM_CLOSE,0,0);
}
static std::string forwardTracking(const std::string &req,uint64_t session) {
    if (!sentinelOn() || questSession()!=session || req.size()>2048) return "false";
    auto a=Json::parse(req);
    if (a.a.size()!=2) return "false";
    const auto &h=a.a[0],&w=a.a[1];
    auto limited=[](const Json &v,double lo,double hi) {
        double n=v.num();
        return std::isfinite(n)?std::clamp(n,lo,hi):0.;
    };
    auto head=Json::object().set("type","vigiahead").set("ok",h["ok"].boolean())
        .set("dx",limited(h["dx"],-1.5,1.5)).set("dy",limited(h["dy"],-1.2,.6))
        .set("dz",limited(h["dz"],-1.,1.)).set("yaw",0).set("pitch",0);
    auto hands=Json::object().set("type","vigiahands");
    for (auto field:{"lx","ly","lc","rx","ry","rc"}) hands.set(field,limited(w[field],0,1));
    questSendText(head.dump(),session);
    questSendText(hands.dump(),session);
    return "true";
}
static void trackingPanel() {
    if (!sentinelOn() || !questConnected()) return;
    if (openingTracking.exchange(true)) {
        if (auto wnd=trackingWindow.load()) { ShowWindow(wnd,SW_RESTORE); SetForegroundWindow(wnd); }
        return;
    }
    const auto session=questSession();
    try {
        webview::webview camera(false,nullptr);
        auto *ctl=static_cast<ICoreWebView2Controller*>(camera.browser_controller().value());
        Microsoft::WRL::ComPtr<ICoreWebView2> view;
        Microsoft::WRL::ComPtr<ICoreWebView2_3> mapped;
        // IID from WebView2.h. MinGW lacks a uuidof specialization for this revision.
        static constexpr GUID webview3{0xa0d6df20,0x3b92,0x416d,{0xaa,0x0c,0x43,0x7a,0x9c,0x72,0x78,0x57}};
        auto path=exeDir()+L"\\camera";
        if (!ctl || FAILED(ctl->get_CoreWebView2(&view)) || FAILED(view->QueryInterface(webview3,(void**)mapped.GetAddressOf())) ||
            FAILED(mapped->SetVirtualHostNameToFolderMapping(L"tracking.vrmin.invalid",path.c_str(),COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY)))
            throw std::runtime_error("WebView2 local mapping failed");
        camera.set_title("VRmin · Sentinel");
        camera.set_size(500,510,WEBVIEW_HINT_NONE);
        camera.bind("tracking",[session](const std::string &r){return forwardTracking(r,session);});
        camera.navigate(std::string("https://tracking.vrmin.invalid/index.html#")+(IDIOMA_ES?"es":"en"));
        trackingWindow=(HWND)camera.window().value();
        if (sentinelOn() && questSession()==session) camera.run();
        trackingWindow=nullptr;
    } catch (const std::exception &e) { logmsg("[sentinel] %s",e.what()); }
    trackingWindow=nullptr;
    openingTracking=false;
    questSendText("{\"type\":\"vigiahead\",\"ok\":false}",session);
    questSendText("{\"type\":\"vigiahands\",\"lc\":0,\"rc\":0}",session);
}


void settingsApply(const Json &m);
std::string pcGpuName();
int pcVram();
std::string pcGpu();
bool reportMake(bool fromHeadset);
std::vector<std::string> logTail();
std::set<std::string> gamesOpenDirs();
std::string gameStatusOf(const std::string &id);
void gameStatusSet(const std::string &id, const std::string &status);
bool steamInstalled();
bool steamRunning();
void steamOpen();
void steamClose();

// ---------- La PC: abrir al iniciar Windows y no suspender ----------
static const wchar_t *RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static bool openAtLogin() {
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, L"VRmin Host", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}
static void setOpenAtLogin(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(exe) + L"\"";
        RegSetValueExW(k, L"VRmin Host", 0, REG_SZ, (const BYTE *)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else RegDeleteValueW(k, L"VRmin Host");
    RegCloseKey(k);
    logmsg("[pc] Open VRmin Host when Windows starts: %s", on ? "yes" : "no");
}
static bool keepAwake() { std::lock_guard<std::mutex> g(g_setLock); return g_set.keepAwake; }
static void awakeThread() {
    // (el «no suspender» de Windows vale para el hilo que lo pide: este hilo vive mientras VRmin Host esté abierto)
    bool on = false;
    while (true) {
        bool want = keepAwake() && questConnected();
        if (want != on) {
            SetThreadExecutionState(want ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
            on = want;
        }
        Sleep(2000);
    }
}

// ---------- «¿Funcionó?»: al cerrar un juego que no se había probado ----------
static std::mutex askLock;
static Json g_ask;                 // {id, name} o nada
static std::set<std::string> wasOpen;
static void watchGames(const std::vector<GameEntry> &games, const std::set<std::string> &open) {
    std::lock_guard<std::mutex> g(askLock);
    for (auto &d : wasOpen)
        if (!open.count(d))
            for (auto &ge : games) {
                std::string low = ge.dir;
                for (auto &c : low) c = (char)tolower((unsigned char)c);
                std::string st = gameStatusOf(ge.id);
                if (low == d && ge.vr && (st.empty() || st == "sin probar")) g_ask = Json::object().set("id", ge.id).set("name", ge.name);
            }
    wasOpen = open;
}

// ---------- Estado para la página ----------
static Json stateJson() {
    Settings s;
    { std::lock_guard<std::mutex> g(g_setLock); s = g_set; }
    SetupState su = setupCheck();
    std::set<std::string> open = gamesOpenDirs();
    std::vector<GameEntry> list = gamesList();
    watchGames(list, open);
    Json prof = profilesState();
    Json games = Json::array();
    for (auto &ge : list) {
        std::string low = ge.dir;
        for (auto &c : low) c = (char)tolower((unsigned char)c);
        games.push(Json::object().set("id", ge.id).set("name", ge.name).set("dir", ge.dir).set("vr", ge.vr).set("open", open.count(low) > 0)
                       .set("status", gameStatusOf(ge.id)).set("own", prof["own"].has(ge.dir)));
    }
    std::string stats;
    if (gameActive()) {
        Json p = perfSnapshot();
        char b[320];
        snprintf(b,sizeof b,"%s · %s · %.0f → %.0f fps · %.1f ms · %.1f Mbps · %s %.0f ms · %s %.0f ms",
                 p["transfer"].str().c_str(),p["encoder"].str().c_str(),
                 p["inputFps"].num(),p["encoderFps"].num(),p["video"].num(),p["targetKbps"].num()/1000,
                 tr("cola","queue"),p["queueMs"].num(),tr("envío","send"),p["sendMs"].num());
        stats = b;
    }
    std::vector<std::string> tail = logTail();
    std::string busy = gamesBusy() ? gamesStatus() : "";
    Json ask;
    { std::lock_guard<std::mutex> g(askLock); ask = g_ask; }
    Json o = Json::object();
    o.set("lang", IDIOMA_ES ? "es" : "en").set("version", VRMIN_WIN_VERSION).set("pairCode", (int)g_pairCode)
     .set("quest", Json::object().set("connected", questConnected()).set("wifi", (bool)g_questWifi))
     .set("setup", Json::object().set("runtimeOk", su.runtimeOk).set("ocOk", su.ocOk))
     .set("steam", Json::object().set("installed", steamInstalled()).set("running", steamRunning()))
     .set("games", games).set("askWorked", ask).set("busy", busy).set("launchError",busy.empty()?gamesStatus():"").set("stats", stats).set("lastLog", tail.empty() ? std::string() : tail.back())
     .set("cfg", Json::object().set("eye", s.eye).set("fps", s.fps).set("mbps", s.mbps).set("codec", s.hevc ? "hevc" : "h264").set("fov", s.fov).set("audio", s.audio))
     .set("gpu", Json::object().set("name", pcGpu()).set("vram", pcVram())).set("prof", prof)
     .set("mic", Json::object().set("on", micEnabled()).set("cable", micCableInstalled()))
     .set("gpuTest",gpuTestState()).set("gpuBusy",gameActive() || gamesBusy()).set("adaptive",s.adaptive).set("liveVR",s.liveVR).set("pc", Json::object().set("openAtLogin", openAtLogin()).set("keepAwake", s.keepAwake)).set("dataDir", utf8(dataDir()))
     .set("cable", cableState()).set("upd", updatesState()).set("sentinel", sentinelOn()).set("vmon", vmonState())
     .set("rec", Json::object().set("on", recording()).set("secs", recording() ? (double)((nowNs() - recordingSince()) / 1000000000ull) : 0.0).set("quest", s.recQuest));
    return o;
}

static void openUrl(const std::string &u) {
    // (solo las páginas de VRmin y de lo que hace falta instalar)
    static const char *ok[] = {"https://ko-fi.com/thevermin", "https://github.com/thevermin/", "https://vb-audio.com/Cable/", "https://store.steampowered.com/about/"};
    for (const char *p : ok)
        if (u.rfind(p, 0) == 0) { ShellExecuteW(nullptr, L"open", wide(u).c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
}

/// Una acción de la página: devuelve lo que la página recibe (JSON)
static std::string handle(const std::string &cmd, const Json &a) {
    if (cmd == "state") return stateJson().dump();
    if (cmd == "log") {
        Json l = Json::array();
        for (auto &s : logTail()) l.push(s);
        return l.dump();
    }
    if (cmd == "settings") { settingsApply(a); return "true"; }
    if (cmd == "prof") { profilesApply(a); return "true"; }
    if (cmd == "play") { gamesLaunch(a.str()); return "true"; }
    if (cmd == "quit") { std::thread(gamesQuit).detach(); return "true"; }
    if (cmd == "gameStatus") { gameStatusSet(a["id"].str(), a["status"].str()); return "true"; }
    if (cmd == "worked") {
        Json ask;
        { std::lock_guard<std::mutex> g(askLock); ask = g_ask; g_ask = Json(); }
        if (!a.str().empty() && ask.has("id")) gameStatusSet(ask["id"].str(), a.str());
        return "true";
    }
    if (cmd=="photosFolder") { photosFolder(); return "true"; }
    if (cmd=="sendFile") { std::thread(sendFile).detach(); return "true"; }
    if (cmd == "prepare") { std::thread([] { setupActivate(); }).detach(); return "true"; }
    if (cmd == "restore") { std::thread([] { setupRestoreSteamVR(); }).detach(); return "true"; }
    if (cmd == "steamOpen" || cmd == "steamShow") { steamOpen(); return "true"; }
    if (cmd == "steamClose") { std::thread(steamClose).detach(); return "true"; }
    if (cmd == "mic") { micSetEnabled(a.boolean(false)); return "true"; }
    if (cmd == "report") { std::thread([] { reportMake(false); }).detach(); return "true"; }
    if (cmd == "logs" || cmd == "data") { ShellExecuteW(nullptr, L"open", dataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); return "true"; }
    if (cmd == "openUrl") { openUrl(a.str()); return "true"; }
    if (cmd == "lang") {
        IDIOMA_ES = a.str() == "es";
        { std::lock_guard<std::mutex> g(g_setLock); g_set.lang = IDIOMA_ES ? "es" : "en"; }
        saveSettings();
        uiRefresh();
        return "true";
    }
    if (cmd == "cableInstall") { std::thread(cableInstallTools).detach(); return "true"; }
    if (cmd=="camera") { std::thread(trackingPanel).detach(); return "true"; }
    if (cmd == "sentinelStart") { std::thread(cableStartSentinel).detach(); return "true"; }
    if (cmd == "updateHost") { std::thread(updatesInstallHost).detach(); return "true"; }
    if (cmd == "questApp") { std::thread(updatesInstallQuestApp).detach(); return "true"; }
    if (cmd == "checkUpdates") { std::thread([] { updatesCheck(true); }).detach(); return "true"; }
    if (cmd == "beta") { updatesSetBeta(a.boolean(false)); return "true"; }
    if (cmd == "vmonInstall") { std::thread(vmonInstall).detach(); return "true"; }
    if (cmd == "record") { recordSet(!recording()); return "true"; }
    if (cmd == "recFolder") { recordOpenFolder(); return "true"; }
    if (cmd == "recQuest") {
        { std::lock_guard<std::mutex> g(g_setLock); g_set.recQuest = a.boolean(true); }
        saveSettings();
        return "true";
    }
    if (cmd == "openAtLogin") { setOpenAtLogin(a.boolean(false)); return "true"; }
    if (cmd=="liveVR") { if (a["on"].t==Json::Bool) liveSetting(a["key"].str(),a["on"].boolean()); return "true"; }
    if(cmd=="gpuTest") { startGpuTest(); return "true"; }
    if (cmd=="adaptive") {
        { std::lock_guard<std::mutex> guard(g_setLock); g_set.adaptive=a.boolean(true); }
        saveSettings(); return "true";
    }
    if (cmd == "keepAwake") {
        { std::lock_guard<std::mutex> g(g_setLock); g_set.keepAwake = a.boolean(false); }
        saveSettings();
        return "true";
    }
    if (cmd == "forget") {
        DeleteFileW((dataDir() + L"\\paired.json").c_str());
        logmsg("[quest] Paired Quests forgotten: they'll ask for the code next time");
        return "true";
    }
    return "null";
}

static std::string loadPage() {
    HRSRC r = FindResourceW(nullptr, L"UI_HTML", RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const char *p = g ? (const char *)LockResource(g) : nullptr;
    return p ? std::string(p, SizeofResource(nullptr, r)) : std::string();
}

/// Abre la ventana y espera a que se cierre. false si no se pudo (sin WebView2): queda la ventana chica
bool uiRun(HINSTANCE inst) {
    std::thread(awakeThread).detach();
    std::string page = loadPage();
    if (page.empty()) { logmsg("[window] The page is missing from VRmin Host.exe"); return false; }
    try {
        webview::webview w(false, nullptr);
        HWND hw = (HWND)w.window().value();
        HICON icon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        if (hw && icon) { SendMessageW(hw, WM_SETICON, ICON_BIG, (LPARAM)icon); SendMessageW(hw, WM_SETICON, ICON_SMALL, (LPARAM)icon); }
        w.set_title("VRmin Host");
        // (que entre en la pantalla, centrada: en pantallas chicas, más chica)
        RECT wa{0, 0, 1280, 800};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        UINT dpi = hw ? GetDpiForWindow(hw) : 96;
        int aw = MulDiv(wa.right - wa.left, 96, dpi ? dpi : 96), ah = MulDiv(wa.bottom - wa.top, 96, dpi ? dpi : 96);
        int ww = std::min(980, aw - 40), wh = std::min(760, ah - 60);
        w.set_size(std::min(720, ww), std::min(520, wh), WEBVIEW_HINT_MIN);
        w.set_size(ww, wh, WEBVIEW_HINT_NONE);
        if (hw) {
            RECT r;
            GetWindowRect(hw, &r);
            SetWindowPos(hw, nullptr, wa.left + (wa.right - wa.left - (r.right - r.left)) / 2, wa.top + (wa.bottom - wa.top - (r.bottom - r.top)) / 2, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER);
        }
        w.bind("vrmin", [](const std::string &req) -> std::string {
            Json a = Json::parse(req);   // ["acción", dato]
            if (a.t != Json::Arr || a.a.empty()) return "null";
            return handle(a.a[0].str(), a.a.size() > 1 ? a.a[1] : Json());
        });
        auto* ctl=static_cast<ICoreWebView2Controller*>(w.browser_controller().value());
        Microsoft::WRL::ComPtr<ICoreWebView2> browser;
        EventRegistrationToken token{};
        if(ctl && SUCCEEDED(ctl->get_CoreWebView2(&browser))) {
            auto* drop=new FileDrop();
            if(FAILED(browser->add_WebMessageReceived(drop,&token))) logmsg("[files] Drop handler unavailable");
            drop->Release();
        }
        w.set_html(page);
        logmsg("[window] VRmin Host window open");
        w.run();
        if(browser) browser->remove_WebMessageReceived(token);
    } catch (const std::exception &e) {
        logmsg("[window] Couldn't open the window with WebView2 (%s): using the simple window", e.what());
        return false;
    }
    return true;
}
