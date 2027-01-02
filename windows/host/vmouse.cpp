// VRmin OS en Windows: el mouse de la PC pasa al visor (como en la Mac y en visionOS). Contra cualquier borde de la
// pantalla que se ve en el visor, seguir empujando un poco y el mouse sigue de largo al visor: ahí vas a la ventana que
// quieras; al volver a la pantalla de la PC en el visor, vuelve a la PC en ese lugar. Mientras está en el visor, la PC
// no lo recibe (ni al teclado: escribe en la ventana del visor), el puntero de la PC se esconde, y Esc lo trae de vuelta.
//
// Cómo: los movimientos crudos del mouse (Raw Input, llegan aunque la ventana de VRmin no esté adelante: hacen falta
// porque contra el borde el puntero no se mueve más), y ganchos de bajo nivel del mouse y del teclado para que la PC
// no los reciba mientras están en el visor. El puntero se esconde cambiando los punteros del sistema por uno vacío, y
// siempre se devuelven (al volver, al apagar la pantalla, al cerrar y al abrir VRmin Host).
#include "host.h"
#include <thread>

static std::mutex vmLock;
static bool g_active = false, g_inVR = false, g_onMon = false;   // (g_onMon: el mouse está en el monitor virtual)
static double g_push = 0;
struct DragSource { HWND window=nullptr; RECT bounds{}; POINT start{}; DWORD process=0; };
static DragSource drag;
static void beginDrag(POINT p) {
    drag={};
    HWND h=GetAncestor(WindowFromPoint(p),GA_ROOT);
    RECT r;
    DWORD pid=0;
    if (!h || !GetWindowThreadProcessId(h,&pid) || pid==GetCurrentProcessId() ||
        !GetWindowRect(h,&r) || p.y<r.top || p.y>r.top+GetSystemMetrics(SM_CYCAPTION)*2+12) return;
    drag={h,r,p,pid};
}
static bool draggingWindow() {
    GUITHREADINFO info{}; info.cbSize=sizeof info;
    RECT r;
    DWORD pid=0;
    if (!drag.window || !(GetAsyncKeyState(VK_LBUTTON)&0x8000) ||
        !GetGUIThreadInfo(0,&info) || !(info.flags&GUI_INMOVESIZE) || info.hwndMoveSize!=drag.window ||
        !GetWindowThreadProcessId(drag.window,&pid) || pid!=drag.process || !GetWindowRect(drag.window,&r)) return false;
    // Exclude a resize from the top border.
    return r.right-r.left==drag.bounds.right-drag.bounds.left &&
           r.bottom-r.top==drag.bounds.bottom-drag.bounds.top;
}

static float g_pendX = 0, g_pendY = 0;
static int g_moved = 0;
static HHOOK g_mHook = nullptr, g_kHook = nullptr;
static HWND g_wnd = nullptr;
static uint64_t g_typingAt = 0, g_reportAt = 0;
static std::string g_problem;

/// La pantalla donde está el mouse: la principal del visor o el monitor virtual
/// (se vuelve a leer cada medio segundo: el gancho del mouse tiene que contestar enseguida)
static RECT curRect(bool onMon) {
    static std::mutex m;
    static RECT monR{};
    static uint64_t monAt = 0;
    if (onMon) {
        std::lock_guard<std::mutex> g(m);
        if (nowNs() - monAt > 500000000ull) {
            monAt = nowNs();
            monR = RECT{};
            uint32_t id = vmonDisplayId();
            if (id) for (auto &d : displaysList()) if (d.id == id) monR = d.r;
        }
        if (monR.right > monR.left) return monR;
    }
    return deskBoundsNow();
}

// ---------------------------------------------------------------- esconder el puntero de la PC
static void cursorsHidden(bool hide) {
    static bool hidden = false;
    if (hide == hidden) return;
    hidden = hide;
    if (!hide) { SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0); return; }   // (los del sistema, como estaban)
    BYTE andMask[128], xorMask[128];
    memset(andMask, 0xFF, sizeof andMask); memset(xorMask, 0, sizeof xorMask);
    const DWORD ids[] = {32512, 32513, 32514, 32515, 32516, 32642, 32643, 32644, 32645, 32646, 32648, 32649, 32650, 32651};
    for (DWORD id : ids) {
        HCURSOR c = CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, andMask, xorMask);
        if (c && !SetSystemCursor(c, id)) DestroyCursor(c);   // (SetSystemCursor se queda con el puntero)
    }
}

static void enterVR(const RECT &b, POINT p, bool mon) {
    {
        std::lock_guard<std::mutex> g(vmLock);
        g_inVR = true; g_pendX = g_pendY = 0; g_moved = 0;
    }
    cursorsHidden(true);
    const float u = (p.x - b.left) / (float)std::max(1L, b.right - b.left), v = (p.y - b.top) / (float)std::max(1L, b.bottom - b.top);
    char js[160];
    snprintf(js, sizeof js, "{\"type\":\"vmouse\",\"enter\":true,\"u\":%.4f,\"v\":%.4f,\"w\":%ld%s}", u, v, b.right - b.left, mon ? ",\"mon\":true" : "");
    questSendText(js);
    logmsg("[mouse] The mouse moved into the headset");
}

static void back(float u, float v, bool mon) {
    bool was;
    { std::lock_guard<std::mutex> g(vmLock); was = g_inVR; g_inVR = false; g_onMon = mon; g_pendX = g_pendY = 0; }
    cursorsHidden(false);
    if (!was) return;
    RECT b = curRect(mon);
    SetCursorPos(b.left + (int)(std::min(std::max(u, 0.01f), 0.99f) * (b.right - b.left)),
                 b.top + (int)(std::min(std::max(v, 0.01f), 0.99f) * (b.bottom - b.top)));
    logmsg("[mouse] The mouse came back to the PC");
}

static void flush() {
    float dx, dy;
    { std::lock_guard<std::mutex> g(vmLock); dx = g_pendX; dy = g_pendY; g_pendX = g_pendY = 0; }
    if (nowNs() - g_reportAt > 2000000000ull) { g_reportAt = nowNs(); if (g_moved) logmsg("[mouse] In the headset: %d moves in 2 s", g_moved); g_moved = 0; }
    if (dx == 0 && dy == 0) return;
    char js[96];
    snprintf(js, sizeof js, "{\"type\":\"vmouse\",\"dx\":%.1f,\"dy\":%.1f}", dx, dy);
    questSendText(js);
}

// ---------------------------------------------------------------- movimientos crudos
static void rawMove(long dx, long dy) {
    bool active, inVR, mon;
    { std::lock_guard<std::mutex> g(vmLock); active = g_active; inVR = g_inVR; mon = g_onMon; }
    if (!active) return;
    if (inVR) {
        std::lock_guard<std::mutex> g(vmLock);
        g_pendX += dx; g_pendY += dy; g_moved++;
        return;
    }
    // contra un borde de la pantalla que se ve en el visor, y empujando hacia afuera: al visor por ese lugar del borde
    RECT b = curRect(mon);
    POINT p; GetCursorPos(&p);
    double along = 0; bool bottom = false;
    if (p.x <= b.left + 1 && dx < 0) along = -dx;
    else if (p.x >= b.right - 2 && dx > 0) along = dx;
    else if (p.y <= b.top + 1 && dy < 0) along = -dy;
    else if (p.y >= b.bottom - 2 && dy > 0) { along = dy; bottom = true; }   // (abajo un poco más: ahí suele estar la barra de tareas)
    if (along == 0) { g_push = 0; return; }
    g_push += along;
    if (g_push < (bottom ? 70 : 40)) return;
    g_push = 0;
    bool held=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
    if (held) {
        if (mon || !draggingWindow()) return;
        auto info=windowForTear(drag.window);
        if (info.t!=Json::Obj) return;
        auto original=drag.bounds;
        const int width=std::max(1L,original.right-original.left);
        info.set("grabX",int(1000.*(drag.start.x-original.left)/width)).set("sh",(int)(b.bottom-b.top));
        if (!PostMessageW(drag.window,WM_CANCELMODE,0,0)) return;
        SetWindowPos(drag.window,nullptr,original.left,original.top,0,0,SWP_ASYNCWINDOWPOS|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        drag={};
        enterVR(b,p,false);
        questSendText("{\"type\":\"vmouse\",\"btn\":1,\"down\":true}");
        questSendText(info.dump());
        return;
    }
    enterVR(b, p, mon);
}

// ---------------------------------------------------------------- ganchos: la PC no recibe el mouse ni el teclado
static LRESULT CALLBACK mouseHook(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        bool active, inVR, mon;
        { std::lock_guard<std::mutex> g(vmLock); active = g_active; inVR = g_inVR; mon = g_onMon; }
        const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)l;
        if (w==WM_LBUTTONUP) drag={};
        if (active && !inVR && w==WM_LBUTTONDOWN && !(m->flags & LLMHF_INJECTED)) beginDrag(m->pt);
        if (active && inVR && !(m->flags & LLMHF_INJECTED)) {
            switch (w) {
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP: {
                flush();
                const bool left = w == WM_LBUTTONDOWN || w == WM_LBUTTONUP, down = w == WM_LBUTTONDOWN || w == WM_RBUTTONDOWN;
                char js[64];
                snprintf(js, sizeof js, "{\"type\":\"vmouse\",\"btn\":%d,\"down\":%s}", left ? 1 : 2, down ? "true" : "false");
                questSendText(js);
                break;
            }
            case WM_MOUSEWHEEL: {   // (120 por vuelta de la ruedita: en la Mac, unos 10 puntos)
                const float sc = (short)HIWORD(m->mouseData) / 12.f;
                char js[64];
                snprintf(js, sizeof js, "{\"type\":\"vmouse\",\"scroll\":%.1f}", sc);
                questSendText(js);
                break;
            }
            default: break;
            }
            return 1;   // (mientras está en el visor, la PC no lo recibe)
        }
        // (como en la Mac y en visionOS: el mouse no se va solo a otra pantalla de la PC; contra el borde sigue al visor)
        if (active && !inVR && w == WM_MOUSEMOVE && !(m->flags & LLMHF_INJECTED)) {
            RECT b = curRect(mon);
            if (m->pt.x < b.left || m->pt.x >= b.right || m->pt.y < b.top || m->pt.y >= b.bottom) {
                SetCursorPos(std::min(std::max(m->pt.x, b.left), b.right - 1), std::min(std::max(m->pt.y, b.top), b.bottom - 1));
                return 1;
            }
        }
    }
    return CallNextHookEx(g_mHook, code, w, l);
}

static LRESULT CALLBACK keyHook(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        bool active, inVR;
        { std::lock_guard<std::mutex> g(vmLock); active = g_active; inVR = g_inVR; }
        const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)l;
        const bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
        if (active && !inVR && down && nowNs() - g_typingAt > 300000000ull) {
            // (escribiendo en la PC: el visor muestra tu teclado real; solo avisa que escribís, no qué)
            g_typingAt = nowNs();
            questSendText("{\"type\":\"typing\"}");
        }
        if (active && inVR && !(k->flags & LLKHF_INJECTED)) {
            if (down) {
                const DWORD vk = k->vkCode;
                if (vk == VK_ESCAPE) {   // (Esc: el mouse vuelve a la PC; así nunca queda sin mouse)
                    questSendText("{\"type\":\"vmouse\",\"off\":true}");
                    back(0.5f, 0.5f, false);
                    return 1;
                }
                const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                const char *named = vk == VK_RETURN ? "return" : vk == VK_BACK ? "delete" : vk == VK_TAB ? "tab" : vk == VK_LEFT ? "left"
                                  : vk == VK_RIGHT ? "right" : vk == VK_UP ? "up" : vk == VK_DOWN ? "down" : vk == VK_DELETE ? "fdelete" : nullptr;
                if (named) {
                    char js[96];
                    snprintf(js, sizeof js, "{\"type\":\"vkey\",\"k\":\"%s\"%s}", named, ctrl ? ",\"cmd\":true" : "");
                    questSendText(js);
                } else {
                    // la letra que escribe esa tecla con el idioma del teclado y Mayús (Ctrl, como Cmd en la Mac: la letra sola)
                    BYTE st[256] = {0};
                    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) st[VK_SHIFT] = 0x80;
                    if (GetKeyState(VK_CAPITAL) & 1) st[VK_CAPITAL] = 0x01;
                    if (!ctrl && (GetAsyncKeyState(VK_RMENU) & 0x8000)) { st[VK_CONTROL] = 0x80; st[VK_MENU] = 0x80; }   // (AltGr)
                    wchar_t buf[8];
                    HKL lay = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
                    int n = ToUnicodeEx(vk, k->scanCode, st, buf, 8, 4, lay);   // (4: sin cambiar el estado de las teclas muertas)
                    if (n > 0) {
                        std::string t = utf8(std::wstring(buf, n));
                        if (ctrl) for (auto &ch : t) ch = (char)tolower((unsigned char)ch);
                        questSendText(Json::object().set("type", "vkey").set("text", t).set("cmd", ctrl).dump());
                    }
                }
            }
            return 1;   // (mientras el mouse está en el visor, las teclas van al visor)
        }
    }
    return CallNextHookEx(g_kHook, code, w, l);
}

static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INPUT) {
        RAWINPUT ri; UINT sz = sizeof ri;
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1 && ri.header.dwType == RIM_TYPEMOUSE
            && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && (ri.data.mouse.lLastX || ri.data.mouse.lLastY))
            rawMove(ri.data.mouse.lLastX, ri.data.mouse.lLastY);
    } else if (msg == WM_TIMER) {
        bool inVR; { std::lock_guard<std::mutex> g(vmLock); inVR = g_inVR; }
        if (inVR) flush();
    }
    return DefWindowProcW(h, msg, w, l);
}

void vmouseStart() {
    cursorsHidden(true); cursorsHidden(false);   // (por si quedaron escondidos: VRmin Host se cerró de golpe con el mouse en el visor)
    std::thread([] {
        WNDCLASSW wc{}; wc.lpfnWndProc = wndProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"VRminMouse";
        RegisterClassW(&wc);
        g_wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        RAWINPUTDEVICE rid{0x01, 0x02, RIDEV_INPUTSINK, g_wnd};   // (el mouse, aunque la ventana no esté adelante)
        if (!RegisterRawInputDevices(&rid, 1, sizeof rid)) logmsg("[mouse] Could not read the mouse (Raw Input)");
        g_mHook = SetWindowsHookExW(WH_MOUSE_LL, mouseHook, GetModuleHandleW(nullptr), 0);
        g_kHook = SetWindowsHookExW(WH_KEYBOARD_LL, keyHook, GetModuleHandleW(nullptr), 0);
        if (!g_mHook || !g_kHook) {
            logmsg("[mouse] Could not hook the mouse and keyboard");
            std::lock_guard<std::mutex> g(vmLock);
            g_problem = tr("El mouse de la PC no puede pasar al visor (Windows no dejó leerlo)", "The PC mouse can't move into the headset (Windows didn't allow reading it)");
        }
        else logmsg("[mouse] Ready: the mouse can go from the PC into the headset through the edges");
        SetTimer(g_wnd, 1, 8, nullptr);   // (los movimientos se juntan y se mandan cada 8 ms)
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }).detach();
}

/// La pantalla de la PC se ve en el visor (o no): solo ahí el mouse puede pasar al visor
void vmouseSetActive(bool on) {
    bool wasVR;
    { std::lock_guard<std::mutex> g(vmLock); g_active = on; wasVR = g_inVR; }
    if (!on && wasVR) back(0.5f, 0.5f, false);
}

/// Lo que manda el visor: el puntero volvió a la pantalla de la PC (o al monitor virtual), o el visor pide el mouse
void vmouseMessage(const Json &m) {
    if (m["back"].boolean(false)) { back((float)m["u"].num(0.5), (float)m["v"].num(0.5), m["mon"].boolean(false)); return; }
    if (m["mode"].str() == "vr") {
        bool ok;
        { std::lock_guard<std::mutex> g(vmLock); ok = g_active && !g_inVR; if (ok) { g_inVR = true; g_pendX = g_pendY = 0; } }
        if (ok) { cursorsHidden(true); logmsg("[mouse] The mouse moved into the headset (you looked at another window)"); }
        else questSendText("{\"type\":\"vmouse\",\"off\":true}");
    }
}

std::string vmouseProblem() { std::lock_guard<std::mutex> g(vmLock); return g_problem; }

/// Al cerrar VRmin Host: el mouse y el puntero vuelven a la PC
void vmouseCleanup() {
    vmouseSetActive(false);
    cursorsHidden(false);
}
