// VRmin OS en Linux (X11): el mouse de la PC pasa al visor (como en la Mac y en Windows). Contra cualquier borde de la
// pantalla que se ve en el visor, seguir empujando un poco y el mouse sigue de largo al visor; al volver a la pantalla
// de la PC en el visor, vuelve a la PC en ese lugar. Mientras está en el visor, X11 le da el mouse y el teclado solo a
// VRmin (un grab, con un puntero vacío): la PC no los recibe, las teclas van a la ventana del visor y Esc lo trae.
//
// Los movimientos llegan crudos con XInput2 (contra el borde el puntero ya no se mueve: hace falta lo que empuja).
#include "host.h"
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include "x11.h"   // (después de la extensión: x11.h saca la macro Bool que la extensión usa)
#include <cmath>
#include <cstdarg>
#include <thread>
#include <poll.h>

static std::mutex vmLock;
static bool g_active = false, g_inVR = false;
static float g_pendX = 0, g_pendY = 0;
static std::string g_problem;

static void send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void send(const char *fmt, ...) {
    char js[200];
    va_list ap; va_start(ap, fmt); vsnprintf(js, sizeof js, fmt, ap); va_end(ap);
    questSendText(js);
}

static ScreenRect shownRect() { return deskBoundsNow(); }

/// Todo pasa en un hilo con su propia conexión a X11
static void loop() {
    Display *d = xOpen();
    if (!d) return;   // (sin X11: Wayland, eso todavía no está)
    int xiOp, ev, er, maj = 2, min = 2;   // (2.1 o más: los movimientos crudos siguen llegando durante el grab)
    if (!XQueryExtension(d, "XInputExtension", &xiOp, &ev, &er) || XIQueryVersion(d, &maj, &min) != Success) {
        logmsg("[mouse] XInput2 is missing: the mouse can't move into the headset");
        std::lock_guard<std::mutex> g(vmLock);
        g_problem = tr("El mouse de la PC no puede pasar al visor (falta XInput2)", "The PC mouse can't move into the headset (XInput2 is missing)");
        XCloseDisplay(d);
        return;
    }
    Window root = DefaultRootWindow(d);
    unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {0};
    XISetMask(mask, XI_RawMotion);
    XISetMask(mask, XI_RawKeyPress);
    XIEventMask em{XIAllMasterDevices, (int)sizeof mask, mask};
    XISelectEvents(d, root, &em, 1);
    // el puntero vacío (mientras el mouse está en el visor no se ve en la PC)
    char none = 0;
    Pixmap pm = XCreateBitmapFromData(d, root, &none, 1, 1);
    XColor black{};
    Cursor blank = XCreatePixmapCursor(d, pm, pm, &black, &black, 0, 0);
    XFlush(d);
    logmsg("[mouse] Ready: the mouse can go from the PC into the headset through the edges");

    bool grabbed = false;
    double push = 0;
    uint64_t typingAt = 0, flushAt = 0;
    auto grab = [&](bool on) {
        if (on == grabbed) return;
        if (on) {
            int a = XGrabPointer(d, root, False, ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, blank, CurrentTime);
            int b = XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
            if (a != GrabSuccess || b != GrabSuccess) logmsg("[mouse] X11 didn't give VRmin the mouse and keyboard (%d, %d)", a, b);
        } else {
            XUngrabPointer(d, CurrentTime);
            XUngrabKeyboard(d, CurrentTime);
        }
        XFlush(d);
        grabbed = on;
    };
    const int fd = ConnectionNumber(d);
    while (true) {
        // lo que pidió el resto (entrar por la ventana del visor, volver, apagar la pantalla)
        bool active, inVR;
        { std::lock_guard<std::mutex> g(vmLock); active = g_active; inVR = g_inVR; }
        grab(active && inVR);
        if (inVR && nowNs() - flushAt > 8000000ull) {   // (los movimientos se juntan y se mandan cada 8 ms)
            flushAt = nowNs();
            float dx, dy;
            { std::lock_guard<std::mutex> g(vmLock); dx = g_pendX; dy = g_pendY; g_pendX = g_pendY = 0; }
            if (dx != 0 || dy != 0) send("{\"type\":\"vmouse\",\"dx\":%.1f,\"dy\":%.1f}", dx, dy);
        }
        if (!XPending(d)) { pollfd p{fd, POLLIN, 0}; poll(&p, 1, 8); continue; }
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == GenericEvent && e.xcookie.extension == xiOp && XGetEventData(d, &e.xcookie)) {
            const XIRawEvent *r = (const XIRawEvent *)e.xcookie.data;
            if (e.xcookie.evtype == XI_RawKeyPress && active && !inVR && nowNs() - typingAt > 300000000ull) {
                // (escribiendo en la PC: el visor muestra tu teclado real; solo avisa que escribís, no qué)
                typingAt = nowNs();
                questSendText("{\"type\":\"typing\"}");
            } else if (e.xcookie.evtype == XI_RawMotion && active) {
                double v[2] = {0, 0};
                const double *val = r->raw_values;
                for (int i = 0; i < 2 && i < r->valuators.mask_len * 8; i++) if (XIMaskIsSet(r->valuators.mask, i)) v[i] = *val++;
                if (inVR) {
                    std::lock_guard<std::mutex> g(vmLock);
                    g_pendX += (float)v[0]; g_pendY += (float)v[1];
                } else {
                    Window rr, cr; int px, py, wx, wy; unsigned int mk;
                    XQueryPointer(d, root, &rr, &cr, &px, &py, &wx, &wy, &mk);
                    const ScreenRect b = shownRect();
                    // (como en la Mac: el mouse no se va solo a otra pantalla de la PC; contra el borde sigue al visor)
                    if (px < b.left || px >= b.right || py < b.top || py >= b.bottom) {
                        XWarpPointer(d, None, root, 0, 0, 0, 0, std::min(std::max(px, b.left), b.right - 1), std::min(std::max(py, b.top), b.bottom - 1));
                        XFlush(d);
                        px = std::min(std::max(px, b.left), b.right - 1); py = std::min(std::max(py, b.top), b.bottom - 1);
                    }
                    double along = 0; bool bottom = false;
                    if (px <= b.left + 1 && v[0] < 0) along = -v[0];
                    else if (px >= b.right - 2 && v[0] > 0) along = v[0];
                    else if (py <= b.top + 1 && v[1] < 0) along = -v[1];
                    else if (py >= b.bottom - 2 && v[1] > 0) { along = v[1]; bottom = true; }   // (abajo un poco más: ahí suele estar el panel)
                    if (along == 0) push = 0;
                    else if ((push += along) >= (bottom ? 70 : 40)) {
                        push = 0;
                        { std::lock_guard<std::mutex> g(vmLock); g_inVR = true; g_pendX = g_pendY = 0; }
                        send("{\"type\":\"vmouse\",\"enter\":true,\"u\":%.4f,\"v\":%.4f,\"w\":%d}", (px - b.left) / (float)std::max(1, b.right - b.left),
                             (py - b.top) / (float)std::max(1, b.bottom - b.top), b.right - b.left);
                        logmsg("[mouse] The mouse moved into the headset");
                    }
                }
            }
            XFreeEventData(d, &e.xcookie);
        } else if ((e.type == ButtonPress || e.type == ButtonRelease) && grabbed) {
            const unsigned btn = e.xbutton.button;
            if (btn == 1 || btn == 3) send("{\"type\":\"vmouse\",\"btn\":%d,\"down\":%s}", btn == 1 ? 1 : 2, e.type == ButtonPress ? "true" : "false");
            else if (e.type == ButtonPress && (btn == 4 || btn == 5)) send("{\"type\":\"vmouse\",\"scroll\":%.1f}", btn == 4 ? 10.f : -10.f);
        } else if (e.type == KeyPress && grabbed) {
            char buf[16];
            KeySym ks = 0;
            int n = XLookupString(&e.xkey, buf, sizeof buf, &ks, nullptr);
            const bool ctrl = (e.xkey.state & ControlMask) != 0;
            if (ks == XK_Escape) {   // (Esc: el mouse vuelve a la PC; así nunca queda sin mouse)
                questSendText("{\"type\":\"vmouse\",\"off\":true}");
                vmouseMessage(Json::object().set("back", true).set("u", 0.5).set("v", 0.5));
                continue;
            }
            const char *named = ks == XK_Return || ks == XK_KP_Enter ? "return" : ks == XK_BackSpace ? "delete" : ks == XK_Tab ? "tab" : ks == XK_Left ? "left"
                              : ks == XK_Right ? "right" : ks == XK_Up ? "up" : ks == XK_Down ? "down" : ks == XK_Delete ? "fdelete" : nullptr;
            if (named) send("{\"type\":\"vkey\",\"k\":\"%s\"%s}", named, ctrl ? ",\"cmd\":true" : "");
            else {
                // la letra de esa tecla (con Ctrl, como Cmd en la Mac: la letra sola). XLookupString da Latin-1: se pasa a UTF-8
                std::string t;
                if (ctrl && ks >= XK_a && ks <= XK_z) t = std::string(1, (char)ks);
                else if (ctrl && ks >= XK_A && ks <= XK_Z) t = std::string(1, (char)(ks - XK_A + 'a'));
                else for (int i = 0; i < n; i++) {
                    unsigned char ch = (unsigned char)buf[i];
                    if (ch < 0x20 || ch == 0x7F) continue;
                    if (ch < 0x80) t += (char)ch; else { t += (char)(0xC0 | (ch >> 6)); t += (char)(0x80 | (ch & 0x3F)); }
                }
                if (!t.empty()) questSendText(Json::object().set("type", "vkey").set("text", t).set("cmd", ctrl).dump());
            }
        }
    }
}

void vmouseStart() { std::thread(loop).detach(); }

/// La pantalla de la PC se ve en el visor (o no): solo ahí el mouse puede pasar al visor
void vmouseSetActive(bool on) {
    bool back;
    { std::lock_guard<std::mutex> g(vmLock); back = !on && g_inVR; g_active = on; if (!on) g_inVR = false; }
    if (back) logmsg("[mouse] The mouse came back to the PC");
}

/// Lo que manda el visor: el puntero volvió a la pantalla de la PC, o el visor pide el mouse
void vmouseMessage(const Json &m) {
    if (m["back"].boolean(false)) {
        { std::lock_guard<std::mutex> g(vmLock); if (!g_inVR) return; g_inVR = false; }
        const ScreenRect b = shownRect();
        const float u = std::min(std::max((float)m["u"].num(0.5), 0.01f), 0.99f), v = std::min(std::max((float)m["v"].num(0.5), 0.01f), 0.99f);
        {
            std::lock_guard<std::mutex> g(xMainLock);
            if (Display *d = xMain()) {
                XWarpPointer(d, None, DefaultRootWindow(d), 0, 0, 0, 0, b.left + (int)(u * (b.right - b.left)), b.top + (int)(v * (b.bottom - b.top)));
                XFlush(d);
            }
        }
        logmsg("[mouse] The mouse came back to the PC");
        return;
    }
    if (m["mode"].str() == "vr") {
        bool ok;
        { std::lock_guard<std::mutex> g(vmLock); ok = g_active && !g_inVR; if (ok) { g_inVR = true; g_pendX = g_pendY = 0; } }
        if (ok) logmsg("[mouse] The mouse moved into the headset (you looked at another window)");
        else questSendText("{\"type\":\"vmouse\",\"off\":true}");
    }
}

std::string vmouseProblem() { std::lock_guard<std::mutex> g(vmLock); return g_problem; }
