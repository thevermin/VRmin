#include "host.h"
#include <shellapi.h>
#include <shlobj.h>

static std::wstring vrpathFile() {
    wchar_t *p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) { r = std::wstring(p) + L"\\openvr\\openvrpaths.vrpath"; CoTaskMemFree(p); }
    return r;
}

// Register only our own directory. SteamVR keeps its other drivers and owns OpenXR.
static std::mutex setupLock;
static HANDLE readyEvent() {
    static HANDLE h = CreateEventW(nullptr, TRUE, FALSE, L"Local\\VRminSteamVRReady");
    return h;
}
void steamReady(bool on) {
    if (!readyEvent()) { logmsg("[SteamVR] Event creation failed: %lu", GetLastError()); return; }
    if (on) SetEvent(readyEvent()); else ResetEvent(readyEvent());
}
static std::wstring driver() { return exeDir() + L"\\driver_vrmin"; }
static std::wstring norm(std::wstring s) {
    for (auto &c:s) if (c == L'/') c=L'\\';
    while (!s.empty() && s.back()==L'\\') s.pop_back();
    return s;
}
static bool matches(const Json &item, const std::wstring &path) {
    return !_wcsicmp(norm(wide(item.str())).c_str(), norm(path).c_str());
}
static bool exists(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
SetupState setupCheck() {
    SetupState s;
    Json j = Json::parse(readFile(vrpathFile()));
    auto &rt=j["runtime"].a;
    s.runtimeOk = !rt.empty() && exists(norm(wide(rt.front().str())) + L"\\bin\\win64\\vrpathreg.exe");
    for (auto &v:j["external_drivers"].a) if (matches(v,driver()))
        s.ocOk = exists(driver()+L"\\bin\\win64\\driver_vrmin.dll") && exists(driver()+L"\\driver.vrdrivermanifest");
    return s;
}
static bool reg(const std::wstring &root, const wchar_t *op, const std::wstring &dir) {
    auto bin = root + L"\\bin\\win64";
    auto exe = bin + L"\\vrpathreg.exe";
    std::wstring cmd = L"\"" + exe + L"\" " + op + L" \"" + dir + L"\"";
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,bin.c_str(),&si,&pi)) {
        logmsg("[SteamVR] vrpathreg failed to start: %lu",GetLastError()); return false;
    }
    DWORD code=1;
    if (WaitForSingleObject(pi.hProcess,15000)==WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess,&code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    logmsg("[SteamVR] vrpathreg %s returned %lu",utf8(op).c_str(),code);
    return code==0;
}
static bool configure(bool enable) {
    std::lock_guard<std::mutex> guard(setupLock);
    auto root=steamVRRoot();
    if (root.empty()) { logmsg("[SteamVR] Install SteamVR and start it once."); return false; }
    Json j=Json::parse(readFile(vrpathFile()));
    auto &rt=j["runtime"].a;
    if (enable && (rt.empty() || !matches(rt.front(),root))) {
        if (!rt.empty() && !matches(rt.front(),dataDir()+L"\\OpenComposite")) {
            logmsg("[SteamVR] A different runtime is active. Select SteamVR in SteamVR settings."); return false;
        }
        if (!reg(root,L"setruntime",root)) return false;
    }
    bool found=false;
    for (auto &x:j["external_drivers"].a) if (matches(x,driver())) found=true;
    if (found!=enable && !reg(root,enable?L"adddriver":L"removedriver",driver())) return false;
    auto result=setupCheck();
    uiRefresh();
    return enable ? (result.runtimeOk && result.ocOk) : !result.ocOk;
}
bool setupActivate() { return configure(true); }
bool setupRestoreSteamVR() { return configure(false); }
void setupOnExit() { steamReady(false); }
