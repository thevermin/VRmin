// Motor de widgets (ver widgets.h). Un QuickJS por widget, con memoria y tiempo limitados: un widget mal hecho no traba
// a los demás ni a la app. Las piezas, los temporizadores y los botones están en JavaScript (PRELUDE); acá solo se
// arranca cada widget, se le pasan sus datos permitidos y se le avisa la hora.
#include "widgets.h"

#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

extern "C" {
#include "quickjs/quickjs.h"
}

namespace wgt {
namespace {

// Lo que ve cada widget además de JavaScript: las piezas para armar su pantalla y lo que le da VRmin.
// (en inglés: es lo que usa la gente que hace widgets)
const char *PRELUDE = R"JS(
(function () {
  "use strict";
  const g = globalThis;
  const timers = [];
  const actions = new Map();
  let nextAction = 1;
  let meta = {};
  let data = {};

  const node = (t, props, kids) => {
    const n = { t };
    if (props) for (const k of Object.keys(props)) n[k] = props[k];
    if (kids && kids.length) n.c = kids.flat(Infinity).filter((k) => k != null && k !== false);
    return n;
  };
  const str = (v) => (v == null ? "" : String(v));
  // (sin memoria o pasado de tiempo: no se tapa, así VRmin lo cuenta y apaga el widget si sigue pasando)
  const fatal = (e) => { if (e == null || (typeof InternalError === "function" && e instanceof InternalError)) throw e; };
  const why = (e) => (e == null ? "out of memory" : e.message ? e.message : String(e));
  const opts = (o) => (o && typeof o === "object" && !Array.isArray(o) && !o.t ? o : null);

  g.widget = (m) => { meta = Object.assign({}, m || {}); };
  g.every = (seconds, fn) => {
    const s = Math.max(1, Number(seconds) || 1);
    timers.push({ every: s * 1000, at: 0, fn });
  };
  g.after = (seconds, fn) => {
    timers.push({ every: 0, at: -Math.max(0, Number(seconds) || 0) * 1000, fn });
  };
  g.column = (...kids) => { const o = opts(kids[0]); return node("column", o, o ? kids.slice(1) : kids); };
  g.row = (...kids) => { const o = opts(kids[0]); return node("row", o, o ? kids.slice(1) : kids); };
  g.label = (s) => node("label", { s: str(s) });
  g.text = (s, o) => node("text", Object.assign({ s: str(s) }, opts(o) || {}));
  g.title = (s, o) => node("title", Object.assign({ s: str(s) }, opts(o) || {}));
  g.number = (s, o) => node("number", Object.assign({ s: str(s) }, opts(o) || {}));
  g.bar = (f, o) => node("bar", Object.assign({ v: Math.max(0, Math.min(1, Number(f) || 0)) }, opts(o) || {}));
  g.spacer = () => node("spacer");
  g.button = (s, fn, o) => {
    const a = nextAction++;
    if (typeof fn === "function") actions.set(a, fn);
    return node("button", Object.assign({ s: str(s), a }, opts(o) || {}));
  };
  g.show = (n) => {
    // (los botones de la pantalla anterior ya no existen)
    const keep = new Set();
    const walk = (x) => { if (!x) return; if (x.a) keep.add(x.a); if (x.c) x.c.forEach(walk); };
    walk(n);
    for (const k of Array.from(actions.keys())) if (!keep.has(k)) actions.delete(k);
    __vrminShow(JSON.stringify(n || null));
  };
  const need = (p) => {
    if (!(p in data)) throw new Error("This widget needs the \"" + p + "\" permission");
    return data[p];
  };
  g.vrmin = Object.freeze({
    battery: () => need("battery"),
    perf: () => need("perf"),
    mac: () => need("mac"),
  });
  g.console = Object.freeze({ log: (...a) => __vrminLog(a.map(str).join(" ")) });

  g.__vrmin = Object.freeze({
    meta: () => JSON.stringify(meta),
    data: (d) => { data = d || {}; },
    tick: (now) => {
      for (const t of timers.slice()) {
        if (t.at < 0) { t.at = now - t.at; continue; }      // after(): primera vez, cuándo le toca
        if (t.at > now) continue;
        if (t.every) t.at = now + t.every; else timers.splice(timers.indexOf(t), 1);
        try { t.fn(); } catch (e) { fatal(e); __vrminLog("Error: " + why(e)); }
      }
    },
    tap: (a) => {
      const fn = actions.get(a);
      if (fn) try { fn(); } catch (e) { fatal(e); __vrminLog("Error: " + why(e)); }
    },
  });
})();
)JS";

constexpr size_t MEMORY_LIMIT = 8 * 1024 * 1024;   // por widget
constexpr size_t STACK_LIMIT = 256 * 1024;
constexpr double CALL_LIMIT_MS = 150;              // lo máximo que puede tardar el widget cada vez que corre

double monoMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct Widget {
    int id = 0;
    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;
    std::vector<std::string> granted;
    std::string lastTree;
    int fails = 0;         // veces seguidas que no pudo correr (se pasó de tiempo o de memoria): a la tercera, se apaga
    double deadline = 0;   // hasta cuándo puede seguir corriendo la llamada actual
    ~Widget() {
        if (ctx) JS_FreeContext(ctx);
        if (rt) JS_FreeRuntime(rt);
    }
};

Host g_host;
std::map<int, std::unique_ptr<Widget>> g_widgets;
std::string g_data = "{}";

Widget *find(int id) {
    auto it = g_widgets.find(id);
    return it == g_widgets.end() ? nullptr : it->second.get();
}

Widget *self(JSContext *ctx) { return static_cast<Widget *>(JS_GetContextOpaque(ctx)); }

int interrupt(JSContext *, void *opaque) {
    auto *w = static_cast<Widget *>(opaque);
    return w->deadline > 0 && monoMs() > w->deadline ? 1 : 0;
}

std::string errorText(JSContext *ctx) {
    JSValue ex = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, ex);
    std::string msg = s ? s : "unknown error";
    if (msg == "null") msg = "out of memory";
    if (s) JS_FreeCString(ctx, s);
    if (JS_IsError(ex)) {
        JSValue st = JS_GetPropertyStr(ctx, ex, "stack");
        if (JS_IsString(st)) {
            const char *t = JS_ToCString(ctx, st);
            if (t && *t) { msg += "\n"; msg += t; }
            if (t) JS_FreeCString(ctx, t);
        }
        JS_FreeValue(ctx, st);
    }
    JS_FreeValue(ctx, ex);
    return msg;
}

JSValue jsShow(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    Widget *w = self(ctx);
    if (argc < 1 || !w) return JS_UNDEFINED;
    size_t len = 0;
    const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_EXCEPTION;
    std::string tree(s, len);
    JS_FreeCString(ctx, s);
    if (tree.size() > 64 * 1024) return JS_ThrowRangeError(ctx, "show(): too much content");
    if (tree != w->lastTree) {   // (si no cambió nada, no se vuelve a dibujar)
        w->lastTree = tree;
        if (g_host.show) g_host.show(w->id, tree);
    }
    return JS_UNDEFINED;
}

JSValue jsLog(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    Widget *w = self(ctx);
    if (argc < 1 || !w) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (s) {
        if (g_host.log) g_host.log(w->id, std::string(s).substr(0, 2000));
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}

/// Llama a __vrmin.<fn>(arg) con el límite de tiempo. false si falló (el error va al registro del widget).
bool callApi(Widget *w, const char *fn, JSValue arg, bool counts = true) {
    JSContext *ctx = w->ctx;
    JSValue glob = JS_GetGlobalObject(ctx);
    JSValue api = JS_GetPropertyStr(ctx, glob, "__vrmin");
    JSValue f = JS_GetPropertyStr(ctx, api, fn);
    w->deadline = monoMs() + CALL_LIMIT_MS;
    JSValue r = JS_Call(ctx, f, api, 1, &arg);
    w->deadline = 0;
    bool ok = !JS_IsException(r);
    if (!ok && g_host.log) g_host.log(w->id, "Error: " + errorText(ctx));
    if (counts) w->fails = ok ? 0 : w->fails + 1;
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, f);
    JS_FreeValue(ctx, api);
    JS_FreeValue(ctx, glob);
    JS_FreeValue(ctx, arg);
    // Promesas que haya dejado el widget (async/await)
    JSContext *pctx;
    for (int i = 0; i < 64 && JS_IsJobPending(w->rt); i++) {
        w->deadline = monoMs() + CALL_LIMIT_MS;
        int jr = JS_ExecutePendingJob(w->rt, &pctx);
        w->deadline = 0;
        if (jr < 0) { if (g_host.log) g_host.log(w->id, "Error: " + errorText(pctx)); break; }
    }
    return ok;
}

/// Los datos que le tocan a este widget (solo las partes de sus permisos)
void giveData(Widget *w) {
    JSContext *ctx = w->ctx;
    JSValue all = JS_ParseJSON(ctx, g_data.c_str(), g_data.size(), "<data>");
    if (JS_IsException(all)) { JS_FreeValue(ctx, JS_GetException(ctx)); all = JS_NewObject(ctx); }
    JSValue mine = JS_NewObject(ctx);
    for (const std::string &p : w->granted) {
        JSValue v = JS_GetPropertyStr(ctx, all, p.c_str());
        if (JS_IsUndefined(v)) continue;
        JS_SetPropertyStr(ctx, mine, p.c_str(), v);
    }
    JS_FreeValue(ctx, all);
    callApi(w, "data", mine, false);
}

std::vector<std::string> parseList(const std::string &json) {
    std::vector<std::string> out;
    // (lista simple de palabras: ["battery","perf"])
    std::string cur;
    bool in = false;
    for (char c : json) {
        if (c == '"') { if (in) { out.push_back(cur); cur.clear(); } in = !in; }
        else if (in) cur += c;
    }
    return out;
}

}  // namespace

void setHost(const Host &h) { g_host = h; }

bool start(int id, const std::string &source, const std::string &granted, std::string &err) {
    stop(id);
    auto w = std::make_unique<Widget>();
    w->id = id;
    w->granted = parseList(granted);
    w->rt = JS_NewRuntime();
    if (!w->rt) { err = "no memory"; return false; }
    JS_SetMemoryLimit(w->rt, MEMORY_LIMIT);
    JS_SetMaxStackSize(w->rt, STACK_LIMIT);
    JS_SetInterruptHandler(w->rt, interrupt, w.get());
    w->ctx = JS_NewContext(w->rt);   // (sin quickjs-libc: el widget no tiene archivos, ni red, ni procesos)
    if (!w->ctx) { err = "no memory"; return false; }
    JS_SetContextOpaque(w->ctx, w.get());
    JSValue glob = JS_GetGlobalObject(w->ctx);
    JS_SetPropertyStr(w->ctx, glob, "__vrminShow", JS_NewCFunction(w->ctx, jsShow, "__vrminShow", 1));
    JS_SetPropertyStr(w->ctx, glob, "__vrminLog", JS_NewCFunction(w->ctx, jsLog, "__vrminLog", 1));
    JS_FreeValue(w->ctx, glob);

    JSValue r = JS_Eval(w->ctx, PRELUDE, strlen(PRELUDE), "<vrmin>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) { err = "prelude: " + errorText(w->ctx); JS_FreeValue(w->ctx, r); return false; }
    JS_FreeValue(w->ctx, r);

    Widget *wp = w.get();
    g_widgets[id] = std::move(w);
    giveData(wp);
    wp->deadline = monoMs() + CALL_LIMIT_MS * 3;   // (la primera vez puede tardar un poco más)
    r = JS_Eval(wp->ctx, source.c_str(), source.size(), "widget.js", JS_EVAL_TYPE_GLOBAL);
    wp->deadline = 0;
    if (JS_IsException(r)) {
        err = errorText(wp->ctx);
        JS_FreeValue(wp->ctx, r);
        g_widgets.erase(id);
        return false;
    }
    JS_FreeValue(wp->ctx, r);
    callApi(wp, "tick", JS_NewFloat64(wp->ctx, monoMs()));   // (lo primero se ve enseguida)
    return true;
}

void stop(int id) { g_widgets.erase(id); }

void stopAll() { g_widgets.clear(); }

std::string meta(int id) {
    Widget *w = find(id);
    if (!w) return "{}";
    JSValue glob = JS_GetGlobalObject(w->ctx);
    JSValue api = JS_GetPropertyStr(w->ctx, glob, "__vrmin");
    JSValue f = JS_GetPropertyStr(w->ctx, api, "meta");
    JSValue r = JS_Call(w->ctx, f, api, 0, nullptr);
    std::string out = "{}";
    if (JS_IsString(r)) {
        const char *s = JS_ToCString(w->ctx, r);
        if (s) { out = s; JS_FreeCString(w->ctx, s); }
    }
    JS_FreeValue(w->ctx, r);
    JS_FreeValue(w->ctx, f);
    JS_FreeValue(w->ctx, api);
    JS_FreeValue(w->ctx, glob);
    return out;
}

void setData(const std::string &json) { g_data = json.empty() ? "{}" : json; }

void tick() {
    const double now = monoMs();   // (el mismo reloj que usó start())
    for (auto &kv : g_widgets) {
        Widget *w = kv.second.get();
        giveData(w);
        callApi(w, "tick", JS_NewFloat64(w->ctx, now));
    }
    for (auto it = g_widgets.begin(); it != g_widgets.end();) {
        if (it->second->fails >= 3) {
            if (g_host.log) g_host.log(it->first, "Stopped: it took too long or used too much memory");
            if (g_host.show) g_host.show(it->first, "null");
            it = g_widgets.erase(it);
        } else ++it;
    }
}

void tap(int id, int action) {
    Widget *w = find(id);
    if (!w) return;
    giveData(w);
    callApi(w, "tap", JS_NewInt32(w->ctx, action));
}

}  // namespace wgt
