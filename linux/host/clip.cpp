// El portapapeles compartido con el visor (como en la Mac): lo que copiás en la PC se puede pegar en el visor, y al revés.
// En X11 el portapapeles es de la ventana que copió: XFixes avisa cuando cambia de dueño y ahí se le pide el texto; lo
// que llega del visor queda en una ventana escondida de VRmin, que se lo da a quien pegue.
#include "host.h"
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include "x11.h"   // (después de la extensión: x11.h saca la macro Bool que la extensión usa)
#include <thread>
#include <poll.h>

static std::mutex clipLock;
static std::string g_pending;     // (lo copiado en el visor, para que el hilo lo ponga en el portapapeles)
static bool g_hasPending = false;

static void loop() {
    Display *d = xOpen();
    if (!d) return;
    int fev, ferr;
    if (!XFixesQueryExtension(d, &fev, &ferr)) { logmsg("[clipboard] XFixes is missing: no shared clipboard"); XCloseDisplay(d); return; }
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    const Atom CLIP = XInternAtom(d, "CLIPBOARD", False), UTF8 = XInternAtom(d, "UTF8_STRING", False),
               TARGETS = XInternAtom(d, "TARGETS", False), TEXT = XInternAtom(d, "TEXT", False), PROP = XInternAtom(d, "VRMIN_CLIP", False);
    XFixesSelectSelectionInput(d, w, CLIP, XFixesSetSelectionOwnerNotifyMask);
    XFlush(d);
    std::string mine;   // lo que VRmin tiene en el portapapeles (lo que vino del visor)
    const int fd = ConnectionNumber(d);
    while (true) {
        {
            std::lock_guard<std::mutex> g(clipLock);
            if (g_hasPending) {
                g_hasPending = false;
                mine = g_pending;
                XSetSelectionOwner(d, CLIP, w, CurrentTime);
                XFlush(d);
            }
        }
        if (!XPending(d)) { pollfd p{fd, POLLIN, 0}; poll(&p, 1, 100); continue; }
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == fev + XFixesSelectionNotify) {
            const XFixesSelectionNotifyEvent *n = (const XFixesSelectionNotifyEvent *)&e;
            if (n->owner != w && n->owner != None) XConvertSelection(d, CLIP, UTF8, PROP, w, n->selection_timestamp);   // (copiaron en la PC: pedir el texto)
        } else if (e.type == SelectionNotify && e.xselection.property == PROP) {
            Atom type; int fmt; unsigned long n, after; unsigned char *data = nullptr;
            if (XGetWindowProperty(d, w, PROP, 0, 200000 / 4 + 1, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && data) {
                std::string t((const char *)data, n);
                XFree(data);
                if (!t.empty() && after == 0 && type == UTF8 && questConnected()) questSendText(Json::object().set("type", "clip").set("text", t).dump());
            }
        } else if (e.type == SelectionRequest) {
            // alguien pega lo que vino del visor
            const XSelectionRequestEvent &r = e.xselectionrequest;
            XSelectionEvent ans{};
            ans.type = SelectionNotify; ans.requestor = r.requestor; ans.selection = r.selection; ans.target = r.target; ans.time = r.time;
            ans.property = r.property ? r.property : r.target;
            if (r.target == TARGETS) {
                Atom l[] = {TARGETS, UTF8, XA_STRING, TEXT};
                XChangeProperty(d, r.requestor, ans.property, XA_ATOM, 32, PropModeReplace, (unsigned char *)l, 4);
            } else if (r.target == UTF8 || r.target == XA_STRING || r.target == TEXT) {
                XChangeProperty(d, r.requestor, ans.property, r.target == TEXT ? UTF8 : r.target, 8, PropModeReplace, (const unsigned char *)mine.data(), (int)mine.size());
            } else ans.property = None;
            XSendEvent(d, r.requestor, False, 0, (XEvent *)&ans);
            XFlush(d);
        }
    }
}

void clipStart() { std::thread(loop).detach(); }

/// Lo copiado en el visor queda en el portapapeles de la PC
void clipSet(const std::string &text) {
    std::lock_guard<std::mutex> g(clipLock);
    g_pending = text;
    g_hasPending = true;
}
