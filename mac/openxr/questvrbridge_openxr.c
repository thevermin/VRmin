/*
 * QuestVRBridge OpenXR runtime (Windows x64, D3D11, Vulkan y OpenGL).
 *
 * Se carga dentro del "Windows" de GameHub (Wine) en lugar de SteamVR/Oculus.
 * - Recibe la pose de la cabeza y los controles del Quest a través de
 *   QuestRenderer (Mac), por TCP en 127.0.0.1:9002.
 * - Copia las imágenes de cada ojo que dibuja el juego y se las manda a
 *   QuestRenderer, que las comprime y las envía al visor.
 *
 * Compilar (desde Linux/Mac con mingw-w64; cabeceras de OpenXR-SDK 1.1.x, por ejemplo release-1.1.43,
 * y de Vulkan-Headers, por ejemplo v1.3.296):
 *   x86_64-w64-mingw32-gcc -O2 -shared -o questvrbridge_openxr.dll questvrbridge_openxr.c questvrbridge_openxr.def \
 *       -I<OpenXR-SDK>/include -I<Vulkan-Headers>/include -ld3d11 -ldxgi -ldxguid -luuid -lws2_32 -lwinmm -static-libgcc -Wl,--kill-at
 * (GitHub Actions lo compila solo: «Runtime OpenXR (Windows)».)
 *
 * El mismo archivo es también el runtime nativo de Linux (libvrmin_openxr.so, solo Vulkan: lo usan los juegos con
 * Proton por wineopenxr y por OpenComposite). Lo de Windows que hace falta está en linux/runtime/win32_linux.h;
 * D3D11, OpenGL y los arreglos para juegos dentro de Wine quedan afuera (#ifdef _WIN32). Ver linux/runtime/build.sh.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define _USE_MATH_DEFINES
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi.h>
#ifdef VRMIN_GPTK3
#include <dxgi1_2.h>   /* IDXGIResource1::CreateSharedHandle (copia directa de GPTK) */
#endif
#include <mmsystem.h>
#else
#include "win32_linux.h"
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <math.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#ifdef _WIN32
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_OPENGL
#else
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_TIMESPEC
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_reflection.h>

#define EXPORT __declspec(dllexport)
#define RT_NAME "QuestVRBridge"
#define BRIDGE_PORT 9002

/* ------------------------------------------------------------------ */
/* Logging                                                             */
/* ------------------------------------------------------------------ */
static CRITICAL_SECTION g_lock;      /* estado de tracking, eventos, acciones */
static volatile LONG g_resetImages;  /* pedido del hilo de red: rearmar la conexión de imágenes */
static CRITICAL_SECTION g_sendlock;  /* socket */
static FILE *g_logf;
static SOCKET g_sock = INVALID_SOCKET;
static void send_packet(uint8_t type, const void *a, uint32_t alen, const void *b, uint32_t blen);

static void logmsg(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_logf) { fprintf(g_logf, "%s\n", buf); fflush(g_logf); }
    send_packet(3, buf, (uint32_t)strlen(buf), NULL, 0);
}

/* ------------------------------------------------------------------ */
/* Tiempo                                                              */
/* ------------------------------------------------------------------ */
#ifdef _WIN32
static LARGE_INTEGER g_qpf;
static int64_t qpc_to_ns(int64_t c) {
    return (int64_t)((double)c * 1e9 / (double)g_qpf.QuadPart);
}
static int64_t now_ns(void) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return qpc_to_ns(c.QuadPart);
}
#else
/* (en Linux, el XrTime es el reloj CLOCK_MONOTONIC en nanosegundos: así lo convierte XR_KHR_convert_timespec_time) */
static int64_t now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}
#endif

/* ------------------------------------------------------------------ */
/* Matemática de poses                                                 */
/* ------------------------------------------------------------------ */
static XrQuaternionf qmul(XrQuaternionf a, XrQuaternionf b) {
    XrQuaternionf r;
    r.w = a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z;
    r.x = a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y;
    r.y = a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x;
    r.z = a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w;
    return r;
}
static XrQuaternionf qconj(XrQuaternionf q) { XrQuaternionf r = { -q.x, -q.y, -q.z, q.w }; return r; }
static XrVector3f qrot(XrQuaternionf q, XrVector3f v) {
    XrQuaternionf p = { v.x, v.y, v.z, 0 };
    XrQuaternionf r = qmul(qmul(q, p), qconj(q));
    XrVector3f o = { r.x, r.y, r.z };
    return o;
}
static XrPosef pmul(XrPosef a, XrPosef b) { /* a ∘ b */
    XrPosef r;
    XrVector3f t = qrot(a.orientation, b.position);
    r.position.x = a.position.x + t.x; r.position.y = a.position.y + t.y; r.position.z = a.position.z + t.z;
    r.orientation = qmul(a.orientation, b.orientation);
    return r;
}
static XrPosef pinv(XrPosef a) {
    XrPosef r;
    r.orientation = qconj(a.orientation);
    XrVector3f t = qrot(r.orientation, a.position);
    r.position.x = -t.x; r.position.y = -t.y; r.position.z = -t.z;
    return r;
}
static XrPosef pident(void) { XrPosef p = { {0,0,0,1}, {0,0,0} }; return p; }

/* ------------------------------------------------------------------ */
/* Estado de tracking que llega del Quest                              */
/* ------------------------------------------------------------------ */
enum { IN_TRIGGER, IN_SQUEEZE, IN_TX, IN_TY, IN_TCLICK, IN_A, IN_B,
       IN_TTOUCH, IN_THTOUCH, IN_ATOUCH, IN_BTOUCH, IN_MENU, IN_COUNT };
typedef struct {
    int valid;
    uint32_t id;
    XrPosef eye[2];
    XrFovf fov[2];
    int handValid[2];
    XrPosef grip[2], aim[2];
    float in[2][IN_COUNT];
    XrVector3f lin[3], ang[3];   /* velocidades en el mundo: 0 = mano izq, 1 = mano der, 2 = cabeza */
    double tms;                  /* tiempo del Quest (ms) */
    int64_t rx;                  /* cuándo llegó (reloj de este runtime, ns) */
} Track;
static Track g_track;            /* protegido por g_lock */
static int g_eyeW = 1024, g_eyeH = 1024, g_fps = 72;
/* Ajustes avanzados por juego (los manda la Mac al saber qué juego es, en la línea "config" con "pv"):
 * campo de visión recortado (las esquinas casi no se ven por las lentes) y emular controles de Valve Index */
static volatile float g_fovK = 1.0f;
static volatile int g_index = 0;
static volatile int g_vive = 0;    /* emular controles de HTC Vive (el stick hace de trackpad) */
static volatile int g_vigia = 0;   /* Modo Centinela: el cuadro se ve en la Mac sin reproyección → adelantar las poses */
static volatile LONG g_cfgVer = 0, g_helloVer = -1;
#ifdef VRMIN_GPTK3
static XrSession g_activeSession = XR_NULL_HANDLE;
#endif
static char g_appName[128];
static int g_connected = 0;

static XrPosef head_pose(const Track *t) {
    XrPosef h = t->eye[0];
    h.position.x = (t->eye[0].position.x + t->eye[1].position.x) * 0.5f;
    h.position.y = (t->eye[0].position.y + t->eye[1].position.y) * 0.5f;
    h.position.z = (t->eye[0].position.z + t->eye[1].position.z) * 0.5f;
    return h;
}

/* Modo Centinela: adelanta cabeza y controles desde que llegó la pose hasta «time» (cuando el juego dice que se va a
 * ver el cuadro), con la velocidad medida. Sin esto, lo que se ve en la Mac va siempre un poco atrasado y a saltos. */
static void predict(Track *t, XrTime time) {
    if (!g_vigia || !t->rx || !time) return;
    double dt = (double)(time - t->rx) / 1e9;
    if (dt <= 0) return;
    if (dt > 0.05) dt = 0.05;   /* nunca más de 50 ms (si no, una pausa de la red lo dispara) */
    for (int k = 0; k < 3; k++) {
        if (k < 2 ? !t->handValid[k] : !t->valid) continue;
        XrVector3f w = t->ang[k];
        float a = sqrtf(w.x * w.x + w.y * w.y + w.z * w.z) * (float)dt;
        XrQuaternionf dq = { 0, 0, 0, 1 };
        if (a > 1e-6f) {
            float sn = sinf(a * 0.5f) / (a / (float)dt);
            dq.x = w.x * sn; dq.y = w.y * sn; dq.z = w.z * sn; dq.w = cosf(a * 0.5f);
        }
        XrVector3f d = { t->lin[k].x * (float)dt, t->lin[k].y * (float)dt, t->lin[k].z * (float)dt };
        if (k < 2) {
            XrPosef *ps[2] = { &t->grip[k], &t->aim[k] };
            for (int j = 0; j < 2; j++) {
                ps[j]->position.x += d.x; ps[j]->position.y += d.y; ps[j]->position.z += d.z;
                ps[j]->orientation = qmul(dq, ps[j]->orientation);
            }
        } else {   /* los dos ojos giran alrededor del centro de la cabeza */
            XrPosef h = head_pose(t);
            for (int e = 0; e < 2; e++) {
                XrVector3f off = { t->eye[e].position.x - h.position.x, t->eye[e].position.y - h.position.y, t->eye[e].position.z - h.position.z };
                off = qrot(dq, off);
                t->eye[e].position.x = h.position.x + d.x + off.x;
                t->eye[e].position.y = h.position.y + d.y + off.y;
                t->eye[e].position.z = h.position.z + d.z + off.z;
                t->eye[e].orientation = qmul(dq, t->eye[e].orientation);
            }
        }
    }
}

/* Formato de la línea "pose": ... "id":N, ... "xr":[77 números] ... */
static void parse_pose_line(const char *line) {
    const char *p = strstr(line, "\"xr\":");
    if (!p) return;
    p += 5;
    while (*p == ' ') p++;
    if (*p != '[') return;
    p++;
    double v[96]; int n = 0;
    while (n < 96 && *p && *p != ']') {
        char *end;
        double d = strtod(p, &end);
        if (end == p) { p++; continue; }
        v[n++] = d; p = end;
        while (*p == ',' || *p == ' ') p++;
    }
    if (n < 77) return;
    for (int i = 0; i < 77; i++) if (!isfinite(v[i]) || fabs(v[i]) > 1000.0) return;  /* datos inválidos: descartar */
    uint32_t id = 0;
    const char *q = strstr(line, "\"id\":");
    if (q) id = (uint32_t)strtoul(q + 5, NULL, 10);

    Track t; memset(&t, 0, sizeof t);
    int k = 0;
    t.valid = v[k++] > 0.5;
    for (int e = 0; e < 2; e++) {
        t.eye[e].position.x = (float)v[k++]; t.eye[e].position.y = (float)v[k++]; t.eye[e].position.z = (float)v[k++];
        t.eye[e].orientation.x = (float)v[k++]; t.eye[e].orientation.y = (float)v[k++];
        t.eye[e].orientation.z = (float)v[k++]; t.eye[e].orientation.w = (float)v[k++];
        t.fov[e].angleLeft = (float)atan(v[k++]); t.fov[e].angleRight = (float)atan(v[k++]);
        t.fov[e].angleDown = (float)atan(v[k++]); t.fov[e].angleUp = (float)atan(v[k++]);
    }
    for (int h = 0; h < 2; h++) {
        t.handValid[h] = v[k++] > 0.5;
        XrPosef *ps[2] = { &t.grip[h], &t.aim[h] };
        for (int j = 0; j < 2; j++) {
            ps[j]->position.x = (float)v[k++]; ps[j]->position.y = (float)v[k++]; ps[j]->position.z = (float)v[k++];
            ps[j]->orientation.x = (float)v[k++]; ps[j]->orientation.y = (float)v[k++];
            ps[j]->orientation.z = (float)v[k++]; ps[j]->orientation.w = (float)v[k++];
        }
        for (int i = 0; i < IN_COUNT; i++) t.in[h][i] = (float)v[k++];
    }
    /* normalizar cuaterniones (por si llegan levemente desnormalizados) */
    XrQuaternionf *qs[6] = { &t.eye[0].orientation, &t.eye[1].orientation, &t.grip[0].orientation, &t.grip[1].orientation, &t.aim[0].orientation, &t.aim[1].orientation };
    for (int i = 0; i < 6; i++) {
        float m = sqrtf(qs[i]->x * qs[i]->x + qs[i]->y * qs[i]->y + qs[i]->z * qs[i]->z + qs[i]->w * qs[i]->w);
        if (m < 1e-4f) { qs[i]->x = qs[i]->y = qs[i]->z = 0; qs[i]->w = 1; }
        else { qs[i]->x /= m; qs[i]->y /= m; qs[i]->z /= m; qs[i]->w /= m; }
    }
    t.id = id;
    const char *tq = strstr(line, "\"t\":");
    t.tms = tq ? strtod(tq + 4, NULL) : 0;
    t.rx = now_ns();
    /* DOOM VFR con controles de Vive no tiene giro con el stick derecho: lo hace VRmin. Empujar el stick derecho a un
     * costado gira 30° (como el giro por saltos): se gira todo lo que ve el juego (cabeza y manos) alrededor de tu cabeza */
    static XrPosef giro = { {0, 0, 0, 1}, {0, 0, 0} };
    static int giroArmado = 1;
    int giroAhora = 0; XrQuaternionf qGiro = { 0, 0, 0, 1 };
    if (g_vive && strstr(g_appName, "DOOMVFR") && t.valid) {
        float x = t.in[1][IN_TX];
        if (giroArmado && fabsf(x) > 0.8f) {
            giroArmado = 0; giroAhora = 1;
            float a = (x > 0 ? -1.0f : 1.0f) * 30.0f * 3.14159265f / 180.0f;
            XrPosef hp = pmul(giro, head_pose(&t));
            qGiro.y = sinf(a / 2); qGiro.w = cosf(a / 2);
            XrVector3f rh = qrot(qGiro, hp.position);
            XrPosef ra = { qGiro, { hp.position.x - rh.x, hp.position.y - rh.y, hp.position.z - rh.z } };
            giro = pmul(ra, giro);
        } else if (fabsf(x) < 0.3f) giroArmado = 1;
    }
    if (giro.orientation.w < 0.99999f || giro.position.x != 0 || giro.position.z != 0) {
        for (int e = 0; e < 2; e++) t.eye[e] = pmul(giro, t.eye[e]);
        for (int h = 0; h < 2; h++) { t.grip[h] = pmul(giro, t.grip[h]); t.aim[h] = pmul(giro, t.aim[h]); }
    }
    EnterCriticalSection(&g_lock);
    {
        /* Velocidad por diferencia entre poses consecutivas, suavizada.
         * Superhot detecta los golpes por la velocidad de la mano. */
        const Track *o = &g_track;
        double dtms = t.tms - o->tms;
        XrPosef now3[3] = { t.grip[0], t.grip[1], head_pose(&t) };
        XrPosef old3[3] = { o->grip[0], o->grip[1], head_pose(o) };
        int okNow[3] = { t.handValid[0], t.handValid[1], t.valid };
        int okOld[3] = { o->handValid[0], o->handValid[1], o->valid };
        for (int k = 0; k < 3; k++) {
            XrVector3f lv = { 0, 0, 0 }, av = { 0, 0, 0 };
            if (giroAhora) { lv = qrot(qGiro, o->lin[k]); av = qrot(qGiro, o->ang[k]); }   /* (el salto del giro no es velocidad) */
            else if (o->tms > 0 && dtms > 1.0 && dtms < 100.0 && okNow[k] && okOld[k]) {
                float dt = (float)(dtms / 1000.0);
                lv.x = (now3[k].position.x - old3[k].position.x) / dt;
                lv.y = (now3[k].position.y - old3[k].position.y) / dt;
                lv.z = (now3[k].position.z - old3[k].position.z) / dt;
                XrQuaternionf dq = qmul(now3[k].orientation, qconj(old3[k].orientation));
                if (dq.w < 0) { dq.x = -dq.x; dq.y = -dq.y; dq.z = -dq.z; dq.w = -dq.w; }
                float sn = sqrtf(dq.x * dq.x + dq.y * dq.y + dq.z * dq.z);
                if (sn > 1e-6f) {
                    float ang = 2.0f * atan2f(sn, dq.w) / dt;
                    av.x = dq.x / sn * ang; av.y = dq.y / sn * ang; av.z = dq.z / sn * ang;
                }
                const float a = 0.6f;   /* suavizado: 60 % nuevo, 40 % anterior */
                lv.x = a * lv.x + (1 - a) * o->lin[k].x; lv.y = a * lv.y + (1 - a) * o->lin[k].y; lv.z = a * lv.z + (1 - a) * o->lin[k].z;
                av.x = a * av.x + (1 - a) * o->ang[k].x; av.y = a * av.y + (1 - a) * o->ang[k].y; av.z = a * av.z + (1 - a) * o->ang[k].z;
            } else if (o->tms > 0 && dtms <= 1.0) {
                lv = o->lin[k]; av = o->ang[k];   /* pose repetida: mantener la última velocidad */
            }
            t.lin[k] = lv; t.ang[k] = av;
        }
    }
    g_track = t;
    LeaveCriticalSection(&g_lock);
}

#ifdef VRMIN_GPTK3
static void push_event(const void *ev, size_t size);
#endif
static void parse_config_line(const char *line) {
#ifdef VRMIN_GPTK3
    int oldEyeW = g_eyeW, oldEyeH = g_eyeH;
#endif
    const char *p;
    if ((p = strstr(line, "\"eye\":"))) { int v = atoi(p + 6 + (p[6] == ' ')); if (v >= 256 && v <= 4096) g_eyeW = g_eyeH = v; }
    if ((p = strstr(line, "\"eyeH\":"))) { int v = atoi(p + 7); if (v >= 256 && v <= 4096) g_eyeH = v; }
    if ((p = strstr(line, "\"fps\":"))) { int v = atoi(p + 6 + (p[6] == ' ')); if (v >= 30 && v <= 144) g_fps = v; }
    if ((p = strstr(line, "\"fovk\":"))) { double v = atof(p + 7); if (v >= 0.6 && v <= 1.0) g_fovK = (float)v; }
    if ((p = strstr(line, "\"index\":"))) g_index = atoi(p + 8) != 0;
    if ((p = strstr(line, "\"vive\":"))) g_vive = atoi(p + 7) != 0;
    if ((p = strstr(line, "\"vg\":"))) g_vigia = atoi(p + 5) != 0;
    if (strstr(line, "\"pv\":")) {
        InterlockedIncrement(&g_cfgVer);
        logmsg("Ajustes del juego: %dx%d por ojo, campo de visión %.0f%%%s", g_eyeW, g_eyeH, g_fovK * 100.0, g_index ? ", controles de Index" : g_vive ? ", controles de Vive" : "");
    }
#ifdef VRMIN_GPTK3
    if (oldEyeW != g_eyeW || oldEyeH != g_eyeH) {
        if (g_activeSession != XR_NULL_HANDLE) {
            XrEventDataSessionStateChanged e = { XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED };
            e.session = g_activeSession; e.state = XR_SESSION_STATE_LOSS_PENDING; e.time = now_ns();
            push_event(&e, sizeof e);
            logmsg("[vrmin] Resolución cambiada: pidiendo a la sesión que se rehaga");
        }
    }
#endif
}

/* ------------------------------------------------------------------ */
/* Red (hilo de recepción + envío)                                     */
/* ------------------------------------------------------------------ */
static int send_all(SOCKET s, const char *p, int n) {
    while (n > 0) {
        int chunk = n > (1 << 20) ? (1 << 20) : n;   /* de a 1 MB */
        int r = send(s, p, chunk, 0);
        if (r <= 0) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK || e == WSAEINTR) { Sleep(1); continue; }
            if (g_logf) { fprintf(g_logf, "send falló (error %d)\n", e); fflush(g_logf); }
            return 0;
        }
        p += r; n -= r;
    }
    return 1;
}

static void send_packet(uint8_t type, const void *a, uint32_t alen, const void *b, uint32_t blen) {
    if (g_sock == INVALID_SOCKET) return;
    if (type == 3 || type == 7 || type == 14) {
        /* Los mensajes de log (y la vibración) nunca esperan: si la conexión está ocupada, solo van al archivo */
        if (!TryEnterCriticalSection(&g_sendlock)) return;
    } else {
        EnterCriticalSection(&g_sendlock);
    }
    if (g_sock != INVALID_SOCKET) {
        uint32_t len = 1 + alen + blen;
        uint8_t hdr[5] = { (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len, type };
        if (!send_all(g_sock, (const char *)hdr, 5) ||
            (alen && !send_all(g_sock, (const char *)a, (int)alen)) ||
            (blen && !send_all(g_sock, (const char *)b, (int)blen))) {
            shutdown(g_sock, SD_BOTH);      /* el hilo de red lo cierra cuando su recv falle */
            g_sock = INVALID_SOCKET;
        }
    }
    LeaveCriticalSection(&g_sendlock);
}

static DWORD WINAPI net_thread(LPVOID arg) {
    (void)arg;
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
    char *buf = (char *)malloc(1 << 16);
    for (;;) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = htons(BRIDGE_PORT);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { closesocket(s); Sleep(1000); continue; }
        int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        int sz = 16 << 20; setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&sz, sizeof sz);
        EnterCriticalSection(&g_sendlock); g_sock = s; LeaveCriticalSection(&g_sendlock);
        g_connected = 1;
        g_resetImages = 1;   /* la Mac pudo haberse reiniciado: la conexión de imágenes (y la memoria compartida) se arman de nuevo */
        logmsg("Runtime OpenXR conectado a QuestRenderer");
        if (g_appName[0]) { g_helloVer = g_cfgVer; send_packet(9, g_appName, (uint32_t)strlen(g_appName), NULL, 0); }   /* qué juego es: la Mac responde con sus ajustes */
        int used = 0;
        for (;;) {
            int r = recv(s, buf + used, (1 << 16) - 1 - used, 0);
            if (r <= 0) break;
            used += r;
            buf[used] = 0;
            char *start = buf, *nl;
            while ((nl = strchr(start, '\n'))) {
                *nl = 0;
                if (strstr(start, "\"resetimg\"")) { g_resetImages = 1; logmsg("La Mac pidió rearmar la imagen (volver al juego)"); }
                else if (strstr(start, "\"xr\":")) parse_pose_line(start);
                else if (strstr(start, "\"config\"")) parse_config_line(start);
                start = nl + 1;
            }
            used = (int)(buf + used - start);
            memmove(buf, start, used);
            if (used >= (1 << 16) - 1) used = 0;
        }
        g_connected = 0;
        EnterCriticalSection(&g_sendlock);
        g_sock = INVALID_SOCKET;
        LeaveCriticalSection(&g_sendlock);
        closesocket(s);                     /* solo este hilo cierra su socket */
        EnterCriticalSection(&g_lock); g_track.valid = 0; LeaveCriticalSection(&g_lock);
        Sleep(1000);
    }
    return 0;
}

/* Hilo de envío de cuadros: el hilo de dibujo deja el cuadro y sigue. */
static HANDLE g_frameEvent;
static uint8_t *g_frameBuf[2];
#ifdef _WIN32
static size_t g_frameCap;
#endif
static int g_frameReady = -1;       /* índice del buffer listo para enviar */
static int g_frameSending = -1;
static uint8_t g_frameHdr[2][9];
static uint32_t g_frameLen[2];
static volatile LONG g_statSubmitted, g_statSent, g_statBusy;
static volatile LONG g_hookHits;
static volatile const char *g_inside = "-";
static volatile int64_t g_lastEndFrame;
static volatile LONG g_skipNoSock, g_skipFmt, g_mapFail, g_noProj, g_layers; static HRESULT g_lastMapHr;
static int64_t g_statT0;
/* Rendimiento (para el indicador del visor): cuánto espera el juego, cuánto tarda en dibujar y la copia de la imagen */
static int64_t g_waitEnd, g_perfT0;
static double g_sumWait, g_sumGame, g_sumCopy, g_sumMap; static long g_nWait, g_nGame, g_nCopy;
static volatile LONG g_perfFrames, g_perfSent, g_perfBusy;

/* Conexión SOLO para imágenes (separada de la de poses: en algunos Wine,
 * mandar un bloque grande y recibir por el mismo socket se traban entre sí). */
static SOCKET g_fsock = INVALID_SOCKET;
static int64_t g_fsockRetry;
static int g_fsockGen;              /* cuenta las conexiones de imágenes (el número de socket se puede repetir) */
static int64_t g_shmFullSince;      /* desde cuándo están todos los lugares ocupados (si dura, la Mac se fue) */

static int frame_sock_ready(void) {
    if (g_fsock != INVALID_SOCKET) return 1;
    if (now_ns() < g_fsockRetry) return 0;
    g_fsockRetry = now_ns() + 1000000000LL;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(BRIDGE_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { closesocket(s); return 0; }
    int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    int sz = 16 << 20; setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&sz, sizeof sz);
    uint8_t hello[6] = { 0, 0, 0, 2, 4, 'F' };   /* paquete tipo 4: "esta conexión es de imágenes" */
    if (!send_all(s, (const char *)hello, 6)) { closesocket(s); return 0; }
    g_fsock = s;
    g_fsockGen++;
    logmsg("Conexión de imágenes abierta");
    return 1;
}

static void send_frame(int idx) {
    if (!frame_sock_ready()) return;
    uint32_t len = 1 + 9 + g_frameLen[idx];
    uint8_t hdr[5] = { (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len, 2 };
    if (!send_all(g_fsock, (const char *)hdr, 5) ||
        !send_all(g_fsock, (const char *)g_frameHdr[idx], 9) ||
        !send_all(g_fsock, (const char *)g_frameBuf[idx], (int)g_frameLen[idx])) {
        closesocket(g_fsock);
        g_fsock = INVALID_SOCKET;
        logmsg("Se cortó la conexión de imágenes; reintentando");
        return;
    }
    InterlockedIncrement(&g_statSent);
}

/* ------------------------------------------------------------------ */
/* Memoria compartida con QuestRenderer (la Mac)                       */
/* Mandar 13 MB por cuadro por TCP dentro de Wine da ~25-30 cuadros/s.  */
/* En cambio, el cuadro se escribe en un archivo mapeado en memoria que */
/* el renderizador (programa nativo de la Mac) mapea también: por TCP   */
/* solo va un aviso chico. Si la Mac no confirma, se sigue por TCP.     */
/* ------------------------------------------------------------------ */
#define SHM_MAGIC 0x31535256u   /* "VRS1" */
#define SHM_SLOTS 3
#define STAGES 2       /* texturas de lectura: se lee la del cuadro anterior (3 sumaba un cuadro más de demora) */
#define SHM_HDR 64
#define SHM_SLOT_MAX ((size_t)2560 * 2 * 2560 * 4)   /* hasta 2560 por ojo */
#ifdef VRMIN_GPTK3
#undef SHM_SLOT_MAX
#define SHM_SLOT_MAX ((size_t)4096 * 2 * 4096 * 4)   /* (GPTK: hasta 4096 por ojo) */
#endif
typedef struct {
    volatile uint32_t magic, nonce, ack, nslots, slotSize;
    uint32_t reserved[3];
    volatile LONG state[SHM_SLOTS];   /* 0 libre · 2 escribiendo · 1 listo para la Mac */
} ShmHdr;
#ifdef _WIN32
static HANDLE g_shmFile = INVALID_HANDLE_VALUE, g_shmMap;
#endif
static uint8_t *g_shm;
static int g_shmMode;               /* 0 esperando confirmación · 1 activa · -1 no disponible (TCP) */
#define OV_MAGIC 0x32564F50u   /* "POV2" en reserved[2]: la Mac sabe dibujar los paneles flotantes ella misma (tipo 12) */
#define OV_MAGIC3 0x33564F50u  /* "POV3": también junto con la copia directa (tipo 13) */
static volatile int g_ovMac, g_ovGpu;
static int64_t g_shmAsked;
static int g_shmGen = -1;           /* conexión de imágenes donde se ofreció */
static volatile LONG g_shmSentStat;

#ifdef _WIN32
/* ¿Corre dentro de Wine (Mac) o en Windows de verdad? (en Windows, VRmin Host es un programa de Windows y la memoria
   compartida es una con nombre, sin archivo en el disco) */
static int running_in_wine(void) { return GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != NULL; }
/* Una por proceso: un juego puede abrir otro programa con VR mientras sigue abierto (The Lab abre Robot Repair) */
static char g_shmWinName[64];
static wchar_t g_shmWinPath[64];

static int shm_create(void) {
    if (g_shm) return 1;
    uint64_t total = SHM_HDR + SHM_SLOT_MAX * SHM_SLOTS;
    if (!running_in_wine()) {
        snprintf(g_shmWinName, sizeof g_shmWinName, "Local\\VRminCuadros%lu", GetCurrentProcessId());
        g_shmMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, (DWORD)(total >> 32), (DWORD)total, g_shmWinName);
        if (!g_shmMap) { logmsg("Memoria compartida: CreateFileMapping falló (%lu)", GetLastError()); return 0; }
        g_shm = (uint8_t *)MapViewOfFile(g_shmMap, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, (SIZE_T)total);
        if (!g_shm) { logmsg("Memoria compartida: MapViewOfFile falló (%lu)", GetLastError()); CloseHandle(g_shmMap); g_shmMap = NULL; return 0; }
        return 1;
    }
    swprintf(g_shmWinPath, 64, L"C:\\questvrbridge\\cuadros_%lu.bin", GetCurrentProcessId());
    CreateDirectoryW(L"C:\\questvrbridge", NULL);
    /* Los que dejaron juegos ya cerrados se borran: si otro proceso todavía lo tiene abierto, no se puede abrir sin
       compartir (y queda) */
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(L"C:\\questvrbridge\\cuadros*.bin", &fd);
    if (fh != INVALID_HANDLE_VALUE) {
        do {
            wchar_t old[MAX_PATH];
            swprintf(old, MAX_PATH, L"C:\\questvrbridge\\%ls", fd.cFileName);
            HANDLE h = CreateFileW(old, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(old); }
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    }
    g_shmFile = CreateFileW(g_shmWinPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_shmFile == INVALID_HANDLE_VALUE) { logmsg("Memoria compartida: no se pudo crear el archivo (%lu)", GetLastError()); return 0; }
    g_shmMap = CreateFileMappingW(g_shmFile, NULL, PAGE_READWRITE, (DWORD)(total >> 32), (DWORD)total, NULL);
    if (!g_shmMap) { logmsg("Memoria compartida: CreateFileMapping falló (%lu)", GetLastError()); CloseHandle(g_shmFile); g_shmFile = INVALID_HANDLE_VALUE; return 0; }
    g_shm = (uint8_t *)MapViewOfFile(g_shmMap, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, (SIZE_T)total);
    if (!g_shm) { logmsg("Memoria compartida: MapViewOfFile falló (%lu)", GetLastError()); CloseHandle(g_shmMap); CloseHandle(g_shmFile); g_shmFile = INVALID_HANDLE_VALUE; return 0; }
    return 1;
}
#else
/* Linux: un archivo en /dev/shm (el juego lo ve igual que VRmin Host aunque corra en el contenedor de Steam o en el
 * Steam de Flatpak). Mientras el juego vive lo tiene trabado (flock): los que quedaron de juegos cerrados se borran. */
static char g_shmPath[96];
static void shm_cleanup(void) { if (g_shmPath[0]) unlink(g_shmPath); }
static int shm_create(void) {
    if (g_shm) return 1;
    uint64_t total = SHM_HDR + SHM_SLOT_MAX * SHM_SLOTS;
    DIR *d = opendir("/dev/shm");
    for (struct dirent *e; d && (e = readdir(d)); ) {
        if (strncmp(e->d_name, "vrmin-frames-", 13)) continue;
        char p[300]; snprintf(p, sizeof p, "/dev/shm/%s", e->d_name);
        int fd = open(p, O_RDWR | O_CLOEXEC);
        if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0) unlink(p);
        if (fd >= 0) close(fd);
    }
    if (d) closedir(d);
    snprintf(g_shmPath, sizeof g_shmPath, "/dev/shm/vrmin-frames-%u-%u", (unsigned)getuid(), (unsigned)getpid());
    int fd = -1;
    for (int i = 0; i < 3 && fd < 0; i++) {   /* (otro juego que arranca justo ahora pudo borrarlo antes de trabarlo) */
        fd = open(g_shmPath, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        struct stat st;
        if (fd >= 0 && (flock(fd, LOCK_EX) != 0 || fstat(fd, &st) != 0 || st.st_nlink == 0)) { close(fd); fd = -1; }
    }
    if (fd < 0 || ftruncate(fd, (off_t)total) != 0) {
        logmsg("Shared memory: couldn't create %s (%s)", g_shmPath, strerror(errno));
        if (fd >= 0) { close(fd); unlink(g_shmPath); }
        g_shmPath[0] = 0;
        return 0;
    }
    void *m = mmap(NULL, (size_t)total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { logmsg("Shared memory: mmap failed (%s)", strerror(errno)); close(fd); shm_cleanup(); g_shmPath[0] = 0; return 0; }
    g_shm = (uint8_t *)m;   /* (fd queda abierto: tiene la traba) */
    atexit(shm_cleanup);
    return 1;
}
#endif

/* Ofrece la memoria compartida por la conexión de imágenes (paquete tipo 5: nonce, tamaño de cada lugar, ruta Unix) */
static void shm_offer(void) {
    if (!shm_create()) { g_shmMode = -1; return; }
    ShmHdr *h = (ShmHdr *)g_shm;
    h->magic = SHM_MAGIC; h->nslots = SHM_SLOTS; h->slotSize = (uint32_t)SHM_SLOT_MAX; h->ack = 0; h->reserved[2] = 0;
    for (int i = 0; i < SHM_SLOTS; i++) h->state[i] = 0;
    uint32_t nonce = (uint32_t)GetTickCount() ^ ((uint32_t)GetCurrentProcessId() << 16) ^ 0x5a5a1234u;
    if (!nonce) nonce = 1;
    MemoryBarrier();
    h->nonce = nonce;
    char unixPath[1024] = "";
#ifndef _WIN32
    snprintf(unixPath, sizeof unixPath, "%s", g_shmPath);
#else
    typedef char *(CDECL *wgufn_t)(LPCWSTR);
    wgufn_t wgufn = (wgufn_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "wine_get_unix_file_name");
    if (wgufn) {
        char *u = wgufn(g_shmWinPath);
        if (u) { strncpy(unixPath, u, sizeof unixPath - 1); HeapFree(GetProcessHeap(), 0, u); }
    } else if (!running_in_wine()) snprintf(unixPath, sizeof unixPath, "mapa:%s", g_shmWinName);   /* (en Windows: el nombre de la memoria) */
#endif
    if (!unixPath[0]) { logmsg("Memoria compartida: no pude saber la ruta en la Mac; sigo por la red"); g_shmMode = -1; return; }
    uint8_t pkt[5 + 1 + 8 + 1024];
    uint32_t plen = (uint32_t)strlen(unixPath);
    uint32_t len = 1 + 8 + plen;
    pkt[0] = (uint8_t)(len >> 24); pkt[1] = (uint8_t)(len >> 16); pkt[2] = (uint8_t)(len >> 8); pkt[3] = (uint8_t)len; pkt[4] = 5;
    pkt[5] = (uint8_t)(nonce >> 24); pkt[6] = (uint8_t)(nonce >> 16); pkt[7] = (uint8_t)(nonce >> 8); pkt[8] = (uint8_t)nonce;
    uint32_t ss = (uint32_t)SHM_SLOT_MAX;
    pkt[9] = (uint8_t)(ss >> 24); pkt[10] = (uint8_t)(ss >> 16); pkt[11] = (uint8_t)(ss >> 8); pkt[12] = (uint8_t)ss;
    memcpy(pkt + 13, unixPath, plen);
    if (!send_all(g_fsock, (const char *)pkt, (int)(4 + len))) {   /* 4 de largo + el paquete (tipo incluido) */ closesocket(g_fsock); g_fsock = INVALID_SOCKET; return; }
    g_shmGen = g_fsockGen; g_shmMode = 0; g_shmAsked = now_ns();
    logmsg("Memoria compartida ofrecida a la Mac (%s)", unixPath);
}

static int session_needs_shm(void);
/* Devuelve 1 si hay que usar la memoria compartida para este cuadro */
static int shm_active(void) {
    /* La Mac se reconectó (por ejemplo, al cambiar la calidad se reinicia): cerrar la conexión de imágenes vieja */
    if (InterlockedExchange(&g_resetImages, 0) && g_fsock != INVALID_SOCKET && g_shmMode >= 0) {
        closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_fsockRetry = 0; g_shmMode = 0;
        logmsg("La Mac se reconectó: rearmando la conexión de imágenes");
    }
    if (g_shmMode < 0) return 0;   /* (la Mac no la soporta: la conexión queda para el hilo de envío por TCP) */
    if (!frame_sock_ready()) return 0;
    if (g_fsockGen != g_shmGen) { g_shmMode = 0; shm_offer(); if (g_shmMode < 0) return 0; }   /* conexión nueva: ofrecer de nuevo */
    if (g_shmMode == 1) return 1;
    if (g_shmMode == 0 && g_shm) {
        ShmHdr *h = (ShmHdr *)g_shm;
        if (h->ack == h->nonce) {
            g_shmMode = 1; g_ovMac = h->reserved[2] == OV_MAGIC || h->reserved[2] == OV_MAGIC3; g_ovGpu = h->reserved[2] == OV_MAGIC3;
            logmsg("Memoria compartida activa: los cuadros ya no pasan por la red%s", g_ovMac ? " (la Mac dibuja los paneles flotantes)" : "");
            return 1;
        }
        if (now_ns() - g_shmAsked > 3000000000LL) {
            /* Vulkan y OpenGL no tienen otro camino: se vuelve a conectar y a ofrecer (la Mac pudo estar reiniciándose).
               D3D11 también lo intenta 3 veces: por la red no entran cuadros grandes (2150 por ojo se descartan todos),
               y en juegos que abren una sesión nueva al cambiar de nivel la oferta pudo quedar en la sesión anterior. */
            static int d3dRetries;
            if (session_needs_shm() || d3dRetries++ < 3) {
                closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_fsockRetry = 0;
                logmsg("La Mac no confirmó la memoria compartida: vuelvo a intentar");
                return 0;
            }
            g_shmMode = -1; logmsg("La Mac no confirmó la memoria compartida: sigo por la red");
        }
    }
    return 0;
}

/* Aviso de cuadro listo (tipo 6): lugar, pose, formato, ancho y alto por ojo */
static void shm_notify_t(uint8_t type, int slot, uint32_t pid, uint8_t fmt, uint32_t ew, uint32_t eh) {
    uint8_t p[4 + 11];
    uint32_t len = 11;   /* tipo + lugar + pose (4) + formato + ancho (2) + alto (2) */
    p[0] = 0; p[1] = 0; p[2] = 0; p[3] = (uint8_t)len; p[4] = type;
    p[5] = (uint8_t)slot;
    p[6] = (uint8_t)(pid >> 24); p[7] = (uint8_t)(pid >> 16); p[8] = (uint8_t)(pid >> 8); p[9] = (uint8_t)pid;
    p[10] = fmt;
    p[11] = (uint8_t)(ew >> 8); p[12] = (uint8_t)ew; p[13] = (uint8_t)(eh >> 8); p[14] = (uint8_t)eh;
    if (!send_all(g_fsock, (const char *)p, 4 + (int)len)) {
        closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_shmMode = 0;
        ((ShmHdr *)g_shm)->state[slot] = 0;
        logmsg("Se cortó la conexión de imágenes; reintentando");
        return;
    }
    InterlockedIncrement(&g_statSent);
}
static void shm_notify(int slot, uint32_t pid, uint8_t fmt, uint32_t ew, uint32_t eh) { shm_notify_t(6, slot, pid, fmt, ew, eh); }
/* Igual, con nq paneles flotantes en el lugar (cada uno: QuadHdr + sus píxeles): tipo 12, después de la imagen del
 * juego; tipo 13, con la imagen en una textura compartida (copia directa) y los paneles al principio del lugar */
static void shm_notify_quads_t(uint8_t type, int slot, uint32_t pid, uint8_t fmt, uint32_t ew, uint32_t eh, uint32_t nq) {
    uint8_t p[4 + 12];
    uint32_t len = 12;
    p[0] = 0; p[1] = 0; p[2] = 0; p[3] = (uint8_t)len; p[4] = type;
    p[5] = (uint8_t)slot;
    p[6] = (uint8_t)(pid >> 24); p[7] = (uint8_t)(pid >> 16); p[8] = (uint8_t)(pid >> 8); p[9] = (uint8_t)pid;
    p[10] = fmt;
    p[11] = (uint8_t)(ew >> 8); p[12] = (uint8_t)ew; p[13] = (uint8_t)(eh >> 8); p[14] = (uint8_t)eh;
    p[15] = (uint8_t)nq;
    if (!send_all(g_fsock, (const char *)p, 4 + (int)len)) {
        closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_shmMode = 0;
        ((ShmHdr *)g_shm)->state[slot] = 0;
        logmsg("Se cortó la conexión de imágenes; reintentando");
        return;
    }
    InterlockedIncrement(&g_statSent);
}
static void shm_notify_quads(int slot, uint32_t pid, uint8_t fmt, uint32_t ew, uint32_t eh, uint32_t nq) { shm_notify_quads_t(12, slot, pid, fmt, ew, eh, nq); }

/* ------------------------------------------------------------------ */
/* Copia directa: el cuadro no sale de la GPU. Se copia (en la GPU) a     */
/* texturas compartidas que DXMT crea como texturas de Metal compartidas  */
/* con un nombre en el sistema; el renderizador (la Mac) las abre por ese */
/* nombre. Se ahorra leer el cuadro de la GPU, copiarlo a la memoria y    */
/* volver a subirlo (≈15–20 ms por cuadro, y el juego no espera).         */
/* El lugar de cada textura se maneja con los mismos estados de la memoria */
/* compartida. Si algo no anda, se sigue con la memoria compartida.       */
/* ------------------------------------------------------------------ */
#define GPU_MAGIC 0x31555047u   /* "GPU1": la Mac abrió las texturas (en reserved[0] del encabezado) */
#define GPU_FAIL  0x4c494146u   /* "FAIL": la Mac no pudo abrirlas */
#ifdef _WIN32
typedef UINT KMT_HANDLE;
typedef struct { LUID luid; KMT_HANDLE hAdapter; } KMT_OPENADAPTERFROMLUID;
typedef struct { union { KMT_HANDLE hAdapter; void *pAdapter; } a; UINT Flags; KMT_HANDLE hDevice; void *pCommandBuffer; UINT CommandBufferSize;
                 void *pAllocationList; UINT AllocationListSize; void *pPatchLocationList; UINT PatchLocationListSize; } KMT_CREATEDEVICE;
typedef struct { KMT_HANDLE hDevice; KMT_HANDLE hGlobalShare; void *pPrivateRuntimeData; UINT PrivateRuntimeDataSize;
                 UINT TotalPrivateDriverDataSize; UINT ResourcePrivateDriverDataSize; UINT NumAllocations; } KMT_QUERYRESOURCEINFO;
typedef struct { KMT_HANDLE hAllocation; const void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT64 GpuVirtualAddress; ULONG_PTR Reserved[6]; } KMT_OPENALLOCATIONINFO2;
typedef struct { KMT_HANDLE hDevice; KMT_HANDLE hGlobalShare; UINT NumAllocations; KMT_OPENALLOCATIONINFO2 *pOpenAllocationInfo2;
                 void *pPrivateRuntimeData; UINT PrivateRuntimeDataSize; void *pResourcePrivateDriverData; UINT ResourcePrivateDriverDataSize;
                 void *pTotalPrivateDriverDataBuffer; UINT TotalPrivateDriverDataBufferSize; KMT_HANDLE hResource; } KMT_OPENRESOURCE;
typedef struct { KMT_HANDLE hDevice; KMT_HANDLE hResource; const KMT_HANDLE *phAllocationList; UINT AllocationCount; } KMT_DESTROYALLOCATION;
typedef LONG (WINAPI *kmt_fn)(void *);
#endif

static uint8_t fmt_code(DXGI_FORMAT f) {
    return (f == DXGI_FORMAT_B8G8R8A8_TYPELESS) ? 0 : 1; /* 0 = BGRA, 1 = RGBA */
}
#ifdef _WIN32

static int g_gpuState;              /* 0 sin probar · 1 esperando a la Mac · 2 activa · -1 no disponible */
static ID3D11Texture2D *g_gpuTex[SHM_SLOTS];
static ID3D11Query *g_gpuQ[SHM_SLOTS];
static int g_gpuPending[SHM_SLOTS];
static uint32_t g_gpuPose[SHM_SLOTS], g_gpuNq[SHM_SLOTS];   /* (paneles flotantes en el lugar, tipo 13) */
static uint32_t g_gpuW, g_gpuH, g_gpuGen; static DXGI_FORMAT g_gpuFmt;   /* (g_gpuW/H: lo que entra en las texturas por ojo) */
static uint32_t g_gpuEW[SHM_SLOTS], g_gpuEH[SHM_SLOTS];   /* el tamaño por ojo del cuadro que hay en cada lugar */
static int g_gpuShmGen = -1;        /* conexión de imágenes donde se ofrecieron */
/* La Mac se entera apenas la GPU termina la copia: se revisa mientras el juego espera su próximo cuadro
 * (xrWaitFrame, a veces en otro hilo). Antes se esperaba como mucho 3 ms en xrEndFrame y casi siempre se avisaba
 * recién en el cuadro siguiente (~14 ms más tarde). g_gpuLock ordena a los dos hilos. */
static CRITICAL_SECTION g_gpuLock;
static ID3D11DeviceContext *g_gpuCtx;
static const GUID IID_Multithread_ = { 0x9b7e4e00, 0x342c, 0x4106, { 0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0 } };   /* ID3D11Multithread */
static int64_t g_gpuAsked;

static void gpu_release(void) {
    for (int i = 0; i < SHM_SLOTS; i++) {
        /* un lugar que esperaba su copia queda libre: si no, quedaba tomado para siempre y a los 1,5 s se
           rearmaba la conexión de imágenes (la imagen se trababa) */
        if (g_gpuPending[i] && g_shm) { MemoryBarrier(); ((ShmHdr *)g_shm)->state[i] = 0; }
        if (g_gpuTex[i]) ID3D11Texture2D_Release(g_gpuTex[i]);
        if (g_gpuQ[i]) ID3D11Query_Release(g_gpuQ[i]);
        g_gpuTex[i] = NULL; g_gpuQ[i] = NULL; g_gpuPending[i] = 0;
    }
    g_gpuW = g_gpuH = 0;
}

/* El nombre con el que DXMT registró la textura compartida en el sistema ("DXMT_shared_resource_…") */
static int gpu_name(ID3D11Device *dev, ID3D11Texture2D *t, char out[64]) {
    static KMT_HANDLE kdev; static int tried;
    static kmt_fn pOpenAd, pCreateDev, pQuery, pOpenRes, pDestroy;
    if (!kdev) {
        if (tried) return 0;
        tried = 1;
        HMODULE gdi = GetModuleHandleA("gdi32.dll");
        if (!gdi) gdi = LoadLibraryA("gdi32.dll");
        if (!gdi) { logmsg("Copia directa: no está gdi32"); return 0; }
        pOpenAd = (kmt_fn)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
        pCreateDev = (kmt_fn)GetProcAddress(gdi, "D3DKMTCreateDevice");
        pQuery = (kmt_fn)GetProcAddress(gdi, "D3DKMTQueryResourceInfo");
        pOpenRes = (kmt_fn)GetProcAddress(gdi, "D3DKMTOpenResource2");
        pDestroy = (kmt_fn)GetProcAddress(gdi, "D3DKMTDestroyAllocation");
        if (!pOpenAd || !pCreateDev || !pQuery || !pOpenRes || !pDestroy) { logmsg("Copia directa: este Wine no tiene recursos compartidos (D3DKMT)"); return 0; }
        IDXGIDevice *dd = NULL; IDXGIAdapter *ad = NULL; DXGI_ADAPTER_DESC desc;
        if (FAILED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dd)) || !dd) { logmsg("Copia directa: sin IDXGIDevice"); return 0; }
        HRESULT hr = IDXGIDevice_GetAdapter(dd, &ad);
        IDXGIDevice_Release(dd);
        if (FAILED(hr) || !ad) { logmsg("Copia directa: sin adaptador"); return 0; }
        hr = IDXGIAdapter_GetDesc(ad, &desc);
        IDXGIAdapter_Release(ad);
        if (FAILED(hr)) return 0;
        KMT_OPENADAPTERFROMLUID oa; memset(&oa, 0, sizeof oa); oa.luid = desc.AdapterLuid;
        LONG st = pOpenAd(&oa);
        if (st) { logmsg("Copia directa: D3DKMTOpenAdapterFromLuid falló (%lx)", (unsigned long)st); return 0; }
        KMT_CREATEDEVICE cd; memset(&cd, 0, sizeof cd); cd.a.hAdapter = oa.hAdapter;
        st = pCreateDev(&cd);
        if (st || !cd.hDevice) { logmsg("Copia directa: D3DKMTCreateDevice falló (%lx)", (unsigned long)st); return 0; }
        kdev = cd.hDevice;
    }
#ifdef VRMIN_GPTK3
    /* D3DMetal (GPTK) no implementa IDXGIResource::GetSharedHandle (E_NOTIMPL): primero CreateSharedHandle de DXGI 1.2. */
    HANDLE h = NULL; HRESULT hr = E_NOTIMPL;
    IDXGIResource1 *r1 = NULL;
    if (SUCCEEDED(ID3D11Texture2D_QueryInterface(t, &IID_IDXGIResource1, (void **)&r1)) && r1) {
        hr = IDXGIResource1_CreateSharedHandle(r1, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &h);
        IDXGIResource1_Release(r1);
    }
    if (FAILED(hr) || !h) {
        IDXGIResource *r = NULL;
        if (FAILED(ID3D11Texture2D_QueryInterface(t, &IID_IDXGIResource, (void **)&r)) || !r) { logmsg("Copia directa: sin IDXGIResource"); return 0; }
        hr = IDXGIResource_GetSharedHandle(r, &h);
        IDXGIResource_Release(r);
    }
#else
    IDXGIResource *r = NULL; HANDLE h = NULL;
    if (FAILED(ID3D11Texture2D_QueryInterface(t, &IID_IDXGIResource, (void **)&r)) || !r) { logmsg("Copia directa: sin IDXGIResource"); return 0; }
    HRESULT hr = IDXGIResource_GetSharedHandle(r, &h);
    IDXGIResource_Release(r);
#endif
    if (FAILED(hr) || !h) { logmsg("Copia directa: la textura no se pudo compartir (%lx)", (unsigned long)hr); return 0; }
    uint8_t data[512]; memset(data, 0, sizeof data);
    KMT_QUERYRESOURCEINFO q; memset(&q, 0, sizeof q);
    q.hDevice = kdev; q.hGlobalShare = (KMT_HANDLE)(uintptr_t)h; q.pPrivateRuntimeData = data; q.PrivateRuntimeDataSize = sizeof data;
    LONG st = pQuery(&q);
    if (st || q.PrivateRuntimeDataSize < 54 || q.PrivateRuntimeDataSize > sizeof data) {
        logmsg("Copia directa: D3DKMTQueryResourceInfo falló (%lx, %u bytes)", (unsigned long)st, q.PrivateRuntimeDataSize); return 0;
    }
    KMT_OPENALLOCATIONINFO2 al; memset(&al, 0, sizeof al);
    KMT_OPENRESOURCE o; memset(&o, 0, sizeof o);
    o.hDevice = kdev; o.hGlobalShare = q.hGlobalShare; o.NumAllocations = 1; o.pOpenAllocationInfo2 = &al;
    o.pPrivateRuntimeData = data; o.PrivateRuntimeDataSize = q.PrivateRuntimeDataSize;
    st = pOpenRes(&o);
    if (st) { logmsg("Copia directa: D3DKMTOpenResource2 falló (%lx)", (unsigned long)st); return 0; }
    KMT_DESTROYALLOCATION da; memset(&da, 0, sizeof da); da.hDevice = kdev; da.hResource = o.hResource;
    pDestroy(&da);
    memcpy(out, data, 54); out[54] = 0;
    if (strncmp(out, "DXMT_shared_resource_", 21) != 0) { logmsg("Copia directa: nombre inesperado («%.20s»)", out); return 0; }
    return 1;
}

/* Crea las texturas compartidas y le pasa sus nombres a la Mac (paquete 10). 0 = no se pudo (sigue la memoria) */
static int gpu_setup(ID3D11Device *dev, uint32_t ew, uint32_t eh, DXGI_FORMAT fmt) {
    gpu_release();
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = ew * 2; d.Height = eh; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = fmt; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    char names[SHM_SLOTS][64];
    for (int i = 0; i < SHM_SLOTS; i++) {
        HRESULT hr = ID3D11Device_CreateTexture2D(dev, &d, NULL, &g_gpuTex[i]);
        if (FAILED(hr) || !g_gpuTex[i]) { logmsg("Copia directa: no se pudo crear una textura compartida (%lx)", (unsigned long)hr); g_gpuTex[i] = NULL; gpu_release(); return 0; }
        D3D11_QUERY_DESC qd; qd.Query = D3D11_QUERY_EVENT; qd.MiscFlags = 0;
        if (FAILED(ID3D11Device_CreateQuery(dev, &qd, &g_gpuQ[i]))) { logmsg("Copia directa: no se pudo crear la consulta"); gpu_release(); return 0; }
        if (!gpu_name(dev, g_gpuTex[i], names[i])) { gpu_release(); return 0; }
    }
    g_gpuW = ew; g_gpuH = eh; g_gpuFmt = fmt; g_gpuGen++;
    /* La copia se revisa también desde el hilo de xrWaitFrame: el contexto de D3D11 tiene que aceptar varios hilos */
    {
        ID3D11DeviceContext *ic = NULL; ID3D11Multithread *mt = NULL;
        ID3D11Device_GetImmediateContext(dev, &ic);
        if (ic && SUCCEEDED(ID3D11DeviceContext_QueryInterface(ic, &IID_Multithread_, (void **)&mt)) && mt) {
            ID3D11Multithread_SetMultithreadProtected(mt, TRUE);
            ID3D11Multithread_Release(mt);
        }
        if (ic) ID3D11DeviceContext_Release(ic);
    }
    ShmHdr *h = (ShmHdr *)g_shm;
    h->reserved[0] = 0; h->reserved[1] = g_gpuGen;
    MemoryBarrier();
    /* [largo][10][generación u32][ancho u16][alto u16][formato][3 nombres de 56] */
    uint8_t p[4 + 1 + 4 + 4 + 1 + SHM_SLOTS * 56];
    uint32_t len = 1 + 4 + 4 + 1 + SHM_SLOTS * 56;
    p[0] = (uint8_t)(len >> 24); p[1] = (uint8_t)(len >> 16); p[2] = (uint8_t)(len >> 8); p[3] = (uint8_t)len; p[4] = 10;
    p[5] = (uint8_t)(g_gpuGen >> 24); p[6] = (uint8_t)(g_gpuGen >> 16); p[7] = (uint8_t)(g_gpuGen >> 8); p[8] = (uint8_t)g_gpuGen;
    p[9] = (uint8_t)(ew >> 8); p[10] = (uint8_t)ew; p[11] = (uint8_t)(eh >> 8); p[12] = (uint8_t)eh;
    p[13] = fmt_code(fmt);
    for (int i = 0; i < SHM_SLOTS; i++) { memset(p + 14 + i * 56, 0, 56); memcpy(p + 14 + i * 56, names[i], 55); }
    if (!send_all(g_fsock, (const char *)p, (int)(4 + len))) { closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_shmMode = 0; gpu_release(); return 0; }
    g_gpuShmGen = g_shmGen; g_gpuState = 1; g_gpuAsked = now_ns();
    logmsg("Copia directa: texturas compartidas ofrecidas a la Mac (%ux%u por ojo: %s, %s, %s)", ew, eh, names[0], names[1], names[2]);
    return 1;
}

/* ¿Terminó la GPU la copia de este lugar? Entonces avisarle a la Mac */
static int gpu_done(ID3D11DeviceContext *ctx, int i) {   /* (con g_gpuLock tomado) */
    if (!g_gpuPending[i]) return 1;
    BOOL done = FALSE;
    if (ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)g_gpuQ[i], &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return 0;
    g_gpuPending[i] = 0;
    MemoryBarrier();
    ((ShmHdr *)g_shm)->state[i] = 1;
    if (g_gpuNq[i]) shm_notify_quads_t(13, i, g_gpuPose[i], fmt_code(g_gpuFmt), g_gpuEW[i], g_gpuEH[i], g_gpuNq[i]);
    else shm_notify_t(11, i, g_gpuPose[i], fmt_code(g_gpuFmt), g_gpuEW[i], g_gpuEH[i]);
    return 1;
}
#endif

static DWORD WINAPI send_thread(LPVOID arg) {
    (void)arg;
    for (;;) {
        WaitForSingleObject(g_frameEvent, INFINITE);
        int idx;
        EnterCriticalSection(&g_lock);
        idx = g_frameReady;
        if (idx >= 0) { g_frameReady = -1; g_frameSending = idx; } else idx = -1;
        LeaveCriticalSection(&g_lock);
        if (idx >= 0) send_frame(idx);
        EnterCriticalSection(&g_lock); g_frameSending = -1; LeaveCriticalSection(&g_lock);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Paths                                                               */
/* ------------------------------------------------------------------ */
#define MAX_PATHS 4096
static char *g_paths[MAX_PATHS];
static int g_npaths;
static XrPath intern_path(const char *s) {
    for (int i = 0; i < g_npaths; i++) if (!strcmp(g_paths[i], s)) return (XrPath)(i + 1);
    if (g_npaths >= MAX_PATHS) return XR_NULL_PATH;
    g_paths[g_npaths] = _strdup(s);
    return (XrPath)(++g_npaths);
}
static const char *path_str(XrPath p) {
    if (p == XR_NULL_PATH || p > (XrPath)g_npaths) return "";
    return g_paths[p - 1];
}

/* ------------------------------------------------------------------ */
/* Objetos                                                             */
/* ------------------------------------------------------------------ */
typedef struct { int dummy; } Instance;
typedef struct ActionSet { char name[XR_MAX_ACTION_SET_NAME_SIZE]; } ActionSet;
#define MAX_BIND 64
typedef struct Action {
    XrActionType type;
    char name[XR_MAX_ACTION_NAME_SIZE];
    ActionSet *set;
    XrPath sub[8]; int nsub;
    struct { XrPath profile, binding; } all[MAX_BIND]; int nall;
    float cur[3][2], prev[3][2];   /* [subaction: 0 = todas, 1 = izq, 2 = der][x,y] */
    int active[3];
    XrTime changeTime[3];
} Action;
#define MAX_ACTIONS 256
static Action *g_actions[MAX_ACTIONS];
static int g_nactions;

typedef struct Swapchain {
    int64_t format;
    DXGI_FORMAT dxgi;
    uint32_t w, h, arraySize, mips, count;
    ID3D11Texture2D *img[3];
    VkImage vimg[3]; VkDeviceMemory vmem[3];   /* (sesión Vulkan) */
    GLuint gltex[3]; int isGl;                 /* (sesión OpenGL) */
    uint32_t next, released;
    uint32_t gen;   /* (cuántas imágenes entregó: si no cambió, la imagen es la misma) */
    /* (OpenComposite de VRmin: la imagen de srcIdx no se copió a la swapchain; se lee directo de la textura del juego) */
    ID3D11Texture2D *src; UINT srcSub; UINT srcX, srcY; uint32_t srcIdx;
} Swapchain;

typedef struct Space {
    int isAction;
    XrReferenceSpaceType ref;
    Action *action;
    XrPath subaction;
    XrPosef offset;
} Space;

#define NQ 6   /* (paneles flotantes que se pegan sobre la imagen, en el orden del juego) */
/* (de qué imagen es la copia de un panel flotante: swapchain, imagen entregada y recorte) */
typedef struct { const void *sc; uint32_t gen; int x, y, w, h; } QKey;
typedef struct Session {
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    int running;
    XrSessionState state;
    /* readback */
    ID3D11Texture2D *staging[3];
    uint32_t stW, stH; DXGI_FORMAT stFmt; int stFlip[3]; int loggedRects;
    uint32_t stPose[3]; int stValid[3]; int stNext;
    XrPath profile;
    int frameCount;
    /* Vulkan (juegos que dibujan con Vulkan, por ejemplo por OpenComposite): la imagen se lee de la GPU a la memoria */
    int vk;
    VkInstance vkInst; VkPhysicalDevice vkPhys; VkDevice vkDev; VkQueue vkQueue;
    VkCommandPool vkPool; VkCommandBuffer vkCb[STAGES]; VkFence vkFence[STAGES];
    VkBuffer vkBuf[STAGES]; VkDeviceMemory vkBufMem[STAGES]; void *vkMap[STAGES];
#ifdef VRMIN_GPTK3
    /* Vulkan GPU path: staging VkImages blitted by the interposer, no CPU readback */
    VkImage vkStageImg[STAGES]; VkDeviceMemory vkStageMem[STAGES]; VkFormat vkStageFmt;
    int vkGpuFrame[STAGES]; float stQ[STAGES][4]; uint64_t stTime[STAGES];
    int vkGpuState; int vkGpuCheck;
#endif
    int vkWarned;
    /* (la espera de la GPU y el paso a la memoria compartida los hace un hilo aparte: el juego no se frena) */
    HANDLE vkThread, vkEv; volatile LONG vkPend[STAGES]; volatile LONG vkStop; int vkRp;
    /* panel flotante (capa «quad»: el menú de Half-Life 2, por ejemplo): se lee y se pega sobre la imagen de cada ojo */
    VkBuffer vkQBuf[STAGES][NQ]; VkDeviceMemory vkQMem[STAGES][NQ]; void *vkQMap[STAGES][NQ]; size_t vkQCap[NQ];
    struct { int on, rgba, blend, premul, flip; uint32_t w, h; XrPosef pose; XrExtent2Df size; XrPosef eye[2]; XrFovf fov[2]; } vkQ[STAGES][NQ];
    /* (D3D11: la imagen de cada panel se copia a una textura de lectura; vkQ guarda dónde cae) */
    ID3D11Texture2D *dQ[STAGES][NQ]; uint32_t dQw[STAGES][NQ], dQh[STAGES][NQ]; DXGI_FORMAT dQf[STAGES][NQ];
    /* (D3D11: la última imagen leída de cada panel. Si el juego no lo cambió desde entonces, no se vuelve a leer de la
     * GPU: los menús quietos no frenan cada cuadro) */
    struct { QKey key; uint8_t *px; size_t cap; int ok; } dQc[NQ];
    int dQskip[STAGES][NQ]; QKey dQkey[STAGES][NQ];   /* (de qué imagen es cada copia, para guardarla al leerla) */
    /* OpenGL: el contexto del juego, y para leer la imagen un framebuffer y dos PBO */
    int gl; HDC gldc; HGLRC glrc;
    GLuint glFbo, glPbo[STAGES]; GLsync glSync[STAGES];
} Session;

static Instance g_instance;
static Session *g_session;
static int session_needs_shm(void) { return g_session && (g_session->vk || g_session->gl); }
static XrPosef g_localOrigin; static int g_localSet;

/* Cola de eventos */
#define MAX_EVENTS 32
static XrEventDataBuffer g_events[MAX_EVENTS];
static int g_evHead, g_evTail;
static void push_event(const void *ev, size_t size) {
    EnterCriticalSection(&g_lock);
    int next = (g_evTail + 1) % MAX_EVENTS;
    if (next != g_evHead) {
        memset(&g_events[g_evTail], 0, sizeof g_events[0]);
        memcpy(&g_events[g_evTail], ev, size);
        g_evTail = next;
    }
    LeaveCriticalSection(&g_lock);
}
static void set_state(Session *s, XrSessionState st) {
    s->state = st;
    XrEventDataSessionStateChanged e = { XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED };
    e.session = (XrSession)s; e.state = st; e.time = now_ns();
    push_event(&e, sizeof e);
    static const char *names[] = { "UNKNOWN","IDLE","READY","SYNCHRONIZED","VISIBLE","FOCUSED","STOPPING","LOSS_PENDING","EXITING" };
    logmsg("Estado de sesión: %s", st < 9 ? names[st] : "?");
}

/* ------------------------------------------------------------------ */
/* Utilidades                                                          */
/* ------------------------------------------------------------------ */
#define FILL_STR(dst, src) do { strncpy((dst), (src), sizeof(dst) - 1); (dst)[sizeof(dst) - 1] = 0; } while (0)

static const char *g_extensions[] = {
#ifdef _WIN32
    XR_KHR_D3D11_ENABLE_EXTENSION_NAME,
    XR_KHR_VULKAN_ENABLE_EXTENSION_NAME,
    XR_KHR_OPENGL_ENABLE_EXTENSION_NAME,
    XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME,
#else
    XR_KHR_VULKAN_ENABLE_EXTENSION_NAME,
    XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME,
    XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME,
#endif
};
#define N_EXT (sizeof g_extensions / sizeof g_extensions[0])

static XrPosef space_world(const Space *sp, const Track *t, int *valid) {
    XrPosef base = pident();
    *valid = 1;
    if (!sp->isAction) {
        switch (sp->ref) {
        case XR_REFERENCE_SPACE_TYPE_VIEW: base = head_pose(t); *valid = t->valid; break;
        case XR_REFERENCE_SPACE_TYPE_LOCAL: base = g_localOrigin; break;
        default: base = pident(); break; /* STAGE = piso del Quest */
        }
    } else {
        const char *sub = path_str(sp->subaction);
        int hand = -1, useAim = 0;
        if (strstr(sub, "/user/hand/left")) hand = 0;
        else if (strstr(sub, "/user/hand/right")) hand = 1;
        Action *a = sp->action;
        if (a) {
            for (int i = 0; i < a->nall; i++) {
                if (g_session && a->all[i].profile != g_session->profile) continue;
                const char *b = path_str(a->all[i].binding);
                int bh = strstr(b, "/user/hand/left") ? 0 : strstr(b, "/user/hand/right") ? 1 : -1;
                if (hand >= 0 && bh != hand) continue;
                if (hand < 0) hand = bh;
                useAim = strstr(b, "/aim/pose") != NULL;
                break;
            }
        }
        if (hand < 0) { *valid = 0; return sp->offset; }
        base = useAim ? t->aim[hand] : t->grip[hand];
        *valid = t->valid && t->handValid[hand];
        /* Emulando Vive: OpenComposite ubica la mano del juego como si fuera un control de Vive (más largo), y quedaba
         * unos centímetros atrás del control real (el control en la punta de los dedos): se adelanta la pose */
        static XrPath vivePath;
        if (g_vive && !vivePath) vivePath = intern_path("/interaction_profiles/htc/vive_controller");
        if (g_vive && g_session && g_session->profile == vivePath) {
            XrPosef adel = { {0, 0, 0, 1}, {0, 0, -0.08f} };
            base = pmul(base, adel);
            /* DOOM VFR: con los controles de Quest las armas quedaban apuntando hacia arriba: las dos manos se inclinan 45° hacia abajo */
            if (strstr(g_appName, "DOOMVFR")) {
                XrPosef incl = { {-0.38268343f, 0, 0, 0.92387953f}, {0, 0, 0} };
                base = pmul(base, incl);
            }
        }
    }
    return pmul(base, sp->offset);
}

/* Valor de un componente de entrada a partir del path de binding */
static int input_value(const Track *t, const char *b, float out[2], int *isPose) {
    int hand = strstr(b, "/user/hand/left") ? 0 : strstr(b, "/user/hand/right") ? 1 : -1;
    *isPose = 0;
    out[0] = out[1] = 0;
    if (hand < 0) return 0;
    const char *c = strstr(b, "/input/");
    if (!c) return 0;
    c += 7;
    const float *in = t->in[hand];
#define IS(pfx) (!strncmp(c, pfx, strlen(pfx)))
    if (IS("grip/pose") || IS("aim/pose") || IS("grip_surface/pose")) { *isPose = 1; return t->handValid[hand]; }
    if (IS("trigger")) { out[0] = strstr(c, "touch") ? in[IN_TTOUCH] : in[IN_TRIGGER]; return 1; }
    if (IS("squeeze/force")) { float f = (in[IN_SQUEEZE] - 0.75f) * 4.0f; out[0] = f < 0 ? 0 : f > 1 ? 1 : f; return 1; }   /* Index: apretar fuerte */
    if (IS("squeeze") || IS("grip/")) { out[0] = in[IN_SQUEEZE]; return 1; }
    if (IS("trackpad") && g_index) return 1;               /* Index: el Quest no tiene trackpad (queda en 0, no copia el joystick) */
    if (IS("select")) { out[0] = in[IN_TRIGGER] > 0.5f; return 1; }
    /* Emulando Vive, el stick hace de trackpad «en cruz» (como los arreglos de la comunidad para DOOM VFR): empujarlo
     * hasta el borde ya es apretar el trackpad en esa dirección (menús, dash), sin hundir el stick; A/X es apretar el centro */
    if (g_vive && IS("trackpad")) {
        static int empujado[2];
        float x = in[IN_TX], y = in[IN_TY];
        if (hand == 1 && strstr(g_appName, "DOOMVFR")) x = 0;   /* (DOOM: el stick derecho a los costados gira; ver parse_pose_line) */
        float m = sqrtf(x * x + y * y);
        empujado[hand] = empujado[hand] ? m > 0.55f : m > 0.8f;
        int centro = in[IN_A] > 0.5f && !empujado[hand];
        const char *rest = strchr(c, '/');
        if (!rest) { out[0] = centro ? 0 : x; out[1] = centro ? 0 : y; return 1; }
        rest++;
        if (!strcmp(rest, "x")) out[0] = centro ? 0 : x;
        else if (!strcmp(rest, "y")) out[0] = centro ? 0 : y;
        else if (!strncmp(rest, "click", 5)) out[0] = (in[IN_TCLICK] > 0.5f || empujado[hand] || centro) ? 1.0f : 0.0f;
        else if (!strncmp(rest, "touch", 5)) out[0] = (in[IN_THTOUCH] > 0.5f || m > 0.1f || centro) ? 1.0f : 0.0f;
        return 1;
    }
    if (g_vive && IS("menu")) { out[0] = in[IN_MENU] > in[IN_B] ? in[IN_MENU] : in[IN_B]; return 1; }   /* (B/Y: el ≡ abre el menú de VRmin) */
    if (IS("thumbstick") || IS("trackpad") || IS("joystick")) {
        const char *rest = strchr(c, '/');
        if (!rest) { out[0] = in[IN_TX]; out[1] = in[IN_TY]; return 1; }
        rest++;
        if (!strcmp(rest, "x")) out[0] = in[IN_TX];
        else if (!strcmp(rest, "y")) out[0] = in[IN_TY];
        else if (!strncmp(rest, "click", 5)) out[0] = in[IN_TCLICK];
        else if (!strncmp(rest, "touch", 5)) out[0] = in[IN_THTOUCH];
        return 1;
    }
    if (IS("a/") || IS("x/")) { out[0] = strstr(c, "touch") ? in[IN_ATOUCH] : in[IN_A]; return 1; }
    if (IS("b/") || IS("y/")) { out[0] = strstr(c, "touch") ? in[IN_BTOUCH] : in[IN_B]; return 1; }
    if (IS("menu") || IS("system")) { out[0] = in[IN_MENU]; return 1; }
#undef IS
    return 0;
}

/* ------------------------------------------------------------------ */
/* Funciones OpenXR                                                    */
/* ------------------------------------------------------------------ */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetInstanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function);
static void init_once(void);
#ifdef _WIN32
static void install_gl_hook(void);
static void install_dxvk_hooks(void);
static void fix_opencomposite_32(void);
static void hook_oc_vulkan(void);
static void fix_opencomposite_stubs(void);
static void fix_opencomposite_models(const char *app);
static void install_wininet_fix(void);
static void copy_unity_logs(int current);
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateInstanceExtensionProperties(const char *layerName, uint32_t cap, uint32_t *count, XrExtensionProperties *props) {
    init_once();
    (void)layerName;
    *count = (uint32_t)N_EXT;
    if (cap == 0) return XR_SUCCESS;
    if (cap < N_EXT) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < N_EXT; i++) {
        FILL_STR(props[i].extensionName, g_extensions[i]);
        props[i].extensionVersion = 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateApiLayerProperties(uint32_t cap, uint32_t *count, XrApiLayerProperties *props) {
    init_once();
    (void)cap; (void)props; *count = 0; return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateInstance(const XrInstanceCreateInfo *info, XrInstance *instance) {
    init_once();
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++) {
        int ok = 0;
        for (size_t j = 0; j < N_EXT; j++) if (!strcmp(info->enabledExtensionNames[i], g_extensions[j])) ok = 1;
        if (!ok) { logmsg("Extensión no soportada pedida: %s", info->enabledExtensionNames[i]); return XR_ERROR_EXTENSION_NOT_PRESENT; }
    }
    logmsg("xrCreateInstance de '%s' (%s)", info->applicationInfo.applicationName, info->applicationInfo.engineName);
#ifdef _WIN32
    install_gl_hook();   /* (solo hace algo si el juego usa OpenGL) */
    install_dxvk_hooks();   /* (solo si el juego trae DXVK, como Half-Life 2: VR Mod) */
    fix_opencomposite_32();
    hook_oc_vulkan();
    fix_opencomposite_stubs();
    fix_opencomposite_models(info->applicationInfo.applicationName);
    install_wininet_fix();
#endif
    /* Pedirle a la Mac los ajustes de este juego (resolución, campo de visión, controles) */
    snprintf(g_appName, sizeof g_appName, "%s", info->applicationInfo.applicationName[0] ? info->applicationInfo.applicationName : "?");
    g_helloVer = g_cfgVer;
    send_packet(9, g_appName, (uint32_t)strlen(g_appName), NULL, 0);
    *instance = (XrInstance)&g_instance;
    return XR_SUCCESS;
}
#ifdef _WIN32
XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroyInstance(XrInstance i) { (void)i; logmsg("xrDestroyInstance"); copy_unity_logs(1); return XR_SUCCESS; }
#else
XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroyInstance(XrInstance i) { (void)i; logmsg("xrDestroyInstance"); return XR_SUCCESS; }
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetInstanceProperties(XrInstance i, XrInstanceProperties *p) {
    (void)i;
    p->runtimeVersion = XR_MAKE_VERSION(0, 1, 0);
    FILL_STR(p->runtimeName, RT_NAME);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrPollEvent(XrInstance i, XrEventDataBuffer *ev) {
    g_inside = "xrPollEvent";
    (void)i;
    XrResult r = XR_EVENT_UNAVAILABLE;
    EnterCriticalSection(&g_lock);
    if (g_evHead != g_evTail) {
        memcpy(ev, &g_events[g_evHead], sizeof *ev);
        g_evHead = (g_evHead + 1) % MAX_EVENTS;
        r = XR_SUCCESS;
    }
    LeaveCriticalSection(&g_lock);
    return r;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrResultToString(XrInstance i, XrResult value, char buffer[XR_MAX_RESULT_STRING_SIZE]) {
    (void)i;
#define RES_CASE(name, val) case val: FILL_STR_N(buffer, #name); return XR_SUCCESS;
#define FILL_STR_N(dst, src) do { strncpy((dst), (src), XR_MAX_RESULT_STRING_SIZE - 1); (dst)[XR_MAX_RESULT_STRING_SIZE - 1] = 0; } while (0)
    switch (value) { XR_LIST_ENUM_XrResult(RES_CASE) default: break; }
    snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "%s_%d", value < 0 ? "XR_UNKNOWN_FAILURE" : "XR_UNKNOWN_SUCCESS", (int)value);
    return XR_SUCCESS;
#undef RES_CASE
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrStructureTypeToString(XrInstance i, XrStructureType value, char buffer[XR_MAX_STRUCTURE_NAME_SIZE]) {
    (void)i;
#define ST_CASE(name, val) case val: strncpy(buffer, #name, XR_MAX_STRUCTURE_NAME_SIZE - 1); buffer[XR_MAX_STRUCTURE_NAME_SIZE - 1] = 0; return XR_SUCCESS;
    switch (value) { XR_LIST_ENUM_XrStructureType(ST_CASE) default: break; }
    snprintf(buffer, XR_MAX_STRUCTURE_NAME_SIZE, "XR_UNKNOWN_STRUCTURE_TYPE_%d", (int)value);
    return XR_SUCCESS;
#undef ST_CASE
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrStringToPath(XrInstance i, const char *s, XrPath *path) {
    (void)i;
    if (!s || s[0] != '/') return XR_ERROR_PATH_FORMAT_INVALID;
    EnterCriticalSection(&g_lock);
    *path = intern_path(s);
    LeaveCriticalSection(&g_lock);
    return *path ? XR_SUCCESS : XR_ERROR_PATH_COUNT_EXCEEDED;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrPathToString(XrInstance i, XrPath path, uint32_t cap, uint32_t *count, char *buffer) {
    (void)i;
    if (path == XR_NULL_PATH || path > (XrPath)g_npaths) return XR_ERROR_PATH_INVALID;
    const char *s = path_str(path);
    uint32_t n = (uint32_t)strlen(s) + 1;
    *count = n;
    if (cap == 0) return XR_SUCCESS;
    if (cap < n) return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(buffer, s, n);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetSystem(XrInstance i, const XrSystemGetInfo *info, XrSystemId *id) {
    (void)i;
    if (info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY) return XR_ERROR_FORM_FACTOR_UNSUPPORTED;
    *id = 1;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetSystemProperties(XrInstance i, XrSystemId id, XrSystemProperties *p) {
    (void)i;
    p->systemId = id;
    p->vendorId = 0x2833;
    FILL_STR(p->systemName, "Quest 3 via QuestVRBridge");
    p->graphicsProperties.maxSwapchainImageWidth = 4096;
    p->graphicsProperties.maxSwapchainImageHeight = 4096;
    p->graphicsProperties.maxLayerCount = 16;
    p->trackingProperties.orientationTracking = XR_TRUE;
    p->trackingProperties.positionTracking = XR_TRUE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateEnvironmentBlendModes(XrInstance i, XrSystemId id, XrViewConfigurationType t, uint32_t cap, uint32_t *count, XrEnvironmentBlendMode *modes) {
    (void)i; (void)id; (void)t;
    *count = 1;
    if (cap == 0) return XR_SUCCESS;
    modes[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateViewConfigurations(XrInstance i, XrSystemId id, uint32_t cap, uint32_t *count, XrViewConfigurationType *types) {
    (void)i; (void)id;
    *count = 1;
    if (cap == 0) return XR_SUCCESS;
    types[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetViewConfigurationProperties(XrInstance i, XrSystemId id, XrViewConfigurationType t, XrViewConfigurationProperties *p) {
    (void)i; (void)id;
    if (t != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    p->viewConfigurationType = t;
    p->fovMutable = XR_TRUE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateViewConfigurationViews(XrInstance i, XrSystemId id, XrViewConfigurationType t, uint32_t cap, uint32_t *count, XrViewConfigurationView *views) {
    (void)i; (void)id;
    if (t != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    *count = 2;
    if (cap == 0) return XR_SUCCESS;
    if (cap < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    /* Esperar (un momento) los ajustes de este juego, así el tamaño pedido ya es el suyo */
    for (int w = 0; w < 150 && g_helloVer >= 0 && g_cfgVer == g_helloVer && g_connected; w++) Sleep(10);
    for (int v = 0; v < 2; v++) {
        views[v].recommendedImageRectWidth = (uint32_t)g_eyeW;
        views[v].recommendedImageRectHeight = (uint32_t)g_eyeH;
        views[v].maxImageRectWidth = 4096;
        views[v].maxImageRectHeight = 4096;
        views[v].recommendedSwapchainSampleCount = 1;
        views[v].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}

#ifdef _WIN32
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetD3D11GraphicsRequirementsKHR(XrInstance i, XrSystemId id, XrGraphicsRequirementsD3D11KHR *req) {
    (void)i; (void)id;
    memset(&req->adapterLuid, 0, sizeof req->adapterLuid);
    IDXGIFactory1 *f = NULL;
    if (SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f))) {
        IDXGIAdapter1 *a = NULL;
        if (SUCCEEDED(IDXGIFactory1_EnumAdapters1(f, 0, &a))) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d))) req->adapterLuid = d.AdapterLuid;
            IDXGIAdapter1_Release(a);
        }
        IDXGIFactory1_Release(f);
    }
    req->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    return XR_SUCCESS;
}
#endif

/* ------------------------------------------------------------------ */
/* Vulkan (XR_KHR_vulkan_enable). Los juegos con Vulkan (por ejemplo,  */
/* juegos de OpenVR por OpenComposite) dibujan en imágenes que crea el */
/* runtime; en xrEndFrame se copian (en la GPU) a memoria que se puede */
/* leer y de ahí a la memoria compartida con la Mac.                   */
/* ------------------------------------------------------------------ */
static PFN_vkGetInstanceProcAddr g_vkGIPA;
#ifdef _WIN32
static void install_vulkan_hook(void);
#else
static void install_vulkan_hook(void) {}   /* (los arreglos de Vulkan son para la GPU de la Mac) */
#endif
static struct {
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkCreateImage CreateImage; PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements; PFN_vkBindImageMemory BindImageMemory;
    PFN_vkCreateBuffer CreateBuffer; PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements; PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkAllocateMemory AllocateMemory; PFN_vkFreeMemory FreeMemory;
    PFN_vkMapMemory MapMemory; PFN_vkUnmapMemory UnmapMemory;
    PFN_vkCreateCommandPool CreateCommandPool; PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers; PFN_vkFreeCommandBuffers FreeCommandBuffers;
    PFN_vkResetCommandBuffer ResetCommandBuffer;
    PFN_vkBeginCommandBuffer BeginCommandBuffer; PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier; PFN_vkCmdCopyImage CmdCopyImage; PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer;
    PFN_vkQueueSubmit QueueSubmit; PFN_vkQueueWaitIdle QueueWaitIdle;
    PFN_vkCreateFence CreateFence; PFN_vkDestroyFence DestroyFence;
    PFN_vkWaitForFences WaitForFences; PFN_vkResetFences ResetFences;
} vk;

/* vkGetInstanceProcAddr del Vulkan de Wine (el mismo vulkan-1.dll que cargó el juego) */
static int vk_loader(void) {
    if (g_vkGIPA) return 1;
#ifdef _WIN32
    HMODULE m = LoadLibraryA("vulkan-1.dll");
    if (m) g_vkGIPA = (PFN_vkGetInstanceProcAddr)(void (*)(void))GetProcAddress(m, "vkGetInstanceProcAddr");
    if (!g_vkGIPA) logmsg("Vulkan: no se encontró vulkan-1.dll");
#else
    /* (en Linux, el cargador de Vulkan del sistema: el mismo que ya usa el juego) */
    void *m = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (m) g_vkGIPA = (PFN_vkGetInstanceProcAddr)dlsym(m, "vkGetInstanceProcAddr");
    if (!g_vkGIPA) logmsg("Vulkan: libvulkan.so.1 not found");
#endif
    return g_vkGIPA != NULL;
}

static int vk_load(VkInstance inst, VkDevice dev) {
#define VKI(n) vk.n = (PFN_vk##n)g_vkGIPA(inst, "vk" #n)
#define VKD(n) do { vk.n = (PFN_vk##n)vk.GetDeviceProcAddr(dev, "vk" #n); if (!vk.n) { logmsg("Vulkan: falta vk" #n); return 0; } } while (0)
    VKI(EnumeratePhysicalDevices); VKI(GetPhysicalDeviceMemoryProperties); VKI(GetDeviceProcAddr);
    if (!vk.GetDeviceProcAddr || !vk.GetPhysicalDeviceMemoryProperties) { logmsg("Vulkan: faltan funciones de la instancia"); return 0; }
    VKD(GetDeviceQueue); VKD(CreateImage); VKD(DestroyImage); VKD(GetImageMemoryRequirements); VKD(BindImageMemory);
    VKD(CreateBuffer); VKD(DestroyBuffer); VKD(GetBufferMemoryRequirements); VKD(BindBufferMemory);
    VKD(AllocateMemory); VKD(FreeMemory); VKD(MapMemory); VKD(UnmapMemory);
    VKD(CreateCommandPool); VKD(DestroyCommandPool); VKD(AllocateCommandBuffers); VKD(FreeCommandBuffers); VKD(ResetCommandBuffer);
    VKD(BeginCommandBuffer); VKD(EndCommandBuffer); VKD(CmdPipelineBarrier);
#ifdef VRMIN_GPTK3
    VKD(CmdCopyImage);
#endif
    VKD(CmdCopyImageToBuffer);
    VKD(QueueSubmit); VKD(QueueWaitIdle); VKD(CreateFence); VKD(DestroyFence); VKD(WaitForFences); VKD(ResetFences);
#undef VKI
#undef VKD
    return 1;
}

/* Tipo de memoria con las propiedades pedidas (y, si hay, también las preferidas) */
static int vk_memtype(Session *s, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags prefer) {
    VkPhysicalDeviceMemoryProperties mp;
    vk.GetPhysicalDeviceMemoryProperties(s->vkPhys, &mp);
    int best = -1;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        if (!((bits >> i) & 1) || (f & want) != want) continue;
        if ((f & prefer) == prefer) return (int)i;
        if (best < 0) best = (int)i;
    }
    return best;
}

static XrResult ext_string(const char *str, uint32_t cap, uint32_t *count, char *buf) {
    uint32_t n = (uint32_t)strlen(str) + 1;
    *count = n;
    if (cap == 0) return XR_SUCCESS;
    if (cap < n) return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(buf, str, n);
    return XR_SUCCESS;
}

/* (no hace falta ninguna extensión de Vulkan: la imagen se lee con una copia común. En 32 bits igual se nombran
 *  algunas que la Mac tiene: Half-Life 2: VR Mod convertía la lista vacía en una extensión sin nombre y se cerraba.
 *  En Linux, también: OpenComposite busca la GPU con vkGetPhysicalDeviceProperties2 en su instancia de Vulkan, que
 *  sin VK_KHR_get_physical_device_properties2 no la encuentra) */
#ifdef _WIN64
#define VK_EXT_INST ""
#define VK_EXT_DEV ""
#else
#define VK_EXT_INST "VK_KHR_external_memory_capabilities VK_KHR_get_physical_device_properties2"
#define VK_EXT_DEV "VK_KHR_external_memory"
#endif
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetVulkanInstanceExtensionsKHR(XrInstance i, XrSystemId id, uint32_t cap, uint32_t *count, char *buf) {
    (void)i; (void)id; install_vulkan_hook(); return ext_string(VK_EXT_INST, cap, count, buf);
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetVulkanDeviceExtensionsKHR(XrInstance i, XrSystemId id, uint32_t cap, uint32_t *count, char *buf) {
    (void)i; (void)id; return ext_string(VK_EXT_DEV, cap, count, buf);
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetVulkanGraphicsDeviceKHR(XrInstance i, XrSystemId id, VkInstance inst, VkPhysicalDevice *out) {
    (void)i; (void)id;
    install_vulkan_hook();
    if (!vk_loader()) return XR_ERROR_RUNTIME_FAILURE;
    PFN_vkEnumeratePhysicalDevices en = (PFN_vkEnumeratePhysicalDevices)g_vkGIPA(inst, "vkEnumeratePhysicalDevices");
#ifdef _WIN32
    uint32_t n = 1;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    if (!en || (en(inst, &n, &pd) < 0) || !pd) { logmsg("Vulkan: no hay GPU"); return XR_ERROR_RUNTIME_FAILURE; }
    *out = pd;   /* (en la Mac hay una sola) */
#else
    /* (en una PC con dos GPU, la dedicada: la misma que elige DXVK para el juego; OpenComposite exige que sea la misma) */
    PFN_vkGetPhysicalDeviceProperties gp = (PFN_vkGetPhysicalDeviceProperties)g_vkGIPA(inst, "vkGetPhysicalDeviceProperties");
    VkPhysicalDevice pds[8];
    uint32_t n = 8;
    if (!en || !gp || en(inst, &n, pds) < 0 || !n) { logmsg("Vulkan: no GPU found"); return XR_ERROR_RUNTIME_FAILURE; }
    *out = pds[0];
    for (uint32_t k = 0; k < n; k++) {
        VkPhysicalDeviceProperties p;
        gp(pds[k], &p);
        if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { *out = pds[k]; break; }
    }
    static VkPhysicalDevice dicho;
    if (*out != dicho) { dicho = *out; VkPhysicalDeviceProperties p; gp(*out, &p); logmsg("Vulkan: GPU %s", p.deviceName); }
#endif
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetVulkanGraphicsRequirementsKHR(XrInstance i, XrSystemId id, XrGraphicsRequirementsVulkanKHR *req) {
    (void)i; (void)id;
    req->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
    req->maxApiVersionSupported = XR_MAKE_VERSION(1, 3, 0);
    return XR_SUCCESS;
}

#ifndef _WIN32
/* XR_KHR_vulkan_enable2 (juegos nativos de Linux): el runtime crea la instancia y el dispositivo de Vulkan del juego,
 * con las funciones que da el juego. No hace falta agregarles ninguna extensión (ver arriba) */
static VkInstance g_vk2Inst;
XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateVulkanInstanceKHR(XrInstance i, const XrVulkanInstanceCreateInfoKHR *ci, VkInstance *out, VkResult *vr) {
    (void)i;
    PFN_vkCreateInstance cr = (PFN_vkCreateInstance)ci->pfnGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
    if (!cr) return XR_ERROR_RUNTIME_FAILURE;
    *vr = cr(ci->vulkanCreateInfo, ci->vulkanAllocator, out);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetVulkanGraphicsDevice2KHR(XrInstance i, const XrVulkanGraphicsDeviceGetInfoKHR *gi, VkPhysicalDevice *out) {
    g_vk2Inst = gi->vulkanInstance;
    return rt_xrGetVulkanGraphicsDeviceKHR(i, gi->systemId, gi->vulkanInstance, out);
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateVulkanDeviceKHR(XrInstance i, const XrVulkanDeviceCreateInfoKHR *ci, VkDevice *out, VkResult *vr) {
    (void)i;
    PFN_vkCreateDevice cr = (PFN_vkCreateDevice)ci->pfnGetInstanceProcAddr(g_vk2Inst, "vkCreateDevice");
    if (!cr) return XR_ERROR_RUNTIME_FAILURE;
    *vr = cr(ci->vulkanPhysicalDevice, ci->vulkanCreateInfo, ci->vulkanAllocator, out);
    return XR_SUCCESS;
}
#endif

/* Ejecuta en la cola del juego un cambio de diseño (layout) de una imagen y espera a que termine */
static int vk_initial_layout(Session *s, VkImage img, VkImageAspectFlags aspect, VkImageLayout layout, uint32_t mips, uint32_t layers) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = s->vkPool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    if (vk.AllocateCommandBuffers(s->vkDev, &ai, &cb) != VK_SUCCESS) return 0;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.BeginCommandBuffer(cb, &bi);
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = aspect; b.subresourceRange.levelCount = mips; b.subresourceRange.layerCount = layers;
    vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vk.EndCommandBuffer(cb);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    int ok = vk.QueueSubmit(s->vkQueue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vk.QueueWaitIdle(s->vkQueue) == VK_SUCCESS;
    vk.FreeCommandBuffers(s->vkDev, s->vkPool, 1, &cb);
    return ok;
}

#ifdef VRMIN_GPTK3
static void vk_gpu_free_stages(Session *s) {
    for (int k = 0; k < STAGES; k++) {
        if (s->vkStageImg[k]) { vk.DestroyImage(s->vkDev, s->vkStageImg[k], NULL); s->vkStageImg[k] = VK_NULL_HANDLE; }
        if (s->vkStageMem[k]) { vk.FreeMemory(s->vkDev, s->vkStageMem[k], NULL); s->vkStageMem[k] = VK_NULL_HANDLE; }
    }
    s->vkStageFmt = VK_FORMAT_UNDEFINED;
    s->stW = s->stH = 0;
}

static int vk_gpu_alloc_stages(Session *s, uint32_t ew, uint32_t eh, VkFormat fmt) {
    VkImageCreateInfo ic = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = fmt;
    ic.extent.width = ew * 2; ic.extent.height = eh; ic.extent.depth = 1;
    ic.mipLevels = 1; ic.arrayLayers = 1; ic.samples = VK_SAMPLE_COUNT_1_BIT;
    ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ic.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ic.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    for (int k = 0; k < STAGES; k++) {
        VkMemoryRequirements mr;
        VkMemoryAllocateInfo ma = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        int ok = vk.CreateImage(s->vkDev, &ic, NULL, &s->vkStageImg[k]) == VK_SUCCESS;
        if (ok) {
            vk.GetImageMemoryRequirements(s->vkDev, s->vkStageImg[k], &mr);
            int mt = vk_memtype(s, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            ma.allocationSize = mr.size; ma.memoryTypeIndex = (uint32_t)mt;
            ok = mt >= 0 && vk.AllocateMemory(s->vkDev, &ma, NULL, &s->vkStageMem[k]) == VK_SUCCESS
                 && vk.BindImageMemory(s->vkDev, s->vkStageImg[k], s->vkStageMem[k], 0) == VK_SUCCESS
                 && vk_initial_layout(s, s->vkStageImg[k], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1);
        }
        if (!ok) {
            logmsg("Vulkan: no se pudo crear la imagen de paso en la GPU");
            vk_gpu_free_stages(s);
            return 0;
        }
    }
    s->vkStageFmt = fmt;
    s->stW = ew; s->stH = eh;
    return 1;
}
#endif

static void vk_free_quad_slot(Session *s, int j) {
    for (int k = 0; k < STAGES; k++) {
        if (s->vkQMap[k][j]) vk.UnmapMemory(s->vkDev, s->vkQMem[k][j]);
        if (s->vkQBuf[k][j]) vk.DestroyBuffer(s->vkDev, s->vkQBuf[k][j], NULL);
        if (s->vkQMem[k][j]) vk.FreeMemory(s->vkDev, s->vkQMem[k][j], NULL);
        s->vkQMap[k][j] = NULL; s->vkQBuf[k][j] = VK_NULL_HANDLE; s->vkQMem[k][j] = VK_NULL_HANDLE; s->vkQ[k][j].on = 0;
    }
    s->vkQCap[j] = 0;
}
static void vk_free_quad(Session *s) { for (int j = 0; j < NQ; j++) vk_free_quad_slot(s, j); }

/* Espera que el hilo de lectura termine con la memoria de lectura k (hasta ms milisegundos) */
static int vk_stage_idle(Session *s, int k, int ms) {
    for (int i = 0; s->vkPend[k] && i < ms; i++) Sleep(1);
    return !s->vkPend[k];
}

static void vk_free_buffers(Session *s) {
    for (int k = 0; k < STAGES; k++) vk_stage_idle(s, k, 2000);
    for (int k = 0; k < STAGES; k++) {
        if (s->vkMap[k]) vk.UnmapMemory(s->vkDev, s->vkBufMem[k]);
        if (s->vkBuf[k]) vk.DestroyBuffer(s->vkDev, s->vkBuf[k], NULL);
        if (s->vkBufMem[k]) vk.FreeMemory(s->vkDev, s->vkBufMem[k], NULL);
        s->vkMap[k] = NULL; s->vkBuf[k] = VK_NULL_HANDLE; s->vkBufMem[k] = VK_NULL_HANDLE; s->stValid[k] = 0;
    }
#ifdef VRMIN_GPTK3
    vk_gpu_free_stages(s);
#endif
    vk_free_quad(s);
}

static int vk_session_setup(Session *s, const XrGraphicsBindingVulkanKHR *vb) {
    if (!vk_loader() || !vk_load(vb->instance, vb->device)) return 0;
    s->vk = 1;
    s->vkInst = vb->instance; s->vkPhys = vb->physicalDevice; s->vkDev = vb->device;
    vk.GetDeviceQueue(s->vkDev, vb->queueFamilyIndex, vb->queueIndex, &s->vkQueue);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = vb->queueFamilyIndex;
    if (vk.CreateCommandPool(s->vkDev, &pi, NULL, &s->vkPool) != VK_SUCCESS) { logmsg("Vulkan: no se pudo crear el command pool"); return 0; }
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = s->vkPool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = STAGES;
    if (vk.AllocateCommandBuffers(s->vkDev, &ai, s->vkCb) != VK_SUCCESS) { logmsg("Vulkan: no se pudieron crear los command buffers"); return 0; }
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (int k = 0; k < STAGES; k++)
        if (vk.CreateFence(s->vkDev, &fi, NULL, &s->vkFence[k]) != VK_SUCCESS) { logmsg("Vulkan: no se pudo crear el fence"); return 0; }
    return 1;
}

static void vk_session_release(Session *s) {
    if (!s->vkDev) return;
    if (s->vkQueue) vk.QueueWaitIdle(s->vkQueue);
    if (s->vkThread) {
        s->vkStop = 1; SetEvent(s->vkEv);
        WaitForSingleObject(s->vkThread, 3000);
        CloseHandle(s->vkThread); CloseHandle(s->vkEv); s->vkThread = s->vkEv = NULL;
    }
    vk_free_buffers(s);
    for (int k = 0; k < STAGES; k++) if (s->vkFence[k]) vk.DestroyFence(s->vkDev, s->vkFence[k], NULL);
    if (s->vkPool) vk.DestroyCommandPool(s->vkDev, s->vkPool, NULL);
}

#ifdef _WIN32   /* (hasta rt_xrCreateSession: OpenGL y los arreglos para OpenComposite y Wine, solo en Windows) */
/* ------------------------------------------------------------------ */
/* OpenGL (XR_KHR_opengl_enable). Los juegos con OpenGL (por ejemplo,  */
/* Google Earth VR por OpenComposite) dibujan en texturas que crea el  */
/* runtime en su contexto; en xrEndFrame se leen (con PBO, sin esperar)*/
/* a la memoria compartida con la Mac.                                 */
/* ------------------------------------------------------------------ */
#include "juego_gl.h"   /* (lo que también necesita el cliente de SteamVR: mac/steamvr/cliente_gl.c) */

/* Activa el contexto del juego en este hilo si hace falta (y después se restaura el que estaba) */
typedef struct { HDC dc; HGLRC rc; int changed; } GlPrev;
static int gl_begin(Session *s, GlPrev *p) {
    p->rc = gl.GetCurrentContext(); p->dc = gl.GetCurrentDC(); p->changed = 0;
    if (p->rc == s->glrc) return 1;
    if (!gl.MakeCurrent(s->gldc, s->glrc)) return 0;
    p->changed = 1;
    return 1;
}
static void gl_end(GlPrev *p) { if (p->changed) gl.MakeCurrent(p->dc, p->rc); }

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetOpenGLGraphicsRequirementsKHR(XrInstance i, XrSystemId id, XrGraphicsRequirementsOpenGLKHR *req) {
    (void)i; (void)id;
    req->minApiVersionSupported = XR_MAKE_VERSION(3, 2, 0);
    req->maxApiVersionSupported = XR_MAKE_VERSION(4, 6, 0);
    return XR_SUCCESS;
}

static const int64_t g_glFormats[] = {
    GL_SRGB8_ALPHA8, GL_RGBA8, GL_DEPTH_COMPONENT32F, GL_DEPTH24_STENCIL8, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT16,
};
#define N_GLFMT (sizeof g_glFormats / sizeof g_glFormats[0])
/* formato interno → formato/tipo para crear la textura; isDepth; el equivalente "typeless" de DXGI */
static DXGI_FORMAT typeless_of_gl(int64_t f, GLenum *fmt, GLenum *type, int *isDepth) {
    *isDepth = 0; *fmt = GL_RGBA; *type = GL_UNSIGNED_BYTE;
    switch (f) {
    case GL_SRGB8_ALPHA8: case GL_RGBA8: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case GL_DEPTH_COMPONENT32F: *isDepth = 1; *fmt = GL_DEPTH_COMPONENT; *type = GL_FLOAT; return DXGI_FORMAT_R32_TYPELESS;
    case GL_DEPTH24_STENCIL8: *isDepth = 1; *fmt = GL_DEPTH_STENCIL; *type = GL_UNSIGNED_INT_24_8; return DXGI_FORMAT_R24G8_TYPELESS;
    case GL_DEPTH_COMPONENT24: *isDepth = 1; *fmt = GL_DEPTH_COMPONENT; *type = GL_UNSIGNED_INT; return DXGI_FORMAT_R24G8_TYPELESS;
    case GL_DEPTH_COMPONENT16: *isDepth = 1; *fmt = GL_DEPTH_COMPONENT; *type = GL_UNSIGNED_SHORT; return DXGI_FORMAT_R16_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

static XrResult gl_create_swapchain(Session *s, const XrSwapchainCreateInfo *ci, XrSwapchain *out) {
    GLenum fmt, type; int isDepth;
    DXGI_FORMAT tl = typeless_of_gl(ci->format, &fmt, &type, &isDepth);
    if (tl == DXGI_FORMAT_UNKNOWN) { logmsg("Formato de swapchain OpenGL no soportado: 0x%llx", (long long)ci->format); return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED; }
    GlPrev p;
    if (!gl_begin(s, &p)) { logmsg("OpenGL: no se pudo activar el contexto del juego"); return XR_ERROR_RUNTIME_FAILURE; }
    Swapchain *sc = calloc(1, sizeof *sc);
    sc->format = ci->format; sc->dxgi = tl; sc->isGl = 1;
    sc->w = ci->width; sc->h = ci->height;
    sc->arraySize = ci->arraySize ? ci->arraySize : 1;
    sc->mips = ci->mipCount ? ci->mipCount : 1;
    sc->count = 3;
    GLenum target = sc->arraySize > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    GLint prevTex = 0; gl.GetIntegerv(sc->arraySize > 1 ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D, &prevTex);
    gl.GenTextures((GLsizei)sc->count, sc->gltex);
    for (uint32_t k = 0; k < sc->count; k++) {
        gl.BindTexture(target, sc->gltex[k]);
        for (uint32_t m = 0; m < sc->mips; m++) {
            GLsizei w = (GLsizei)(sc->w >> m), h = (GLsizei)(sc->h >> m);
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            if (target == GL_TEXTURE_2D_ARRAY) gl.TexImage3D(target, (GLint)m, (GLint)ci->format, w, h, (GLsizei)sc->arraySize, 0, fmt, type, NULL);
            else gl.TexImage2D(target, (GLint)m, (GLint)ci->format, w, h, 0, fmt, type, NULL);
        }
        gl.TexParameteri(target, GL_TEXTURE_MAX_LEVEL, (GLint)sc->mips - 1);
    }
    gl.BindTexture(target, (GLuint)prevTex);
    gl_end(&p);
    logmsg("Swapchain OpenGL %ux%u formato 0x%llx capas %u%s", ci->width, ci->height, (long long)ci->format, sc->arraySize, isDepth ? " (profundidad)" : "");
    *out = (XrSwapchain)sc;
    return XR_SUCCESS;
}

/* OpenComposite copia los cuadros con funciones de OpenGL 4.3/4.5 que la Mac no tiene (llega hasta 4.1):
 * se hacen con funciones viejas equivalentes */
static struct {
    int ok;
    void (WINAPI *GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *);
    GLenum (WINAPI *GetError)(void);
    GLboolean (WINAPI *IsEnabled)(GLenum);
    void (WINAPI *Enable)(GLenum); void (WINAPI *Disable)(GLenum);
    PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer;
    GLuint fbo[2];
} glx;
static int glx_load(void) {
    if (glx.ok) return glx.ok > 0;
    glx.ok = -1;
    if (!gl_load() || !gl_load_ext()) return 0;
    HMODULE m = GetModuleHandleA("opengl32.dll");
    FARPROC f;
    f = GetProcAddress(m, "glGetTexLevelParameteriv"); memcpy(&glx.GetTexLevelParameteriv, &f, sizeof f);
    f = GetProcAddress(m, "glGetError"); memcpy(&glx.GetError, &f, sizeof f);
    f = GetProcAddress(m, "glIsEnabled"); memcpy(&glx.IsEnabled, &f, sizeof f);
    f = GetProcAddress(m, "glEnable"); memcpy(&glx.Enable, &f, sizeof f);
    f = GetProcAddress(m, "glDisable"); memcpy(&glx.Disable, &f, sizeof f);
    PROC p = gl.GetProcAddress("glBlitFramebuffer"); memcpy(&glx.BlitFramebuffer, &p, sizeof p);
    if (!glx.GetTexLevelParameteriv || !glx.GetError || !glx.IsEnabled || !glx.BlitFramebuffer) return 0;
    gl.GenFramebuffers(2, glx.fbo);
    glx.ok = 1;
    return 1;
}
/* Enlaza la textura con el tipo que tenga (2D o arreglo 2D) y devuelve ese tipo; 0 si no se pudo */
static GLenum glx_bind_any(GLuint tex) {
    static const GLenum tipos[] = { GL_TEXTURE_2D, GL_TEXTURE_2D_ARRAY };
    while (glx.GetError() != GL_NO_ERROR) {}
    for (int i = 0; i < 2; i++) {
        gl.BindTexture(tipos[i], tex);
        if (glx.GetError() == GL_NO_ERROR) return tipos[i];
    }
    return 0;
}
static void APIENTRY emu_glGetTextureLevelParameteriv(GLuint tex, GLint level, GLenum pname, GLint *params) {
    if (!glx_load()) return;
    GLint p2d = 0, parr = 0;
    gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &p2d); gl.GetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &parr);
    GLenum t = glx_bind_any(tex);
    if (t) glx.GetTexLevelParameteriv(t, level, pname, params);
    gl.BindTexture(GL_TEXTURE_2D, (GLuint)p2d); gl.BindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)parr);
}
static void glx_attach(GLenum fb, GLuint tex, GLenum target, GLint level, GLint z, GLbitfield *mask) {
    GLint p2d = 0, parr = 0, fmt = 0;
    gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &p2d); gl.GetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &parr);
    gl.BindTexture(target, tex);
    glx.GetTexLevelParameteriv(target, level, GL_TEXTURE_INTERNAL_FORMAT, &fmt);
    gl.BindTexture(GL_TEXTURE_2D, (GLuint)p2d); gl.BindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)parr);
    GLenum at = GL_COLOR_ATTACHMENT0; *mask = GL_COLOR_BUFFER_BIT;
    if (fmt == GL_DEPTH24_STENCIL8 || fmt == GL_DEPTH32F_STENCIL8) { at = GL_DEPTH_STENCIL_ATTACHMENT; *mask = GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT; }
    else if (fmt == GL_DEPTH_COMPONENT16 || fmt == GL_DEPTH_COMPONENT24 || fmt == GL_DEPTH_COMPONENT32F || fmt == GL_DEPTH_COMPONENT32) { at = GL_DEPTH_ATTACHMENT; *mask = GL_DEPTH_BUFFER_BIT; }
    if (target == GL_TEXTURE_2D_ARRAY) gl.FramebufferTextureLayer(fb, at, tex, level, z);
    else gl.FramebufferTexture2D(fb, at, GL_TEXTURE_2D, tex, level);
}
static void APIENTRY emu_glCopyImageSubData(GLuint src, GLenum srcTarget, GLint srcLevel, GLint srcX, GLint srcY, GLint srcZ,
                                            GLuint dst, GLenum dstTarget, GLint dstLevel, GLint dstX, GLint dstY, GLint dstZ,
                                            GLsizei w, GLsizei h, GLsizei depth) {
    if (!glx_load()) return;
    static int avisado;
    if (!avisado) { avisado = 1; logmsg("OpenGL: copia de cuadros de OpenComposite hecha sin OpenGL 4.3 (0x%x → 0x%x)", srcTarget, dstTarget); }
    static GLenum errJuego; static int nErrJuego;   /* (diagnóstico: errores de OpenGL que dejó el juego) */
    { GLenum e0 = glx.GetError(); if (e0 != GL_NO_ERROR) { errJuego = e0; nErrJuego++; } }
    GLint rfb = 0, dfb = 0;
    gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb); gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
    GLboolean sc = glx.IsEnabled(GL_SCISSOR_TEST), srgb = glx.IsEnabled(GL_FRAMEBUFFER_SRGB);
    if (sc) glx.Disable(GL_SCISSOR_TEST);
    if (srgb) glx.Disable(GL_FRAMEBUFFER_SRGB);
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, glx.fbo[0]);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, glx.fbo[1]);
    for (GLsizei z = 0; z < (depth > 0 ? depth : 1); z++) {
        GLbitfield m1, m2;
        glx_attach(GL_READ_FRAMEBUFFER, src, srcTarget, srcLevel, srcZ + z, &m1);
        glx_attach(GL_DRAW_FRAMEBUFFER, dst, dstTarget, dstLevel, dstZ + z, &m2);
        glx.BlitFramebuffer(srcX, srcY, srcX + w, srcY + h, dstX, dstY, dstX + w, dstY + h, m1 & m2, GL_NEAREST);
    }
    {   /* (diagnóstico cada ~5 s: qué textura manda el juego y si la copia dio error) */
        static int64_t ult;
        GLenum err = glx.GetError();
        if (err != GL_NO_ERROR || now_ns() - ult > 5000000000LL) {
            ult = now_ns();
            GLint fmt = 0, sw = 0, shh = 0, ss = 0, p2d = 0;
            gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &p2d);
            if (srcTarget == GL_TEXTURE_2D || srcTarget == GL_TEXTURE_2D_MULTISAMPLE) {
                gl.BindTexture(srcTarget, src);
                glx.GetTexLevelParameteriv(srcTarget, srcLevel, GL_TEXTURE_INTERNAL_FORMAT, &fmt);
                glx.GetTexLevelParameteriv(srcTarget, srcLevel, GL_TEXTURE_WIDTH, &sw);
                glx.GetTexLevelParameteriv(srcTarget, srcLevel, GL_TEXTURE_HEIGHT, &shh);
                glx.GetTexLevelParameteriv(srcTarget, srcLevel, GL_TEXTURE_SAMPLES, &ss);
                gl.BindTexture(GL_TEXTURE_2D, (GLuint)p2d);
            }
            /* brillo de la textura del juego (antes de la copia): 8x8 puntos */
            GLint pack = 0, row = 0; unsigned sum = 0, mx = 0;
            gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack); gl.GetIntegerv(GL_PACK_ROW_LENGTH, &row);
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0); gl.PixelStorei(GL_PACK_ROW_LENGTH, 0);
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, glx.fbo[0]);
            for (int yy = 0; yy < 8; yy++) for (int xx = 0; xx < 8; xx++) {
                unsigned char px[4] = { 0 };
                gl.ReadPixels(srcX + (2 * xx + 1) * w / 16, srcY + (2 * yy + 1) * h / 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                unsigned v = (px[0] + px[1] + px[2]) / 3; sum += v; if (v > mx) mx = v;
            }
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack); gl.PixelStorei(GL_PACK_ROW_LENGTH, row);
            while (glx.GetError() != GL_NO_ERROR) {}
            logmsg("Diagnóstico copia: textura %u tipo 0x%x formato 0x%x %dx%d muestras %d, copia %dx%d desde %d,%d · error 0x%x · "
                   "brillo del juego %.1f (máx %u) · errores de OpenGL del juego %d (último 0x%x) · shaders %ld bien, %ld rechazados",
                   src, srcTarget, fmt, sw, shh, ss, w, h, srcX, srcY, err, sum / 64.0, mx, nErrJuego, errJuego, g_shOk, g_shFail);
            nErrJuego = 0;
        }
    }
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb); gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)dfb);
    if (sc) glx.Enable(GL_SCISSOR_TEST);
    if (srgb) glx.Enable(GL_FRAMEBUFFER_SRGB);
}

static PROC WINAPI hook_wglGetProcAddress(LPCSTR name) {
    PROC p = g_origWglGPA(name);
    PROC q = gl_arreglar(name, p);
    if (q != p) return q;
    if (!p && name && !strcmp(name, "glGetTextureLevelParameteriv")) return (PROC)(void (*)(void))emu_glGetTextureLevelParameteriv;
    if (!p && name && !strcmp(name, "glCopyImageSubData")) return (PROC)(void (*)(void))emu_glCopyImageSubData;
    return p;
}
static void install_gl_hook(void) {
    static int done;
    if (done) return;
    done = 1;
    void *o = NULL;
    if (patch_iat(GetModuleHandleA(NULL), "opengl32.dll", "wglGetProcAddress", (void *)hook_wglGetProcAddress, &o)) {
        g_origWglGPA = (PROC (WINAPI *)(LPCSTR))o;
        logmsg("OpenGL: ajuste de contexto instalado");
    }
    /* También en OpenComposite, para darle las funciones que la Mac no tiene */
    if (patch_iat(GetModuleHandleA("vrclient_x64.dll"), "opengl32.dll", "wglGetProcAddress", (void *)hook_wglGetProcAddress, &o)) {
        if (!g_origWglGPA) g_origWglGPA = (PROC (WINAPI *)(LPCSTR))o;
        logmsg("OpenGL: funciones para OpenComposite instaladas");
    }
}

/* OpenComposite nunca implementó IVRCompositor::GetFrameTimeRemaining: si un juego la llama (Google Earth VR),
 * OpenComposite aborta y el juego nunca manda cuadros. Se busca esa función en su DLL (vrclient_x64.dll, ya
 * cargada en el proceso) por el nombre que usa al abortar, y se la cambia en memoria por una que responde
 * «quedan 5 ms» (el archivo en disco no se toca). */
static void fix_opencomposite_stubs(void) {
    static int done;
    if (done) return;
    done = 1;
    unsigned char *b = (unsigned char *)GetModuleHandleA("vrclient_x64.dll");
    if (!b) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    static const char nombre[] = "\0GetFrameTimeRemaining";   /* (con el \0 de antes y el de después) */
    unsigned char *lit = NULL, *text = NULL; DWORD textSize = 0; int nLit = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        unsigned char *s = b + sec[i].VirtualAddress; DWORD sz = sec[i].Misc.VirtualSize;
        if (!memcmp(sec[i].Name, ".text", 6)) { text = s; textSize = sz; }
        if (!memcmp(sec[i].Name, ".rdata", 7))
            for (DWORD k = 0; k + sizeof nombre <= sz; k++)
                if (!memcmp(s + k, nombre, sizeof nombre)) { lit = s + k + 1; nLit++; }
    }
    if (nLit != 1 || !text) { logmsg("OpenComposite: no encontré GetFrameTimeRemaining (%d)", nLit); return; }
    /* La única instrucción «lea reg, [rip+x]» que apunta a ese nombre está dentro de la función */
    unsigned char *fn = NULL; int nLea = 0;
    for (DWORD k = 0; k + 7 <= textSize; k++) {
        unsigned char *p = text + k;
        if ((p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 5 &&
            p + 7 + *(int32_t *)(p + 3) == lit) {
            nLea++;
            for (unsigned char *q = p; q > p - 0x40 && q > text; q--)
                if (q[-1] == 0xCC) { fn = q; break; }   /* el comienzo: después del relleno int3 */
        }
    }
    if (nLea != 1 || !fn) { logmsg("OpenComposite: no encontré dónde arreglar GetFrameTimeRemaining (%d)", nLea); return; }
    /* mov eax, 0.005f ; movd xmm0, eax ; ret */
    static const unsigned char nuevo[] = { 0xB8, 0x0A, 0xD7, 0xA3, 0x3B, 0x66, 0x0F, 0x6E, 0xC0, 0xC3 };
    DWORD viejo;
    if (!VirtualProtect(fn, sizeof nuevo, PAGE_EXECUTE_READWRITE, &viejo)) return;
    memcpy(fn, nuevo, sizeof nuevo);
    VirtualProtect(fn, sizeof nuevo, viejo, &viejo);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof nuevo);
    logmsg("OpenComposite: GetFrameTimeRemaining arreglada");
}

/* Google Earth VR solo reconoce los controles si el modelo dice «Rift» (o «Vive»); OpenComposite los presenta como
 * «Oculus Quest (… Controller)» y Earth ni los dibuja ni les hace caso. Solo para Earth, se cambia ese texto en la
 * memoria de OpenComposite (el archivo no se toca). */
static void ocm_replace(unsigned char *s, DWORD sz, const char *de, const char *a) {
    size_t ld = strlen(de) + 1, la = strlen(a) + 1;
    for (DWORD k = 0; k + ld <= sz; k++) {
        if (memcmp(s + k, de, ld) || (k > 0 && s[k - 1] != 0)) continue;
        DWORD viejo;
        if (!VirtualProtect(s + k, ld, PAGE_READWRITE, &viejo)) return;
        memset(s + k, 0, ld); memcpy(s + k, a, la < ld ? la : ld - 1);
        VirtualProtect(s + k, ld, viejo, &viejo);
        logmsg("OpenComposite: modelo «%s» presentado como «%s»", de, a);
    }
}
/* Google Earth VR hace caso a los botones solo por los eventos «botón apretado/soltado» de OpenVR, y OpenComposite
 * (en el modo de controles viejo) no los manda: el juego ve el botón apretado pero no hace nada. Se arman esos
 * eventos comparando el estado de los controles entre una consulta y otra. (Solo si OpenComposite no los manda.) */
typedef unsigned char (*PFN_ocPoll)(void *self, void *ev, uint32_t cb);
typedef unsigned char (*PFN_ocPollPose)(void *self, int origin, void *ev, uint32_t cb, void *pose);
typedef unsigned char (*PFN_ocState)(void *self, uint32_t dev, void *st, uint32_t cb);
static PFN_ocPoll o_ocPoll; static PFN_ocPollPose o_ocPollPose; static PFN_ocState o_ocState;
typedef void (*PFN_ocDevPoses)(void *self, int origin, float secs, void *poses, uint32_t count);
static PFN_ocDevPoses o_ocDevPoses;
static volatile LONG g_ocSendsButtons;
static volatile int64_t g_realBindingsAt;   /* cuándo OpenComposite cargó los controles de verdad (0: todavía no) */
static uint64_t g_prevPressed[8], g_prevTouched[8];
static struct { uint32_t type, dev, button; } g_evq[64];
static int g_vrqHead, g_vrqTail;   /* (otros nombres: g_evHead/g_evTail son la cola de eventos de OpenXR) */
static CRITICAL_SECTION g_evLock; static INIT_ONCE g_evOnce = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK ev_init(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_evLock); return TRUE; }
/* Cuando el juego pregunta el estado de un control, los cambios de botones quedan anotados como eventos.
 * (No se le pregunta nada a OpenComposite desde adentro de PollNextEvent: ahí reinicia su sesión y se rompe.) */
static unsigned char h_ocState(void *self, uint32_t dev, void *st, uint32_t cb) {
    unsigned char r = o_ocState(self, dev, st, cb);
    if (r && st && cb >= 64 && dev < 8) {   /* (diagnóstico: grip y palancas, solo cuando cambian) */
        static int lg[8]; static LONG n; float ax[5][2]; uint64_t pr;
        memcpy(&pr, (uint8_t *)st + 8, 8); memcpy(ax, (uint8_t *)st + 24, 40);
        int k = (int)(ax[2][0] * 10 + 0.5f) * 4 + (int)((pr >> 2) & 1) * 2 + (fabsf(ax[0][0]) > 0.5f);
        if (k != lg[dev] && InterlockedIncrement(&n) < 200)
            logmsg("Diagnóstico grip: disp %u botón grip %d · eje2 (grip) %.2f · stick %.2f,%.2f", dev, (int)((pr >> 2) & 1), ax[2][0], ax[0][0], ax[0][1]);
        lg[dev] = k;
    }
    if (!r || g_ocSendsButtons || dev >= 8 || !st || cb < 24) return r;
    /* Hasta que OpenComposite no reinició su sesión con los controles (y pasaron 3 s), no se arma nada */
    if (!g_realBindingsAt || now_ns() - g_realBindingsAt < 3000000000LL) {
        memcpy(&g_prevPressed[dev], (uint8_t *)st + 8, 8);
        return r;
    }
    InitOnceExecuteOnce(&g_evOnce, ev_init, NULL, NULL);
    uint64_t pr, tc; memcpy(&pr, (uint8_t *)st + 8, 8); memcpy(&tc, (uint8_t *)st + 16, 8);
    EnterCriticalSection(&g_evLock);
    for (int bit = 0; bit < 64; bit++) {
        uint64_t m = 1ULL << bit;
        for (int k = 0; k < 1; k++) {   /* (solo apretar/soltar: los eventos de «tocar» confundían a Earth al arrancar) */
            uint64_t now = k ? tc : pr, before = k ? g_prevTouched[dev] : g_prevPressed[dev];
            if (!((now ^ before) & m)) continue;
            int next = (g_vrqTail + 1) % 64;
            if (next == g_vrqHead) continue;   /* (cola llena) */
            g_evq[g_vrqTail].type = k ? ((now & m) ? 202 : 203) : ((now & m) ? 200 : 201);
            g_evq[g_vrqTail].dev = dev; g_evq[g_vrqTail].button = (uint32_t)bit; g_vrqTail = next;
            { static LONG nq; if (InterlockedIncrement(&nq) < 60) logmsg("Diagnóstico eventos: en cola tipo %u disp %u botón %d (controles reales hace %.1f s)", g_evq[(g_vrqTail + 63) % 64].type, dev, bit, (now_ns() - g_realBindingsAt) / 1e9); }
        }
    }
    g_prevPressed[dev] = pr; g_prevTouched[dev] = tc;
    LeaveCriticalSection(&g_evLock);
    return r;
}
static int ev_synth(void *self, void *ev, uint32_t cb) {
    (void)self;
    InitOnceExecuteOnce(&g_evOnce, ev_init, NULL, NULL);
    int got = 0;
    EnterCriticalSection(&g_evLock);
    if (g_vrqHead != g_vrqTail && ev && cb >= 20) {
        uint8_t *e = (uint8_t *)ev; memset(e, 0, cb);
        memcpy(e + 0, &g_evq[g_vrqHead].type, 4); memcpy(e + 4, &g_evq[g_vrqHead].dev, 4);
        memcpy(e + 16, &g_evq[g_vrqHead].button, 4);   /* (VREvent_t: tipo, dispositivo, edad, y el botón a los 16 bytes) */
        { static LONG nd; if (InterlockedIncrement(&nd) < 60) logmsg("Diagnóstico eventos: entregado tipo %u disp %u botón %u (cola %d→%d, tamaño %u)", g_evq[g_vrqHead].type, g_evq[g_vrqHead].dev, g_evq[g_vrqHead].button, g_vrqHead, g_vrqTail, cb); }
        g_vrqHead = (g_vrqHead + 1) % 64; got = 1;
    }
    LeaveCriticalSection(&g_evLock);
    if (got) { static LONG avisado; if (InterlockedIncrement(&avisado) == 1) logmsg("OpenComposite: armando los eventos de botones para el juego"); }
    return got;
}
static void ev_seen(void *ev) {
    uint32_t ty; memcpy(&ty, ev, 4);
    { static LONG ns; uint32_t d; memcpy(&d, (uint8_t *)ev + 4, 4); if (InterlockedIncrement(&ns) < 80) logmsg("Diagnóstico eventos: OpenComposite mandó tipo %u disp %u", ty, d); }
    if ((ty == 200 || ty == 201) && !g_ocSendsButtons) { g_ocSendsButtons = 1; logmsg("OpenComposite ya manda eventos de botones: no hace falta armarlos"); }
}
static unsigned char h_ocPoll(void *self, void *ev, uint32_t cb) {
    if (o_ocPoll(self, ev, cb)) { if (ev) ev_seen(ev); return 1; }
    return !g_ocSendsButtons && ev_synth(self, ev, cb);
}
static unsigned char h_ocPollPose(void *self, int origin, void *ev, uint32_t cb, void *pose) {
    if (o_ocPollPose(self, origin, ev, cb, pose)) { if (ev) ev_seen(ev); return 1; }
    if (g_ocSendsButtons || !ev_synth(self, ev, cb)) return 0;
    if (pose) {   /* la pose del control en el momento del evento (Earth apunta con ella) */
        uint8_t poses[16][80]; uint32_t dev; memcpy(&dev, (uint8_t *)ev + 4, 4);
        memset(pose, 0, 80);
        if (o_ocDevPoses && dev < 16) { memset(poses, 0, sizeof poses); o_ocDevPoses(self, origin, 0.0f, poses, 16); memcpy(pose, poses[dev], 80); }
    }
    return 1;
}
/* La función de OpenComposite que usa ese nombre (para sus registros) y el lugar de su tabla de métodos */
static void **oc_vtable_slot(unsigned char *b, const char *nombreMetodo) {
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    unsigned char *text = NULL, *rd = NULL; DWORD textSize = 0, rdSize = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!memcmp(sec[i].Name, ".text", 6)) { text = b + sec[i].VirtualAddress; textSize = sec[i].Misc.VirtualSize; }
        if (!memcmp(sec[i].Name, ".rdata", 7)) { rd = b + sec[i].VirtualAddress; rdSize = sec[i].Misc.VirtualSize; }
    }
    if (!text || !rd) return NULL;
    size_t ln = strlen(nombreMetodo) + 1; unsigned char *lit = NULL; int nLit = 0;
    for (DWORD k = 1; k + ln <= rdSize; k++) if (rd[k - 1] == 0 && !memcmp(rd + k, nombreMetodo, ln)) { lit = rd + k; nLit++; }
    if (nLit != 1) return NULL;
    unsigned char *fn = NULL; int nLea = 0;
    for (DWORD k = 0; k + 7 <= textSize; k++) {
        unsigned char *p = text + k;
        if ((p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 5 && p + 7 + *(int32_t *)(p + 3) == lit) {
            nLea++;
            for (unsigned char *q = p; q > p - 0x80 && q > text; q--) if (q[-1] == 0xCC) { fn = q; break; }
        }
    }
    if (nLea != 1 || !fn) return NULL;
    void **slot = NULL; int nSlot = 0;
    for (DWORD k = 0; k + 8 <= rdSize; k += 8) if (*(unsigned char **)(rd + k) == fn) { slot = (void **)(rd + k); nSlot++; }
    return nSlot == 1 ? slot : NULL;
}
static int oc_patch_slot(void **slot, void *nuevo, void **orig) {
    DWORD viejo;
    if (!slot || !VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &viejo)) return 0;
    *orig = *slot; *slot = nuevo;
    VirtualProtect(slot, sizeof(void *), viejo, &viejo);
    return 1;
}
/* Earth pregunta en cada cuadro si cada control está conectado, y OpenComposite contesta del derecho (el que se
 * usa, con posición todo el tiempo) un cuadro sí y otro no: Earth lo dibuja pero no le hace caso. Para Earth, un
 * control con posición cuenta siempre como conectado. */
typedef unsigned char (*PFN_ocConn)(void *self, uint32_t dev);
typedef int (*PFN_ocClass)(void *self, uint32_t dev);
static PFN_ocConn o_ocConn; static PFN_ocClass o_ocClass;
static LONG g_connForced;
static unsigned char h_ocConn(void *self, uint32_t dev) {
    unsigned char r = o_ocConn(self, dev);
    /* (solo si ese control de verdad tiene posición: 1 = izquierdo, 2 = derecho; uno quieto en la mesa se apaga) */
    if (!r && (dev == 1 || dev == 2) && g_track.valid && g_track.handValid[dev - 1]) {
        if (InterlockedIncrement(&g_connForced) == 1) logmsg("OpenComposite decía que el control %u no estaba conectado: se lo cuenta como conectado", dev);
        return 1;
    }
    return r;
}
static int h_ocClass(void *self, uint32_t dev) {
    int r = o_ocClass(self, dev);
    return (r == 0 && (dev == 1 || dev == 2) && g_track.valid && g_track.handValid[dev - 1]) ? 2 : r;   /* 2 = TrackedDeviceClass_Controller */
}
static void fix_opencomposite_connected(unsigned char *b) {
    void **sConn = oc_vtable_slot(b, "CVRSystem_017::IsTrackedDeviceConnected");
    void **sClass = oc_vtable_slot(b, "CVRSystem_017::GetTrackedDeviceClass");
    if (!sConn || !sClass) { logmsg("OpenComposite: no encontré dónde arreglar los controles conectados"); return; }
    void *o;
    if (oc_patch_slot(sConn, (void *)h_ocConn, &o)) memcpy(&o_ocConn, &o, sizeof o);
    if (oc_patch_slot(sClass, (void *)h_ocClass, &o)) memcpy(&o_ocClass, &o, sizeof o);
}
/* La raíz del parpadeo: OpenComposite guarda el control derecho en su «backend» (XrBackend::GetDevice) y un cuadro
 * sí y otro no lo devuelve vacío. Se envuelve ese método: si vuelve vacío para un control que la Mac sí está
 * siguiendo, se devuelve el último que había (con su referencia sumada, como hace un shared_ptr). */
typedef void **(*PFN_ocGetDev)(void *self, void **out, uint32_t idx);
static PFN_ocGetDev o_ocGetDev;
static void *g_devCache[3][2];
static LONG g_devFixed;
static void **h_ocGetDev(void *self, void **out, uint32_t idx) {
    void **r = o_ocGetDev(self, out, idx);
    if (idx != 1 && idx != 2) return r;
    if (out[0]) {
        if (out[0] != g_devCache[idx][0]) {   /* otro objeto: se guarda (con una referencia propia para que no se borre) */
            if (out[1]) InterlockedIncrement((volatile LONG *)((uint8_t *)out[1] + 8));
            g_devCache[idx][0] = out[0]; g_devCache[idx][1] = out[1];
        }
    } else if (g_devCache[idx][0] && g_track.valid && g_track.handValid[idx - 1]) {
        if (g_devCache[idx][1]) InterlockedIncrement((volatile LONG *)((uint8_t *)g_devCache[idx][1] + 8));
        out[0] = g_devCache[idx][0]; out[1] = g_devCache[idx][1];
        if (InterlockedIncrement(&g_devFixed) == 1) logmsg("OpenComposite perdía el control %u entre cuadros: se usa el último que tenía", idx);
    }
    return r;
}
/* La tabla de métodos de una clase de OpenComposite, por su nombre (RTTI de Visual C++) */
static void **oc_class_vtable(unsigned char *b, const char *clase) {
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    DWORD imgSize = nt->OptionalHeader.SizeOfImage;
    char nombre[128]; snprintf(nombre, sizeof nombre, ".?AV%s@@", clase);
    size_t ln = strlen(nombre) + 1;
    DWORD td = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && !td; i++) {
        if (memcmp(sec[i].Name, ".data", 6)) continue;
        unsigned char *s = b + sec[i].VirtualAddress;
        for (DWORD k = 0; k + ln <= sec[i].Misc.VirtualSize; k++) if (!memcmp(s + k, nombre, ln)) { td = sec[i].VirtualAddress + k - 0x10; break; }
    }
    if (!td) return NULL;
    void **vt = NULL; int n = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (memcmp(sec[i].Name, ".rdata", 7)) continue;
        unsigned char *s = b + sec[i].VirtualAddress; DWORD sz = sec[i].Misc.VirtualSize;
        for (DWORD k = 0; k + 24 <= sz; k += 4) {
            uint32_t *col = (uint32_t *)(s + k);
            if (col[0] != 1 || col[1] != 0 || col[3] != td || col[5] != sec[i].VirtualAddress + k) continue;   /* (objeto principal) */
            unsigned char *colVa = s + k;
            for (DWORD j = 0; j + 16 <= sz; j += 8)
                if (*(unsigned char **)(s + j) == colVa) { vt = (void **)(s + j + 8); n++; }
        }
    }
    (void)imgSize;
    return n == 1 ? vt : NULL;
}
static void fix_opencomposite_devices(unsigned char *b) {
    void **vt = oc_class_vtable(b, "XrBackend");
    void *o;
    if (vt && oc_patch_slot(&vt[1], (void *)h_ocGetDev, &o)) { memcpy(&o_ocGetDev, &o, sizeof o); logmsg("OpenComposite: controles sin parpadeo instalado"); }
    else logmsg("OpenComposite: no encontré XrBackend::GetDevice");
}

/* Earth decide el tipo de visor por el modelo del visor (propiedad 1001 del dispositivo 0), y OpenComposite no la
 * conoce: Earth recibe un texto vacío y probablemente no elige ningún esquema de controles. Se le contesta «Rift». */
typedef uint32_t (*PFN_ocStrProp)(void *self, uint32_t dev, int prop, char *val, uint32_t size, int *err);
static PFN_ocStrProp o_ocStrProp;
static uint32_t h_ocStrProp(void *self, uint32_t dev, int prop, char *val, uint32_t size, int *err) {
    uint32_t r = o_ocStrProp(self, dev, prop, val, size, err);
    if (dev == 0 && prop == 1001 && r <= 1) {
        static const char modelo[] = "Oculus Rift CV1";
        if (val && size >= sizeof modelo) memcpy(val, modelo, sizeof modelo);
        if (err) *err = (val && size >= sizeof modelo) ? 0 : 3;   /* 0 = éxito, 3 = búfer chico */
        static LONG avisado; if (InterlockedIncrement(&avisado) == 1) logmsg("OpenComposite: modelo del visor presentado como «%s»", modelo);
        return sizeof modelo;
    }
    return r;
}
static void fix_opencomposite_events(unsigned char *b) {
    void **sPoll = oc_vtable_slot(b, "CVRSystem_017::PollNextEvent");
    void **sPose = oc_vtable_slot(b, "CVRSystem_017::PollNextEventWithPose");
    void **sState = oc_vtable_slot(b, "CVRSystem_017::GetControllerState");
    if (!sPoll || !sPose || !sState) { logmsg("OpenComposite: no encontré dónde armar los eventos de botones"); return; }
    void *o;
    if (oc_patch_slot(sState, (void *)h_ocState, &o)) memcpy(&o_ocState, &o, sizeof o);
    void **sPoses = oc_vtable_slot(b, "CVRSystem_017::GetDeviceToAbsoluteTrackingPose");
    if (sPoses) memcpy(&o_ocDevPoses, sPoses, sizeof o_ocDevPoses);
    if (oc_patch_slot(sPoll, (void *)h_ocPoll, &o)) memcpy(&o_ocPoll, &o, sizeof o);
    if (oc_patch_slot(sPose, (void *)h_ocPollPose, &o)) memcpy(&o_ocPollPose, &o, sizeof o);
    logmsg("OpenComposite: eventos de botones listos para armar si hacen falta");
}

/* (diagnóstico: qué estado de los controles recibe el juego por OpenVR; solo se anotan los cambios) */
static PFN_ocState o_diagState;
static unsigned char h_diagState(void *self, uint32_t dev, void *st, uint32_t cb) {
    unsigned char r = o_diagState(self, dev, st, cb);
    static uint64_t lp[8], lt[8]; static int la[8]; static LONG n;
    if (r && dev < 8 && st && cb >= 64) {
        uint64_t pr, tc; float ax[5][2];
        memcpy(&pr, (uint8_t *)st + 8, 8); memcpy(&tc, (uint8_t *)st + 16, 8); memcpy(ax, (uint8_t *)st + 24, 40);
        int a1 = (int)(ax[1][0] * 10 + 0.5f);
        if ((pr != lp[dev] || tc != lt[dev] || a1 != la[dev]) && InterlockedIncrement(&n) < 400)
            logmsg("Controles (OpenVR) disp %u: apretados 0x%llx tocados 0x%llx · ejes %.2f,%.2f %.2f %.2f",
                   dev, (unsigned long long)pr, (unsigned long long)tc, ax[0][0], ax[0][1], ax[1][0], ax[2][0]);
        lp[dev] = pr; lt[dev] = tc; la[dev] = a1;
    }
    return r;
}
static __attribute__((unused)) void diag_opencomposite_state(unsigned char *b) {
    void **s = oc_vtable_slot(b, "CVRSystem_017::GetControllerState");
    void *o;
    if (s && oc_patch_slot(s, (void *)h_diagState, &o)) { memcpy(&o_diagState, &o, sizeof o); logmsg("Diagnóstico: anotando el estado de los controles que ve el juego"); }
}

static void fix_opencomposite_models(const char *app) {
    if (!app || !strstr(app, "Earth")) return;
    unsigned char *b = (unsigned char *)GetModuleHandleA("vrclient_x64.dll");
    if (!b) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (memcmp(sec[i].Name, ".rdata", 7)) continue;
        unsigned char *s = b + sec[i].VirtualAddress; DWORD sz = sec[i].Misc.VirtualSize;
        ocm_replace(s, sz, "Oculus Quest (Left Controller)", "Oculus Rift (Left Controller)");
        ocm_replace(s, sz, "Oculus Quest (Right Controller)", "Oculus Rift (Right Controller)");
        ocm_replace(s, sz, "Oculus Quest2", "Oculus Rift S");
    }
    fix_opencomposite_events(b);
    (void)fix_opencomposite_connected;   /* (reemplazado por fix_opencomposite_devices: arregla el parpadeo en el origen) */
    fix_opencomposite_devices(b);
    void **sStr = oc_vtable_slot(b, "CVRSystem_017::GetStringTrackedDeviceProperty"); void *o;
    if (sStr && oc_patch_slot(sStr, (void *)h_ocStrProp, &o)) memcpy(&o_ocStrProp, &o, sizeof o);
}

#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateSession(XrInstance i, const XrSessionCreateInfo *info, XrSession *session) {
    (void)i;
    const XrBaseInStructure *n = (const XrBaseInStructure *)info->next;
#ifdef _WIN32
    const XrGraphicsBindingD3D11KHR *gb = NULL;
#else
    const void *gb = NULL;   /* (en Linux, solo Vulkan) */
#endif
    const XrGraphicsBindingVulkanKHR *vb = NULL;
    while (n) {
#ifdef _WIN32
        if (n->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) gb = (const XrGraphicsBindingD3D11KHR *)n;
#endif
        if (n->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) vb = (const XrGraphicsBindingVulkanKHR *)n;
#ifdef _WIN32
        if (n->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR) {
            const XrGraphicsBindingOpenGLWin32KHR *gb2 = (const XrGraphicsBindingOpenGLWin32KHR *)n;
            if (g_session) return XR_ERROR_LIMIT_REACHED;
            if (!gb2->hGLRC || !gl_load()) { logmsg("xrCreateSession: OpenGL no disponible"); return XR_ERROR_GRAPHICS_DEVICE_INVALID; }
            Session *s = calloc(1, sizeof *s);
            s->gl = 1; s->gldc = gb2->hDC; s->glrc = gb2->hGLRC;
            GlPrev p;
            if (!gl_begin(s, &p) || !gl_load_ext()) { gl_end(&p); free(s); logmsg("xrCreateSession: no se pudo usar el contexto OpenGL del juego"); return XR_ERROR_GRAPHICS_DEVICE_INVALID; }
            gl_end(&p);
            g_session = s;
            *session = (XrSession)s;
#ifdef VRMIN_GPTK3
            g_activeSession = *session;
#endif
            logmsg("Sesión creada (OpenGL)");
            set_state(s, XR_SESSION_STATE_IDLE);
            set_state(s, XR_SESSION_STATE_READY);
            return XR_SUCCESS;
        }
#endif
        n = n->next;
    }
    if (g_session) return XR_ERROR_LIMIT_REACHED;
    if (vb && !gb) {
        Session *s = calloc(1, sizeof *s);
        if (!vb->device || !vk_session_setup(s, vb)) { vk_session_release(s); free(s); logmsg("xrCreateSession: Vulkan no disponible"); return XR_ERROR_GRAPHICS_DEVICE_INVALID; }
        g_session = s;
        *session = (XrSession)s;
#ifdef VRMIN_GPTK3
        g_activeSession = *session;
#endif
        logmsg("Sesión creada (Vulkan, familia de cola %u)", vb->queueFamilyIndex);
        set_state(s, XR_SESSION_STATE_IDLE);
        set_state(s, XR_SESSION_STATE_READY);
        return XR_SUCCESS;
    }
#ifndef _WIN32
    logmsg("xrCreateSession without Vulkan");
    return XR_ERROR_GRAPHICS_DEVICE_INVALID;
#else
    if (!gb || !gb->device) { logmsg("xrCreateSession sin D3D11 ni Vulkan"); return XR_ERROR_GRAPHICS_DEVICE_INVALID; }
    Session *s = calloc(1, sizeof *s);
    s->dev = gb->device;
    ID3D11Device_AddRef(s->dev);
    ID3D11Device_GetImmediateContext(s->dev, &s->ctx);
    g_session = s;
    *session = (XrSession)s;
#ifdef VRMIN_GPTK3
    g_activeSession = *session;
#endif
    logmsg("Sesión creada (D3D11, nivel 0x%x)", (unsigned)ID3D11Device_GetFeatureLevel(s->dev));
    set_state(s, XR_SESSION_STATE_IDLE);
    set_state(s, XR_SESSION_STATE_READY);
    return XR_SUCCESS;
#endif
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroySession(XrSession session) {
    Session *s = (Session *)session;
    if (s->vk) vk_session_release(s);
#ifdef _WIN32
    if (s->gl) {
        GlPrev p;
        if (gl_begin(s, &p)) {
            if (s->glPbo[0]) gl.DeleteBuffers(STAGES, s->glPbo);
            if (s->glFbo) gl.DeleteFramebuffers(1, &s->glFbo);
            for (int k = 0; k < STAGES; k++) if (s->glSync[k]) gl.DeleteSync(s->glSync[k]);
            gl_end(&p);
        }
    }
    for (int k = 0; k < 3; k++) if (s->staging[k]) ID3D11Texture2D_Release(s->staging[k]);
    for (int k = 0; k < STAGES; k++) for (int j = 0; j < NQ; j++) if (s->dQ[k][j]) ID3D11Texture2D_Release(s->dQ[k][j]);
#endif
    for (int j = 0; j < NQ; j++) free(s->dQc[j].px);
#ifdef _WIN32
    EnterCriticalSection(&g_gpuLock); gpu_release(); g_gpuShmGen = -1; g_gpuCtx = NULL; LeaveCriticalSection(&g_gpuLock);
    /* La copia directa, solo en la primera sesión que la usó: en juegos que abren otra sesión al cambiar de nivel
       (The Lab y sus experiencias) las texturas compartidas nuevas se veían negras en el visor. Sigue la memoria
       compartida, que funciona igual (un poco más de trabajo para la Mac). */
    if (g_gpuState > 0) { g_gpuState = -1; logmsg("Copia directa: solo en la primera sesión; la próxima sigue con la memoria compartida"); }
    if (s->ctx) ID3D11DeviceContext_Release(s->ctx);
    if (s->dev) ID3D11Device_Release(s->dev);
#endif
    if (g_session == s) g_session = NULL;
#ifdef VRMIN_GPTK3
    if (g_activeSession == (XrSession)s) g_activeSession = XR_NULL_HANDLE;
#endif
    free(s);
    logmsg("Sesión destruida");
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrBeginSession(XrSession session, const XrSessionBeginInfo *info) {
    (void)info;
    Session *s = (Session *)session;
    s->running = 1;
    set_state(s, XR_SESSION_STATE_SYNCHRONIZED);
    set_state(s, XR_SESSION_STATE_VISIBLE);
    set_state(s, XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEndSession(XrSession session) {
    Session *s = (Session *)session;
    s->running = 0;
    set_state(s, XR_SESSION_STATE_IDLE);
    set_state(s, XR_SESSION_STATE_EXITING);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrRequestExitSession(XrSession session) {
    Session *s = (Session *)session;
    set_state(s, XR_SESSION_STATE_VISIBLE);
    set_state(s, XR_SESSION_STATE_SYNCHRONIZED);
    set_state(s, XR_SESSION_STATE_STOPPING);
    return XR_SUCCESS;
}

/* --- Espacios --- */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateReferenceSpaces(XrSession s, uint32_t cap, uint32_t *count, XrReferenceSpaceType *types) {
    (void)s;
    *count = 3;
    if (cap == 0) return XR_SUCCESS;
    if (cap < 3) return XR_ERROR_SIZE_INSUFFICIENT;
    types[0] = XR_REFERENCE_SPACE_TYPE_VIEW;
    types[1] = XR_REFERENCE_SPACE_TYPE_LOCAL;
    types[2] = XR_REFERENCE_SPACE_TYPE_STAGE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateReferenceSpace(XrSession s, const XrReferenceSpaceCreateInfo *info, XrSpace *space) {
    (void)s;
    if (info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW &&
        info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL &&
        info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE) return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
    Space *sp = calloc(1, sizeof *sp);
    sp->ref = info->referenceSpaceType;
    sp->offset = info->poseInReferenceSpace;
    *space = (XrSpace)sp;
    if (sp->ref == XR_REFERENCE_SPACE_TYPE_LOCAL && !g_localSet) {
        /* LOCAL: origen a la altura de los ojos (1,6 m) sobre el centro */
        g_localOrigin = pident();
        g_localOrigin.position.y = 1.6f;
        g_localSet = 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetReferenceSpaceBoundsRect(XrSession s, XrReferenceSpaceType t, XrExtent2Df *b) {
    (void)s; (void)t;
    b->width = 0; b->height = 0;
    return XR_SPACE_BOUNDS_UNAVAILABLE;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateActionSpace(XrSession s, const XrActionSpaceCreateInfo *info, XrSpace *space) {
    (void)s;
    Space *sp = calloc(1, sizeof *sp);
    sp->isAction = 1;
    sp->action = (Action *)info->action;
    sp->subaction = info->subactionPath;
    sp->offset = info->poseInActionSpace;
    *space = (XrSpace)sp;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroySpace(XrSpace space) { free((Space *)space); return XR_SUCCESS; }

/* Qué cosa sigue un espacio: 0/1 = mano, 2 = cabeza, -1 = fijo */
static int space_tracked(const Space *sp) {
    if (!sp->isAction) return sp->ref == XR_REFERENCE_SPACE_TYPE_VIEW ? 2 : -1;
    const char *sub = path_str(sp->subaction);
    if (strstr(sub, "/user/hand/left")) return 0;
    if (strstr(sub, "/user/hand/right")) return 1;
    Action *a = sp->action;
    if (a) for (int i = 0; i < a->nall; i++) {
        if (g_session && a->all[i].profile != g_session->profile) continue;
        const char *b = path_str(a->all[i].binding);
        if (strstr(b, "/user/hand/left")) return 0;
        if (strstr(b, "/user/hand/right")) return 1;
    }
    return -1;
}

static void fill_velocity(void *next, const Track *t, const Space *sp, XrPosef baseWorld, int valid) {
    XrBaseOutStructure *n = (XrBaseOutStructure *)next;
    while (n) {
        if (n->type == XR_TYPE_SPACE_VELOCITY) {
            XrSpaceVelocity *v = (XrSpaceVelocity *)n;
            int k = space_tracked(sp);
            memset(&v->linearVelocity, 0, sizeof v->linearVelocity);
            memset(&v->angularVelocity, 0, sizeof v->angularVelocity);
            v->velocityFlags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
            if (k >= 0 && valid) {
                /* expresar la velocidad en los ejes del espacio base */
                XrQuaternionf inv = qconj(baseWorld.orientation);
                v->linearVelocity = qrot(inv, t->lin[k]);
                v->angularVelocity = qrot(inv, t->ang[k]);
            } else if (!valid) {
                v->velocityFlags = 0;
            }
        }
        n = n->next;
    }
}

static LONG g_dgLocOk, g_dgLocBad, g_dgPoseOn[3], g_dgPoseOff[3];
static LONG g_dgPoseHit, g_dgPoseMiss, g_dgPoseFix, g_dgAhead;
static double g_dgQuadMs; static LONG g_dgQuadN;   /* (tiempo pegando paneles flotantes) */
static uint32_t g_newestId;   /* (la pose del momento de cuadro más nuevo ya pedido, para vk_lag.txt = -1) */
static XrFovf g_dgLayerFov, g_dgOurFov;   /* (diagnóstico: campo de visión con que el juego dice que dibujó / el nuestro) */   /* (diagnóstico: cuadros con la pose con la que se dibujaron / sin ella) */   /* (diagnóstico de controles) */
static Track track_for_time(XrTime time);
XRAPI_ATTR XrResult XRAPI_CALL rt_xrLocateSpace(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation *loc) {
    g_inside = "xrLocateSpace";
    Track t = track_for_time(time);
    predict(&t, time);
    int v1, v2;
    XrPosef a = space_world((Space *)space, &t, &v1);
    XrPosef b = space_world((Space *)baseSpace, &t, &v2);
    loc->pose = pmul(pinv(b), a);
    if (((Space *)space)->action) { if (v1 && v2) InterlockedIncrement(&g_dgLocOk); else InterlockedIncrement(&g_dgLocBad); }
    if (v1 && v2)
        loc->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
                             XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    else
        loc->locationFlags = 0;
    if (!v1 || !v2) loc->pose = pident();
    fill_velocity(loc->next, &t, (Space *)space, b, v1 && v2);
    return XR_SUCCESS;
}

/* OpenXR 1.1: varias ubicaciones de una vez (Unity la pide si existe) */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrLocateSpaces(XrSession session, const XrSpacesLocateInfo *info, XrSpaceLocations *out) {
    (void)session;
    g_inside = "xrLocateSpaces";
    if (!info || !out || out->locationCount < info->spaceCount) return XR_ERROR_VALIDATION_FAILURE;
    XrSpaceVelocities *vels = NULL;
    for (XrBaseOutStructure *n = (XrBaseOutStructure *)out->next; n; n = n->next)
        if (n->type == XR_TYPE_SPACE_VELOCITIES) vels = (XrSpaceVelocities *)n;
    for (uint32_t i = 0; i < info->spaceCount; i++) {
        XrSpaceVelocity v = { XR_TYPE_SPACE_VELOCITY };
        XrSpaceLocation l = { XR_TYPE_SPACE_LOCATION };
        l.next = vels ? &v : NULL;
        rt_xrLocateSpace(info->spaces[i], info->baseSpace, info->time, &l);
        out->locations[i].locationFlags = l.locationFlags;
        out->locations[i].pose = l.pose;
        if (vels && i < vels->velocityCount) {
            vels->velocities[i].velocityFlags = v.velocityFlags;
            vels->velocities[i].linearVelocity = v.linearVelocity;
            vels->velocities[i].angularVelocity = v.angularVelocity;
        }
    }
    return XR_SUCCESS;
}

/* --- Vistas --- */
#define POSE_HIST 16
static struct { XrTime time; uint32_t id; } g_poseHist[POSE_HIST];
static int g_poseHistIdx;
static Track g_poseTrack[POSE_HIST];
/* La pose de un momento dado: la primera vez que alguien la pide (vistas o ubicación de la cabeza/controles) se
 * guarda, y las demás veces para ese mismo momento se devuelve la misma. Así el juego dibuja con la misma pose que
 * después se le informa a la Mac para corregir la imagen; si no, al mover la cabeza la imagen temblaba (DOOM VFR
 * pide la cabeza y las vistas en momentos distintos del cuadro). */
static volatile XrTime g_frameTimes[4];   /* los últimos momentos de cuadro que dio xrWaitFrame */
static Track track_for_time(XrTime time) {
    Track t;
    EnterCriticalSection(&g_lock);
    int esCuadro = 0;
    for (int q = 0; q < 4; q++) if (g_frameTimes[q] == time) esCuadro = 1;
    if (!esCuadro) { t = g_track; LeaveCriticalSection(&g_lock); return t; }   /* (otro momento: la pose de ahora) */
    int ya = -1;
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == time) { ya = hh; break; }
    if (ya >= 0) t = g_poseTrack[ya];
    else {
        t = g_track;
        g_poseHist[g_poseHistIdx].time = time;
        g_poseHist[g_poseHistIdx].id = t.id;
        g_poseTrack[g_poseHistIdx] = t;
        g_poseHistIdx = (g_poseHistIdx + 1) % POSE_HIST;
    }
    LeaveCriticalSection(&g_lock);
    return t;
}

#ifdef _WIN32
#ifdef VRMIN_GPTK3
static void gptk_reap_ready(void);
#endif
#endif
XRAPI_ATTR XrResult XRAPI_CALL rt_xrLocateViews(XrSession s, const XrViewLocateInfo *info, XrViewState *state, uint32_t cap, uint32_t *count, XrView *views) {
    g_inside = "xrLocateViews";
#ifdef _WIN32
#ifdef VRMIN_GPTK3
    gptk_reap_ready();
#endif
#endif
    (void)s;
    *count = 2;
    if (cap == 0) return XR_SUCCESS;
    if (cap < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    Track t = track_for_time(info->displayTime);
    predict(&t, info->displayTime);
    int vb;
    XrPosef base = space_world((Space *)info->space, &t, &vb);
    XrPosef binv = pinv(base);
    for (int e = 0; e < 2; e++) {
        if (t.valid) {
            views[e].pose = pmul(binv, t.eye[e]);
            views[e].fov = t.fov[e];
            if (g_fovK < 0.999f) {   /* campo de visión recortado: el juego dibuja menos (la Mac completa el borde en negro) */
                const float k = g_fovK;
                views[e].fov.angleLeft = atanf(tanf(t.fov[e].angleLeft) * k); views[e].fov.angleRight = atanf(tanf(t.fov[e].angleRight) * k);
                views[e].fov.angleUp = atanf(tanf(t.fov[e].angleUp) * k); views[e].fov.angleDown = atanf(tanf(t.fov[e].angleDown) * k);
            }
        } else {
            views[e].pose = pident();
            views[e].pose.position.x = e ? 0.032f : -0.032f;
            XrFovf f = { -0.8f, 0.8f, 0.8f, -0.8f };
            f.angleLeft = -0.8f; f.angleRight = 0.8f; f.angleUp = 0.8f; f.angleDown = -0.8f;
            views[e].fov = f;
        }
    }
    state->viewStateFlags = t.valid ? (XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
                                       XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT) : 0;
    return XR_SUCCESS;
}

/* --- Swapchains --- */
#ifdef _WIN32
static const int64_t g_formats[] = {
    DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
    DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM,
    DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
};
#define N_FMT (sizeof g_formats / sizeof g_formats[0])
#endif
static const int64_t g_vkFormats[] = {
    VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT_S8_UINT,   /* (sin D24S8: Metal no lo tiene) */
};
#define N_VKFMT (sizeof g_vkFormats / sizeof g_vkFormats[0])
/* Formato de Vulkan → el equivalente "typeless" de DXGI (así el resto del código no cambia) */
static DXGI_FORMAT typeless_of_vk(int64_t f, int *isDepth) {
    *isDepth = 0;
    switch (f) {
    case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case VK_FORMAT_D32_SFLOAT: *isDepth = 1; return DXGI_FORMAT_R32_TYPELESS;
    case VK_FORMAT_D16_UNORM: *isDepth = 1; return DXGI_FORMAT_R16_TYPELESS;
    case VK_FORMAT_D32_SFLOAT_S8_UINT: *isDepth = 2; return DXGI_FORMAT_R32G8X24_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

#ifdef _WIN32
static DXGI_FORMAT typeless_of(int64_t f, int *isDepth) {
    *isDepth = 0;
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT: *isDepth = 1; return DXGI_FORMAT_R32_TYPELESS;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: *isDepth = 1; return DXGI_FORMAT_R24G8_TYPELESS;
    case DXGI_FORMAT_D16_UNORM: *isDepth = 1; return DXGI_FORMAT_R16_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: *isDepth = 1; return DXGI_FORMAT_R32G8X24_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateSwapchainFormats(XrSession s, uint32_t cap, uint32_t *count, int64_t *formats) {
#ifndef _WIN32
    (void)s;   /* (en Linux, siempre Vulkan) */
#else
    if (((Session *)s)->gl) {
        *count = (uint32_t)N_GLFMT;
        if (cap == 0) return XR_SUCCESS;
        if (cap < N_GLFMT) return XR_ERROR_SIZE_INSUFFICIENT;
        for (uint32_t i = 0; i < N_GLFMT; i++) formats[i] = g_glFormats[i];
        return XR_SUCCESS;
    }
    if (((Session *)s)->vk) {
#endif
        *count = (uint32_t)N_VKFMT;
        if (cap == 0) return XR_SUCCESS;
        if (cap < N_VKFMT) return XR_ERROR_SIZE_INSUFFICIENT;
        for (uint32_t i = 0; i < N_VKFMT; i++) formats[i] = g_vkFormats[i];
        return XR_SUCCESS;
#ifdef _WIN32
    }
    *count = (uint32_t)N_FMT;
    if (cap == 0) return XR_SUCCESS;
    if (cap < N_FMT) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < N_FMT; i++) formats[i] = g_formats[i];
    return XR_SUCCESS;
#endif
}

static XrResult vk_create_swapchain(Session *s, const XrSwapchainCreateInfo *ci, XrSwapchain *out) {
    int isDepth;
    DXGI_FORMAT tl = typeless_of_vk(ci->format, &isDepth);
    if (tl == DXGI_FORMAT_UNKNOWN) { logmsg("Formato de swapchain Vulkan no soportado: %lld", (long long)ci->format); return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED; }
    Swapchain *sc = calloc(1, sizeof *sc);
    sc->format = ci->format; sc->dxgi = tl;
    sc->w = ci->width; sc->h = ci->height;
    sc->arraySize = ci->arraySize ? ci->arraySize : 1;
    sc->mips = ci->mipCount ? ci->mipCount : 1;
    sc->count = 3;
    VkImageCreateInfo ic = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT) ic.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = (VkFormat)ci->format;
    ic.extent.width = ci->width; ic.extent.height = ci->height; ic.extent.depth = 1;
    ic.mipLevels = sc->mips; ic.arrayLayers = sc->arraySize;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               (isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) ic.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    ic.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ic.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageAspectFlags aspect = !isDepth ? VK_IMAGE_ASPECT_COLOR_BIT
                              : (isDepth == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageLayout layout = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    for (uint32_t k = 0; k < sc->count; k++) {
        VkMemoryRequirements mr;
        VkMemoryAllocateInfo ma = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        int ok = vk.CreateImage(s->vkDev, &ic, NULL, &sc->vimg[k]) == VK_SUCCESS;
        if (ok) {
            vk.GetImageMemoryRequirements(s->vkDev, sc->vimg[k], &mr);
            int mt = vk_memtype(s, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            ma.allocationSize = mr.size; ma.memoryTypeIndex = (uint32_t)mt;
            ok = mt >= 0 && vk.AllocateMemory(s->vkDev, &ma, NULL, &sc->vmem[k]) == VK_SUCCESS
                 && vk.BindImageMemory(s->vkDev, sc->vimg[k], sc->vmem[k], 0) == VK_SUCCESS
                 && vk_initial_layout(s, sc->vimg[k], aspect, layout, sc->mips, sc->arraySize);
        }
        if (!ok) {
            logmsg("Vulkan: no se pudo crear la imagen %ux%u formato %lld capas %u", ci->width, ci->height, (long long)ci->format, sc->arraySize);
            for (uint32_t j = 0; j <= k; j++) {
                if (sc->vimg[j]) vk.DestroyImage(s->vkDev, sc->vimg[j], NULL);
                if (sc->vmem[j]) vk.FreeMemory(s->vkDev, sc->vmem[j], NULL);
            }
            free(sc);
            return XR_ERROR_RUNTIME_FAILURE;
        }
    }
    logmsg("Swapchain Vulkan %ux%u formato %lld capas %u%s", ci->width, ci->height, (long long)ci->format, sc->arraySize, isDepth ? " (profundidad)" : "");
    *out = (XrSwapchain)sc;
    return XR_SUCCESS;
}

#ifdef VRMIN_GPTK3
/* Lista local de nombres de app (uno por línea, fuera del repositorio) que reciben un swapchain por ojo. */
static int app_in_list(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[160];
    int hit = 0;
    while (!hit && fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (n && strcmp(line, g_appName) == 0) hit = 1;
    }
    fclose(f);
    return hit;
}
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateSwapchain(XrSession session, const XrSwapchainCreateInfo *ci, XrSwapchain *out) {
    Session *s = (Session *)session;
    if (s->vk) return vk_create_swapchain(s, ci, out);
#ifndef _WIN32
    return XR_ERROR_GRAPHICS_DEVICE_INVALID;
#else
    if (s->gl) return gl_create_swapchain(s, ci, out);
#ifdef VRMIN_GPTK3
    /* VRmin: en D3DMetal el render estéreo instanciado sobre texturas array dibuja los dos ojos
     * en la capa 0 y deja la 1 sin tocar (verificado con volcados). En DXMT el array funciona.
     * No todos los juegos usan esa ruta: unos renderizan multipaso por capa y el array les va bien
     * (rechazarles rompe el nivel). Por eso el rechazo es por comportamiento detectado, no universal:
     * en readback se marca en array_broken_apps.txt a la app cuya capa 1 sale gris con la 0 viva,
     * y solo a esa se le rechaza arraySize>1 en los arranques siguientes (fallback: un swapchain por ojo). */
    if (ci->arraySize > 1) {
        static int d3dm3 = -1;
        static char brokenList[2048];
        if (d3dm3 < 0) {
            const char *b = getenv("VRMIN_BACKEND");
            d3dm3 = (b && strcmp(b, "d3dmetal") == 0);
            FILE *bf = fopen("C:\\questvrbridge\\array_broken_apps.txt", "r");
            if (bf) { size_t nr = fread(brokenList, 1, sizeof(brokenList) - 1, bf); brokenList[nr] = 0; fclose(bf); }
        }
        if (d3dm3 && g_appName[0]) {
            const char *p = brokenList;
            while (*p) {
                const char *eol = strchr(p, '\n');
                size_t len = eol ? (size_t)(eol - p) : strlen(p);
                while (len && (p[len - 1] == '\r' || p[len - 1] == ' ')) len--;
                if (len == strlen(g_appName) && strncmp(p, g_appName, len) == 0) {
                    logmsg("OpenXR (D3DMetal): swapchain arraySize=%u rechazado para %s (capa 1 sin renderizar detectada antes); la app usa un swapchain por ojo", ci->arraySize, g_appName);
                    return XR_ERROR_FEATURE_UNSUPPORTED;
                }
                if (!eol) break;
                p = eol + 1;
            }
        }
    }
#endif
    int isDepth;
    DXGI_FORMAT tl = typeless_of(ci->format, &isDepth);
    if (tl == DXGI_FORMAT_UNKNOWN) { logmsg("Formato de swapchain no soportado: %lld", (long long)ci->format); return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED; }
#ifdef VRMIN_GPTK3
    if (ci->arraySize > 1 && app_in_list("C:\\questvrbridge\\array_off_apps.txt")) {
        logmsg("Swapchain arraySize=%u rechazado para %s: la app usa un swapchain por ojo", ci->arraySize, g_appName);
        return XR_ERROR_FEATURE_UNSUPPORTED;
    }
#endif
    Swapchain *sc = calloc(1, sizeof *sc);
    sc->format = ci->format; sc->dxgi = tl;
    sc->w = ci->width; sc->h = ci->height;
    sc->arraySize = ci->arraySize ? ci->arraySize : 1;
    sc->mips = ci->mipCount ? ci->mipCount : 1;
    sc->count = 3;
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = ci->width; d.Height = ci->height;
    d.MipLevels = sc->mips; d.ArraySize = sc->arraySize;
    /* VRmin: en D3DMetal las texturas array sin tipo dejan la capa 1 en gris al renderizar
     * (verificado con volcados: las tres rutas de lectura coinciden, la capa 1 ya es gris en GPU).
     * Con el formato tipado que pide el juego la capa 1 debería salir en color.
     * Solo para arraySize>1: el resto de rutas queda como estaba. */
#ifdef VRMIN_GPTK3
    d.Format = sc->arraySize > 1 ? (DXGI_FORMAT)ci->format : tl;
#else
    d.Format = tl;
#endif
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (isDepth) d.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
    else d.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) d.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    for (uint32_t k = 0; k < sc->count; k++) {
        HRESULT hr = ID3D11Device_CreateTexture2D(s->dev, &d, NULL, &sc->img[k]);
        if (FAILED(hr)) {
            logmsg("CreateTexture2D falló (0x%08lx) %ux%u fmt %lld array %u", (unsigned long)hr, ci->width, ci->height, (long long)ci->format, sc->arraySize);
            for (uint32_t j = 0; j < k; j++) ID3D11Texture2D_Release(sc->img[j]);
            free(sc);
            return XR_ERROR_RUNTIME_FAILURE;
        }
    }
    sc->next = 0; sc->released = 0;
    logmsg("Swapchain %ux%u formato %lld capas %u%s", ci->width, ci->height, (long long)ci->format, sc->arraySize, isDepth ? " (profundidad)" : "");
    *out = (XrSwapchain)sc;
    return XR_SUCCESS;
#endif
}

#ifdef _WIN32
static XrCompositionLayerProjectionView g_lastViews[2];   /* (los ojos del último cuadro con imagen 3D: ver d3d_black_frame) */
static int g_haveLastViews;
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroySwapchain(XrSwapchain h) {
    Swapchain *sc = (Swapchain *)h;
#ifdef _WIN32
    if (g_lastViews[0].subImage.swapchain == h || g_lastViews[1].subImage.swapchain == h) g_haveLastViews = 0;
    if (sc->src) ID3D11Texture2D_Release(sc->src);
    for (uint32_t k = 0; k < sc->count; k++) if (sc->img[k]) ID3D11Texture2D_Release(sc->img[k]);
    if (sc->isGl && g_session && g_session->gl) {
        GlPrev p;
        if (gl_begin(g_session, &p)) { gl.DeleteTextures((GLsizei)sc->count, sc->gltex); gl_end(&p); }
    }
#endif
    if (g_session && g_session->vk) {
        vk.QueueWaitIdle(g_session->vkQueue);
        for (uint32_t k = 0; k < sc->count; k++) {
            if (sc->vimg[k]) vk.DestroyImage(g_session->vkDev, sc->vimg[k], NULL);
            if (sc->vmem[k]) vk.FreeMemory(g_session->vkDev, sc->vmem[k], NULL);
        }
    }
    free(sc);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateSwapchainImages(XrSwapchain h, uint32_t cap, uint32_t *count, XrSwapchainImageBaseHeader *images) {
    Swapchain *sc = (Swapchain *)h;
    *count = sc->count;
    if (cap == 0) return XR_SUCCESS;
    if (cap < sc->count) return XR_ERROR_SIZE_INSUFFICIENT;
#ifdef _WIN32
    if (sc->isGl) {
        XrSwapchainImageOpenGLKHR *gi = (XrSwapchainImageOpenGLKHR *)images;
        for (uint32_t k = 0; k < sc->count; k++) gi[k].image = sc->gltex[k];
        return XR_SUCCESS;
    }
#endif
    if (sc->vimg[0]) {
        XrSwapchainImageVulkanKHR *vi = (XrSwapchainImageVulkanKHR *)images;
        for (uint32_t k = 0; k < sc->count; k++) vi[k].image = sc->vimg[k];
        return XR_SUCCESS;
    }
#ifdef _WIN32
    XrSwapchainImageD3D11KHR *im = (XrSwapchainImageD3D11KHR *)images;
    for (uint32_t k = 0; k < sc->count; k++) im[k].texture = sc->img[k];
#endif
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrAcquireSwapchainImage(XrSwapchain h, const XrSwapchainImageAcquireInfo *i, uint32_t *index) {
    g_inside = "xrAcquireSwapchainImage";
    (void)i;
    Swapchain *sc = (Swapchain *)h;
    *index = sc->next;
    sc->next = (sc->next + 1) % sc->count;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrWaitSwapchainImage(XrSwapchain h, const XrSwapchainImageWaitInfo *i) { (void)h; (void)i; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL rt_xrReleaseSwapchainImage(XrSwapchain h, const XrSwapchainImageReleaseInfo *i) {
    (void)i;
    Swapchain *sc = (Swapchain *)h;
    sc->released = (sc->next + sc->count - 1) % sc->count;
    sc->gen++;
    return XR_SUCCESS;
}

/* --- Frames --- */
static int64_t g_nextFrame;

/* Copia directa: ¿terminó la GPU alguna copia pendiente? Entonces se le avisa a la Mac ya (no en el próximo cuadro) */
#ifdef _WIN32
static void gpu_poll(void) {
    if (g_gpuState != 2 || !g_gpuCtx) return;
    if (!TryEnterCriticalSection(&g_gpuLock)) return;   /* (xrEndFrame está trabajando: se revisa en un momento) */
    if (g_gpuState == 2 && g_gpuCtx)
        for (int i = 0; i < SHM_SLOTS; i++) gpu_done(g_gpuCtx, i);
    LeaveCriticalSection(&g_gpuLock);
}
#else
static void gpu_poll(void) {}   /* (la copia directa es de D3D11) */
#endif

static void vk_flush_deferred(void);
XRAPI_ATTR XrResult XRAPI_CALL rt_xrWaitFrame(XrSession session, const XrFrameWaitInfo *i, XrFrameState *st) {
    g_inside = "xrWaitFrame";
    vk_flush_deferred();   /* (Vulkan: la copia del cuadro anterior, ahora que el juego ya mandó su dibujo) */
#ifdef _WIN32
#ifdef VRMIN_GPTK3
    gptk_reap_ready();
#endif
#endif
    (void)i;
    Session *s = (Session *)session;
    int64_t period = 1000000000LL / g_fps;
    int64_t now = now_ns();
    if (g_nextFrame == 0 || g_nextFrame < now - period) g_nextFrame = now;
    else g_nextFrame += period;
    while (now_ns() < g_nextFrame - 1500000) { gpu_poll(); Sleep(1); }
    while (now_ns() < g_nextFrame) { gpu_poll(); /* espera activa breve */ }
#ifdef _WIN32
#ifdef VRMIN_GPTK3
    gptk_reap_ready();
#endif
#endif
    { int64_t e = now_ns(); g_sumWait += (e - now) / 1e6; g_nWait++; g_waitEnd = e; }
    st->predictedDisplayTime = g_nextFrame + period;
    { static int q; g_frameTimes[q] = st->predictedDisplayTime; q = (q + 1) % 4; }
    st->predictedDisplayPeriod = period;
    st->shouldRender = (s->state == XR_SESSION_STATE_VISIBLE || s->state == XR_SESSION_STATE_FOCUSED) ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrBeginFrame(XrSession s, const XrFrameBeginInfo *i) {
    g_inside = "xrBeginFrame"; (void)s; (void)i;
#ifdef _WIN32
#ifdef VRMIN_GPTK3
    gptk_reap_ready();
#endif
#endif
    return XR_SUCCESS; }


#ifdef _WIN32
static int d3d_quads_copy(Session *s, int k, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq);
static uint32_t d3d_quads_write(Session *s, int k, uint8_t *dst, size_t room, size_t *used);
#endif
static void quad_eyes(Session *s, int k, int qn, const XrCompositionLayerProjection *pl, uint32_t id);

#ifdef _WIN32
/* La imagen que hay que leer de una swapchain (D3D11): la última entregada, o la textura del juego si OpenComposite de
 * VRmin no la copió (vrmin_image_source). Ajusta sub y el recorte. */
static ID3D11Resource *sc_image(Swapchain *sc, UINT *sub, D3D11_BOX *box) {
    if (sc->src && sc->srcIdx == sc->released) {
        *sub = sc->srcSub;
        box->left += sc->srcX; box->right += sc->srcX;
        box->top += sc->srcY; box->bottom += sc->srcY;
        return (ID3D11Resource *)sc->src;
    }
    return (ID3D11Resource *)sc->img[sc->released];
}

/* Para OpenComposite de VRmin (mac/opencomposite): la imagen recién pedida de esta swapchain no se copia; se lee directo
 * de la textura del juego (texture, su subrecurso y el recorte x, y, w, h) al cerrar el cuadro. Devuelve 1 si se puede
 * (si no, OpenComposite la copia como siempre). Con texture NULL, se vuelve a usar la imagen de la swapchain. */
#ifdef VRMIN_GPTK3
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t eye;
    uint64_t ptr;
    uint32_t sub, x, y, w, h, flip;
    uint64_t displayTime;
    uint32_t poseId;
    float q[4];                 /* head orientation of the frame (x, y, z, w) */
} VrminSourcePacket;
typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint32_t mask;              /* bit e: p[e] is valid (both eyes of a frame go out in one write) */
    uint32_t fovk_milli;        /* 1000 = full FOV; from the GUI "Field of view" setting */
    VrminSourcePacket p[2];
} VrminSourceFile;
#pragma pack(pop)

static uint32_t g_source_seq = 0;
static int g_source_mode = -1;
static uint32_t g_src_pid = 0;   /* pose id the game rendered this eye with (set by the caller) */
static float g_src_q[4] = { 0, 0, 0, 1 };
static uint32_t pose_track_for_layer(const XrCompositionLayerProjection *pl, XrTime displayTime, Track *out) {
    /* Same stamp rule as the shared-memory readback: the exact displayTime hit wins, otherwise the
       latest pose. No orientation matching: picking an older entry by orientation makes the stamp
       lag the rendered pose by a varying amount, which the headset reprojects as judder. */
    uint32_t id = g_track.id;
    int hit = -1;
    EnterCriticalSection(&g_lock);
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { hit = hh; break; }
    if (hit >= 0) { id = g_poseHist[hit].id; *out = g_poseTrack[hit]; }
    else *out = g_track;
    LeaveCriticalSection(&g_lock);
    return id;
}

static VrminSourcePacket g_src_pend[2];
static uint32_t g_src_mask = 0;
/* VRMIN_SOURCE (set by the app per game): oc = OpenComposite games (images taken from the submitted swapchain copies,
   upright: flip 0, the direct image source is off); xr = OpenXR games (layers as submitted, flipped on the Mac: flip 1).
   Unset: both paths as before. One source per frame; mixing them alternates two different textures. */
static int vrmin_source_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *s = getenv("VRMIN_SOURCE");
        mode = (s && strcmp(s, "oc") == 0) ? 1 : (s && strcmp(s, "xr") == 0) ? 2 : 0;
    }
    return mode;
}

/* Direct apply in the interposer (same process, Mach-O dylib): one locked batch call at freeze
   time replaces the vrmin_source.bin file poll. The address comes from vrmin_direct.txt, which
   the interposer publishes at load; missing file means the file packet path below is used. */
static void vrmin_send_source(int eye_override, void *texture, uint32_t sub, uint32_t x, uint32_t y, uint32_t w, uint32_t hh, int flip) {
    if (g_source_mode < 0) {
        const char *b = getenv("VRMIN_BACKEND");
        g_source_mode = (b && strcmp(b, "d3dmetal") == 0) ? 1 : 0;
    }
    if (!g_source_mode || !texture) return;
    uint32_t eye = eye_override >= 0 ? (uint32_t)eye_override : ((sub == 0 || sub == 1) ? sub : (x > 0 ? 1u : 0u));
    VrminSourcePacket *p = &g_src_pend[eye & 1];
    p->magic = 0x564D5256u;
    p->eye = eye & 1;
    p->ptr = (uint64_t)(uintptr_t)texture;
    p->sub = sub; p->x = x; p->y = y; p->w = w; p->h = hh; p->flip = flip ? 1 : 0; p->poseId = g_src_pid;
    memcpy(p->q, g_src_q, sizeof p->q);
    p->displayTime = (uint64_t)timeGetTime();
    g_src_mask |= 1u << (eye & 1);
}

static uint32_t vrmin_fovk_milli(void) {
    float k = g_fovK;
    if (!(k >= 0.5f && k <= 1.0f)) k = 1.0f;
    return (uint32_t)(k * 1000.0f + 0.5f);
}

static void vrmin_source_commit(void) {
    if (!g_src_mask) return;
    VrminSourceFile f;
    memset(&f, 0, sizeof f);
    f.magic = 0x564D5257u;
    f.seq = ++g_source_seq;
    f.mask = g_src_mask;
    f.fovk_milli = vrmin_fovk_milli();
    memcpy(f.p, g_src_pend, sizeof f.p);
    g_src_mask = 0;
    FILE *fp = fopen("C:\\questvrbridge\\vrmin_source.bin", "wb");
    if (!fp) return;
    fwrite(&f, sizeof f, 1, fp);
    fclose(fp);
}
#endif

__declspec(dllexport) int __cdecl vrmin_image_source(XrSwapchain h, void *texture, uint32_t sub, uint32_t x, uint32_t y, uint32_t w, uint32_t hh) {
    Swapchain *sc = (Swapchain *)h;
    if (!sc || !sc->img[0] || !sc->count) return 0;   /* (solo D3D11) */
    if (sc->src) { ID3D11Texture2D_Release(sc->src); sc->src = NULL; }
#ifdef VRMIN_GPTK3
    if (vrmin_source_mode() == 0) {
        vrmin_send_source(-1, texture, sub, x, y, w, hh, 1);
        vrmin_source_commit();
    }
    /* Direct image source is validated below and falls back to OpenComposite's swapchain copy
       whenever the texture/rect is not usable, so the same path works for all OpenComposite games. */
#endif
    if (!texture) return 1;
    ID3D11Texture2D *t = (ID3D11Texture2D *)texture;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    int dep = 0;
    DXGI_FORMAT tl = typeless_of(d.Format, &dep);
    if (tl == DXGI_FORMAT_UNKNOWN) tl = d.Format;
    if (tl != sc->dxgi || d.SampleDesc.Count != 1 || sub >= d.MipLevels * d.ArraySize
        || w < sc->w || hh < sc->h || x + w > d.Width || y + hh > d.Height) return 0;
    ID3D11Texture2D_AddRef(t);
    sc->src = t; sc->srcSub = sub; sc->srcX = x; sc->srcY = y;
    sc->srcIdx = (sc->next + sc->count - 1) % sc->count;   /* (la imagen recién pedida) */
    return 1;
}
#endif

/* Para OpenComposite de VRmin: una línea en el registro de VRmin (sus estadísticas) */
__declspec(dllexport) void __cdecl vrmin_log(const char *msg) {
    if (msg) logmsg("%s", msg);
}

#ifdef _WIN32

/* Copia los dos ojos (en la GPU) lado a lado en dst. 0 = algo no coincide (se descarta el cuadro) */
static int copy_eyes(Session *s, const XrCompositionLayerProjection *pl, ID3D11Texture2D *dst, uint32_t ew, uint32_t eh, DXGI_FORMAT fmt) {
    for (int e = 0; e < 2; e++) {
        const XrSwapchainSubImage *si = &pl->views[e].subImage;
        Swapchain *sc = (Swapchain *)si->swapchain;
        if (!sc || sc->dxgi != fmt) { InterlockedIncrement(&g_skipFmt); return 0; }
        UINT sub = si->imageArrayIndex * sc->mips; /* mip 0 de la capa */
        int x = si->imageRect.offset.x, y = si->imageRect.offset.y;
        int w = si->imageRect.extent.width, h = si->imageRect.extent.height;
        if (w < 0) { x += w; w = -w; }
        if (h < 0) { y += h; h = -h; }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (w > (int)ew) w = (int)ew;
        if (h > (int)eh) h = (int)eh;
        D3D11_BOX box;
        box.left = (UINT)x; box.top = (UINT)y;
        box.right = box.left + (UINT)w; box.bottom = box.top + (UINT)h;
        box.front = 0; box.back = 1;
        if (box.right > sc->w) box.right = sc->w;
        if (box.bottom > sc->h) box.bottom = sc->h;
        if (box.right <= box.left || box.bottom <= box.top) { InterlockedIncrement(&g_skipFmt); return 0; }
        ID3D11Resource *from = sc_image(sc, &sub, &box);
        ID3D11DeviceContext_CopySubresourceRegion(s->ctx, (ID3D11Resource *)dst, 0, e * ew, 0, 0, from, sub, &box);
    }
    return 1;
}

#ifdef VRMIN_GPTK3
/* GPTK 3: freeze the eyes into our own staging ring and apply them to the interposer asynchronously.
   The D3D11 copy and its event query stay on the game thread, but xrEndFrame no longer waits for the GPU:
   the query is polled without blocking when the runtime is called again for the next frame (WaitFrame/
   BeginFrame/LocateViews/EndFrame). The image and its pose are stored together in the slot and handed to
   the interposer only after the GPU copy finished, so the frame/pose pairing is unchanged. */
typedef void (__attribute__((ms_abi)) *gptk_direct_fn)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int, uint32_t, const float *,
        void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int, uint32_t, const float *, uint64_t, uint32_t);
typedef void (__attribute__((ms_abi)) *gptk_wait_fn)(void);
static gptk_direct_fn g_gptkDirectFn;
static gptk_wait_fn g_gptkWaitFn;
static int g_gptkDirectTried;
static ID3D11Device *g_gptkDev;
static ID3D11Texture2D *g_gptkStage[3];
static ID3D11Query *g_gptkQ[3];
static int g_gptkStageW, g_gptkStageH;
static DXGI_FORMAT g_gptkStageFmt = DXGI_FORMAT_UNKNOWN;
typedef struct {
    int pending;
    ID3D11DeviceContext *ctx;
    ID3D11Texture2D *stage;
    uint32_t x[2], y[2], w[2], h[2], pid[2];
    uint32_t ew, eh;
    uint64_t displayTime;
    uint32_t fovk;
    int flip;
    float qrot[4];
} GptkPending;
static GptkPending g_gptkPend[3];
static int g_gptkHead, g_gptkCount;
static DWORD g_gptkThread;

static void gptk_load_direct(void) {
    if (g_gptkDirectTried) return;
    g_gptkDirectTried = 1;
#ifdef _WIN64
    HANDLE hf = CreateFileA("C:\\questvrbridge\\vrmin_direct.txt", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        char abuf[128] = { 0 }; DWORD rd = 0;
        if (ReadFile(hf, abuf, sizeof(abuf) - 1, &rd, NULL) && rd) {
            g_gptkDirectFn = (gptk_direct_fn)(void *)(uintptr_t)strtoull(abuf, NULL, 16);
            const char *nl = strchr(abuf, '\n');
            if (nl) g_gptkWaitFn = (gptk_wait_fn)(void *)(uintptr_t)strtoull(nl + 1, NULL, 16);
        }
        CloseHandle(hf);
    }
#endif
}

static void gptk_free_slot(int idx) {
    GptkPending *p = &g_gptkPend[idx];
    p->pending = 0;
    if (g_gptkCount > 0) g_gptkCount--;
    g_gptkHead = (g_gptkHead + 1) % 3;
}

static void gptk_apply_slot(int idx) {
    GptkPending *p = &g_gptkPend[idx];
    if (g_gptkDirectFn && p->stage) {
        g_gptkDirectFn(p->stage, 0, p->x[0], p->y[0], p->w[0], p->h[0], p->flip, p->pid[0], p->qrot,
                       p->stage, 0, p->x[1], p->y[1], p->w[1], p->h[1], p->flip, p->pid[1], p->qrot,
                       p->displayTime, p->fovk);
    }
    gptk_free_slot(idx);
}

static void gptk_reap_ready(void) {
    if (g_gptkCount <= 0) return;
    DWORD th = GetCurrentThreadId();
    if (g_gptkThread && th != g_gptkThread) return;
    while (g_gptkCount > 0) {
        int idx = g_gptkHead;
        GptkPending *p = &g_gptkPend[idx];
        if (!p->pending) { gptk_free_slot(idx); continue; }
        ID3D11Query *q = g_gptkQ[idx];
        if (q && p->ctx) {
            BOOL done = FALSE;
            HRESULT hr = ID3D11DeviceContext_GetData(p->ctx, (ID3D11Asynchronous *)q, &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (hr == S_OK && done) { gptk_apply_slot(idx); continue; }
            break;
        }
        /* No event query: at least one runtime call elapsed after Flush. */
        gptk_apply_slot(idx);
    }
}

/* Wait for the oldest pending copy only. A query that is not consumed yet must never be reused:
   reusing an unfinished event query leaves it permanently uncompleted in D3DMetal. */
static void gptk_wait_head(void) {
    if (g_gptkCount <= 0) return;
    int idx = g_gptkHead;
    GptkPending *p = &g_gptkPend[idx];
    if (!p->pending) { gptk_free_slot(idx); return; }
    ID3D11Query *q = g_gptkQ[idx];
    if (!q || !p->ctx) { gptk_apply_slot(idx); return; }
    for (;;) {
        BOOL done = FALSE;
        HRESULT hr = ID3D11DeviceContext_GetData(p->ctx, (ID3D11Asynchronous *)q, &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_OK && done) { gptk_apply_slot(idx); return; }
        Sleep(1);
    }
}

static void gptk_drain_pending(void) {
    if (g_gptkCount <= 0) return;
    g_gptkThread = GetCurrentThreadId();
    while (g_gptkCount > 0) {
        gptk_reap_ready();
        if (g_gptkCount > 0) gptk_wait_head();
    }
}

static int gptk_ensure_stages(Session *s, int ew, int eh, DXGI_FORMAT fmt) {
    if (g_gptkDev != s->dev) {
        gptk_drain_pending();
        for (int k = 0; k < 3; k++) {
            if (g_gptkQ[k]) { ID3D11Query_Release(g_gptkQ[k]); g_gptkQ[k] = NULL; }
            if (g_gptkStage[k]) { ID3D11Texture2D_Release(g_gptkStage[k]); g_gptkStage[k] = NULL; }
        }
        g_gptkDev = s->dev;
        g_gptkStageW = 0; g_gptkStageH = 0; g_gptkStageFmt = DXGI_FORMAT_UNKNOWN;
        g_gptkHead = 0; g_gptkCount = 0; g_gptkThread = 0;
    }
    if (!g_gptkStage[0] || g_gptkStageW != ew || g_gptkStageH != eh || g_gptkStageFmt != fmt) {
        gptk_drain_pending();
        for (int k = 0; k < 3; k++) { if (g_gptkStage[k]) { ID3D11Texture2D_Release(g_gptkStage[k]); g_gptkStage[k] = NULL; } }
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = ew * 2; d.Height = eh; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = fmt; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        for (int k = 0; k < 3; k++)
            ID3D11Device_CreateTexture2D(s->dev, &d, NULL, &g_gptkStage[k]);
        g_gptkStageW = ew; g_gptkStageH = eh; g_gptkStageFmt = fmt;
    }
    return g_gptkStage[0] != NULL;
}

/* Returns 1 if the frame was queued for asynchronous apply, 0 if there is no direct apply function (file path). */
static int gptk_queue_frame(Session *s, const XrCompositionLayerProjection *pl, XrTime displayTime) {
    gptk_load_direct();
    if (!g_gptkDirectFn) return 0;
    Swapchain *sc0 = (Swapchain *)pl->views[0].subImage.swapchain;
    int ew = pl->views[0].subImage.imageRect.extent.width;
    int eh = pl->views[0].subImage.imageRect.extent.height;
    if (ew < 0) ew = -ew;
    if (eh < 0) eh = -eh;
    if (!sc0 || ew <= 0 || eh <= 0 || ew > 4096 || eh > 4096) return 0;
    gptk_reap_ready();
    if (g_gptkCount >= 3) gptk_wait_head();
    if (!gptk_ensure_stages(s, ew, eh, sc0->dxgi)) return 0;
    if (g_gptkWaitFn) g_gptkWaitFn();
    gptk_reap_ready();
    if (g_gptkCount >= 3) gptk_wait_head();
    gptk_reap_ready();
    int idx = (g_gptkHead + g_gptkCount) % 3;
    GptkPending *p = &g_gptkPend[idx];
    memset(p, 0, sizeof *p);
    if (!g_gptkQ[idx]) {
        D3D11_QUERY_DESC qd; qd.Query = D3D11_QUERY_EVENT; qd.MiscFlags = 0;
        ID3D11Device_CreateQuery(s->dev, &qd, &g_gptkQ[idx]);
    }
    if (!copy_eyes(s, pl, g_gptkStage[idx], (uint32_t)ew, (uint32_t)eh, sc0->dxgi)) return 0;
    ID3D11DeviceContext_Flush(s->ctx);
    Track trk; memset(&trk, 0, sizeof trk);
    uint32_t pidNow = pose_track_for_layer(pl, displayTime, &trk);
    p->ctx = s->ctx; p->stage = g_gptkStage[idx];
    p->ew = (uint32_t)ew; p->eh = (uint32_t)eh; p->flip = pl->views[0].subImage.imageRect.extent.height < 0;
    p->displayTime = (uint64_t)displayTime; p->fovk = vrmin_fovk_milli();
    for (int e = 0; e < 2; e++) {
        p->x[e] = (uint32_t)e * (uint32_t)ew; p->y[e] = 0;
        p->w[e] = (uint32_t)ew; p->h[e] = (uint32_t)eh; p->pid[e] = pidNow;
    }
    p->qrot[0] = trk.eye[0].orientation.x; p->qrot[1] = trk.eye[0].orientation.y;
    p->qrot[2] = trk.eye[0].orientation.z; p->qrot[3] = trk.eye[0].orientation.w;
    if (g_gptkQ[idx]) {
        ID3D11DeviceContext_End(s->ctx, (ID3D11Asynchronous *)g_gptkQ[idx]);
        ID3D11DeviceContext_Flush(s->ctx);
    }
    p->pending = 1;
    g_gptkCount++;
    if (!g_gptkThread) g_gptkThread = GetCurrentThreadId();
    return 1;
}
#endif

#ifdef VRMIN_GPTK3
/* VRMIN2: publish floating panels (menu/HUD quads) for the macOS interposer.
   Only the small quad textures and their clip-space corners go here; the eye
   frame itself is never written to this file. Shared memory file:
   C:\questvrbridge\vrmin_quads.bin (two 8 MiB buffers, seqlock in header). */
#define V2Q_MAGIC 0x44415551u
#define V2Q_BUF (8u * 1024u * 1024u)
typedef struct { uint32_t magic, seq, nq, used, buf, pad[11]; } V2QHdr;
static HANDLE g_v2q_file = INVALID_HANDLE_VALUE, g_v2q_map = NULL;
static V2QHdr *g_v2q = NULL;
static uint32_t g_v2q_seq = 0, g_v2q_last_nq = 0;
static int g_v2q_wrote = 0;
static void v2q_publish(const uint8_t *data, size_t len, uint32_t nq) {
    if (!g_v2q) {
        g_v2q_file = CreateFileA("C:\\questvrbridge\\vrmin_quads.bin",
            GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (g_v2q_file == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER sz; sz.QuadPart = 64 + 2 * (LONGLONG)V2Q_BUF;
        if (!SetFilePointerEx(g_v2q_file, sz, NULL, FILE_BEGIN) || !SetEndOfFile(g_v2q_file)) return;
        g_v2q_map = CreateFileMappingA(g_v2q_file, NULL, PAGE_READWRITE, 0, 64 + 2 * V2Q_BUF, NULL);
        if (!g_v2q_map) return;
        g_v2q = (V2QHdr *)MapViewOfFile(g_v2q_map, FILE_MAP_ALL_ACCESS, 0, 0, 64 + 2 * V2Q_BUF);
        if (!g_v2q) return;
        g_v2q->magic = V2Q_MAGIC;
    }
    if (!nq && !g_v2q_last_nq && g_v2q_wrote) return;
    g_v2q_wrote = 1;
    if (len > V2Q_BUF) { len = 0; nq = 0; }
    uint32_t seq = ++g_v2q_seq;
    uint32_t buf = seq & 1u;
    if (len) memcpy((uint8_t *)g_v2q + 64 + (size_t)buf * V2Q_BUF, data, len);
    MemoryBarrier();
    g_v2q->nq = nq; g_v2q->used = (uint32_t)len; g_v2q->buf = buf;
    MemoryBarrier();
    g_v2q->seq = seq;
    g_v2q_last_nq = nq;
}
#endif

#ifdef VRMIN_GPTK3
#define VRMIN_VKSYNC_MAGIC 0x53564B56u
typedef struct {
    uint32_t magic;
    volatile LONG status;       /* 0 unknown, 1 active, -1 unavailable */
    volatile LONG inflight;
    uint32_t seq;
    uint32_t token;             /* VRMIN_INSTANCE, set by the interposer in this process */
    uint32_t pad[11];
} VrminVkSync;
static HANDLE g_vkSyncFile = INVALID_HANDLE_VALUE, g_vkSyncMap = NULL;
static VrminVkSync *g_vkSync = NULL;
static int g_vkInterposerCached = -1;
static uint32_t g_vkSourceSeq = 0;

static int vk_interposer_has_vulkan(void) {
    if (g_vkInterposerCached >= 0) return g_vkInterposerCached;
    g_vkInterposerCached = 0;
    HANDLE hf = CreateFileA("C:\\questvrbridge\\vrmin_direct.txt", GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        char buf[256] = { 0 };
        DWORD rd = 0;
        if (ReadFile(hf, buf, sizeof(buf) - 1, &rd, NULL) && rd) {
            const char *p = buf;
            for (int line = 0; line < 3 && p; line++) {
                if (strncmp(p, "vk", 2) == 0) g_vkInterposerCached = 1;
                p = strchr(p, '\n');
                if (p) p++;
            }
        }
        CloseHandle(hf);
    }
    return g_vkInterposerCached;
}

static int vk_sync_init(void) {
    if (g_vkSync) return 1;
    DeleteFileA("C:\\questvrbridge\\vrmin_source.bin");
    DeleteFileA("C:\\questvrbridge\\vrmin_vk_sync.bin");   /* new inode marks a fresh session */
    g_vkSyncFile = CreateFileA("C:\\questvrbridge\\vrmin_vk_sync.bin",
        GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_vkSyncFile == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER sz; sz.QuadPart = sizeof(VrminVkSync);
    if (!SetFilePointerEx(g_vkSyncFile, sz, NULL, FILE_BEGIN) || !SetEndOfFile(g_vkSyncFile)) return 0;
    g_vkSyncMap = CreateFileMappingA(g_vkSyncFile, NULL, PAGE_READWRITE, 0, sizeof(VrminVkSync), NULL);
    if (!g_vkSyncMap) return 0;
    g_vkSync = (VrminVkSync *)MapViewOfFile(g_vkSyncMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(VrminVkSync));
    if (!g_vkSync) return 0;
    g_vkSync->magic = VRMIN_VKSYNC_MAGIC;
    g_vkSync->status = 0;
    g_vkSync->inflight = 0;
    g_vkSync->seq = 0;
    g_vkSync->token = (uint32_t)GetCurrentProcessId();
    MemoryBarrier();
    return 1;
}

static int vk_gpu_usable(Session *s) {
    if (s->vkGpuState < 0) return 0;
    if (s->vkGpuState == 1) {
        if (g_vkSync && g_vkSync->magic == VRMIN_VKSYNC_MAGIC) {
            if (g_vkSync->status < 0) {
                s->vkGpuState = -1;
                logmsg("Vulkan: el interposer no pudo abrir la imagen en Metal; sigo con la memoria compartida");
                return 0;
            }
            if (g_vkSync->status == 0 && ++s->vkGpuCheck > 180) {
                s->vkGpuState = -1;
                logmsg("Vulkan: el interposer no confirmó el camino GPU; sigo con la memoria compartida");
                return 0;
            }
        }
        return 1;
    }
    const char *lib = getenv("VRMIN_VULKAN_LIB");
    if (lib && *lib) {
        s->vkGpuState = -1;
        logmsg("Vulkan: con %s no hay camino GPU por el interposer; sigo con la memoria compartida", lib);
        return 0;
    }
    if (!vk_interposer_has_vulkan()) {
        s->vkGpuState = -1;
        logmsg("Vulkan: el interposer no trae el camino GPU; sigo con la memoria compartida");
        return 0;
    }
    if (!vk_sync_init()) {
        s->vkGpuState = -1;
        logmsg("Vulkan: no se pudo crear el estado compartido del camino GPU; sigo con la memoria compartida");
        return 0;
    }
    s->vkGpuState = 1;
    s->vkGpuCheck = 0;
    logmsg("Vulkan: camino GPU por el interposer activo (sin lectura por CPU)");
    return 1;
}

static void vk_gpu_wait_slot(void) {
    if (!g_vkSync || g_vkSync->magic != VRMIN_VKSYNC_MAGIC) return;
    int64_t t0 = now_ns();
    while (g_vkSync->inflight >= 2 && now_ns() - t0 < 1000000000LL) Sleep(1);
}

static void quad_eyes(Session *s, int k, int qn, const XrCompositionLayerProjection *pl, uint32_t id);
/* VRMIN2 NAL mode (D3D11): the eye frame never leaves the GPU and is never
   read back. vrmin_send_source() (called by the caller) hands the eye texture
   pointers to the interposer, which blits them into the SBS frame. Only the
   floating panels (menu/HUD) go through the CPU: they are small, and they are
   published to vrmin_quads.bin for the interposer to composite on the GPU. No
   shared-memory frame slots, no frame notifications, no cuadros_*.bin. */
static void readback(Session *s, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq, XrTime displayTime) {
    static uint8_t *qbuf = NULL;
    if (!qbuf) qbuf = (uint8_t *)malloc(V2Q_BUF);
    if (!qbuf) return;
    uint32_t id = 0;
    EnterCriticalSection(&g_lock);
    id = g_track.id;
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { id = g_poseHist[hh].id; break; }
    LeaveCriticalSection(&g_lock);
    int qn = d3d_quads_copy(s, 0, pl, qls, nq);
    if (qn) quad_eyes(s, 0, qn, pl, id);
    size_t used = 0;
    uint32_t n = d3d_quads_write(s, 0, qbuf, V2Q_BUF, &used);
    v2q_publish(qbuf, used, n);
    InterlockedIncrement(&g_statSent);
}
#else
static void readback(Session *s, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq, XrTime displayTime) {
    Swapchain *sc0 = (Swapchain *)pl->views[0].subImage.swapchain;
    if (!sc0 || sc0->dxgi == DXGI_FORMAT_UNKNOWN) return;
    if (sc0->dxgi != DXGI_FORMAT_R8G8B8A8_TYPELESS && sc0->dxgi != DXGI_FORMAT_B8G8R8A8_TYPELESS) return;
    /* Algunos programas (OpenComposite con D3D11) mandan la altura NEGATIVA para indicar
       "imagen dada vuelta". Lo normalizamos: rectángulo positivo + bandera de volteo. */
    int rw = pl->views[0].subImage.imageRect.extent.width, rh = pl->views[0].subImage.imageRect.extent.height;
    int flip = rh < 0;
    uint32_t ew = (uint32_t)(rw < 0 ? -rw : rw);
    uint32_t eh = (uint32_t)(rh < 0 ? -rh : rh);
    if (!ew || !eh || ew > 4096 || eh > 4096) { InterlockedIncrement(&g_skipFmt); return; }

    if (!s->staging[0] || s->stW != ew || s->stH != eh || s->stFmt != sc0->dxgi) {
        for (int k = 0; k < 3; k++) { if (s->staging[k]) ID3D11Texture2D_Release(s->staging[k]); s->staging[k] = NULL; s->stValid[k] = 0; }
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = ew * 2; d.Height = eh; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = sc0->dxgi; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (int k = 0; k < 3; k++) {
            if (FAILED(ID3D11Device_CreateTexture2D(s->dev, &d, NULL, &s->staging[k]))) { logmsg("No se pudo crear la textura de lectura"); return; }
        }
        s->stW = ew; s->stH = eh; s->stFmt = sc0->dxgi;
        size_t need = (size_t)ew * 2 * eh * 4;
        if (need > g_frameCap) {
            /* Esperar a que el hilo de envío suelte los buffers antes de cambiarlos */
            for (int w = 0; w < 2000; w++) {
                EnterCriticalSection(&g_lock);
                int busy = (g_frameSending >= 0 || g_frameReady >= 0);
                if (!busy) { g_frameReady = -2; }   /* -2: bloqueado mientras se cambian */
                LeaveCriticalSection(&g_lock);
                if (!busy) break;
                Sleep(1);
            }
            uint8_t *n0 = malloc(need), *n1 = malloc(need);
            uint8_t *o0 = g_frameBuf[0], *o1 = g_frameBuf[1];
            EnterCriticalSection(&g_lock);
            g_frameBuf[0] = n0; g_frameBuf[1] = n1; g_frameCap = need;
            g_frameReady = -1;
            LeaveCriticalSection(&g_lock);
            free(o0); free(o1);
        }
        logmsg("Imagen del juego: %ux%u por ojo (%s)%s", ew, eh, fmt_code(sc0->dxgi) ? "RGBA" : "BGRA", flip ? ", dada vuelta (se corrige)" : "");
    }

    /* Copia directa (la imagen no sale de la GPU): con la memoria compartida funcionando, sin Modo Centinela
       (que necesita los píxeles) y sin imagen dada vuelta */
    if (g_gpuState >= 0 && !g_vigia && !flip && shm_active() && ew <= 2560 && eh <= 2560 && (!nq || g_ovGpu || !g_ovMac)) {
        /* Las texturas se rehacen solo si el cuadro no entra: juegos como The Lab cambian el tamaño del cuadro
           todo el tiempo según cuánto da la placa de video. Se hacen con lugar de sobra (de a 256 píxeles, y por lo
           menos lo que mide la imagen del juego por ojo), así no hay que rehacerlas a cada rato. */
        if (ew > g_gpuW || eh > g_gpuH || g_gpuFmt != sc0->dxgi || g_gpuShmGen != g_shmGen) {
            Swapchain *sc1 = (Swapchain *)pl->views[1].subImage.swapchain;
            uint32_t scw = sc0->w / (sc1 == sc0 && pl->views[1].subImage.imageArrayIndex == pl->views[0].subImage.imageArrayIndex ? 2 : 1), sch = sc0->h;
            uint32_t cw = (ew + 255) & ~255u, ch = (eh + 255) & ~255u;
            if (scw > cw) cw = scw;
            if (sch > ch) ch = sch;
            if (cw < g_gpuW && g_gpuFmt == sc0->dxgi) cw = g_gpuW;
            if (ch < g_gpuH && g_gpuFmt == sc0->dxgi) ch = g_gpuH;
            if (cw > 2560) cw = 2560;
            if (ch > 2560) ch = 2560;
            if (!gpu_setup(s->dev, cw, ch, sc0->dxgi)) { g_gpuState = -1; logmsg("Copia directa no disponible: sigo con la memoria compartida"); }
        } else if (g_gpuState == 1) {
            ShmHdr *h = (ShmHdr *)g_shm;
            if (h->reserved[0] == GPU_MAGIC && h->reserved[1] == g_gpuGen) { g_gpuState = 2; logmsg("Copia directa activa: el cuadro ya no sale de la GPU"); }
            else if (h->reserved[0] == GPU_FAIL || now_ns() - g_gpuAsked > 3000000000LL) {
                g_gpuState = -1; gpu_release();
                logmsg(h->reserved[0] == GPU_FAIL ? "La Mac no pudo abrir las texturas compartidas: sigo con la memoria compartida"
                                                  : "La Mac no confirmó la copia directa: sigo con la memoria compartida");
            }
        }
        if (g_gpuState == 2) {
            for (int i = 0; i < SHM_SLOTS; i++) gpu_done(s->ctx, i);   /* (los que terminaron desde el cuadro anterior) */
            ShmHdr *sh = (ShmHdr *)g_shm;
            int ss = -1;
            for (int i = 0; i < SHM_SLOTS; i++) if (!g_gpuPending[i] && InterlockedCompareExchange(&sh->state[i], 2, 0) == 0) { ss = i; break; }
            if (ss < 0) {
                if (!g_shmFullSince) g_shmFullSince = now_ns();
                else if (now_ns() - g_shmFullSince > 1500000000LL) {
                    g_shmFullSince = 0;
                    for (int i = 0; i < SHM_SLOTS; i++) g_gpuPending[i] = 0;
                    closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_fsockRetry = 0; g_shmMode = 0;
                    logmsg("La Mac no libera los cuadros: rearmando la conexión de imágenes");
                }
                InterlockedIncrement(&g_statBusy); return;
            }
            g_shmFullSince = 0;
            int64_t c0 = now_ns();
            g_inside = "xrEndFrame: copia directa en la GPU";
            if (!copy_eyes(s, pl, g_gpuTex[ss], ew, eh, sc0->dxgi)) { sh->state[ss] = 0; return; }
            uint32_t pid = 0;
            EnterCriticalSection(&g_lock);
            pid = g_track.id;
            for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { pid = g_poseHist[hh].id; break; }
            LeaveCriticalSection(&g_lock);
            /* paneles flotantes (menú): su imagen va al principio del lugar en la memoria, y la Mac los dibuja encima */
            g_gpuNq[ss] = 0;
            if (nq && g_ovGpu) {
                int qn = d3d_quads_copy(s, s->stNext, pl, qls, nq);
                if (qn) {
                    quad_eyes(s, s->stNext, qn, pl, pid);
                    size_t used = 0;
                    g_gpuNq[ss] = d3d_quads_write(s, s->stNext, g_shm + SHM_HDR + (size_t)ss * SHM_SLOT_MAX, SHM_SLOT_MAX, &used);
                }
            }
            g_gpuPose[ss] = pid; g_gpuEW[ss] = ew; g_gpuEH[ss] = eh; g_gpuPending[ss] = 1;
            ID3D11DeviceContext_End(s->ctx, (ID3D11Asynchronous *)g_gpuQ[ss]);
            ID3D11DeviceContext_Flush(s->ctx);
            g_gpuCtx = s->ctx;
            gpu_done(s->ctx, ss);   /* (si ya terminó, se avisa ahora; si no, lo avisa gpu_poll mientras el juego espera) */
            g_sumMap += (now_ns() - c0) / 1e6; g_sumCopy += (now_ns() - c0) / 1e6; g_nCopy++;
            return;
        }
    }

    g_inside = "xrEndFrame: copiando ojos en la GPU";
    /* 1) Copiar los dos ojos a la textura de lectura actual */
    int k = s->stNext;
    if (!copy_eyes(s, pl, s->staging[k], ew, eh, s->stFmt)) return;
#ifdef VRMIN_GPTK3
    /* VRmin: submit the copy commands to the GPU now. Without this they stay in the
     * context's buffer and Map() waits for all of them together; with Flush the GPU
     * works while the game draws the next frame. */
    ID3D11DeviceContext_Flush(s->ctx);
#endif
    uint32_t id = 0;
    EnterCriticalSection(&g_lock);
    id = g_track.id;
    for (int h = 0; h < POSE_HIST; h++) if (g_poseHist[h].time == displayTime) { id = g_poseHist[h].id; break; }
    LeaveCriticalSection(&g_lock);
    { int qn = g_ovMac ? d3d_quads_copy(s, k, pl, qls, nq) : d3d_quads_copy(s, k, pl, qls, 0);   /* (paneles: solo si la Mac los dibuja) */
      if (qn) quad_eyes(s, k, qn, pl, id); }
    s->stPose[k] = id; s->stValid[k] = 1; s->stFlip[k] = flip;
    s->stNext = (k + 1) % STAGES;

    /* 2) Leer la copia del cuadro anterior (ya tuvo un cuadro entero para terminar en la GPU) */
    int r = s->stNext;
    if (!s->stValid[r]) return;
    if (g_sock == INVALID_SOCKET && g_fsock == INVALID_SOCKET) { InterlockedIncrement(&g_skipNoSock); return; }
    #ifdef VRMIN_GPTK3
    if (shm_active() && s->stW <= 4096 && s->stH <= 4096) {
#else
    if (shm_active() && s->stW <= 2560 && s->stH <= 2560) {
#endif
        ShmHdr *sh = (ShmHdr *)g_shm;
        int ss = -1;
        for (int i = 0; i < SHM_SLOTS; i++) if (InterlockedCompareExchange(&sh->state[i], 2, 0) == 0) { ss = i; break; }
        if (ss < 0) {
            /* la Mac todavía procesa los anteriores; si pasa más de 1,5 s, se fue (se reinició): rearmar */
            if (!g_shmFullSince) g_shmFullSince = now_ns();
            else if (now_ns() - g_shmFullSince > 1500000000LL) {
                g_shmFullSince = 0;
                closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_fsockRetry = 0; g_shmMode = 0;
                logmsg("La Mac no libera los cuadros: rearmando la conexión de imágenes");
            }
            InterlockedIncrement(&g_statBusy); return;
        }
        g_shmFullSince = 0;
        D3D11_MAPPED_SUBRESOURCE sm;
        int64_t c0 = now_ns();
        g_inside = "xrEndFrame: leyendo imagen de la GPU (Map)";
        HRESULT shr = ID3D11DeviceContext_Map(s->ctx, (ID3D11Resource *)s->staging[r], 0, D3D11_MAP_READ, 0, &sm);
        if (FAILED(shr)) { sh->state[ss] = 0; g_lastMapHr = shr; InterlockedIncrement(&g_mapFail); s->stValid[r] = 0; return; }
        g_sumMap += (now_ns() - c0) / 1e6;   /* cuánto se esperó a la GPU (el resto de la copia es memcpy) */
        uint32_t rb = s->stW * 2 * 4;
        if (sm.RowPitch < rb) { ID3D11DeviceContext_Unmap(s->ctx, (ID3D11Resource *)s->staging[r], 0); sh->state[ss] = 0; s->stValid[r] = 0; InterlockedIncrement(&g_skipFmt); return; }
        g_inside = "xrEndFrame: copiando imagen a la memoria compartida";
        uint8_t *dst = g_shm + SHM_HDR + (size_t)ss * SHM_SLOT_MAX;
        if (!s->stFlip[r] && sm.RowPitch == rb) memcpy(dst, sm.pData, (size_t)rb * s->stH);
        else for (uint32_t y = 0; y < s->stH; y++) {
            uint32_t sy = s->stFlip[r] ? s->stH - 1 - y : y;
            memcpy(dst + (size_t)y * rb, (uint8_t *)sm.pData + (size_t)sy * sm.RowPitch, rb);
        }
        ID3D11DeviceContext_Unmap(s->ctx, (ID3D11Resource *)s->staging[r], 0);
        size_t used = (size_t)rb * s->stH;
        uint32_t nqs = g_ovMac ? d3d_quads_write(s, r, dst + used, SHM_SLOT_MAX - used, &used) : 0;
        g_sumCopy += (now_ns() - c0) / 1e6; g_nCopy++;
        s->stValid[r] = 0;
        MemoryBarrier();
        sh->state[ss] = 1;
        if (nqs) shm_notify_quads(ss, s->stPose[r], fmt_code(s->stFmt), s->stW, s->stH, nqs);
        else shm_notify(ss, s->stPose[r], fmt_code(s->stFmt), s->stW, s->stH);
        return;
    }
    /* Esperando que la Mac confirme la memoria compartida: no mezclar con envíos por TCP en la misma conexión */
    if (g_shmMode == 0) { InterlockedIncrement(&g_statBusy); s->stValid[r] = 0; return; }
    int slot = -1;
    EnterCriticalSection(&g_lock);
    if (g_frameReady == -1) slot = (g_frameSending == 0) ? 1 : 0;
    LeaveCriticalSection(&g_lock);
    if (slot < 0) { InterlockedIncrement(&g_statBusy); return; } /* el envío anterior todavía no terminó: descartamos este cuadro */
    D3D11_MAPPED_SUBRESOURCE m;
    g_inside = "xrEndFrame: leyendo imagen de la GPU (Map)";
    HRESULT mhr = ID3D11DeviceContext_Map(s->ctx, (ID3D11Resource *)s->staging[r], 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(mhr)) { g_lastMapHr = mhr; InterlockedIncrement(&g_mapFail); s->stValid[r] = 0; return; }
    g_inside = "xrEndFrame: copiando imagen a memoria";
    uint32_t rowBytes = s->stW * 2 * 4;
    if (m.RowPitch < rowBytes) { ID3D11DeviceContext_Unmap(s->ctx, (ID3D11Resource *)s->staging[r], 0); s->stValid[r] = 0; InterlockedIncrement(&g_skipFmt); return; }
    for (uint32_t y = 0; y < s->stH; y++) {
        uint32_t sy = s->stFlip[r] ? s->stH - 1 - y : y;
        memcpy(g_frameBuf[slot] + (size_t)y * rowBytes, (uint8_t *)m.pData + (size_t)sy * m.RowPitch, rowBytes);
    }
    ID3D11DeviceContext_Unmap(s->ctx, (ID3D11Resource *)s->staging[r], 0);
    s->stValid[r] = 0;
    uint8_t *h = g_frameHdr[slot];
    uint32_t pid = s->stPose[r];
    h[0] = (uint8_t)(pid >> 24); h[1] = (uint8_t)(pid >> 16); h[2] = (uint8_t)(pid >> 8); h[3] = (uint8_t)pid;
    h[4] = fmt_code(s->stFmt);
    h[5] = (uint8_t)(s->stW >> 8); h[6] = (uint8_t)s->stW;
    h[7] = (uint8_t)(s->stH >> 8); h[8] = (uint8_t)s->stH;
    g_frameLen[slot] = rowBytes * s->stH;
    EnterCriticalSection(&g_lock); g_frameReady = slot; LeaveCriticalSection(&g_lock);
    SetEvent(g_frameEvent);
}
#endif

/* Memoria de lectura (visible desde la CPU) para el panel flotante j, de al menos w×h (solo crece: los paneles
 * cambian de tamaño seguido y rehacerla en cada cuadro trababa todo) */
#endif

static int vk_quad_buffers(Session *s, int j, uint32_t w, uint32_t h) {
    size_t need = (size_t)w * h * 4;
    if (s->vkQBuf[0][j] && s->vkQCap[j] >= need) return 1;
    vk.QueueWaitIdle(s->vkQueue);
    for (int k = 0; k < STAGES; k++) vk_stage_idle(s, k, 2000);
    vk_free_quad_slot(s, j);
    VkBufferCreateInfo bc = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bc.size = (VkDeviceSize)need; bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    for (int k = 0; k < STAGES; k++) {
        VkMemoryRequirements mr;
        VkMemoryAllocateInfo ma = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        int ok = vk.CreateBuffer(s->vkDev, &bc, NULL, &s->vkQBuf[k][j]) == VK_SUCCESS;
        if (ok) {
            vk.GetBufferMemoryRequirements(s->vkDev, s->vkQBuf[k][j], &mr);
            int mt = vk_memtype(s, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            ma.allocationSize = mr.size; ma.memoryTypeIndex = (uint32_t)mt;
            ok = mt >= 0 && vk.AllocateMemory(s->vkDev, &ma, NULL, &s->vkQMem[k][j]) == VK_SUCCESS
                 && vk.BindBufferMemory(s->vkDev, s->vkQBuf[k][j], s->vkQMem[k][j], 0) == VK_SUCCESS
                 && vk.MapMemory(s->vkDev, s->vkQMem[k][j], 0, VK_WHOLE_SIZE, 0, &s->vkQMap[k][j]) == VK_SUCCESS;
        }
        if (!ok) { logmsg("Vulkan: no se pudo crear la memoria del panel flotante"); vk_free_quad_slot(s, j); return 0; }
    }
    s->vkQCap[j] = need;
    logmsg("Panel flotante %d del juego: hasta %ux%u, se pega sobre la imagen", j + 1, w, h);
    return 1;
}

/* Pega el panel flotante sobre la imagen de los dos ojos (ya en la memoria compartida, filas de arriba hacia abajo):
 * por cada píxel del ojo, el rayo desde el ojo se cruza con el plano del panel y se toma el color de ese punto */
/* Los giros reales de los paneles: OpenComposite los pierde al armar la capa (solo copia la posición), así que se
 * anotan cuando el juego los fija (SetOverlayTransformAbsolute) y se buscan después por esa misma posición */
typedef struct { float pos[3]; float m[12]; DWORD at; } OvXf;
static OvXf g_ovXf[32];
static int g_ovXfNext;
static void __attribute__((unused)) ovxf_note(const float *m34) {
    if (!m34) return;
    float p[3] = { m34[3], m34[7], m34[11] };
    int k = -1;
    for (int i = 0; i < 32; i++) if (g_ovXf[i].at && !memcmp(g_ovXf[i].pos, p, sizeof p)) { k = i; break; }
    if (k < 0) { k = g_ovXfNext; g_ovXfNext = (g_ovXfNext + 1) % 32; }
    memcpy(g_ovXf[k].pos, p, sizeof p); memcpy(g_ovXf[k].m, m34, sizeof g_ovXf[k].m); g_ovXf[k].at = GetTickCount();
}
static const OvXf *ovxf_find(XrVector3f p) {
    for (int i = 0; i < 32; i++)
        if (g_ovXf[i].at && fabsf(g_ovXf[i].pos[0] - p.x) < 1e-4f && fabsf(g_ovXf[i].pos[1] - p.y) < 1e-4f && fabsf(g_ovXf[i].pos[2] - p.z) < 1e-4f)
            return &g_ovXf[i];
    return NULL;
}

/* Cuaternión de una rotación dada por sus ejes (columnas x, y, z, ya normalizados) */
static XrQuaternionf quat_from_axes(XrVector3f x, XrVector3f y, XrVector3f z) {
    float m00 = x.x, m11 = y.y, m22 = z.z, tr = m00 + m11 + m22;
    XrQuaternionf q;
    if (tr > 0) { float sq = sqrtf(tr + 1.0f) * 2; q.w = 0.25f * sq; q.x = (y.z - z.y) / sq; q.y = (z.x - x.z) / sq; q.z = (x.y - y.x) / sq; }
    else if (m00 > m11 && m00 > m22) { float sq = sqrtf(1.0f + m00 - m11 - m22) * 2; q.w = (y.z - z.y) / sq; q.x = 0.25f * sq; q.y = (y.x + x.y) / sq; q.z = (z.x + x.z) / sq; }
    else if (m11 > m22) { float sq = sqrtf(1.0f + m11 - m00 - m22) * 2; q.w = (z.x - x.z) / sq; q.x = (y.x + x.y) / sq; q.y = 0.25f * sq; q.z = (z.y + y.z) / sq; }
    else { float sq = sqrtf(1.0f + m22 - m00 - m11) * 2; q.w = (x.y - y.x) / sq; q.x = (z.x + x.z) / sq; q.y = (z.y + y.z) / sq; q.z = 0.25f * sq; }
    return q;
}

/* Dónde cae el panel flotante j (del lugar k): su pose respecto de la capa de la imagen 3D, su tamaño, los ojos y el
 * campo de visión de la capa, y cómo se mezcla. (Lo usan Vulkan y D3D11.) */
static void quad_meta(Session *s, int k, int j, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *ql,
                      const Swapchain *qs, int qw, int qh, int qflip, const Track *tk) {
    /* dónde está el panel respecto de la capa de la imagen 3D (y cada ojo, con la pose y el campo de visión de la capa) */
    int v1, v2;
    XrPosef pw = space_world((const Space *)pl->space, tk, &v1), qw0 = space_world((const Space *)ql->space, tk, &v2);
    /* el giro: el que fijó el juego (si se lo vio fijarlo), o si no, mirando a la cabeza con el «arriba» del mundo */
    XrPosef qpose = ql->pose; XrExtent2Df qsize = ql->size; int real = 0;
    /* (el OpenComposite de VRmin ya manda el giro y el tamaño reales: si el giro no es el neutro, se usa tal cual) */
    if (fabsf(ql->pose.orientation.w) < 0.99999f) real = 1;
    const OvXf *xf = real ? NULL : ovxf_find(ql->pose.position);
    if (xf) {
        const float *m = xf->m;
        XrVector3f cx = { m[0], m[4], m[8] }, cy = { m[1], m[5], m[9] }, cz = { m[2], m[6], m[10] };
        float lx = sqrtf(cx.x * cx.x + cx.y * cx.y + cx.z * cx.z), ly = sqrtf(cy.x * cy.x + cy.y * cy.y + cy.z * cy.z);
        float lz = sqrtf(cz.x * cz.x + cz.y * cz.y + cz.z * cz.z);
        if (lx > 1e-4f && ly > 1e-4f && lz > 1e-4f && fabsf(m[0]) > 0.05f && fabsf(m[5]) > 0.05f) {
            cx.x /= lx; cx.y /= lx; cx.z /= lx; cy.x /= ly; cy.y /= ly; cy.z /= ly; cz.x /= lz; cz.y /= lz; cz.z /= lz;
            qpose.orientation = quat_from_axes(cx, cy, cz);
            /* (OpenComposite multiplicó el tamaño por m[0] y m[5]; con giro, lo correcto es el largo de cada eje) */
            qsize.width = ql->size.width / m[0] * lx; qsize.height = ql->size.height / m[5] * ly;
            if (qsize.width < 0) qsize.width = -qsize.width;
            if (qsize.height < 0) qsize.height = -qsize.height;
            real = 1;
        }
    }
    /* (sin giro conocido, el panel mira a la cabeza: un tamaño negativo lo mostraría al revés, como un espejo) */
    if (qsize.width < 0) qsize.width = -qsize.width;
    if (qsize.height < 0) qsize.height = -qsize.height;
    s->vkQ[k][j].pose = pmul(pinv(pw), pmul(qw0, qpose));
    if (!real) {
        XrVector3f P = s->vkQ[k][j].pose.position;
        XrVector3f H = { (pl->views[0].pose.position.x + pl->views[1].pose.position.x) * 0.5f,
                         (pl->views[0].pose.position.y + pl->views[1].pose.position.y) * 0.5f,
                         (pl->views[0].pose.position.z + pl->views[1].pose.position.z) * 0.5f };
        XrVector3f z = { H.x - P.x, H.y - P.y, H.z - P.z };
        float zl = sqrtf(z.x * z.x + z.y * z.y + z.z * z.z);
        if (zl > 1e-4f) {
            z.x /= zl; z.y /= zl; z.z /= zl;
            XrVector3f x = { z.z, 0, -z.x };   /* arriba (0,1,0) × z */
            float xl = sqrtf(x.x * x.x + x.z * x.z);
            if (xl > 1e-4f) {
                x.x /= xl; x.z /= xl;
                XrVector3f y = { z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x };
                s->vkQ[k][j].pose.orientation = quat_from_axes(x, y, z);
            }
        }
    }
    s->vkQ[k][j].size = qsize;
    for (int e = 0; e < 2; e++) { s->vkQ[k][j].eye[e] = pl->views[e].pose; s->vkQ[k][j].fov[e] = pl->views[e].fov; }
    s->vkQ[k][j].w = (uint32_t)qw; s->vkQ[k][j].h = (uint32_t)qh;
    s->vkQ[k][j].rgba = fmt_code(qs->dxgi) != 0;
    s->vkQ[k][j].blend = (ql->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT) != 0;
    s->vkQ[k][j].premul = (ql->layerFlags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT) == 0;
    s->vkQ[k][j].flip = qflip;
    s->vkQ[k][j].on = 1;
}


/* Un panel flotante para la Mac: tamaño, banderas (1 mezcla con alfa, 2 alfa premultiplicado, 4 dado vuelta, 8 RGBA)
 * y sus 4 esquinas en cada ojo como posiciones de recorte (x, y, z, w) dentro del rectángulo de ese ojo (w <= 0: no se
 * ve en ese ojo). Esquinas: abajo-izq., abajo-der., arriba-izq., arriba-der. Después vienen w×h píxeles. */
typedef struct { uint32_t w, h, flags, pad; float c[2][4][4]; } QuadHdr;
static void vk_quad_header(Session *s, int r, int j, QuadHdr *q) {
    q->w = s->vkQ[r][j].w; q->h = s->vkQ[r][j].h; q->pad = 0;
    q->flags = (s->vkQ[r][j].blend ? 1 : 0) | (s->vkQ[r][j].premul ? 2 : 0) | (s->vkQ[r][j].flip ? 4 : 0) | (s->vkQ[r][j].rgba ? 8 : 0);
    const float hw = s->vkQ[r][j].size.width * 0.5f, hh = s->vkQ[r][j].size.height * 0.5f;
    for (int e = 0; e < 2; e++) {
        XrPosef qe = pmul(pinv(s->vkQ[r][j].eye[e]), s->vkQ[r][j].pose);
        XrVector3f c = qe.position;
        XrVector3f ux = qrot(qe.orientation, (XrVector3f){1, 0, 0}), uy = qrot(qe.orientation, (XrVector3f){0, 1, 0});
        const XrFovf fv = s->vkQ[r][j].fov[e];
        float tl = tanf(fv.angleLeft), tr = tanf(fv.angleRight), tu = tanf(fv.angleUp), td = tanf(fv.angleDown);
        for (int k = 0; k < 4; k++) {
            float sx = (k & 1) ? hw : -hw, sy = (k & 2) ? hh : -hh;
            XrVector3f p = { c.x + ux.x * sx + uy.x * sy, c.y + ux.y * sx + uy.y * sy, c.z + ux.z * sx + uy.z * sy };
            float w = -p.z;
            /* ndc = 2·(tangente − borde)/(ancho) − 1, multiplicado por w para que la GPU corrija la perspectiva */
            q->c[e][k][0] = (2.0f * (p.x - tl * w) / (tr - tl)) - w;
            q->c[e][k][1] = (2.0f * (p.y - td * w) / (tu - td)) - w;
            q->c[e][k][2] = 0.0f;
            q->c[e][k][3] = w;
        }
    }
}

/* Los paneles se proyectan con los ojos de la pose que se le informa al visor (la de la imagen): si no, temblaban
 * igual que antes la imagen */
static void quad_eyes(Session *s, int k, int qn, const XrCompositionLayerProjection *pl, uint32_t id) {
    Track tr; int found = 0;
    EnterCriticalSection(&g_lock);
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].id == id && g_poseTrack[hh].valid) { tr = g_poseTrack[hh]; found = 1; break; }
    LeaveCriticalSection(&g_lock);
    if (!found) return;
    int vb; XrPosef pinvw = pinv(space_world((const Space *)pl->space, &tr, &vb));
    if (vb) for (int j = 0; j < qn; j++) for (int e = 0; e < 2; e++) s->vkQ[k][j].eye[e] = pmul(pinvw, tr.eye[e]);
}

#ifdef _WIN32
/* D3D11: copia (en la GPU) la imagen de cada panel flotante a su textura de lectura del lugar k, y anota dónde cae.
 * Devuelve cuántos quedaron (en orden: menú, HUD…). */
static int d3d_quads_copy(Session *s, int k, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq) {
    for (int j = 0; j < NQ; j++) s->vkQ[k][j].on = 0;
    if (!nq) return 0;
    Track tk; EnterCriticalSection(&g_lock); tk = g_track; LeaveCriticalSection(&g_lock);
    int qn = 0;
    for (int i = 0; i < nq && qn < NQ; i++) {
        const XrCompositionLayerQuad *ql = qls[i];
        Swapchain *qs = (Swapchain *)ql->subImage.swapchain;
        int qx = ql->subImage.imageRect.offset.x, qy = ql->subImage.imageRect.offset.y;
        int qw = ql->subImage.imageRect.extent.width, qh = ql->subImage.imageRect.extent.height;
        int qflip = qh < 0;   /* (alto negativo: la imagen viene dada vuelta) */
        if (qw < 0) { qx += qw; qw = -qw; }
        if (qh < 0) { qy += qh; qh = -qh; }
        if (!qs || !qs->img[0] || (qs->dxgi != DXGI_FORMAT_R8G8B8A8_TYPELESS && qs->dxgi != DXGI_FORMAT_B8G8R8A8_TYPELESS)
            || qx < 0 || qy < 0 || qw <= 0 || qh <= 0 || qx + qw > (int)qs->w || qy + qh > (int)qs->h || qw > 4096 || qh > 4096) continue;
        int j = qn;
        const QKey key = { qs, qs->gen, qx, qy, qw, qh };
        s->dQskip[k][j] = s->dQc[j].ok && !memcmp(&s->dQc[j].key, &key, sizeof key);
        if (s->dQskip[k][j]) { quad_meta(s, k, j, pl, ql, qs, qw, qh, qflip, &tk); qn++; continue; }   /* (igual que la última vez) */
        s->dQkey[k][j] = key;
        /* (la textura de lectura solo crece: los paneles cambian de tamaño seguido) */
        if (!s->dQ[k][j] || s->dQw[k][j] < (uint32_t)qw || s->dQh[k][j] < (uint32_t)qh || s->dQf[k][j] != qs->dxgi) {
            if (s->dQ[k][j]) ID3D11Texture2D_Release(s->dQ[k][j]);
            s->dQ[k][j] = NULL;
            D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
            d.Width = (UINT)qw > s->dQw[k][j] ? (UINT)qw : s->dQw[k][j]; d.Height = (UINT)qh > s->dQh[k][j] ? (UINT)qh : s->dQh[k][j];
            d.MipLevels = 1; d.ArraySize = 1; d.Format = qs->dxgi; d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(ID3D11Device_CreateTexture2D(s->dev, &d, NULL, &s->dQ[k][j]))) { s->dQ[k][j] = NULL; s->dQw[k][j] = s->dQh[k][j] = 0; continue; }
            s->dQw[k][j] = d.Width; s->dQh[k][j] = d.Height; s->dQf[k][j] = qs->dxgi;
        }
        D3D11_BOX box = { (UINT)qx, (UINT)qy, 0, (UINT)(qx + qw), (UINT)(qy + qh), 1 };
        UINT qsub = ql->subImage.imageArrayIndex * qs->mips;
        ID3D11Resource *from = sc_image(qs, &qsub, &box);
        ID3D11DeviceContext_CopySubresourceRegion(s->ctx, (ID3D11Resource *)s->dQ[k][j], 0, 0, 0, 0, from, qsub, &box);
        quad_meta(s, k, j, pl, ql, qs, qw, qh, qflip, &tk);
        qn++;
    }
    return qn;
}

/* D3D11: escribe en dst los paneles del lugar k (cada uno: QuadHdr + sus píxeles) para que los dibuje la Mac. Espera a
 * que la GPU termine sus copias. Devuelve cuántos entraron; *used suma lo que ocupan. */
static uint32_t d3d_quads_write(Session *s, int k, uint8_t *dst, size_t room, size_t *used) {
    uint32_t n = 0; size_t at = 0;
    int64_t q0 = now_ns(); int any = 0;
    for (int j = 0; j < NQ; j++) if (s->vkQ[k][j].on && (s->dQ[k][j] || s->dQskip[k][j])) {
        uint32_t w = s->vkQ[k][j].w, h = s->vkQ[k][j].h;
        size_t px = (size_t)w * h * 4;
        if (at + sizeof(QuadHdr) + px > room) break;
        QuadHdr *qh = (QuadHdr *)(dst + at);
        uint8_t *o = dst + at + sizeof(QuadHdr);
        if (s->dQskip[k][j]) {   /* (no cambió: la copia guardada) */
            if (!s->dQc[j].ok || s->dQc[j].cap < px) continue;
            vk_quad_header(s, k, j, qh);
            memcpy(o, s->dQc[j].px, px);
            at += sizeof(QuadHdr) + px; n++;
            continue;
        }
        any = 1;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ID3D11DeviceContext_Map(s->ctx, (ID3D11Resource *)s->dQ[k][j], 0, D3D11_MAP_READ, 0, &m))) continue;
        vk_quad_header(s, k, j, qh);
        for (uint32_t y = 0; y < h; y++) memcpy(o + (size_t)y * w * 4, (const uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
        ID3D11DeviceContext_Unmap(s->ctx, (ID3D11Resource *)s->dQ[k][j], 0);
        if (s->dQc[j].cap < px) { free(s->dQc[j].px); s->dQc[j].px = (uint8_t *)malloc(px); s->dQc[j].cap = s->dQc[j].px ? px : 0; }
        if (s->dQc[j].px) { memcpy(s->dQc[j].px, o, px); s->dQc[j].key = s->dQkey[k][j]; s->dQc[j].ok = 1; }
        at += sizeof(QuadHdr) + px; n++;
    }
    if (any) { g_dgQuadMs += (now_ns() - q0) / 1e6; g_dgQuadN++; }
    *used += at;
    return n;
}
#endif

static void vk_composite_quad(Session *s, int r, int j, uint8_t *dst, uint32_t ew, uint32_t eh, int dstRgba) {
    uint32_t qw = s->vkQ[r][j].w, qh = s->vkQ[r][j].h;
    if (!s->vkQMap[r][j] || !qw || !qh) return;
    /* (primero se copia entero y en orden: leer salteado de la memoria de la GPU en Wine de 32 bits tardaba segundos) */
    static uint8_t *local; static size_t localSz;
    size_t need = (size_t)qw * qh * 4;
    if (need > localSz) { free(local); local = (uint8_t *)malloc(need); localSz = local ? need : 0; }
    if (!local) return;
    memcpy(local, s->vkQMap[r][j], need);
    const uint8_t *src = local;
    const float hw = s->vkQ[r][j].size.width * 0.5f, hh = s->vkQ[r][j].size.height * 0.5f;
    if (hw <= 0 || hh <= 0) return;
    const int swap = s->vkQ[r][j].rgba != dstRgba;
    const size_t rb = (size_t)ew * 2 * 4;
    for (int e = 0; e < 2; e++) {
        XrPosef qe = pmul(pinv(s->vkQ[r][j].eye[e]), s->vkQ[r][j].pose);
        XrVector3f c = qe.position;
        XrVector3f ux = qrot(qe.orientation, (XrVector3f){1, 0, 0}), uy = qrot(qe.orientation, (XrVector3f){0, 1, 0});
        XrVector3f n = qrot(qe.orientation, (XrVector3f){0, 0, 1});
        const XrFovf fv = s->vkQ[r][j].fov[e];
        float tl = tanf(fv.angleLeft), tr = tanf(fv.angleRight), tu = tanf(fv.angleUp), td = tanf(fv.angleDown);
        if (tr - tl < 1e-4f || tu - td < 1e-4f) continue;
        /* zona de la imagen que puede tocar el panel (sus 4 esquinas; si alguna queda detrás del ojo, toda) */
        int x0 = 0, y0 = 0, x1 = (int)ew, y1 = (int)eh, front = 1;
        float mnx = 1e9f, mxx = -1e9f, mny = 1e9f, mxy = -1e9f;
        for (int q = 0; q < 4; q++) {
            float sx = (q & 1) ? hw : -hw, sy = (q & 2) ? hh : -hh;
            XrVector3f p = { c.x + ux.x * sx + uy.x * sy, c.y + ux.y * sx + uy.y * sy, c.z + ux.z * sx + uy.z * sy };
            if (p.z > -1e-3f) { front = 0; break; }
            float tx = p.x / -p.z, ty = p.y / -p.z;
            if (tx < mnx) mnx = tx;
            if (tx > mxx) mxx = tx;
            if (ty < mny) mny = ty;
            if (ty > mxy) mxy = ty;
        }
        if (front) {
            x0 = (int)floorf((mnx - tl) / (tr - tl) * ew) - 1; x1 = (int)ceilf((mxx - tl) / (tr - tl) * ew) + 1;
            y0 = (int)floorf((tu - mxy) / (tu - td) * eh) - 1; y1 = (int)ceilf((tu - mny) / (tu - td) * eh) + 1;
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > (int)ew) x1 = (int)ew;
            if (y1 > (int)eh) y1 = (int)eh;
        }
        {   /* (diagnóstico, cada 5 s por panel: dónde queda respecto del ojo izquierdo y cuánto se ve) */
            static int64_t last[NQ];
            int64_t now = now_ns();
            if (e == 0 && now - last[j] > 5000000000LL) {
                last[j] = now;
                unsigned long asum = 0; for (size_t i = 3; i < need; i += 4 * 61) asum += src[i];
                logmsg("Panel %d: %ux%u, %.2fx%.2f m, centro en el ojo (%.2f, %.2f, %.2f) m, normal (%.2f, %.2f, %.2f), %s, zona %d..%d x %d..%d, opacidad media %lu, mezcla %d premult %d",
                       j + 1, qw, qh, hw * 2, hh * 2, c.x, c.y, c.z, n.x, n.y, n.z, front ? "delante" : "con esquinas detrás",
                       x0, x1, y0, y1, asum / (need / (4 * 61) + 1), s->vkQ[r][j].blend, s->vkQ[r][j].premul);
            }
        }
        if (x0 >= x1 || y0 >= y1) continue;
        const float cn = c.x * n.x + c.y * n.y + c.z * n.z;
        for (int py = y0; py < y1; py++) {
            float ty = tu - ((float)py + 0.5f) / eh * (tu - td);
            uint8_t *row = dst + (size_t)py * rb + (size_t)e * ew * 4;
            for (int px = x0; px < x1; px++) {
                float tx = tl + ((float)px + 0.5f) / ew * (tr - tl);
                float den = tx * n.x + ty * n.y - n.z;
                if (den > -1e-6f && den < 1e-6f) continue;
                float k = cn / den;
                if (k <= 0) continue;
                float rx = tx * k - c.x, ry = ty * k - c.y, rz = -k - c.z;
                float u = (rx * ux.x + ry * ux.y + rz * ux.z) / (2 * hw) + 0.5f;
                float v = 0.5f - (rx * uy.x + ry * uy.y + rz * uy.z) / (2 * hh);
                if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
                int sy = (int)(v * (float)qh), sx = (int)(u * (float)qw);
                if (s->vkQ[r][j].flip) sy = (int)qh - 1 - sy;
                const uint8_t *sp = src + ((size_t)sy * qw + (size_t)sx) * 4;
                uint8_t *dp = row + (size_t)px * 4;
                int sr = swap ? sp[2] : sp[0], sg = sp[1], sb = swap ? sp[0] : sp[2], a = sp[3];
                if (!s->vkQ[r][j].blend) { dp[0] = (uint8_t)sr; dp[1] = (uint8_t)sg; dp[2] = (uint8_t)sb; continue; }
                if (!s->vkQ[r][j].premul) { sr = sr * a / 255; sg = sg * a / 255; sb = sb * a / 255; }
                int ia = 255 - a;
                dp[0] = (uint8_t)(sr + dp[0] * ia / 255); dp[1] = (uint8_t)(sg + dp[1] * ia / 255); dp[2] = (uint8_t)(sb + dp[2] * ia / 255);
            }
        }
    }
}

/* Diagnóstico del temblor con Vulkan (solo si existe C:\questvrbridge\diag_cuadros.txt): a los ~20 s de juego se
 * guardan 120 cuadros seguidos (ojo izquierdo, achicado a la cuarta parte) en C:\questvrbridge\cuadros_diag, con la
 * pose de cada uno, para comparar cuánto se corre la imagen entre cuadros con cuánto giroAhora la cabeza. Una vez por sesión. */
static void vk_dump_frame(Session *s, int r, const uint8_t *img, uint32_t ew, uint32_t eh) {
#ifndef _WIN32
    (void)s; (void)r; (void)img; (void)ew; (void)eh;   /* (diagnóstico solo para Windows y la Mac) */
#else
    static int n = -1, frames, on = -1;
    if (on < 0) on = GetFileAttributesA("C:\\questvrbridge\\diag_cuadros.txt") != INVALID_FILE_ATTRIBUTES;
    if (!on || n >= 120) return;
    if (++frames < 1200) return;
    if (n < 0) { CreateDirectoryA("C:\\questvrbridge\\cuadros_diag", NULL); n = 0; logmsg("Diagnóstico: guardando 120 cuadros en C:\\questvrbridge\\cuadros_diag"); }
    uint32_t w = ew / 4, h = eh / 4;
    char name[96]; snprintf(name, sizeof name, "C:\\questvrbridge\\cuadros_diag\\c%03d.ppm", n);
    FILE *fp = fopen(name, "wb");
    if (!fp) { n = 120; return; }
    fprintf(fp, "P6\n%u %u\n255\n", w, h);
    const size_t rb = (size_t)ew * 2 * 4;
    int rgba = fmt_code(s->stFmt) != 0;
    unsigned char *line = (unsigned char *)malloc((size_t)w * 3);
    for (uint32_t y = 0; y < h && line; y++) {
        const uint8_t *row = img + (size_t)(y * 4) * rb;
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *p = row + (size_t)(x * 4) * 4;
            line[x * 3] = rgba ? p[0] : p[2]; line[x * 3 + 1] = p[1]; line[x * 3 + 2] = rgba ? p[2] : p[0];
        }
        fwrite(line, 1, (size_t)w * 3, fp);
    }
    free(line); fclose(fp);
    /* pose con la que se informó el cuadro, y la pose más nueva en este momento */
    XrQuaternionf qf = { 0, 0, 0, 1 }, qn;
    uint32_t idn;
    EnterCriticalSection(&g_lock);
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].id == s->stPose[r]) { qf = g_poseTrack[hh].eye[0].orientation; break; }
    qn = g_track.eye[0].orientation; idn = g_track.id;
    LeaveCriticalSection(&g_lock);
    logmsg("diag %03d t=%.1f id=%u q=%.5f,%.5f,%.5f,%.5f ahora id=%u q=%.5f,%.5f,%.5f,%.5f", n, now_ns() / 1e6, s->stPose[r],
           qf.x, qf.y, qf.z, qf.w, idn, qn.x, qn.y, qn.z, qn.w);
    n++;
#endif
}

static void vk_send_stage(Session *s, int r) {
    if (!s->stValid[r]) return;
    int64_t c0 = now_ns();
    if (vk.WaitForFences(s->vkDev, 1, &s->vkFence[r], VK_TRUE, 1000000000ULL) != VK_SUCCESS) {
        s->stValid[r] = 0; InterlockedIncrement(&g_mapFail); return;
    }
    g_sumMap += (now_ns() - c0) / 1e6;
    ShmHdr *sh = (ShmHdr *)g_shm;
    int ss = -1;
    for (int i = 0; i < SHM_SLOTS; i++) if (InterlockedCompareExchange(&sh->state[i], 2, 0) == 0) { ss = i; break; }
    if (ss < 0) {
        if (!g_shmFullSince) g_shmFullSince = now_ns();
        else if (now_ns() - g_shmFullSince > 1500000000LL) {
            g_shmFullSince = 0;
            closesocket(g_fsock); g_fsock = INVALID_SOCKET; g_fsockRetry = 0; g_shmMode = 0;
            logmsg("La Mac no libera los cuadros: rearmando la conexión de imágenes");
        }
        InterlockedIncrement(&g_statBusy); s->stValid[r] = 0; return;
    }
    g_shmFullSince = 0;
    uint32_t rb = s->stW * 2 * 4;
    uint8_t *dst = g_shm + SHM_HDR + (size_t)ss * SHM_SLOT_MAX;
    const uint8_t *src = (const uint8_t *)s->vkMap[r];
    if (!s->stFlip[r]) memcpy(dst, src, (size_t)rb * s->stH);
    else for (uint32_t y = 0; y < s->stH; y++) memcpy(dst + (size_t)y * rb, src + (size_t)(s->stH - 1 - y) * rb, rb);
    /* Paneles flotantes (menú, HUD): si la Mac sabe, se le mandan aparte (su imagen y dónde cae en cada ojo) y los
     * dibuja ella en la GPU, a la resolución del visor, después de agrandar la imagen del juego. Si no, se pegan acá. */
    uint32_t nqSent = 0;
    { int64_t q0 = now_ns(), any = 0;
      for (int j = 0; j < NQ; j++) any += s->vkQ[r][j].on;
      if (any) {
          size_t used = (size_t)rb * s->stH;
          for (int j = 0; j < NQ; j++) if (s->vkQ[r][j].on) {
              if (!g_ovMac) { vk_composite_quad(s, r, j, dst, s->stW, s->stH, fmt_code(s->stFmt) != 0); continue; }
              size_t px = (size_t)s->vkQ[r][j].w * s->vkQ[r][j].h * 4;
              if (used + sizeof(QuadHdr) + px > SHM_SLOT_MAX || !s->vkQMap[r][j]) break;
              QuadHdr *qh = (QuadHdr *)(dst + used);
              vk_quad_header(s, r, j, qh);
              memcpy(dst + used + sizeof(QuadHdr), s->vkQMap[r][j], px);
              used += sizeof(QuadHdr) + px; nqSent++;
          }
          g_dgQuadMs += (now_ns() - q0) / 1e6; g_dgQuadN++;
      } }
    vk_dump_frame(s, r, dst, s->stW, s->stH);
    g_sumCopy += (now_ns() - c0) / 1e6; g_nCopy++;
    s->stValid[r] = 0;
    MemoryBarrier();
    sh->state[ss] = 1;
    if (nqSent) shm_notify_quads(ss, s->stPose[r], fmt_code(s->stFmt), s->stW, s->stH, nqSent);
    else shm_notify(ss, s->stPose[r], fmt_code(s->stFmt), s->stW, s->stH);
}

#ifdef VRMIN_GPTK3
static void vk_gpu_source_write(const VrminSourceFile *f) {
    FILE *fp = fopen("C:\\questvrbridge\\vrmin_source.bin", "wb");
    if (!fp) return;
    fwrite(f, 1, sizeof *f, fp);
    fclose(fp);
}

/* Vulkan GPU path: the staging VkImage is ready on the GPU; publish the quads and hand the image
   handle to the macOS interposer, which blits it into the SBS IOSurface (no CPU readback/SHM). */
static void vk_gpu_send_stage(Session *s, int r) {
    int64_t c0 = now_ns();
    if (vk.WaitForFences(s->vkDev, 1, &s->vkFence[r], VK_TRUE, 1000000000ULL) != VK_SUCCESS) {
        InterlockedIncrement(&g_mapFail);
        return;
    }
    g_sumMap += (now_ns() - c0) / 1e6;
    static uint8_t *qbuf = NULL;
    if (!qbuf) qbuf = (uint8_t *)malloc(V2Q_BUF);
    uint32_t nq = 0;
    size_t used = 0;
    if (qbuf) {
        for (int j = 0; j < NQ; j++) if (s->vkQ[r][j].on && s->vkQMap[r][j]) {
            size_t px = (size_t)s->vkQ[r][j].w * s->vkQ[r][j].h * 4;
            if (used + sizeof(QuadHdr) + px > V2Q_BUF) break;
            QuadHdr *qh = (QuadHdr *)(qbuf + used);
            vk_quad_header(s, r, j, qh);
            memcpy(qbuf + used + sizeof(QuadHdr), s->vkQMap[r][j], px);
            used += sizeof(QuadHdr) + px;
            nq++;
        }
        v2q_publish(qbuf, used, nq);
    }
    VrminSourceFile f;
    memset(&f, 0, sizeof f);
    f.magic = 0x564B5257u;
    f.seq = ++g_vkSourceSeq;
    f.mask = 3;
    for (int e = 0; e < 2; e++) {
        VrminSourcePacket *p = &f.p[e];
        p->magic = 0x564B5256u;
        p->eye = (uint32_t)e;
        p->ptr = (uint64_t)s->vkStageImg[r];
        p->sub = 0;
        p->x = (uint32_t)e * s->stW; p->y = 0; p->w = s->stW; p->h = s->stH;
        p->flip = s->stFlip[r] ? 1 : 0;
        p->displayTime = s->stTime[r];
        p->poseId = s->stPose[r];
        memcpy(p->q, s->stQ[r], sizeof p->q);
    }
    vk_gpu_source_write(&f);
    InterlockedIncrement(&g_statSent);
}
#endif

static DWORD WINAPI vk_reader(void *arg) {
    Session *s = (Session *)arg;
    while (!s->vkStop) {
        WaitForSingleObject(s->vkEv, 100);
        while (!s->vkStop && s->vkPend[s->vkRp]) {
#ifdef VRMIN_GPTK3
            if (s->vkGpuFrame[s->vkRp]) vk_gpu_send_stage(s, s->vkRp);
            else
#endif
            vk_send_stage(s, s->vkRp);
            MemoryBarrier();
            InterlockedExchange(&s->vkPend[s->vkRp], 0);
            s->vkRp = (s->vkRp + 1) % STAGES;
        }
    }
    return 0;
}

/* Con qué pose se dibujó el cuadro: la que el juego dice en la capa (la pose de cada ojo). Se busca entre las
 * últimas poses entregadas la que coincide; si ninguna coincide, la del momento del cuadro. DOOM VFR dibuja con una
 * pose de un cuadro antes que el momento que informa: el visor corregía con la equivocada y la imagen temblaba. */
static uint32_t pose_id_for_layer(const XrCompositionLayerProjection *pl, XrTime displayTime) {
    uint32_t id;
    EnterCriticalSection(&g_lock);
    id = g_track.id;
    int hit = -1;
    for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { id = g_poseHist[hh].id; hit = hh; break; }
    InterlockedIncrement(hit >= 0 ? &g_dgPoseHit : &g_dgPoseMiss);
    {   /* ¿el juego ya pidió un cuadro posterior antes de entregar este? (OpenComposite adelantado un cuadro) */
        XrTime newest = displayTime; g_newestId = id;
        for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time > newest) { newest = g_poseHist[hh].time; g_newestId = g_poseHist[hh].id; }
        if (newest > displayTime) InterlockedIncrement(&g_dgAhead);
    }
    g_dgLayerFov = pl->views[0].fov; g_dgOurFov = g_track.fov[0];
    if (!g_vigia && pl->space) {
        int best = -1; float bd = 1e9f, dHit = 1e9f;
        for (int hh = 0; hh < POSE_HIST; hh++) {
            const Track *tr = &g_poseTrack[hh];
            if (!g_poseHist[hh].time || !tr->valid) continue;
            int vb;
            XrPosef eye = pmul(space_world((const Space *)pl->space, tr, &vb), pl->views[0].pose);
            if (!vb) continue;
            const XrQuaternionf a = eye.orientation, b = tr->eye[0].orientation;
            float dot = fabsf(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
            float dx = eye.position.x - tr->eye[0].position.x, dy = eye.position.y - tr->eye[0].position.y, dz = eye.position.z - tr->eye[0].position.z;
            float d = (1.0f - dot) + (dx * dx + dy * dy + dz * dz);
            if (hh == hit) dHit = d;
            if (d < bd) { bd = d; best = hh; }
        }
        /* (coincide de verdad: menos de ~0,5° y ~5 mm de diferencia) */
        if (best >= 0 && bd < 4e-5f && dHit >= 4e-5f) { id = g_poseHist[best].id; InterlockedIncrement(&g_dgPoseFix); }
    }
    LeaveCriticalSection(&g_lock);
    return id;
}

/* Vulkan por OpenComposite: OpenComposite copia la imagen del juego apenas este llama a Submit, y DOOM VFR y DXVK
 * (Half-Life 2) mandan a la GPU el dibujo del cuadro recién después: la copia se queda con el cuadro anterior
 * (confirmado comparando 120 cuadros de DOOM VFR con las poses: la imagen se corre como la pose de un cuadro antes). Se le
 * informa al visor la pose de hace «lag» cuadros (por defecto 1; se puede probar 0 o 2 sin recompilar escribiéndolo
 * en C:\questvrbridge\vk_lag.txt, se relee cada 2 s). Si no, el visor corrige con otra pose y tiembla al mover la cabeza. */
static uint32_t vk_lagged_id(uint32_t id) {
    static uint32_t hist[3]; static int lag = 1; static DWORD leido;
    DWORD now = GetTickCount();
    if (now - leido > 2000) {
        leido = now;
        FILE *fp = fopen("C:\\questvrbridge\\vk_lag.txt", "r");
        if (fp) { int v; if (fscanf(fp, "%d", &v) == 1 && v >= -1 && v <= 2 && v != lag) { lag = v; logmsg("Vulkan: pose de %d cuadro(s) antes", lag); } fclose(fp); }
    }
    hist[2] = hist[1]; hist[1] = hist[0]; hist[0] = id;
    if (lag < 0) return g_newestId ? g_newestId : id;   /* (-1: la del cuadro más nuevo ya pedido) */
    return hist[lag] ? hist[lag] : id;
}

/* Vulkan: copia los dos ojos (en la GPU) a memoria que se puede leer, lado a lado; lee la del cuadro
   anterior (ya terminó en la GPU) y la pasa a la memoria compartida con la Mac */
/* Copia sin cuadro de atraso (Vulkan por OpenComposite): OpenComposite copia la imagen del juego a nuestra
 * swapchain apenas el juego llama a Submit, antes de que el juego mande a la GPU el dibujo de ese cuadro, así que la
 * swapchain siempre tiene el cuadro anterior (por eso se le informaba al visor la pose de un cuadro antes). Ahora se
 * anota de qué imagen del juego copia OpenComposite (su vkCmdCopyImage), y nuestra copia se hace un poco después
 * (al empezar el cuadro siguiente, cuando el juego ya mandó el dibujo) directo desde esa imagen: un cuadro menos de
 * demora. Por ahora apagada (la imagen del juego todavía no estaba lista): se prueba con 1 en C:\questvrbridge\vk_diferido.txt. */
typedef struct { uint64_t dst, src; uint32_t layer; int64_t at; } OcCopy;
static OcCopy g_ocCopy[24];
static PFN_vkCmdCopyImage o_ocCmdCopyImage;
#ifdef _WIN32
static void VKAPI_CALL h_ocCmdCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageCopy *r) {
    if (n == 1 && r && !r->srcOffset.x && !r->srcOffset.y && !r->dstOffset.x && !r->dstOffset.y && sl == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        EnterCriticalSection(&g_lock);
        int k = -1, old = 0;
        for (int i = 0; i < 24; i++) {
            if (g_ocCopy[i].dst == (uint64_t)dst) { k = i; break; }
            if (g_ocCopy[i].at < g_ocCopy[old].at) old = i;
        }
        if (k < 0) k = old;
        g_ocCopy[k].dst = (uint64_t)dst; g_ocCopy[k].src = (uint64_t)src; g_ocCopy[k].layer = r->srcSubresource.baseArrayLayer; g_ocCopy[k].at = now_ns();
        LeaveCriticalSection(&g_lock);
    }
    o_ocCmdCopyImage(cb, src, sl, dst, dl, n, r);
}
#endif
static int oc_src_for(VkImage dst, VkImage *src, uint32_t *layer) {
    int ok = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < 24; i++)
        if (g_ocCopy[i].dst == (uint64_t)dst && now_ns() - g_ocCopy[i].at < 500000000LL) { *src = (VkImage)g_ocCopy[i].src; *layer = g_ocCopy[i].layer; ok = 1; break; }
    LeaveCriticalSection(&g_lock);
    return ok;
}
static int vk_diferido(void) {
    static int on = 0; static DWORD leido;   /* (apagada: en DOOM y Half-Life 2 la imagen tampoco está lista al empezar el cuadro siguiente y volvía el temblor) */
    DWORD now = GetTickCount();
    if (now - leido > 2000) {
        leido = now;
        FILE *fp = fopen("C:\\questvrbridge\\vk_diferido.txt", "r");
        int v = 0;
        if (fp) { if (fscanf(fp, "%d", &v) != 1) v = 0; fclose(fp); }
        if ((v != 0) != on) { on = v != 0; logmsg("Vulkan: copia sin cuadro de atraso %s", on ? "encendida" : "apagada"); }
    }
    return on && o_ocCmdCopyImage != NULL;
}
#ifdef _WIN32
static void hook_oc_vulkan(void) {
    static HMODULE hecho;
    HMODULE m = GetModuleHandleA("vrclient_x64.dll");
    if (!m) m = GetModuleHandleA("vrclient.dll");
    if (!m || m == hecho) return;
    hecho = m;
    void *o;
    if (patch_iat(m, "vulkan-1.dll", "vkCmdCopyImage", (void *)h_ocCmdCopyImage, &o)) { memcpy(&o_ocCmdCopyImage, &o, sizeof o); logmsg("OpenComposite: copias de imagen anotadas (Vulkan sin cuadro de atraso)"); }
}
#endif

static void vk_readback(Session *s, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq, XrTime displayTime, int diferido) {
    Swapchain *sc0 = (Swapchain *)pl->views[0].subImage.swapchain;
    if (!sc0 || !sc0->vimg[0]) return;
    if (sc0->dxgi != DXGI_FORMAT_R8G8B8A8_TYPELESS && sc0->dxgi != DXGI_FORMAT_B8G8R8A8_TYPELESS) return;
    int rw = pl->views[0].subImage.imageRect.extent.width, rh = pl->views[0].subImage.imageRect.extent.height;
    int flip = rh < 0;
    uint32_t ew = (uint32_t)(rw < 0 ? -rw : rw);
    uint32_t eh = (uint32_t)(rh < 0 ? -rh : rh);
    if (!ew || !eh || ew > 2560 || eh > 2560) { InterlockedIncrement(&g_skipFmt); return; }
#ifdef VRMIN_GPTK3
    int useGpu = 0;
    int64_t gpuC0 = 0;
    useGpu = vk_gpu_usable(s);
    if (useGpu) {
        if (!s->vkStageImg[0] || s->stW != ew || s->stH != eh || s->vkStageFmt != (VkFormat)sc0->format) {
            for (int q = 0; q < STAGES; q++) vk_stage_idle(s, q, 2000);
            vk.QueueWaitIdle(s->vkQueue);
            vk_gpu_free_stages(s);
            if (vk_gpu_alloc_stages(s, ew, eh, (VkFormat)sc0->format)) {
                s->stFmt = sc0->dxgi;
                logmsg("Imagen del juego (Vulkan, GPU): %ux%u por ojo (%s)%s", ew, eh, fmt_code(sc0->dxgi) ? "RGBA" : "BGRA", flip ? ", dada vuelta (se corrige)" : "");
            } else {
                s->vkGpuState = -1;
                useGpu = 0;
            }
        }
    }
#endif

#ifdef VRMIN_GPTK3
    if (!useGpu) {
#endif
        if (!shm_active()) {   /* (con Vulkan, los cuadros van solo por la memoria compartida) */
            if (g_shmMode < 0 && !s->vkWarned) { s->vkWarned = 1; logmsg("Vulkan: sin memoria compartida con la Mac no se pueden mandar los cuadros"); }
            InterlockedIncrement(&g_statBusy); return;
        }

        if (!s->vkBuf[0] || s->stW != ew || s->stH != eh || s->stFmt != sc0->dxgi) {
            vk.QueueWaitIdle(s->vkQueue);
            vk_free_buffers(s);
            VkBufferCreateInfo bc = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
            bc.size = (VkDeviceSize)ew * 2 * eh * 4; bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            for (int k = 0; k < STAGES; k++) {
                VkMemoryRequirements mr;
                VkMemoryAllocateInfo ma = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
                int ok = vk.CreateBuffer(s->vkDev, &bc, NULL, &s->vkBuf[k]) == VK_SUCCESS;
                if (ok) {
                    vk.GetBufferMemoryRequirements(s->vkDev, s->vkBuf[k], &mr);
                    int mt = vk_memtype(s, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
                    ma.allocationSize = mr.size; ma.memoryTypeIndex = (uint32_t)mt;
                    ok = mt >= 0 && vk.AllocateMemory(s->vkDev, &ma, NULL, &s->vkBufMem[k]) == VK_SUCCESS
                         && vk.BindBufferMemory(s->vkDev, s->vkBuf[k], s->vkBufMem[k], 0) == VK_SUCCESS
                         && vk.MapMemory(s->vkDev, s->vkBufMem[k], 0, VK_WHOLE_SIZE, 0, &s->vkMap[k]) == VK_SUCCESS;
                }
                if (!ok) { logmsg("Vulkan: no se pudo crear la memoria de lectura"); vk_free_buffers(s); return; }
            }
            s->stW = ew; s->stH = eh; s->stFmt = sc0->dxgi;
            logmsg("Imagen del juego (Vulkan): %ux%u por ojo (%s)%s", ew, eh, fmt_code(sc0->dxgi) ? "RGBA" : "BGRA", flip ? ", dada vuelta (se corrige)" : "");
        }
#ifdef VRMIN_GPTK3
    }
#endif

    /* 1) Copiar los dos ojos a la memoria de lectura (o a la imagen de paso en la GPU con GPTK 3) */
#ifdef VRMIN_GPTK3
    if (useGpu) vk_gpu_wait_slot();
    gpuC0 = now_ns();
#endif
    g_inside = "xrEndFrame: copiando ojos en la GPU (Vulkan)";
    int k = s->stNext;
    if (!vk_stage_idle(s, k, 30)) { InterlockedIncrement(&g_statBusy); return; }   /* (el hilo de lectura todavía la usa) */
    vk.WaitForFences(s->vkDev, 1, &s->vkFence[k], VK_TRUE, 1000000000ULL);
    VkImage imgs[2]; uint32_t layers[2]; VkBufferImageCopy reg[2];
    int sx[2], sy[2], sw[2], sh[2];
    int deJuego = diferido;   /* (los dos ojos se copian desde la imagen del juego) */
#ifdef VRMIN_GPTK3
    DXGI_FORMAT wantFmt = useGpu ? sc0->dxgi : s->stFmt;
#else
    DXGI_FORMAT wantFmt = s->stFmt;
#endif
    for (int e = 0; e < 2; e++) {
        const XrSwapchainSubImage *si = &pl->views[e].subImage;
        Swapchain *sc = (Swapchain *)si->swapchain;
        if (!sc || !sc->vimg[0] || sc->dxgi != wantFmt
#ifdef VRMIN_GPTK3
            || (useGpu && (VkFormat)sc->format != s->vkStageFmt)
#endif
            ) { InterlockedIncrement(&g_skipFmt); return; }
        int x = si->imageRect.offset.x, y = si->imageRect.offset.y;
        int w = si->imageRect.extent.width, h = si->imageRect.extent.height;
        if (w < 0) { x += w; w = -w; }
        if (h < 0) { y += h; h = -h; }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (w > (int)ew) w = (int)ew;
        if (h > (int)eh) h = (int)eh;
        if (x + w > (int)sc->w) w = (int)sc->w - x;
        if (y + h > (int)sc->h) h = (int)sc->h - y;
        if (w <= 0 || h <= 0) { InterlockedIncrement(&g_skipFmt); return; }
        imgs[e] = sc->vimg[sc->released]; layers[e] = si->imageArrayIndex;
        if (deJuego) {
            VkImage src; uint32_t sl;
            if (si->imageArrayIndex == 0 && oc_src_for(imgs[e], &src, &sl)) { imgs[e] = src; layers[e] = sl; }
            else deJuego = 0;
        }
        sx[e] = x; sy[e] = y; sw[e] = w; sh[e] = h;
        memset(&reg[e], 0, sizeof reg[e]);
        reg[e].bufferOffset = (VkDeviceSize)e * ew * 4;
        reg[e].bufferRowLength = ew * 2; reg[e].bufferImageHeight = eh;
        reg[e].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        reg[e].imageSubresource.baseArrayLayer = layers[e]; reg[e].imageSubresource.layerCount = 1;
        reg[e].imageOffset.x = x; reg[e].imageOffset.y = y;
        reg[e].imageExtent.width = (uint32_t)w; reg[e].imageExtent.height = (uint32_t)h; reg[e].imageExtent.depth = 1;
    }
    if (diferido && !deJuego)   /* (no se sabe de dónde copió OpenComposite: la de la swapchain, como antes) */
        for (int e = 0; e < 2; e++) { Swapchain *sc = (Swapchain *)pl->views[e].subImage.swapchain; imgs[e] = sc->vimg[sc->released]; layers[e] = pl->views[e].subImage.imageArrayIndex; }
    { static int dicho = -1; if (diferido && dicho != deJuego) { dicho = deJuego; logmsg(deJuego ? "Vulkan: se copia directo de la imagen del juego (sin cuadro de atraso)" : "Vulkan: no encontré la imagen del juego: copia con un cuadro de atraso"); } }
    /* (la imagen del juego ya está lista para copiar —así la deja para OpenComposite— y queda igual) */
    const VkImageLayout eyeL = deJuego ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    int nb = (imgs[1] == imgs[0] && layers[1] == layers[0]) ? 1 : 2;   /* (los dos ojos en la misma imagen y capa: un solo cambio) */
    VkImageMemoryBarrier toSrc[2 + NQ + 1], back[2 + NQ + 1];
    for (int e = 0; e < nb; e++) {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = imgs[e];
        b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        b.subresourceRange.levelCount = 1; b.subresourceRange.baseArrayLayer = layers[e]; b.subresourceRange.layerCount = 1;
        toSrc[e] = b; back[e] = b;
        toSrc[e].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; toSrc[e].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toSrc[e].oldLayout = eyeL; toSrc[e].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back[e].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; back[e].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        back[e].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; back[e].newLayout = eyeL;
    }
    /* paneles flotantes: su imagen también se copia a memoria que se puede leer, y se anota dónde está cada uno */
    VkBufferImageCopy qreg[NQ]; VkImage qimg[NQ]; int qn = 0, nbq = nb;
    Track tk; EnterCriticalSection(&g_lock); tk = g_track; LeaveCriticalSection(&g_lock);
    for (int j = 0; j < NQ; j++) s->vkQ[k][j].on = 0;
    for (int i = 0; i < nq && qn < NQ; i++) {
        const XrCompositionLayerQuad *ql = qls[i];
        Swapchain *qs = (Swapchain *)ql->subImage.swapchain;
        int qx = ql->subImage.imageRect.offset.x, qy = ql->subImage.imageRect.offset.y;
        int qw = ql->subImage.imageRect.extent.width, qh = ql->subImage.imageRect.extent.height;
        int qflip = qh < 0;   /* (alto negativo: la imagen viene dada vuelta) */
        if (qw < 0) { qx += qw; qw = -qw; }
        if (qh < 0) { qy += qh; qh = -qh; }
        if (!qs || !qs->vimg[0] || (qs->dxgi != DXGI_FORMAT_R8G8B8A8_TYPELESS && qs->dxgi != DXGI_FORMAT_B8G8R8A8_TYPELESS)
            || qx < 0 || qy < 0 || qw <= 0 || qh <= 0 || qx + qw > (int)qs->w || qy + qh > (int)qs->h || qw > 4096 || qh > 4096
            || !vk_quad_buffers(s, qn, (uint32_t)qw, (uint32_t)qh)) continue;
        int j = qn++;
        qimg[j] = qs->vimg[qs->released];
        uint32_t qlay = ql->subImage.imageArrayIndex;
        VkImageLayout qL = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        if (deJuego) { VkImage src; uint32_t sl; if (qlay == 0 && oc_src_for(qimg[j], &src, &sl)) { qimg[j] = src; qlay = sl; qL = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; } }
        memset(&qreg[j], 0, sizeof qreg[j]);
        qreg[j].bufferRowLength = (uint32_t)qw; qreg[j].bufferImageHeight = (uint32_t)qh;
        qreg[j].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        qreg[j].imageSubresource.baseArrayLayer = qlay; qreg[j].imageSubresource.layerCount = 1;
        qreg[j].imageOffset.x = qx; qreg[j].imageOffset.y = qy;
        qreg[j].imageExtent.width = (uint32_t)qw; qreg[j].imageExtent.height = (uint32_t)qh; qreg[j].imageExtent.depth = 1;
        toSrc[nbq] = toSrc[0]; toSrc[nbq].image = qimg[j]; toSrc[nbq].subresourceRange.baseArrayLayer = qlay; toSrc[nbq].oldLayout = qL;
        back[nbq] = back[0]; back[nbq].image = qimg[j]; back[nbq].subresourceRange.baseArrayLayer = qlay; back[nbq].newLayout = qL;
        nbq++;
        quad_meta(s, k, j, pl, ql, qs, qw, qh, qflip, &tk);
    }
#ifdef VRMIN_GPTK3
    if (useGpu) {
        VkImageMemoryBarrier sb = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        sb.srcQueueFamilyIndex = sb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        sb.image = s->vkStageImg[k];
        sb.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        sb.subresourceRange.levelCount = 1; sb.subresourceRange.baseArrayLayer = 0; sb.subresourceRange.layerCount = 1;
        sb.srcAccessMask = 0; sb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sb.oldLayout = sb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toSrc[nbq] = sb;
        back[nbq] = sb;
        back[nbq].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        back[nbq].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        nbq++;
    }
#endif
    VkCommandBuffer cb = s->vkCb[k];
    vk.ResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.BeginCommandBuffer(cb, &bi);
    vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, (uint32_t)nbq, toSrc);
#ifdef VRMIN_GPTK3
    if (useGpu) {
        VkImageCopy ireg[2];
        for (int e = 0; e < 2; e++) {
            memset(&ireg[e], 0, sizeof ireg[e]);
            ireg[e].srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ireg[e].srcSubresource.baseArrayLayer = layers[e]; ireg[e].srcSubresource.layerCount = 1;
            ireg[e].srcOffset.x = sx[e]; ireg[e].srcOffset.y = sy[e];
            ireg[e].dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ireg[e].dstSubresource.baseArrayLayer = 0; ireg[e].dstSubresource.layerCount = 1;
            ireg[e].dstOffset.x = (int32_t)(e * ew); ireg[e].dstOffset.y = 0;
            ireg[e].extent.width = (uint32_t)sw[e]; ireg[e].extent.height = (uint32_t)sh[e]; ireg[e].extent.depth = 1;
            vk.CmdCopyImage(cb, imgs[e], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->vkStageImg[k],
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ireg[e]);
        }
    } else
#endif
    for (int e = 0; e < 2; e++) vk.CmdCopyImageToBuffer(cb, imgs[e], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->vkBuf[k], 1, &reg[e]);
    for (int j = 0; j < qn; j++) vk.CmdCopyImageToBuffer(cb, qimg[j], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->vkQBuf[k][j], 1, &qreg[j]);
    VkBufferMemoryBarrier hb[1 + NQ];
    int hbN = 0;
#ifdef VRMIN_GPTK3
    if (!useGpu) {
#endif
        VkBufferMemoryBarrier x = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        x.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; x.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x.buffer = s->vkBuf[k]; x.size = VK_WHOLE_SIZE;
        hb[hbN++] = x;
#ifdef VRMIN_GPTK3
    }
#endif
    for (int j = 0; j < qn; j++) {
        VkBufferMemoryBarrier x = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        x.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; x.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x.buffer = s->vkQBuf[k][j]; x.size = VK_WHOLE_SIZE;
        hb[hbN++] = x;
    }
    vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                          0, NULL, (uint32_t)hbN, hb, (uint32_t)nbq, back);
    vk.EndCommandBuffer(cb);
    vk.ResetFences(s->vkDev, 1, &s->vkFence[k]);
    VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    sub.commandBufferCount = 1; sub.pCommandBuffers = &cb;
    if (vk.QueueSubmit(s->vkQueue, 1, &sub, s->vkFence[k]) != VK_SUCCESS) {
        /* (el fence quedó sin señal: se rearma para que el próximo uso no espere de más) */
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vk.DestroyFence(s->vkDev, s->vkFence[k], NULL); vk.CreateFence(s->vkDev, &fi, NULL, &s->vkFence[k]);
        InterlockedIncrement(&g_mapFail); return;
    }
    uint32_t id = deJuego ? pose_id_for_layer(pl, displayTime) : vk_lagged_id(pose_id_for_layer(pl, displayTime));
    s->stPose[k] = id;
    /* los paneles se proyectan con los ojos de la pose que se le informa al visor (la de la imagen): si no, temblaban
     * igual que antes la imagen */
    if (qn) quad_eyes(s, k, qn, pl, id);
#ifdef VRMIN_GPTK3
    s->vkGpuFrame[k] = useGpu;
    if (useGpu) {
        s->stTime[k] = (uint64_t)displayTime;
        XrQuaternionf o;
        EnterCriticalSection(&g_lock);
        o = g_track.eye[0].orientation;
        for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { o = g_poseTrack[hh].eye[0].orientation; break; }
        LeaveCriticalSection(&g_lock);
        s->stQ[k][0] = o.x; s->stQ[k][1] = o.y; s->stQ[k][2] = o.z; s->stQ[k][3] = o.w;
        s->stValid[k] = 0;
        g_sumCopy += (now_ns() - gpuC0) / 1e6; g_nCopy++;
    } else
#endif
    s->stValid[k] = 1;
    s->stFlip[k] = flip;
    s->stNext = (k + 1) % STAGES;

    /* 2) Leer la copia y pasarla a la memoria compartida: apenas la GPU termina este mismo cuadro (no el anterior:
     *    un cuadro menos de atraso al mover la cabeza, DOOM VFR mareaba), pero en un hilo aparte, para que el juego
     *    no se quede esperando a la GPU (con DOOM eso le bajaba los cuadros por segundo y la imagen temblaba) */
    if (!s->vkThread) {
        s->vkEv = CreateEventA(NULL, FALSE, FALSE, NULL);
        s->vkRp = k; s->vkStop = 0;
        s->vkThread = CreateThread(NULL, 0, vk_reader, s, 0, NULL);
    }
    InterlockedExchange(&s->vkPend[k], 1);
    SetEvent(s->vkEv);
}

/* La copia diferida: lo que mandó el juego en xrEndFrame (las capas, copiadas: sus punteros ya no valen después)
 * se copia de la GPU al empezar el cuadro siguiente (xrWaitFrame) */
static struct {
    int on; Session *s; XrTime t; int nq;
    XrCompositionLayerProjection pl; XrCompositionLayerProjectionView views[2];
    XrCompositionLayerQuad q[NQ];
} g_vkPend;
static void vk_flush_deferred(void) {
    if (!g_vkPend.on) return;
    g_vkPend.on = 0;
    if (!g_vkPend.s || !g_vkPend.s->vk) return;
    const XrCompositionLayerQuad *qls[NQ];
    for (int i = 0; i < g_vkPend.nq; i++) qls[i] = &g_vkPend.q[i];
    g_vkPend.pl.views = g_vkPend.views;
    vk_readback(g_vkPend.s, &g_vkPend.pl, qls, g_vkPend.nq, g_vkPend.t, 1);
}
static void vk_defer(Session *s, const XrCompositionLayerProjection *pl, const XrCompositionLayerQuad *const *qls, int nq, XrTime t) {
    vk_flush_deferred();   /* (si el juego no llamó a xrWaitFrame entre dos cuadros) */
    if (pl->viewCount < 2 || !pl->views) return;
    g_vkPend.s = s; g_vkPend.t = t; g_vkPend.pl = *pl; g_vkPend.pl.next = NULL;
    g_vkPend.views[0] = pl->views[0]; g_vkPend.views[1] = pl->views[1];
    g_vkPend.views[0].next = g_vkPend.views[1].next = NULL;
    g_vkPend.nq = nq;
    for (int i = 0; i < nq; i++) { g_vkPend.q[i] = *qls[i]; g_vkPend.q[i].next = NULL; }
    g_vkPend.on = 1;
}

#ifdef _WIN32
/* OpenGL: lee los dos ojos lado a lado con PBO (el del cuadro anterior ya terminó en la GPU) y los pasa a la
   memoria compartida con la Mac. OpenGL guarda las filas de abajo hacia arriba: se dan vuelta al copiar. */
static void gl_readback(Session *s, const XrCompositionLayerProjection *pl, XrTime displayTime) {
    Swapchain *sc0 = (Swapchain *)pl->views[0].subImage.swapchain;
    if (!sc0 || !sc0->isGl || sc0->dxgi != DXGI_FORMAT_R8G8B8A8_TYPELESS) return;
    int rw = pl->views[0].subImage.imageRect.extent.width, rh = pl->views[0].subImage.imageRect.extent.height;
    int flip = !(rh < 0);   /* (OpenGL: de abajo hacia arriba, salvo que la altura venga negativa) */
    uint32_t ew = (uint32_t)(rw < 0 ? -rw : rw), eh = (uint32_t)(rh < 0 ? -rh : rh);
    if (!ew || !eh || ew > 2560 || eh > 2560) { InterlockedIncrement(&g_skipFmt); return; }
    if (!shm_active()) {
        if (g_shmMode < 0 && !s->vkWarned) { s->vkWarned = 1; logmsg("OpenGL: sin memoria compartida con la Mac no se pueden mandar los cuadros"); }
        InterlockedIncrement(&g_statBusy); return;
    }
    GlPrev p;
    if (!gl_begin(s, &p)) { InterlockedIncrement(&g_mapFail); return; }
    GLint prevRead = 0, prevPack = 0, prevRow = 0;
    gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
    gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
    gl.GetIntegerv(GL_PACK_ROW_LENGTH, &prevRow);
    size_t size = (size_t)ew * 2 * eh * 4;
    if (!s->glPbo[0] || s->stW != ew || s->stH != eh) {
        if (s->glPbo[0]) gl.DeleteBuffers(STAGES, s->glPbo);
        for (int k = 0; k < STAGES; k++) { if (s->glSync[k]) gl.DeleteSync(s->glSync[k]); s->glSync[k] = NULL; s->stValid[k] = 0; }
        gl.GenBuffers(STAGES, s->glPbo);
        for (int k = 0; k < STAGES; k++) { gl.BindBuffer(GL_PIXEL_PACK_BUFFER, s->glPbo[k]); gl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)size, NULL, GL_STREAM_READ); }
        if (!s->glFbo) gl.GenFramebuffers(1, &s->glFbo);
        s->stW = ew; s->stH = eh; s->stFmt = sc0->dxgi;
        logmsg("Imagen del juego (OpenGL): %ux%u por ojo (RGBA)", ew, eh);
    }
    /* 1) Leer los dos ojos al PBO actual (la GPU lo hace sola; acá no se espera) */
    g_inside = "xrEndFrame: leyendo ojos (OpenGL)";
    int k = s->stNext;
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, s->glFbo);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, s->glPbo[k]);
    gl.PixelStorei(GL_PACK_ROW_LENGTH, (GLint)(ew * 2));
    int ok = 1;
    for (int e = 0; e < 2 && ok; e++) {
        const XrSwapchainSubImage *si = &pl->views[e].subImage;
        Swapchain *sc = (Swapchain *)si->swapchain;
        if (!sc || !sc->isGl || sc->dxgi != s->stFmt) { ok = 0; break; }
        int x = si->imageRect.offset.x, y = si->imageRect.offset.y, w = si->imageRect.extent.width, h = si->imageRect.extent.height;
        if (w < 0) { x += w; w = -w; }
        if (h < 0) { y += h; h = -h; }
        if (w > (int)ew) w = (int)ew;
        if (h > (int)eh) h = (int)eh;
        GLuint tex = sc->gltex[sc->released];
        if (sc->arraySize > 1) gl.FramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0, (GLint)si->imageArrayIndex);
        else gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.ReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, (void *)(uintptr_t)((size_t)e * ew * 4));
    }
    if (ok) {
        if (s->glSync[k]) gl.DeleteSync(s->glSync[k]);
        s->glSync[k] = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        uint32_t id = 0;
        EnterCriticalSection(&g_lock);
        id = g_track.id;
        for (int hh = 0; hh < POSE_HIST; hh++) if (g_poseHist[hh].time == displayTime) { id = g_poseHist[hh].id; break; }
        LeaveCriticalSection(&g_lock);
        s->stPose[k] = id; s->stValid[k] = 1; s->stFlip[k] = flip;
        s->stNext = (k + 1) % STAGES;
        /* 2) El PBO del cuadro anterior → memoria compartida */
        int r = s->stNext;
        ShmHdr *sh = (ShmHdr *)g_shm;
        int ss = -1;
        if (s->stValid[r]) for (int i = 0; i < SHM_SLOTS; i++) if (InterlockedCompareExchange(&sh->state[i], 2, 0) == 0) { ss = i; break; }
        if (s->stValid[r] && ss < 0) { InterlockedIncrement(&g_statBusy); s->stValid[r] = 0; }
        if (ss >= 0) {
            int64_t c0 = now_ns();
            if (s->glSync[r]) gl.ClientWaitSync(s->glSync[r], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, s->glPbo[r]);
            const uint8_t *src = (const uint8_t *)gl.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)size, GL_MAP_READ_BIT);
            g_sumMap += (now_ns() - c0) / 1e6;
            if (src) {
                uint32_t rb = s->stW * 2 * 4;
                uint8_t *dst = g_shm + SHM_HDR + (size_t)ss * SHM_SLOT_MAX;
                if (!s->stFlip[r]) memcpy(dst, src, (size_t)rb * s->stH);
                else for (uint32_t yy = 0; yy < s->stH; yy++) memcpy(dst + (size_t)yy * rb, src + (size_t)(s->stH - 1 - yy) * rb, rb);
                {   /* (diagnóstico: brillo medio de lo que llega, cada ~5 s) */
                    static int64_t ult;
                    if (now_ns() - ult > 5000000000LL) {
                        ult = now_ns();
                        uint64_t sum = 0, n = 0; uint32_t mx = 0;
                        size_t tot = (size_t)rb * s->stH;
                        for (size_t o = 0; o + 3 < tot; o += 4 * 61) { uint32_t v = dst[o] + dst[o + 1] + dst[o + 2]; sum += v; n++; if (v > mx) mx = v; }
                        logmsg("Diagnóstico: brillo medio de la imagen %.1f (máx %u, alfa al medio %u)", n ? sum / (3.0 * n) : 0.0, mx / 3, dst[((tot / 2) & ~(size_t)3) + 3]);
                    }
                }
                gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
                g_sumCopy += (now_ns() - c0) / 1e6; g_nCopy++;
                MemoryBarrier();
                sh->state[ss] = 1;
                shm_notify(ss, s->stPose[r], fmt_code(s->stFmt), s->stW, s->stH);
            } else { sh->state[ss] = 0; InterlockedIncrement(&g_mapFail); }
            s->stValid[r] = 0;
        }
    } else InterlockedIncrement(&g_skipFmt);
    gl.PixelStorei(GL_PACK_ROW_LENGTH, prevRow);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)prevPack);
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prevRead);
    gl_end(&p);
}
#endif

/* Anota en el registro las capas que manda el juego cada vez que cambian (cuántas, de qué tipo, su imagen y dónde
 * están), para ver en un reporte qué paneles llegan y cuáles no se pueden mostrar */
static void log_layers(const XrFrameEndInfo *info) {
    static uint32_t last; static int logged;
    uint32_t sig = info->layerCount * 2654435761u;
    for (uint32_t i = 0; i < info->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = info->layers[i];
        if (!l) continue;
        sig = sig * 31u + (uint32_t)l->type + (uint32_t)l->layerFlags * 7u;
        if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const XrCompositionLayerQuad *q = (const XrCompositionLayerQuad *)l;
            sig = sig * 31u + (uint32_t)(uintptr_t)q->subImage.swapchain + (uint32_t)q->subImage.imageRect.extent.width * 131u
                  + (uint32_t)q->subImage.imageRect.extent.height;
        }
    }
    if (sig == last || logged >= 60) return;
    last = sig; logged++;
    int nq = 0;
    logmsg("Capas del juego: %u", info->layerCount);
    for (uint32_t i = 0; i < info->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = info->layers[i];
        if (!l) { logmsg("  %u: vacía", i); continue; }
        if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) { logmsg("  %u: imagen 3D", i); continue; }
        if (l->type != XR_TYPE_COMPOSITION_LAYER_QUAD) { logmsg("  %u: tipo %d (no se muestra)", i, (int)l->type); continue; }
        const XrCompositionLayerQuad *q = (const XrCompositionLayerQuad *)l;
        const Swapchain *qs = (const Swapchain *)q->subImage.swapchain;
        const Space *sp = (const Space *)q->space;
        const char *where = !sp ? "?" : sp->isAction ? "control" : sp->ref == XR_REFERENCE_SPACE_TYPE_VIEW ? "cabeza"
                          : sp->ref == XR_REFERENCE_SPACE_TYPE_LOCAL ? "local" : "piso";
        logmsg("  %u: panel %d · imagen %ux%u formato %d · recorte %d,%d %dx%d · %.2fx%.2f m en (%.2f, %.2f, %.2f) respecto de %s · banderas 0x%x%s",
               i, nq, qs ? qs->w : 0, qs ? qs->h : 0, qs ? (int)qs->dxgi : -1,
               q->subImage.imageRect.offset.x, q->subImage.imageRect.offset.y, q->subImage.imageRect.extent.width, q->subImage.imageRect.extent.height,
               q->size.width, q->size.height, q->pose.position.x, q->pose.position.y, q->pose.position.z, where, (unsigned)q->layerFlags,
               nq >= NQ ? " · NO SE MUESTRA (demasiados paneles)" : "");
        nq++;
    }
}

#ifdef _WIN32
/* Cuadro con paneles y sin imagen 3D (OpenXR: fondo negro con los paneles encima; por ejemplo, la pantalla de carga de
 * The Lab). Se manda con los ojos en negro y los paneles, como cualquier cuadro: si no, el visor seguiría mostrando la
 * última escena con los paneles pegados encima. Los ojos (ubicación, campo de visión, recorte) son los del último
 * cuadro con imagen 3D. Solo D3D11. */
static XrSpace g_lastProjSpace;
static Swapchain g_black;
static void d3d_remember_views(const XrCompositionLayerProjection *pl) {
    memcpy(g_lastViews, pl->views, sizeof g_lastViews);
    g_lastProjSpace = pl->space;
    g_haveLastViews = 1;
}
static void d3d_black_frame(Session *s, const XrCompositionLayerQuad *const *qls, int nq, XrTime displayTime) {
    Swapchain *sc0 = (Swapchain *)g_lastViews[0].subImage.swapchain;
    if (!g_haveLastViews || !sc0 || !sc0->img[0]) return;
    if (!g_black.img[0] || g_black.w != sc0->w || g_black.h != sc0->h || g_black.dxgi != sc0->dxgi || g_black.arraySize != sc0->arraySize) {
        if (g_black.img[0]) ID3D11Texture2D_Release(g_black.img[0]);
        memset(&g_black, 0, sizeof g_black);
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = sc0->w; d.Height = sc0->h; d.MipLevels = 1; d.ArraySize = sc0->arraySize ? sc0->arraySize : 1;
        d.Format = sc0->dxgi; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        void *zero = calloc((size_t)sc0->w * sc0->h, 4);
        D3D11_SUBRESOURCE_DATA init[16];
        for (UINT i = 0; i < d.ArraySize && i < 16; i++) { init[i].pSysMem = zero; init[i].SysMemPitch = sc0->w * 4; init[i].SysMemSlicePitch = 0; }
        HRESULT hr = zero && d.ArraySize <= 16 ? ID3D11Device_CreateTexture2D(s->dev, &d, init, &g_black.img[0]) : E_OUTOFMEMORY;
        free(zero);
        if (FAILED(hr)) { g_black.img[0] = NULL; logmsg("Cuadro sin imagen 3D: no se pudo crear la imagen negra (0x%08lx)", (unsigned long)hr); return; }
        g_black.format = sc0->format; g_black.dxgi = sc0->dxgi; g_black.w = sc0->w; g_black.h = sc0->h;
        g_black.arraySize = d.ArraySize; g_black.mips = 1; g_black.count = 1;
    }
    XrCompositionLayerProjectionView v[2];
    memcpy(v, g_lastViews, sizeof v);
    v[0].subImage.swapchain = v[1].subImage.swapchain = (XrSwapchain)&g_black;
    XrCompositionLayerProjection pl = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    pl.space = g_lastProjSpace; pl.viewCount = 2; pl.views = v;
    EnterCriticalSection(&g_gpuLock);
    readback(s, &pl, qls, nq, displayTime);
    LeaveCriticalSection(&g_gpuLock);
}
#endif

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEndFrame(XrSession session, const XrFrameEndInfo *info) {
    Session *s = (Session *)session;
    g_inside = "xrEndFrame";
#ifdef _WIN32
#ifdef VRMIN_GPTK3
    gptk_reap_ready();
#endif
#endif
    int hadProj = 0;
    InterlockedExchangeAdd(&g_layers, (LONG)info->layerCount);
    log_layers(info);
    for (uint32_t i = 0; i < info->layerCount; i++) {
        if (info->layers[i] && info->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) hadProj = 1;
    }
    if (!hadProj) InterlockedIncrement(&g_noProj);
    for (uint32_t i = 0; i < info->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = info->layers[i];
        if (l && l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const XrCompositionLayerProjection *pl = (const XrCompositionLayerProjection *)l;
            if (pl->viewCount >= 2) {
                if (!s->loggedRects) {
                    s->loggedRects = 1;
                    for (int e = 0; e < 2; e++) {
                        const XrSwapchainSubImage *si = &pl->views[e].subImage;
                        logmsg("Ojo %d: swapchain %p capa %u rect %d,%d %dx%d", e, (void *)si->swapchain, si->imageArrayIndex,
                               si->imageRect.offset.x, si->imageRect.offset.y, si->imageRect.extent.width, si->imageRect.extent.height);
                    }
                    logmsg("Ajuste multi-pass consultado por el juego %ld veces", (long)g_hookHits);
                }
                const XrCompositionLayerQuad *qls[NQ]; int nq = 0;   /* (los paneles flotantes, en orden) */
                for (uint32_t j = 0; j < info->layerCount && nq < NQ; j++)
                    if (info->layers[j] && info->layers[j]->type == XR_TYPE_COMPOSITION_LAYER_QUAD) qls[nq++] = (const XrCompositionLayerQuad *)info->layers[j];
                if (s->vk) {
                    if (vk_diferido()) vk_defer(s, pl, qls, nq, info->displayTime);   /* (se copia al empezar el cuadro siguiente) */
                    else { vk_flush_deferred(); vk_readback(s, pl, qls, nq, info->displayTime, 0); }
                }
#ifdef _WIN32
                else if (s->gl) gl_readback(s, pl, info->displayTime);
                else {
#ifdef VRMIN_GPTK3
                    gptk_load_direct();
                    if (g_gptkDirectFn) {
                        /* Asynchronous freeze: copy + event query are issued here, but the CPU does not
                           wait for the GPU. The query is polled on the next runtime calls; the image and
                           its pose stay paired in the pending slot until the GPU copy is complete. */
                        gptk_queue_frame(s, pl, info->displayTime);
                    } else {
                    static void *prevSrc[2]; static UINT prevSub[2]; static uint32_t prevPid[2];
                    static uint32_t prevX[2], prevY[2], prevW[2], prevH[2];
                    static int prevFlip[2];
                    static float prevQ[2][4];
                    {
                        /* The packet flip flag means "texture rows are upside down" (the same signal the
                           shared-memory readback uses): a negative imageRect height. The interposer
                           inverts iff this flag is set, in both its shader and verbatim paths. */
                        for (int e = 0; e < 2; e++)
                            if (prevSrc[e]) { g_src_pid = prevPid[e]; memcpy(g_src_q, prevQ[e], sizeof g_src_q); vrmin_send_source(e, prevSrc[e], prevSub[e], prevX[e], prevY[e], prevW[e], prevH[e], prevFlip[e]); }
                        vrmin_source_commit();
                    }
                    {
                        /* Freeze this frame's pixels into our own staging texture (the same copy the
                           shared-memory readback makes) and hand the interposer that texture with this
                           frame's pose: the game cannot overwrite it afterwards. */
                        static ID3D11Texture2D *prevStage[3];
                        static int prevStageW = 0, prevStageH = 0, prevStageNext = 0;
                        static DXGI_FORMAT prevStageFmt = DXGI_FORMAT_UNKNOWN;
                        Swapchain *sc0 = (Swapchain *)pl->views[0].subImage.swapchain;
                        int ew0 = pl->views[0].subImage.imageRect.extent.width;
                        int eh0 = pl->views[0].subImage.imageRect.extent.height;
                        if (ew0 < 0) ew0 = -ew0;
                        if (eh0 < 0) eh0 = -eh0;
                        int frozen = 0;
                        if (sc0 && ew0 > 0 && eh0 > 0 && ew0 <= 4096 && eh0 <= 4096) {
                            if (!prevStage[0] || prevStageW != ew0 || prevStageH != eh0 || prevStageFmt != sc0->dxgi) {
                                for (int k = 0; k < 3; k++) { if (prevStage[k]) ID3D11Texture2D_Release(prevStage[k]); prevStage[k] = NULL; }
                                D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
                                d.Width = ew0 * 2; d.Height = eh0; d.MipLevels = 1; d.ArraySize = 1;
                                d.Format = sc0->dxgi; d.SampleDesc.Count = 1;
                                d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                                for (int k = 0; k < 3; k++)
                                    ID3D11Device_CreateTexture2D(s->dev, &d, NULL, &prevStage[k]);
                                prevStageW = ew0; prevStageH = eh0; prevStageFmt = sc0->dxgi;
                            }
                            typedef void (__attribute__((ms_abi)) *vrmin_direct_fn)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int, uint32_t, const float *,
                        void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int, uint32_t, const float *, uint64_t, uint32_t);
                            typedef void (__attribute__((ms_abi)) *vrmin_wait_fn)(void);
                            static vrmin_direct_fn directFn = NULL;
                            static vrmin_wait_fn waitFn = NULL;
                            static int directTried = 0;
                            if (!directTried) {
                                directTried = 1;
#ifdef _WIN64
                                HANDLE hf = CreateFileA("C:\\questvrbridge\\vrmin_direct.txt", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                                if (hf != INVALID_HANDLE_VALUE) {
                                    char abuf[128] = { 0 }; DWORD rd = 0;
                                    if (ReadFile(hf, abuf, sizeof(abuf) - 1, &rd, NULL) && rd) {
                                        directFn = (vrmin_direct_fn)(void *)(uintptr_t)strtoull(abuf, NULL, 16);
                                        const char *nl = strchr(abuf, '\n');
                                        if (nl) waitFn = (vrmin_wait_fn)(void *)(uintptr_t)strtoull(nl + 1, NULL, 16);
                                    }
                                    CloseHandle(hf);
                                }
#endif
                                logmsg("[vrmin] direct source apply fn=%p", (void *)directFn);
                            }
                            /* Natural backpressure like the shared-memory slot wait: wait for a free
                               pipeline slot before freezing the next frame. */
                            if (waitFn) waitFn();
                            int k = prevStageNext; prevStageNext = (k + 1) % 3;
                            if (prevStage[k] && copy_eyes(s, pl, prevStage[k], ew0, eh0, sc0->dxgi)) {
                                ID3D11DeviceContext_Flush(s->ctx);
                                /* Wait for the D3D11 copy into staging to finish on the GPU before the
                                   interposer reads it: the interposer blits on its own Metal queue and
                                   must not read the previous contents of the staging slot. */
                                {
                                    static ID3D11Query *copyQ = NULL;
                                    if (!copyQ) {
                                        D3D11_QUERY_DESC qd; qd.Query = D3D11_QUERY_EVENT; qd.MiscFlags = 0;
                                        ID3D11Device_CreateQuery(s->dev, &qd, &copyQ);
                                    }
                                    if (copyQ) {
                                        ID3D11DeviceContext_End(s->ctx, (ID3D11Asynchronous *)copyQ);
                                        ID3D11DeviceContext_Flush(s->ctx);
                                        for (int spin = 0; spin < 200000; spin++) {
                                            BOOL done = FALSE;
                                            HRESULT hr = ID3D11DeviceContext_GetData(s->ctx, (ID3D11Asynchronous *)copyQ, &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH);
                                            if (hr == S_OK && done) break;
                                            if (hr != S_OK && hr != S_FALSE) break;
                                            Sleep(0);
                                        }
                                    }
                                }
                                frozen = 1;
                                int flipAll = pl->views[0].subImage.imageRect.extent.height < 0;
                                for (uint32_t e = 0; e < 2 && e < pl->viewCount; e++) {
                                    prevSrc[e] = (void *)prevStage[k]; prevSub[e] = 0;
                                    prevFlip[e] = flipAll;
                                    { uint32_t pidNow = 0; Track trk; memset(&trk, 0, sizeof trk);
                                      pidNow = pose_track_for_layer(pl, info->displayTime, &trk); prevPid[e] = pidNow;
                                      prevQ[e][0] = trk.eye[0].orientation.x; prevQ[e][1] = trk.eye[0].orientation.y;
                                      prevQ[e][2] = trk.eye[0].orientation.z; prevQ[e][3] = trk.eye[0].orientation.w;
                                    }
                                    prevX[e] = e * (uint32_t)ew0; prevY[e] = 0;
                                    prevW[e] = (uint32_t)ew0; prevH[e] = (uint32_t)eh0;
                                }
                                if (directFn) {
                                    directFn(prevSrc[0], prevSub[0], prevX[0], prevY[0], prevW[0], prevH[0], prevFlip[0], prevPid[0], prevQ[0],
                                             prevSrc[1], prevSub[1], prevX[1], prevY[1], prevW[1], prevH[1], prevFlip[1], prevPid[1], prevQ[1],
                                             (uint64_t)info->displayTime, vrmin_fovk_milli());
                                    prevSrc[0] = NULL; prevSrc[1] = NULL;   /* applied directly: no file packet next frame */
                                }
                            }
                        }
                        if (!frozen) { prevSrc[0] = NULL; prevSrc[1] = NULL; }
                    }
                    }
#endif
                    d3d_remember_views(pl);
                    EnterCriticalSection(&g_gpuLock);
                    readback(s, pl, qls, nq, info->displayTime);
                    LeaveCriticalSection(&g_gpuLock);
                }
#endif
                break;
            }
        }
    }
#ifdef _WIN32
    if (!hadProj && !s->vk && !s->gl && s->dev) {
        const XrCompositionLayerQuad *qls[NQ]; int nq = 0;
        for (uint32_t j = 0; j < info->layerCount && nq < NQ; j++)
            if (info->layers[j] && info->layers[j]->type == XR_TYPE_COMPOSITION_LAYER_QUAD) qls[nq++] = (const XrCompositionLayerQuad *)info->layers[j];
        if (nq) d3d_black_frame(s, qls, nq, info->displayTime);
    }
#endif
    g_lastEndFrame = now_ns();
    if (g_waitEnd) { g_sumGame += (g_lastEndFrame - g_waitEnd) / 1e6; g_nGame++; }
    g_inside = "fuera del runtime (en el juego)";
    InterlockedIncrement(&g_perfFrames);
    if (!g_perfT0) g_perfT0 = g_lastEndFrame;
    else if (g_lastEndFrame - g_perfT0 > 1000000000LL) {
        double secs = (g_lastEndFrame - g_perfT0) / 1e9;
        char js[256];
        int n = snprintf(js, sizeof js, "{\"fps\":%.0f,\"hz\":%d,\"espera\":%.2f,\"juego\":%.2f,\"copia\":%.2f,\"gpu\":%.2f}",
                         g_perfFrames / secs, g_fps, g_nWait ? g_sumWait / g_nWait : 0.0, g_nGame ? g_sumGame / g_nGame : 0.0, g_nCopy ? g_sumCopy / g_nCopy : 0.0, g_nCopy ? g_sumMap / g_nCopy : 0.0);
        if (n > 0) send_packet(7, js, (uint32_t)n, NULL, 0);
        g_perfFrames = 0; g_sumWait = g_sumGame = g_sumCopy = g_sumMap = 0; g_nWait = g_nGame = g_nCopy = 0;
        g_perfT0 = g_lastEndFrame;
    }
    if (++s->frameCount == 1) { logmsg("Primer cuadro del juego recibido (%u capas)", info->layerCount); g_statT0 = now_ns(); }
    InterlockedIncrement(&g_statSubmitted);
    int64_t tnow = now_ns();
    if (g_statT0 && tnow - g_statT0 > 5000000000LL) {
        double secs = (tnow - g_statT0) / 1e9;
        logmsg("Juego: %.0f cuadros/s dibujados, %.0f/s enviados a la Mac, %.0f/s descartados (red ocupada)%s | sin conexión %ld, formato %ld, lectura GPU falló %ld (0x%08lx) | cuadros sin imagen 3D %ld, capas %ld",
               g_statSubmitted / secs, g_statSent / secs, g_statBusy / secs, g_sock == INVALID_SOCKET ? " [SIN CONEXIÓN]" : "",
               (long)g_skipNoSock, (long)g_skipFmt, (long)g_mapFail, (unsigned long)g_lastMapHr, (long)g_noProj, (long)g_layers);
        logmsg("Diagnóstico controles: ubicaciones bien %ld / mal %ld · pose activa (sin mano/izq/der) %ld/%ld/%ld, inactiva %ld/%ld/%ld · manos válidas izq %d der %d",
               g_dgLocOk, g_dgLocBad, g_dgPoseOn[0], g_dgPoseOn[1], g_dgPoseOn[2], g_dgPoseOff[0], g_dgPoseOff[1], g_dgPoseOff[2], g_track.handValid[0], g_track.handValid[1]);
        g_dgLocOk = g_dgLocBad = 0; for (int q = 0; q < 3; q++) g_dgPoseOn[q] = g_dgPoseOff[q] = 0;
        if (g_dgPoseHit + g_dgPoseMiss) logmsg("Diagnóstico poses: %ld cuadros con su pose, %ld sin ella · %ld corregidos con la pose de la capa · %ld con un cuadro posterior ya pedido · espera de la copia %.1f ms promedio",
                                               g_dgPoseHit, g_dgPoseMiss, g_dgPoseFix, g_dgAhead, g_nCopy ? g_sumMap / g_nCopy : 0.0);
        if (g_dgQuadN) { logmsg("Paneles flotantes: %ld cuadros, %.1f ms promedio pegándolos", g_dgQuadN, g_dgQuadMs / g_dgQuadN); g_dgQuadN = 0; g_dgQuadMs = 0; }
        if (g_dgPoseHit + g_dgPoseMiss) {
            const float r = 57.29578f; const XrFovf a = g_dgLayerFov, b = g_dgOurFov;
            logmsg("Diagnóstico campo de visión (ojo izq., grados): juego %.1f/%.1f/%.1f/%.1f · visor %.1f/%.1f/%.1f/%.1f · recorte %.2f",
                   a.angleLeft * r, a.angleRight * r, a.angleUp * r, a.angleDown * r, b.angleLeft * r, b.angleRight * r, b.angleUp * r, b.angleDown * r, g_fovK);
        }
        g_dgPoseHit = g_dgPoseMiss = g_dgPoseFix = g_dgAhead = 0;
        g_statSubmitted = g_statSent = g_statBusy = 0;
        g_skipNoSock = g_skipFmt = g_mapFail = g_noProj = g_layers = 0;
        g_statT0 = tnow;
    }
    return XR_SUCCESS;
}

/* --- Acciones --- */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateActionSet(XrInstance i, const XrActionSetCreateInfo *ci, XrActionSet *out) {
    (void)i;
    ActionSet *as = calloc(1, sizeof *as);
    FILL_STR(as->name, ci->actionSetName);
    *out = (XrActionSet)as;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroyActionSet(XrActionSet a) { (void)a; return XR_SUCCESS; }

XRAPI_ATTR XrResult XRAPI_CALL rt_xrCreateAction(XrActionSet set, const XrActionCreateInfo *ci, XrAction *out) {
    Action *a = calloc(1, sizeof *a);
    a->type = ci->actionType;
    a->set = (ActionSet *)set;
    FILL_STR(a->name, ci->actionName);
    a->nsub = (int)(ci->countSubactionPaths < 8 ? ci->countSubactionPaths : 8);
    for (int k = 0; k < a->nsub; k++) a->sub[k] = ci->subactionPaths[k];
    EnterCriticalSection(&g_lock);
    if (g_nactions < MAX_ACTIONS) g_actions[g_nactions++] = a;
    LeaveCriticalSection(&g_lock);
    *out = (XrAction)a;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrDestroyAction(XrAction a) { (void)a; return XR_SUCCESS; }

XRAPI_ATTR XrResult XRAPI_CALL rt_xrSuggestInteractionProfileBindings(XrInstance i, const XrInteractionProfileSuggestedBinding *sb) {
    (void)i;
    EnterCriticalSection(&g_lock);
    for (uint32_t k = 0; k < sb->countSuggestedBindings; k++) {
        Action *a = (Action *)sb->suggestedBindings[k].action;
        if (a->nall < MAX_BIND) {
            a->all[a->nall].profile = sb->interactionProfile;
            a->all[a->nall].binding = sb->suggestedBindings[k].binding;
            a->nall++;
        }
    }
    LeaveCriticalSection(&g_lock);
    logmsg("Bindings sugeridos para %s (%u)", path_str(sb->interactionProfile), sb->countSuggestedBindings);
#ifdef _WIN32
    if (sb->countSuggestedBindings >= 10) g_realBindingsAt = now_ns();   /* (OpenComposite ya armó los controles de verdad) */
#endif
    return XR_SUCCESS;
}

static const char *g_profilePref[] = {
    "/interaction_profiles/oculus/touch_controller",
    "/interaction_profiles/meta/touch_controller_plus",
    "/interaction_profiles/meta/touch_plus_controller",
    "/interaction_profiles/meta/touch_pro_controller",
    "/interaction_profiles/valve/index_controller",
    "/interaction_profiles/htc/vive_controller",
    "/interaction_profiles/microsoft/motion_controller",
    "/interaction_profiles/khr/simple_controller",
};

XRAPI_ATTR XrResult XRAPI_CALL rt_xrAttachSessionActionSets(XrSession session, const XrSessionActionSetsAttachInfo *info) {
    (void)info;
    Session *s = (Session *)session;
    EnterCriticalSection(&g_lock);
    s->profile = XR_NULL_PATH;
    /* Emular Vive: si el juego tiene controles de Vive, se eligen esos (el stick hace de trackpad) */
    if (g_vive) {
        XrPath vp = intern_path("/interaction_profiles/htc/vive_controller");
        for (int k = 0; k < g_nactions && !s->profile; k++)
            for (int j = 0; j < g_actions[k]->nall; j++)
                if (g_actions[k]->all[j].profile == vp) { s->profile = vp; break; }
    }
    /* Emular Index: si el juego tiene controles de Index, se eligen esos (dedos y botones como en un Index) */
    if (g_index && !s->profile) {
        XrPath ip = intern_path("/interaction_profiles/valve/index_controller");
        for (int k = 0; k < g_nactions && !s->profile; k++)
            for (int j = 0; j < g_actions[k]->nall; j++)
                if (g_actions[k]->all[j].profile == ip) { s->profile = ip; break; }
    }
    for (size_t p = 0; p < sizeof g_profilePref / sizeof g_profilePref[0] && !s->profile; p++) {
        XrPath pp = intern_path(g_profilePref[p]);
        for (int k = 0; k < g_nactions && !s->profile; k++)
            for (int j = 0; j < g_actions[k]->nall; j++)
                if (g_actions[k]->all[j].profile == pp) { s->profile = pp; break; }
    }
    LeaveCriticalSection(&g_lock);
    logmsg("Perfil de controles elegido: %s", s->profile ? path_str(s->profile) : "(ninguno)");
    XrEventDataInteractionProfileChanged e = { XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED };
    e.session = session;
    push_event(&e, sizeof e);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetCurrentInteractionProfile(XrSession session, XrPath topLevel, XrInteractionProfileState *st) {
    (void)topLevel;
    Session *s = (Session *)session;
    st->interactionProfile = s->profile;
    return XR_SUCCESS;
}

static int sub_index(XrPath p) {
    if (p == XR_NULL_PATH) return 0;
    const char *s = path_str(p);
    if (!strcmp(s, "/user/hand/left")) return 1;
    if (!strcmp(s, "/user/hand/right")) return 2;
    return -1;
}

static void eval_action(Session *s, Action *a, const Track *t, XrTime now) {
    for (int si = 0; si < 3; si++) {
        float best[2] = { 0, 0 }; int active = 0;
        const char *filter = si == 1 ? "/user/hand/left/" : si == 2 ? "/user/hand/right/" : "";
        for (int j = 0; j < a->nall; j++) {
            if (a->all[j].profile != s->profile) continue;
            const char *b = path_str(a->all[j].binding);
            if (filter[0] && strncmp(b, filter, strlen(filter))) continue;
            float v[2]; int isPose;
            if (!input_value(t, b, v, &isPose)) continue;
            int hand = strstr(b, "/user/hand/left") ? 0 : 1;
            if (!t->valid || !t->handValid[hand]) continue;
            active = 1;
            if (a->type == XR_ACTION_TYPE_VECTOR2F_INPUT) {
                if (v[0]*v[0] + v[1]*v[1] > best[0]*best[0] + best[1]*best[1]) { best[0] = v[0]; best[1] = v[1]; }
            } else if (fabsf(v[0]) > fabsf(best[0])) best[0] = v[0];
        }
        if (a->type == XR_ACTION_TYPE_BOOLEAN_INPUT) best[0] = best[0] > 0.5f ? 1.0f : 0.0f;
        a->prev[si][0] = a->cur[si][0]; a->prev[si][1] = a->cur[si][1];
        a->cur[si][0] = best[0]; a->cur[si][1] = best[1];
        if (a->cur[si][0] != a->prev[si][0] || a->cur[si][1] != a->prev[si][1]) a->changeTime[si] = now;
        a->active[si] = active;
    }
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrSyncActions(XrSession session, const XrActionsSyncInfo *info) {
    g_inside = "xrSyncActions";
    (void)info;
    Session *s = (Session *)session;
    if (s->state != XR_SESSION_STATE_FOCUSED) return XR_SESSION_NOT_FOCUSED;
    Track t;
    EnterCriticalSection(&g_lock);
    t = g_track;
    XrTime now = now_ns();
    for (int k = 0; k < g_nactions; k++) eval_action(s, g_actions[k], &t, now);
    LeaveCriticalSection(&g_lock);
    return XR_SUCCESS;
}

static int get_si(Action *a, XrPath sub) {
    int si = sub_index(sub);
    (void)a;
    return si;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetActionStateBoolean(XrSession s, const XrActionStateGetInfo *gi, XrActionStateBoolean *st) {
    (void)s;
    Action *a = (Action *)gi->action;
    if (a->type != XR_ACTION_TYPE_BOOLEAN_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    int si = get_si(a, gi->subactionPath); if (si < 0) return XR_ERROR_PATH_UNSUPPORTED;
    EnterCriticalSection(&g_lock);
    st->currentState = a->cur[si][0] > 0.5f;
    st->changedSinceLastSync = (a->cur[si][0] > 0.5f) != (a->prev[si][0] > 0.5f);
    st->lastChangeTime = a->changeTime[si];
    st->isActive = a->active[si];
    LeaveCriticalSection(&g_lock);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetActionStateFloat(XrSession s, const XrActionStateGetInfo *gi, XrActionStateFloat *st) {
    (void)s;
    Action *a = (Action *)gi->action;
    if (a->type != XR_ACTION_TYPE_FLOAT_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    int si = get_si(a, gi->subactionPath); if (si < 0) return XR_ERROR_PATH_UNSUPPORTED;
    EnterCriticalSection(&g_lock);
    st->currentState = a->cur[si][0];
    st->changedSinceLastSync = a->cur[si][0] != a->prev[si][0];
    st->lastChangeTime = a->changeTime[si];
    st->isActive = a->active[si];
    LeaveCriticalSection(&g_lock);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetActionStateVector2f(XrSession s, const XrActionStateGetInfo *gi, XrActionStateVector2f *st) {
    (void)s;
    Action *a = (Action *)gi->action;
    if (a->type != XR_ACTION_TYPE_VECTOR2F_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    int si = get_si(a, gi->subactionPath); if (si < 0) return XR_ERROR_PATH_UNSUPPORTED;
    EnterCriticalSection(&g_lock);
    st->currentState.x = a->cur[si][0]; st->currentState.y = a->cur[si][1];
    st->changedSinceLastSync = a->cur[si][0] != a->prev[si][0] || a->cur[si][1] != a->prev[si][1];
    st->lastChangeTime = a->changeTime[si];
    st->isActive = a->active[si];
    LeaveCriticalSection(&g_lock);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetActionStatePose(XrSession s, const XrActionStateGetInfo *gi, XrActionStatePose *st) {
    (void)s;
    Action *a = (Action *)gi->action;
    if (a->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    int si = get_si(a, gi->subactionPath); if (si < 0) return XR_ERROR_PATH_UNSUPPORTED;
    EnterCriticalSection(&g_lock);
    st->isActive = a->active[si];
    if (st->isActive) InterlockedIncrement(&g_dgPoseOn[si]); else InterlockedIncrement(&g_dgPoseOff[si]);
    LeaveCriticalSection(&g_lock);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrEnumerateBoundSourcesForAction(XrSession session, const XrBoundSourcesForActionEnumerateInfo *info, uint32_t cap, uint32_t *count, XrPath *sources) {
    Session *s = (Session *)session;
    Action *a = (Action *)info->action;
    uint32_t n = 0;
    for (int j = 0; j < a->nall; j++) if (a->all[j].profile == s->profile) { if (cap && n < cap) sources[n] = a->all[j].binding; n++; }
    *count = n;
    if (cap && cap < n) return XR_ERROR_SIZE_INSUFFICIENT;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetInputSourceLocalizedName(XrSession s, const XrInputSourceLocalizedNameGetInfo *info, uint32_t cap, uint32_t *count, char *buffer) {
    (void)s;
    const char *name = path_str(info->sourcePath);
    uint32_t n = (uint32_t)strlen(name) + 1;
    *count = n;
    if (cap == 0) return XR_SUCCESS;
    if (cap < n) return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(buffer, name, n);
    return XR_SUCCESS;
}

/* Vibración: va al Quest como un mensaje (tipo 14) por cada mano que tenga la acción en el perfil actual.
   dur en ms (-1 = la mínima), amp 0..1 (0 = parar), freq en Hz (0 = la del control). */
static void send_haptic(Session *s, const XrHapticActionInfo *i, double durMs, float amp, float freq) {
    Action *a = (Action *)i->action;
    int si = sub_index(i->subactionPath);
    if (si < 0) return;
    int hands = 0;
    EnterCriticalSection(&g_lock);
    for (int j = 0; j < a->nall; j++) {
        if (a->all[j].profile != s->profile) continue;
        const char *b = path_str(a->all[j].binding);
        if (!strstr(b, "/output/haptic")) continue;
        int h = strstr(b, "/user/hand/left/") ? 1 : strstr(b, "/user/hand/right/") ? 2 : 0;
        if (h && (si == 0 || si == h)) hands |= h;
    }
    LeaveCriticalSection(&g_lock);
    for (int h = 0; h < 2; h++) {
        if (!(hands & (1 << h))) continue;
        char m[128];
        int n = snprintf(m, sizeof m, "{\"type\":\"haptic\",\"hand\":%d,\"dur\":%.1f,\"amp\":%.3f,\"freq\":%.1f}", h, durMs, amp, freq);
        send_packet(14, m, (uint32_t)n, NULL, 0);
    }
}

XRAPI_ATTR XrResult XRAPI_CALL rt_xrApplyHapticFeedback(XrSession s, const XrHapticActionInfo *i, const XrHapticBaseHeader *h) {
    if (((Action *)i->action)->type != XR_ACTION_TYPE_VIBRATION_OUTPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (h->type != XR_TYPE_HAPTIC_VIBRATION) return XR_SUCCESS;
    const XrHapticVibration *v = (const XrHapticVibration *)h;
    double ms = v->duration <= 0 ? -1.0 : (double)v->duration / 1e6;
    if (ms > 10000) ms = 10000;
    float amp = v->amplitude < 0 ? 0 : v->amplitude > 1 ? 1 : v->amplitude;
    send_haptic((Session *)s, i, ms, amp, v->frequency > 0 ? v->frequency : 0);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrStopHapticFeedback(XrSession s, const XrHapticActionInfo *i) {
    if (((Action *)i->action)->type != XR_ACTION_TYPE_VIBRATION_OUTPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    send_haptic((Session *)s, i, -1.0, 0, 0);
    return XR_SUCCESS;
}

/* --- Cuando reemplazamos openxr_loader.dll --- */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrInitializeLoaderKHR(const void *info) { (void)info; init_once(); logmsg("xrInitializeLoaderKHR (modo loader)"); return XR_SUCCESS; }

#ifdef _WIN32
/* --- Conversión de tiempo (XR_KHR_win32_convert_performance_counter_time) --- */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrConvertWin32PerformanceCounterToTimeKHR(XrInstance i, const LARGE_INTEGER *pc, XrTime *t) {
    (void)i; *t = qpc_to_ns(pc->QuadPart); return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrConvertTimeToWin32PerformanceCounterKHR(XrInstance i, XrTime t, LARGE_INTEGER *pc) {
    (void)i; pc->QuadPart = (LONGLONG)((double)t * (double)g_qpf.QuadPart / 1e9); return XR_SUCCESS;
}
#else
/* --- Conversión de tiempo (XR_KHR_convert_timespec_time: CLOCK_MONOTONIC, como now_ns) --- */
XRAPI_ATTR XrResult XRAPI_CALL rt_xrConvertTimespecTimeToTimeKHR(XrInstance i, const struct timespec *ts, XrTime *t) {
    (void)i; *t = (XrTime)ts->tv_sec * 1000000000LL + ts->tv_nsec; return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL rt_xrConvertTimeToTimespecTimeKHR(XrInstance i, XrTime t, struct timespec *ts) {
    (void)i; ts->tv_sec = (time_t)(t / 1000000000LL); ts->tv_nsec = (long)(t % 1000000000LL); return XR_SUCCESS;
}
#endif

/* ------------------------------------------------------------------ */
/* Tabla de funciones                                                  */
/* ------------------------------------------------------------------ */
#define FN(name) { #name, (PFN_xrVoidFunction)rt_##name }
static const struct { const char *name; PFN_xrVoidFunction fn; } g_fns[] = {
    FN(xrGetInstanceProcAddr), FN(xrEnumerateInstanceExtensionProperties), FN(xrEnumerateApiLayerProperties),
    FN(xrCreateInstance), FN(xrDestroyInstance), FN(xrGetInstanceProperties), FN(xrPollEvent),
    FN(xrResultToString), FN(xrStructureTypeToString), FN(xrStringToPath), FN(xrPathToString),
    FN(xrGetSystem), FN(xrGetSystemProperties), FN(xrEnumerateEnvironmentBlendModes),
    FN(xrEnumerateViewConfigurations), FN(xrGetViewConfigurationProperties), FN(xrEnumerateViewConfigurationViews),
#ifdef _WIN32
    FN(xrGetD3D11GraphicsRequirementsKHR),
#endif
    FN(xrGetVulkanInstanceExtensionsKHR), FN(xrGetVulkanDeviceExtensionsKHR),
    FN(xrGetVulkanGraphicsDeviceKHR), FN(xrGetVulkanGraphicsRequirementsKHR),
#ifdef _WIN32
    FN(xrGetOpenGLGraphicsRequirementsKHR),
#else
    FN(xrCreateVulkanInstanceKHR), FN(xrCreateVulkanDeviceKHR), FN(xrGetVulkanGraphicsDevice2KHR),
    { "xrGetVulkanGraphicsRequirements2KHR", (PFN_xrVoidFunction)rt_xrGetVulkanGraphicsRequirementsKHR },
#endif
    FN(xrCreateSession), FN(xrDestroySession), FN(xrBeginSession), FN(xrEndSession), FN(xrRequestExitSession),
    FN(xrEnumerateReferenceSpaces), FN(xrCreateReferenceSpace), FN(xrGetReferenceSpaceBoundsRect),
    FN(xrCreateActionSpace), FN(xrLocateSpace), FN(xrLocateSpaces), FN(xrDestroySpace),
    FN(xrLocateViews),
    FN(xrEnumerateSwapchainFormats), FN(xrCreateSwapchain), FN(xrDestroySwapchain), FN(xrEnumerateSwapchainImages),
    FN(xrAcquireSwapchainImage), FN(xrWaitSwapchainImage), FN(xrReleaseSwapchainImage),
    FN(xrWaitFrame), FN(xrBeginFrame), FN(xrEndFrame),
    FN(xrCreateActionSet), FN(xrDestroyActionSet), FN(xrCreateAction), FN(xrDestroyAction),
    FN(xrSuggestInteractionProfileBindings), FN(xrAttachSessionActionSets), FN(xrGetCurrentInteractionProfile),
    FN(xrGetActionStateBoolean), FN(xrGetActionStateFloat), FN(xrGetActionStateVector2f), FN(xrGetActionStatePose),
    FN(xrSyncActions), FN(xrEnumerateBoundSourcesForAction), FN(xrGetInputSourceLocalizedName),
    FN(xrApplyHapticFeedback), FN(xrStopHapticFeedback),
#ifdef _WIN32
    FN(xrInitializeLoaderKHR), FN(xrConvertWin32PerformanceCounterToTimeKHR), FN(xrConvertTimeToWin32PerformanceCounterKHR),
#else
    FN(xrInitializeLoaderKHR), FN(xrConvertTimespecTimeToTimeKHR), FN(xrConvertTimeToTimespecTimeKHR),
#endif
};

XRAPI_ATTR XrResult XRAPI_CALL rt_xrGetInstanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function) {
    init_once();
    (void)instance;
    for (size_t k = 0; k < sizeof g_fns / sizeof g_fns[0]; k++)
        if (!strcmp(g_fns[k].name, name)) { *function = g_fns[k].fn; return XR_SUCCESS; }
    *function = NULL;
    logmsg("Función no implementada pedida: %s", name);
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}


#ifdef _WIN32   /* (hasta el punto de entrada: arreglos para juegos dentro de Wine, solo en Windows) */
/* ------------------------------------------------------------------ */
/* Desactivar "single-pass instanced" en el dispositivo D3D11 del juego */
/* ------------------------------------------------------------------ */
/* La traducción DirectX->Metal de GameHub dice soportar
 * VPAndRTArrayIndexFromAnyShaderFeedingRasterizer pero no lo implementa:
 * Unity dibuja los dos ojos encimados en la capa 0. Si respondemos FALSE,
 * Unity pasa a dibujar cada ojo por separado (multi-pass). */
typedef HRESULT (STDMETHODCALLTYPE *PFN_CheckFeatureSupport)(ID3D11Device *, D3D11_FEATURE, void *, UINT);
static PFN_CheckFeatureSupport g_origCFS;
static void **g_vtOrig, **g_vtCopy;
static HRESULT STDMETHODCALLTYPE hook_CheckFeatureSupport(ID3D11Device *d, D3D11_FEATURE f, void *data, UINT size) {
    HRESULT hr = g_origCFS(d, f, data, size);
    if (SUCCEEDED(hr) && f == D3D11_FEATURE_D3D11_OPTIONS3 && data && size >= sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS3)) {
        ((D3D11_FEATURE_DATA_D3D11_OPTIONS3 *)data)->VPAndRTArrayIndexFromAnyShaderFeedingRasterizer = FALSE;
        InterlockedIncrement(&g_hookHits);
        if (g_vtCopy && *(void ***)d == g_vtCopy) {
            *(void ***)d = g_vtOrig;   /* dispositivo intacto de nuevo */
            logmsg("Unity consultó el soporte de dibujo en una pasada: respondimos NO y restauramos el dispositivo");
        }
    }
    return hr;
}
/* Plan B: interceptar D3D11CreateDevice cuando Unity lo pide con GetProcAddress
 * y cambiarle el vtable SOLO al dispositivo del juego (copia en memoria propia). */
static PFN_D3D11_CREATE_DEVICE g_origCreate;
static FARPROC (WINAPI *g_origGPA)(HMODULE, LPCSTR);

static void patch_device(ID3D11Device *dev) {
    void **vt = *(void ***)dev;
    if (vt == g_vtCopy) return;
    size_t n = sizeof(ID3D11Device5Vtbl) / sizeof(void *);
    size_t idx = offsetof(ID3D11DeviceVtbl, CheckFeatureSupport) / sizeof(void *);
    if (vt != g_vtOrig) {
        void **copy = (void **)malloc(n * sizeof(void *));
        memcpy(copy, vt, n * sizeof(void *));
        g_origCFS = (PFN_CheckFeatureSupport)vt[idx];
        copy[idx] = (void *)hook_CheckFeatureSupport;
        g_vtOrig = vt; g_vtCopy = copy;
    }
    *(void ***)dev = g_vtCopy;
    logmsg("Dispositivo D3D11 del juego ajustado (dibujo multi-pass)");
}

static HRESULT WINAPI hook_D3D11CreateDevice(IDXGIAdapter *a, D3D_DRIVER_TYPE t, HMODULE sw, UINT flags,
                                             const D3D_FEATURE_LEVEL *fl, UINT nfl, UINT sdk,
                                             ID3D11Device **dev, D3D_FEATURE_LEVEL *ofl, ID3D11DeviceContext **ctx) {
    static LONG count = 0;
    HRESULT hr = g_origCreate(a, t, sw, flags, fl, nfl, sdk, dev, ofl, ctx);
    LONG n = InterlockedIncrement(&count);
    if (SUCCEEDED(hr) && dev && *dev) {
        if (n == 1) patch_device(*dev);   /* solo el dispositivo principal; el de video queda intacto */
        else logmsg("Dispositivo D3D11 #%ld (secundario) sin modificar", (long)n);
    }
    return hr;
}

static FARPROC WINAPI hook_GetProcAddress(HMODULE m, LPCSTR name) {
    FARPROC p = g_origGPA(m, name);
    if (p && ((ULONG_PTR)name >> 16) && !strcmp(name, "D3D11CreateDevice")) {
        g_origCreate = (PFN_D3D11_CREATE_DEVICE)(void *)p;
        logmsg("Unity pidió D3D11CreateDevice: interceptado");
        return (FARPROC)(void *)hook_D3D11CreateDevice;
    }
    return p;
}


/* Vulkan: algunos juegos (DOOM VFR) piden funciones de la GPU que Metal no tiene (por ejemplo depth bounds o
   cull distance) y vkCreateDevice falla. Se interceptan vkCreateDevice/vkGetInstanceProcAddr del juego y se
   apagan solo las funciones que la Mac no tiene; el resto queda igual. */
static PFN_vkCreateDevice g_origVkCreateDevice;
static PFN_vkGetInstanceProcAddr g_origVkGIPA;
static const char *const g_vkFeatNames[] = {
    "robustBufferAccess", "fullDrawIndexUint32", "imageCubeArray", "independentBlend", "geometryShader",
    "tessellationShader", "sampleRateShading", "dualSrcBlend", "logicOp", "multiDrawIndirect",
    "drawIndirectFirstInstance", "depthClamp", "depthBiasClamp", "fillModeNonSolid", "depthBounds", "wideLines",
    "largePoints", "alphaToOne", "multiViewport", "samplerAnisotropy", "textureCompressionETC2",
    "textureCompressionASTC_LDR", "textureCompressionBC", "occlusionQueryPrecise", "pipelineStatisticsQuery",
    "vertexPipelineStoresAndAtomics", "fragmentStoresAndAtomics", "shaderTessellationAndGeometryPointSize",
    "shaderImageGatherExtended", "shaderStorageImageExtendedFormats", "shaderStorageImageMultisample",
    "shaderStorageImageReadWithoutFormat", "shaderStorageImageWriteWithoutFormat",
    "shaderUniformBufferArrayDynamicIndexing", "shaderSampledImageArrayDynamicIndexing",
    "shaderStorageBufferArrayDynamicIndexing", "shaderStorageImageArrayDynamicIndexing", "shaderClipDistance",
    "shaderCullDistance", "shaderFloat64", "shaderInt64", "shaderInt16", "shaderResourceResidency",
    "shaderResourceMinLod", "sparseBinding", "sparseResidencyBuffer", "sparseResidencyImage2D",
    "sparseResidencyImage3D", "sparseResidency2Samples", "sparseResidency4Samples", "sparseResidency8Samples",
    "sparseResidency16Samples", "sparseResidencyAliased", "variableMultisampleRate", "inheritedQueries",
};
#define N_VKFEAT (sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32))

/* Apaga en «want» lo que la GPU no tiene; devuelve cuántas apagó */
static int vk_mask_features(VkPhysicalDeviceFeatures *want, const VkPhysicalDeviceFeatures *has) {
    VkBool32 *w = (VkBool32 *)want; const VkBool32 *h = (const VkBool32 *)has;
    int n = 0;
    for (size_t i = 0; i < N_VKFEAT; i++)
        if (w[i] && !h[i]) {
            w[i] = VK_FALSE; n++;
            logmsg("Vulkan: el juego pidió «%s», que la GPU de la Mac no tiene: se apaga", i < sizeof g_vkFeatNames / sizeof g_vkFeatNames[0] ? g_vkFeatNames[i] : "?");
        }
    return n;
}

static VkResult VKAPI_CALL hook_vkCreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *al, VkDevice *dev) {
    static PFN_vkGetPhysicalDeviceFeatures gpf;
    if (!gpf) gpf = (PFN_vkGetPhysicalDeviceFeatures)(void (*)(void))GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetPhysicalDeviceFeatures");
    if (!gpf || !ci) return g_origVkCreateDevice(pd, ci, al, dev);
    VkPhysicalDeviceFeatures has; gpf(pd, &has);
    VkDeviceCreateInfo c = *ci;
    VkPhysicalDeviceFeatures f;
    if (ci->pEnabledFeatures) { f = *ci->pEnabledFeatures; vk_mask_features(&f, &has); c.pEnabledFeatures = &f; }
    /* (también en VkPhysicalDeviceFeatures2 dentro de pNext: se cambia y se restaura después) */
    VkPhysicalDeviceFeatures2 *f2 = NULL; VkPhysicalDeviceFeatures saved;
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)ci->pNext; n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) { f2 = (VkPhysicalDeviceFeatures2 *)n; break; }
    if (f2) { saved = f2->features; vk_mask_features(&f2->features, &has); }
    VkResult r = g_origVkCreateDevice(pd, &c, al, dev);
    if (f2) f2->features = saved;
    logmsg("Vulkan: vkCreateDevice del juego → %d", (int)r);
    return r;
}

/* DOOM VFR en la Mac:
 * - Sus shaders escriben gl_CullDistance, y la traducción de MoltenVK a Metal falla con eso (el shader no compila y
 *   todo queda negro): ver spv_redirect_cull.
 * - Usa profundidad de 24 bits (X8_D24), que las GPU de Apple no tienen: se usa 32 bits (D32_SFLOAT). */
static PFN_vkCreateShaderModule g_origVkCreateShaderModule;
static PFN_vkCreateImage g_origVkCreateImage;
static PFN_vkCreateImageView g_origVkCreateImageView;
static PFN_vkCreateRenderPass g_origVkCreateRenderPass;
static VkFormat vk_fix_format(VkFormat f) {
    if (f == VK_FORMAT_X8_D24_UNORM_PACK32) return VK_FORMAT_D32_SFLOAT;
    if (f == VK_FORMAT_D24_UNORM_S8_UINT) return VK_FORMAT_D32_SFLOAT_S8_UINT;
    return f;
}
/* gl_PerVertex de DOOM: escribe primero la «cull distance» y después la «clip distance». MoltenVK no sabe traducir
 * la cull (el shader no compila → negro). Las escrituras a la cull se mandan a la clip (que igual se sobreescribe
 * enseguida), y así la cull queda sin usar y MoltenVK no la emite. Probado con SPIRV-Cross sobre shaders de DOOM. */
static int spv_redirect_cull(uint32_t *c, size_t n) {
    enum { MX = 16, MC = 512 };
    uint32_t sId[MX], sCull[MX], sClip[MX]; int ns = 0;
    uint32_t pId[MX], pS[MX]; int np = 0;
    uint32_t vId[MX], vS[MX]; int nv = 0;
    uint32_t kId[MC], kT[MC], kV[MC]; int nk = 0;
    for (size_t i = 5; i < n; ) {   /* structs con cull y clip */
        uint32_t op = c[i] & 0xFFFF, wc = c[i] >> 16; if (!wc || i + wc > n) return 0;
        if (op == 72 && wc >= 5 && c[i + 3] == 11 && (c[i + 4] == 3 || c[i + 4] == 4)) {
            int k = 0; while (k < ns && sId[k] != c[i + 1]) k++;
            if (k == ns) { if (ns == MX) return 0; sId[ns] = c[i + 1]; sCull[ns] = sClip[ns] = 0xFFFFFFFF; ns++; }
            if (c[i + 4] == 4) sCull[k] = c[i + 2]; else sClip[k] = c[i + 2];
        }
        i += wc;
    }
    for (size_t i = 5; i < n; ) {   /* punteros, variables y constantes enteras */
        uint32_t op = c[i] & 0xFFFF, wc = c[i] >> 16;
        if (op == 32 && wc == 4) for (int k = 0; k < ns; k++) if (sId[k] == c[i + 3] && np < MX) { pId[np] = c[i + 1]; pS[np++] = k; }
        if (op == 59 && wc >= 4) for (int k = 0; k < np; k++) if (pId[k] == c[i + 1] && nv < MX) { vId[nv] = c[i + 2]; vS[nv++] = pS[k]; }
        if (op == 43 && wc == 4 && nk < MC) { kT[nk] = c[i + 1]; kId[nk] = c[i + 2]; kV[nk++] = c[i + 3]; }
        i += wc;
    }
    int cambios = 0;
    for (size_t i = 5; i < n; ) {   /* OpAccessChain / OpInBoundsAccessChain a la cull → a la clip */
        uint32_t op = c[i] & 0xFFFF, wc = c[i] >> 16;
        if ((op == 65 || op == 66) && wc >= 5)
            for (int k = 0; k < nv; k++) {
                if (vId[k] != c[i + 3]) continue;
                int s = vS[k]; if (sCull[s] == 0xFFFFFFFF || sClip[s] == 0xFFFFFFFF) break;
                int ki = -1; for (int q = 0; q < nk; q++) if (kId[q] == c[i + 4]) { ki = q; break; }
                if (ki < 0 || kV[ki] != sCull[s]) break;
                for (int q = 0; q < nk; q++) if (kT[q] == kT[ki] && kV[q] == sClip[s]) { c[i + 4] = kId[q]; cambios++; break; }
                break;
            }
        i += wc;
    }
    return cambios;
}
static VkResult VKAPI_CALL hook_vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *ci, const VkAllocationCallbacks *al, VkShaderModule *sm) {
    if (!ci || ci->codeSize < 20 || ci->pCode[0] != 0x07230203) return g_origVkCreateShaderModule(d, ci, al, sm);
    size_t n = ci->codeSize / 4; const uint32_t *w = ci->pCode;
    int usaCull = 0;
    for (size_t i = 5; i < n; ) {
        uint32_t op = w[i] & 0xFFFF, wc = w[i] >> 16; if (!wc || i + wc > n) break;
        if (op == 72 && wc >= 5 && w[i + 3] == 11 && w[i + 4] == 4) usaCull = 1;
        i += wc;
    }
    if (!usaCull) return g_origVkCreateShaderModule(d, ci, al, sm);
    uint32_t *c = (uint32_t *)malloc(ci->codeSize);
    if (!c) return g_origVkCreateShaderModule(d, ci, al, sm);
    memcpy(c, w, ci->codeSize);
    int cambios = spv_redirect_cull(c, n);
    VkShaderModuleCreateInfo c2 = *ci; c2.pCode = c;
    VkResult r = g_origVkCreateShaderModule(d, cambios ? &c2 : ci, al, sm);
    free(c);
    static LONG nd; LONG k = InterlockedIncrement(&nd);
    if (k == 1 || k % 100 == 0) logmsg("Vulkan: %ld shaders con gl_CullDistance arreglados para MoltenVK (último: %d escrituras)", k, cambios);
    return r;
}
static VkResult VKAPI_CALL hook_vkCreateImage(VkDevice d, const VkImageCreateInfo *ci, const VkAllocationCallbacks *al, VkImage *im) {
    if (ci && vk_fix_format(ci->format) != ci->format) { VkImageCreateInfo c = *ci; c.format = vk_fix_format(ci->format); return g_origVkCreateImage(d, &c, al, im); }
    return g_origVkCreateImage(d, ci, al, im);
}
static VkResult VKAPI_CALL hook_vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *al, VkImageView *iv) {
    if (ci && vk_fix_format(ci->format) != ci->format) { VkImageViewCreateInfo c = *ci; c.format = vk_fix_format(ci->format); return g_origVkCreateImageView(d, &c, al, iv); }
    return g_origVkCreateImageView(d, ci, al, iv);
}
static VkResult VKAPI_CALL hook_vkCreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *al, VkRenderPass *rp) {
    if (!ci || !ci->attachmentCount || ci->attachmentCount > 32) return g_origVkCreateRenderPass(d, ci, al, rp);
    VkAttachmentDescription a[32]; int cambia = 0;
    for (uint32_t i = 0; i < ci->attachmentCount; i++) { a[i] = ci->pAttachments[i]; VkFormat f = vk_fix_format(a[i].format); if (f != a[i].format) { a[i].format = f; cambia = 1; } }
    if (!cambia) return g_origVkCreateRenderPass(d, ci, al, rp);
    VkRenderPassCreateInfo c = *ci; c.pAttachments = a;
    static LONG avisado; if (InterlockedIncrement(&avisado) == 1) logmsg("Vulkan: profundidad de 24 bits cambiada a 32 bits (la GPU de la Mac no tiene la de 24)");
    return g_origVkCreateRenderPass(d, &c, al, rp);
}

/* MoltenVK contesta VK_SUBOPTIMAL_KHR cuando la ventana del juego no tiene justo el tamaño de su swapchain (pasa con
 * las pantallas Retina), y DOOM VFR lo toma como error fatal y se cierra. Es un aviso, no un error: se pasa como
 * VK_SUCCESS (la imagen se puede usar igual). */
static PFN_vkAcquireNextImageKHR g_origVkAcquire;
static PFN_vkQueuePresentKHR g_origVkPresent;
static PFN_vkGetDeviceProcAddr g_origVkGDPA;
static VkResult VKAPI_CALL hook_vkAcquireNextImageKHR(VkDevice d, VkSwapchainKHR sc, uint64_t to, VkSemaphore se, VkFence fe, uint32_t *idx) {
    VkResult r = g_origVkAcquire(d, sc, to, se, fe, idx);
    if (r == VK_SUBOPTIMAL_KHR) { static LONG n; if (InterlockedIncrement(&n) == 1) logmsg("Vulkan: «imagen no óptima» de la ventana tomada como normal"); return VK_SUCCESS; }
    return r;
}
static VkResult VKAPI_CALL hook_vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR *pi) {
    VkResult r = g_origVkPresent(q, pi);
    return r == VK_SUBOPTIMAL_KHR ? VK_SUCCESS : r;
}
static PFN_vkVoidFunction vk_wrap(const char *name, PFN_vkVoidFunction p);
static PFN_vkVoidFunction VKAPI_CALL hook_vkGetDeviceProcAddr(VkDevice d, const char *name) {
    return vk_wrap(name, g_origVkGDPA(d, name));
}
static PFN_vkVoidFunction vk_wrap(const char *name, PFN_vkVoidFunction p) {
    if (!p || !name) return p;
    if (!strcmp(name, "vkAcquireNextImageKHR")) { g_origVkAcquire = (PFN_vkAcquireNextImageKHR)p; return (PFN_vkVoidFunction)hook_vkAcquireNextImageKHR; }
    if (!strcmp(name, "vkQueuePresentKHR")) { g_origVkPresent = (PFN_vkQueuePresentKHR)p; return (PFN_vkVoidFunction)hook_vkQueuePresentKHR; }
    if (!strcmp(name, "vkGetDeviceProcAddr")) { g_origVkGDPA = (PFN_vkGetDeviceProcAddr)p; return (PFN_vkVoidFunction)hook_vkGetDeviceProcAddr; }
    /* (las mismas de DOOM, si las pide por acá en vez de usarlas importadas) */
    if (!strcmp(name, "vkCreateShaderModule")) { g_origVkCreateShaderModule = (PFN_vkCreateShaderModule)p; return (PFN_vkVoidFunction)hook_vkCreateShaderModule; }
    if (!strcmp(name, "vkCreateImage")) { g_origVkCreateImage = (PFN_vkCreateImage)p; return (PFN_vkVoidFunction)hook_vkCreateImage; }
    if (!strcmp(name, "vkCreateImageView")) { g_origVkCreateImageView = (PFN_vkCreateImageView)p; return (PFN_vkVoidFunction)hook_vkCreateImageView; }
    if (!strcmp(name, "vkCreateRenderPass")) { g_origVkCreateRenderPass = (PFN_vkCreateRenderPass)p; return (PFN_vkVoidFunction)hook_vkCreateRenderPass; }
    return p;
}

static PFN_vkVoidFunction VKAPI_CALL hook_vkGetInstanceProcAddr(VkInstance inst, const char *name) {
    PFN_vkVoidFunction p = vk_wrap(name, g_origVkGIPA(inst, name));
    if (p && name && !strcmp(name, "vkCreateDevice")) {
        g_origVkCreateDevice = (PFN_vkCreateDevice)p;
        return (PFN_vkVoidFunction)hook_vkCreateDevice;
    }
    return p;
}

/* OpenComposite arranca siempre con una sesión D3D11 provisoria. En juegos de 32 bits el D3D11 de Wine (sin DXMT)
 * no llega al nivel 11_0 que pide en una Mac (OpenGL 4.1), y OpenComposite se cerraba («createDeviceRes»). Si falla,
 * se reintenta con niveles más bajos: esa sesión es solo de paso, el juego después dibuja con Vulkan. */
#ifndef _WIN64
typedef HRESULT (WINAPI *PFN_D3D11CreateDeviceX)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                                ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
static PFN_D3D11CreateDeviceX o_ocD3D11CreateDevice;
static HRESULT WINAPI h_ocD3D11CreateDevice(IDXGIAdapter *ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL *lv, UINT nl, UINT sdk,
                                            ID3D11Device **dev, D3D_FEATURE_LEVEL *got, ID3D11DeviceContext **ctx) {
    HRESULT hr = o_ocD3D11CreateDevice(ad, dt, sw, fl, lv, nl, sdk, dev, got, ctx);
    if (SUCCEEDED(hr)) return hr;
    /* Se prueba cada nivel por separado (y el «que elija Wine») y se anota cuál responde */
    static const D3D_FEATURE_LEVEL bajos[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
                                              D3D_FEATURE_LEVEL_9_3, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1 };
    HRESULT hr2 = o_ocD3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, sdk, dev, got, ctx);
    logmsg("OpenComposite: D3D11 provisorio (32 bits) 0x%08lx → nivel automático: 0x%08lx", (unsigned long)hr, (unsigned long)hr2);
    for (int i = 0; FAILED(hr2) && i < 6; i++) {
        hr2 = o_ocD3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &bajos[i], 1, sdk, dev, got, ctx);
        logmsg("OpenComposite: D3D11 nivel %x: 0x%08lx", (unsigned)bajos[i], (unsigned long)hr2);
    }
    for (int i = 0; FAILED(hr2) && i < 2; i++) {   /* último recurso: los otros tipos de dispositivo de Wine */
        hr2 = o_ocD3D11CreateDevice(NULL, i ? D3D_DRIVER_TYPE_REFERENCE : D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, sdk, dev, got, ctx);
        logmsg("OpenComposite: D3D11 tipo %s: 0x%08lx", i ? "REFERENCE" : "WARP", (unsigned long)hr2);
    }
    return hr2;
}
#endif
#ifndef _WIN64
/* Como oc_vtable_slot, para OpenComposite de 32 bits: el nombre se usa con su dirección absoluta (no relativa) y los
 * lugares de la tabla de métodos son de 4 bytes */
static void **oc_vtable_slot32(unsigned char *b, const char *nombreMetodo) {
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    unsigned char *text = NULL, *rd = NULL; DWORD textSize = 0, rdSize = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!memcmp(sec[i].Name, ".text", 6)) { text = b + sec[i].VirtualAddress; textSize = sec[i].Misc.VirtualSize; }
        if (!memcmp(sec[i].Name, ".rdata", 7)) { rd = b + sec[i].VirtualAddress; rdSize = sec[i].Misc.VirtualSize; }
    }
    if (!text || !rd) return NULL;
    size_t ln = strlen(nombreMetodo) + 1; unsigned char *lit = NULL; int nLit = 0;
    for (DWORD k = 1; k + ln <= rdSize; k++) if (rd[k - 1] == 0 && !memcmp(rd + k, nombreMetodo, ln)) { lit = rd + k; nLit++; }
    if (nLit != 1) return NULL;
    unsigned char *fn = NULL; int nRef = 0;
    for (DWORD k = 0; k + 4 <= textSize; k++) {
        unsigned char *p = text + k;
        if (*(unsigned char **)p == lit) {
            nRef++;
            for (unsigned char *q = p; q > p - 0x100 && q > text; q--) if (q[-1] == 0xCC) { fn = q; break; }
        }
    }
    if (nRef != 1 || !fn) return NULL;
    void **slot = NULL; int nSlot = 0;
    for (DWORD k = 0; k + 4 <= rdSize; k += 4) if (*(unsigned char **)(rd + k) == fn) { slot = (void **)(rd + k); nSlot++; }
    return nSlot == 1 ? slot : NULL;
}
typedef int (__attribute__((thiscall)) *PFN_ocSetOvAbs)(void *self, uint64_t h, int origin, const float *m34);
static PFN_ocSetOvAbs o_ocSetOvAbs;
static int __attribute__((thiscall)) h_ocSetOvAbs(void *self, uint64_t h, int origin, const float *m34) {
    ovxf_note(m34);
    return o_ocSetOvAbs(self, h, origin, m34);
}
#endif
static void fix_opencomposite_32(void) {
#ifndef _WIN64
    /* (por cada vez que se carga OpenComposite: Half-Life 2 lo carga, lo descarga y lo vuelve a cargar en otro lugar) */
    static HMODULE hecho;
    HMODULE m = GetModuleHandleA("vrclient.dll");
    if (!m || m == hecho) return;
    hecho = m;
    void *o;
    if (patch_iat(m, "d3d11.dll", "D3D11CreateDevice", (void *)h_ocD3D11CreateDevice, &o))
        memcpy(&o_ocD3D11CreateDevice, &o, sizeof o);
    /* el giro de los paneles flotantes: se anota cuando el juego lo fija */
    void **slot = oc_vtable_slot32((unsigned char *)m, "CVROverlay_028::SetOverlayTransformAbsolute");
    if (slot && oc_patch_slot(slot, (void *)h_ocSetOvAbs, &o)) { memcpy(&o_ocSetOvAbs, &o, sizeof o); logmsg("OpenComposite: giro de los paneles flotantes anotado"); }
    else logmsg("OpenComposite: no encontré dónde se fija el giro de los paneles flotantes");
#endif
}

/* --- DXVK (Half-Life 2: VR Mod trae el suyo: DirectX 9 → Vulkan) ---
 * DXVK 2 se niega a arrancar si la GPU no tiene algunas funciones (geometryShader, shaderCullDistance, robustness2,
 * VK_KHR_pipeline_library…) que las de Apple (MoltenVK) no tienen. Half-Life 2 (DirectX 9) no las necesita: se le dice
 * a DXVK que sí están (vkGetPhysicalDeviceFeatures/2, vkEnumerateDeviceExtensionProperties) y al crear el dispositivo
 * se apagan de nuevo (vkCreateDevice), así MoltenVK no lo rechaza. DXVK carga el Vulkan de Wine (winevulkan.dll) por su cuenta,
 * sin pasar por las importaciones del juego, así que se intervienen esas funciones directamente: empiezan todas con
 * los mismos 5 bytes («mov edi,edi»/«push ebp; mov ebp,esp» de Wine), que se cambian por un salto (y se guardan,
 * con un salto de vuelta, para llamar a la original). Nuestro runtime se carga cuando DXVK inicia OpenVR, antes de
 * que busque la GPU. */
#ifndef _WIN64
static void *hot_hook(void *fn, void *hook) {
    unsigned char *p = (unsigned char *)fn;
    if (!p || memcmp(p, "\x66\x90\x55\x89\xe5", 5)) return NULL;
    unsigned char *tr = (unsigned char *)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return NULL;
    memcpy(tr, p, 5); tr[5] = 0xE9; *(int32_t *)(tr + 6) = (int32_t)((p + 5) - (tr + 10));
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return NULL;
    p[0] = 0xE9; *(int32_t *)(p + 1) = (int32_t)((unsigned char *)hook - (p + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return tr;
}
static PFN_vkGetPhysicalDeviceFeatures g_dxRealFeat;
static PFN_vkGetPhysicalDeviceFeatures2 g_dxRealFeat2;
static PFN_vkCreateDevice g_dxRealCreate;
static PFN_vkEnumerateDeviceExtensionProperties g_dxRealExt;
/* Lo que DXVK 2.7 exige (dxvk_device_info.cpp, «required»): se presenta como disponible; al crear el dispositivo se
 * apaga lo que la GPU no tiene de verdad. A Half-Life 2 (DirectX 9) le alcanza con lo que sí hay. */
static void dx_fake_core(VkPhysicalDeviceFeatures *f) {
    f->depthBiasClamp = f->depthClamp = f->dualSrcBlend = f->fillModeNonSolid = f->fullDrawIndexUint32 = VK_TRUE;
    f->geometryShader = f->imageCubeArray = f->independentBlend = f->multiDrawIndirect = f->multiViewport = VK_TRUE;
    f->occlusionQueryPrecise = f->robustBufferAccess = f->sampleRateShading = f->shaderClipDistance = VK_TRUE;
    f->shaderCullDistance = f->shaderImageGatherExtended = f->shaderInt64 = f->shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    f->textureCompressionBC = VK_TRUE;
}
static void VKAPI_CALL dx_GetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures *f) {
    g_dxRealFeat(pd, f);
    if (f) dx_fake_core(f);
}
static void VKAPI_CALL dx_GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) {
    g_dxRealFeat2(pd, f);
    if (!f) return;
    dx_fake_core(&f->features);
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)f->pNext; n; n = n->pNext) {
        switch (n->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:
            ((VkPhysicalDeviceVulkan11Features *)n)->shaderDrawParameters = VK_TRUE; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: {
            VkPhysicalDeviceVulkan12Features *v = (VkPhysicalDeviceVulkan12Features *)n;
            v->bufferDeviceAddress = v->descriptorIndexing = v->descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            v->descriptorBindingUpdateUnusedWhilePending = v->descriptorBindingPartiallyBound = v->hostQueryReset = VK_TRUE;
            v->runtimeDescriptorArray = v->samplerMirrorClampToEdge = v->timelineSemaphore = VK_TRUE;
            v->uniformBufferStandardLayout = v->vulkanMemoryModel = VK_TRUE;
            break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: {
            VkPhysicalDeviceVulkan13Features *v = (VkPhysicalDeviceVulkan13Features *)n;
            v->dynamicRendering = v->maintenance4 = v->shaderDemoteToHelperInvocation = VK_TRUE;
            v->shaderZeroInitializeWorkgroupMemory = v->synchronization2 = VK_TRUE;
            break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT:
            ((VkPhysicalDeviceRobustness2FeaturesEXT *)n)->robustBufferAccess2 = VK_TRUE;
            ((VkPhysicalDeviceRobustness2FeaturesEXT *)n)->nullDescriptor = VK_TRUE; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR:
            ((VkPhysicalDeviceMaintenance5FeaturesKHR *)n)->maintenance5 = VK_TRUE; break;
        default: break;
        }
    }
}
static size_t dx_feat_size(VkStructureType t) {
    switch (t) {
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: return sizeof(VkPhysicalDeviceVulkan11Features);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: return sizeof(VkPhysicalDeviceVulkan12Features);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: return sizeof(VkPhysicalDeviceVulkan13Features);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT: return sizeof(VkPhysicalDeviceRobustness2FeaturesEXT);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR: return sizeof(VkPhysicalDeviceMaintenance5FeaturesKHR);
    default: return 0;
    }
}
static const char g_plib[] = "VK_KHR_pipeline_library";
static int dx_has_plib(VkPhysicalDevice pd) {
    if (!g_dxRealExt) return 1;   /* (sin el gancho de extensiones no se inventó nada) */
    uint32_t n = 0;
    if (g_dxRealExt(pd, NULL, &n, NULL) < 0 || !n) return 0;
    VkExtensionProperties *e = (VkExtensionProperties *)calloc(n, sizeof *e);
    int has = 0;
    if (e && g_dxRealExt(pd, NULL, &n, e) >= 0)
        for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, g_plib)) has = 1;
    free(e);
    return has;
}
/* VK_KHR_pipeline_library: DXVK la exige y MoltenVK no la tiene (sin VK_EXT_graphics_pipeline_library no se usa) */
static VkResult VKAPI_CALL dx_EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer, uint32_t *count, VkExtensionProperties *out) {
    if (layer || !count || dx_has_plib(pd)) return g_dxRealExt(pd, layer, count, out);
    uint32_t n = 0;
    VkResult r = g_dxRealExt(pd, NULL, &n, NULL);
    if (r < 0) return r;
    if (!out) { *count = n + 1; return VK_SUCCESS; }
    VkExtensionProperties *e = (VkExtensionProperties *)calloc(n + 1, sizeof *e);
    if (!e) return VK_ERROR_OUT_OF_HOST_MEMORY;
    r = g_dxRealExt(pd, NULL, &n, e);
    if (r < 0) { free(e); return r; }
    strcpy(e[n].extensionName, g_plib); e[n].specVersion = 1;
    uint32_t m = *count < n + 1 ? *count : n + 1;
    memcpy(out, e, m * sizeof *e);
    free(e);
    *count = m;
    return m < n + 1 ? VK_INCOMPLETE : VK_SUCCESS;
}
static VkResult VKAPI_CALL dx_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *al, VkDevice *dev) {
    if (!ci) return g_dxRealCreate(pd, ci, al, dev);
    VkPhysicalDeviceFeatures has; g_dxRealFeat(pd, &has);
    VkDeviceCreateInfo c = *ci; VkPhysicalDeviceFeatures f;
    if (ci->pEnabledFeatures) { f = *ci->pEnabledFeatures; vk_mask_features(&f, &has); c.pEnabledFeatures = &f; }
    /* las estructuras de funciones de la cadena: se guarda la original, se apaga lo que no hay y después se restaura */
    enum { MAXS = 8 };
    VkBaseOutStructure *ns[MAXS]; unsigned char saved[MAXS][512]; size_t sz[MAXS]; int nn = 0;
    VkPhysicalDeviceFeatures2 *f2 = NULL; VkPhysicalDeviceFeatures savedCore;
    for (VkBaseOutStructure *n = (VkBaseOutStructure *)ci->pNext; n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) { f2 = (VkPhysicalDeviceFeatures2 *)n; continue; }
        size_t s = dx_feat_size(n->sType);
        if (!s || s > sizeof saved[0] || nn >= MAXS) continue;
        unsigned char real[512]; memset(real, 0, s);
        ((VkBaseOutStructure *)real)->sType = n->sType;
        VkPhysicalDeviceFeatures2 q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 }; q.pNext = real;
        g_dxRealFeat2(pd, &q);
        ns[nn] = n; sz[nn] = s; memcpy(saved[nn], n, s); nn++;
        VkBool32 *w = (VkBool32 *)((unsigned char *)n + sizeof(VkBaseOutStructure));
        const VkBool32 *h = (const VkBool32 *)(real + sizeof(VkBaseOutStructure));
        for (size_t i = 0; i < (s - sizeof(VkBaseOutStructure)) / sizeof(VkBool32); i++) if (!h[i]) w[i] = VK_FALSE;
    }
    if (f2) { savedCore = f2->features; vk_mask_features(&f2->features, &has); }
    /* y la extensión inventada no se le pide a MoltenVK */
    const char *exts[256]; uint32_t ne = 0;
    if (ci->enabledExtensionCount <= 256 && !dx_has_plib(pd)) {
        for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
            if (strcmp(ci->ppEnabledExtensionNames[i], g_plib)) exts[ne++] = ci->ppEnabledExtensionNames[i];
        c.enabledExtensionCount = ne; c.ppEnabledExtensionNames = exts;
    }
    VkResult r = g_dxRealCreate(pd, &c, al, dev);
    if (f2) f2->features = savedCore;
    for (int i = 0; i < nn; i++) {   /* (sin pisar el pNext, por las dudas) */
        void *nx = ns[i]->pNext; memcpy(ns[i], saved[i], sz[i]); ns[i]->pNext = nx;
    }
    logmsg("DXVK: vkCreateDevice → %d", (int)r);
    return r;
}
static void install_dxvk_hooks(void) {
    static int done;
    if (done) return;
    if (!GetModuleHandleA("dxvk_d3d9.dll") && !GetModuleHandleA("dxvk_dxgi.dll")) return;
    HMODULE wv = LoadLibraryA("winevulkan.dll");
    if (!wv) return;
    done = 1;
    static const char *fn[] = { "vkGetPhysicalDeviceFeatures", "vkGetPhysicalDeviceFeatures2", "vkCreateDevice", "vkEnumerateDeviceExtensionProperties" };
    for (int i = 0; i < 3; i++) {   /* (las tres primeras o ninguna; la de extensiones, si se puede) */
        unsigned char *p = (unsigned char *)GetProcAddress(wv, fn[i]);
        if (!p || memcmp(p, "\x66\x90\x55\x89\xe5", 5)) { logmsg("DXVK: %s no tiene el comienzo esperado: no se toca", fn[i]); return; }
    }
    void *a = hot_hook((void *)GetProcAddress(wv, "vkGetPhysicalDeviceFeatures"), (void *)dx_GetPhysicalDeviceFeatures);
    void *b = hot_hook((void *)GetProcAddress(wv, "vkGetPhysicalDeviceFeatures2"), (void *)dx_GetPhysicalDeviceFeatures2);
    void *c = hot_hook((void *)GetProcAddress(wv, "vkCreateDevice"), (void *)dx_CreateDevice);
    void *d = hot_hook((void *)GetProcAddress(wv, "vkEnumerateDeviceExtensionProperties"), (void *)dx_EnumerateDeviceExtensionProperties);
    memcpy(&g_dxRealFeat, &a, sizeof a); memcpy(&g_dxRealFeat2, &b, sizeof b); memcpy(&g_dxRealCreate, &c, sizeof c);
    memcpy(&g_dxRealExt, &d, sizeof d);
    if (!d) logmsg("DXVK: vkEnumerateDeviceExtensionProperties no tiene el comienzo esperado: VK_KHR_pipeline_library no se presenta");
    logmsg("DXVK: GPU presentada con lo que DXVK exige (%s, %s, %s, %s)", a ? "sí" : "no", b ? "sí" : "no", c ? "sí" : "no", d ? "sí" : "no");
}
#else
static void install_dxvk_hooks(void) {}
#endif

/* Se instala una vez, cuando el juego usa Vulkan con nuestro runtime (en el .exe del juego) */
static void install_vulkan_hook(void) {
    static int done;
    if (done) return;
    done = 1;
    HMODULE exe = GetModuleHandleA(NULL), vk1 = GetModuleHandleA("vulkan-1.dll");
    if (!vk1) return;
    void *o = NULL;
    int a = patch_iat(exe, "vulkan-1.dll", "vkCreateDevice", (void *)hook_vkCreateDevice, &o);
    if (a) g_origVkCreateDevice = (PFN_vkCreateDevice)o;
    else g_origVkCreateDevice = (PFN_vkCreateDevice)(void (*)(void))GetProcAddress(vk1, "vkCreateDevice");
    int b = patch_iat(exe, "vulkan-1.dll", "vkGetInstanceProcAddr", (void *)hook_vkGetInstanceProcAddr, &o);
    if (b) g_origVkGIPA = (PFN_vkGetInstanceProcAddr)o;
    /* (las funciones de la ventana: directas o pedidas con vkGetDeviceProcAddr) */
    if (patch_iat(exe, "vulkan-1.dll", "vkGetDeviceProcAddr", (void *)hook_vkGetDeviceProcAddr, &o)) g_origVkGDPA = (PFN_vkGetDeviceProcAddr)o;
    else g_origVkGDPA = (PFN_vkGetDeviceProcAddr)(void (*)(void))GetProcAddress(vk1, "vkGetDeviceProcAddr");
    if (patch_iat(exe, "vulkan-1.dll", "vkAcquireNextImageKHR", (void *)hook_vkAcquireNextImageKHR, &o)) g_origVkAcquire = (PFN_vkAcquireNextImageKHR)o;
    if (patch_iat(exe, "vulkan-1.dll", "vkQueuePresentKHR", (void *)hook_vkQueuePresentKHR, &o)) g_origVkPresent = (PFN_vkQueuePresentKHR)o;
    if (patch_iat(exe, "vulkan-1.dll", "vkCreateShaderModule", (void *)hook_vkCreateShaderModule, &o)) g_origVkCreateShaderModule = (PFN_vkCreateShaderModule)o;
    if (patch_iat(exe, "vulkan-1.dll", "vkCreateImage", (void *)hook_vkCreateImage, &o)) g_origVkCreateImage = (PFN_vkCreateImage)o;
    if (patch_iat(exe, "vulkan-1.dll", "vkCreateImageView", (void *)hook_vkCreateImageView, &o)) g_origVkCreateImageView = (PFN_vkCreateImageView)o;
    if (patch_iat(exe, "vulkan-1.dll", "vkCreateRenderPass", (void *)hook_vkCreateRenderPass, &o)) g_origVkCreateRenderPass = (PFN_vkCreateRenderPass)o;
    logmsg("Vulkan: ajuste de funciones de la GPU instalado (vkCreateDevice %s, vkGetInstanceProcAddr %s)", a ? "sí" : "no", b ? "sí" : "no");
}

static void install_d3d11_hook(void) {
    /* Plan A: parchear el vtable compartido (no funciona en todas las traducciones) */
    ID3D11Device *dev = NULL;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, NULL);
    if (SUCCEEDED(hr) && dev && getenv("QVRB_SIN_PLAN_A")) { ID3D11Device_Release(dev); dev = NULL; }
    if (SUCCEEDED(hr) && dev) {
        D3D11_FEATURE_DATA_D3D11_OPTIONS3 o3; memset(&o3, 0, sizeof o3);
        ID3D11Device_CheckFeatureSupport(dev, D3D11_FEATURE_D3D11_OPTIONS3, &o3, sizeof o3);
        logmsg("GPU informa 'array index desde vertex shader' = %d", (int)o3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer);
        void **vt = *(void ***)dev;
        size_t idx = offsetof(ID3D11DeviceVtbl, CheckFeatureSupport) / sizeof(void *);
        DWORD old;
        if (VirtualProtect(&vt[idx], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) {
            g_origCFS = (PFN_CheckFeatureSupport)vt[idx];
            vt[idx] = (void *)hook_CheckFeatureSupport;
            VirtualProtect(&vt[idx], sizeof(void *), old, &old);
            logmsg("Ajuste D3D11 instalado (vtable)");
        }
        ID3D11Device_Release(dev);
    }
    /* Plan B: interceptar el GetProcAddress de Unity */
    HMODULE up = GetModuleHandleA("UnityPlayer.dll");
    if (patch_iat(up, "KERNEL32.dll", "GetProcAddress", (void *)hook_GetProcAddress, (void **)&g_origGPA))
        logmsg("Interceptación de D3D11CreateDevice instalada en UnityPlayer.dll");
    else
        logmsg("No se pudo interceptar GetProcAddress en UnityPlayer.dll (%s)", up ? "sin import" : "módulo no encontrado");
}

#endif

/* ------------------------------------------------------------------ */
/* Punto de entrada del loader                                         */
/* ------------------------------------------------------------------ */
#ifdef _WIN32
static char g_dir[MAX_PATH];
static void copy_unity_logs(int current) {
    const char *up = getenv("USERPROFILE");
    if (!up || !g_dir[0]) return;
    char src[MAX_PATH * 2], dst[MAX_PATH * 2];
    snprintf(src, sizeof src, "%s\\AppData\\LocalLow\\SUPERHOT_Team\\SUPERHOT_VR\\%s", up, current ? "Player.log" : "Player-prev.log");
    snprintf(dst, sizeof dst, "%s%s", g_dir, current ? "unity_actual.log" : "unity_anterior.log");
    CopyFileA(src, dst, FALSE);
}

/* Copia el error.log del último reporte de crash de Unity */
static void copy_last_crash(void) {
    const char *tmp = getenv("TEMP");
    if (!tmp || !g_dir[0]) return;
    char pat[MAX_PATH * 2], best[MAX_PATH] = "";
    FILETIME bt = {0, 0};
    snprintf(pat, sizeof pat, "%s\\SUPERHOT_Team\\SUPERHOT_VR\\Crashes\\*", tmp);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &bt) > 0) { bt = fd.ftLastWriteTime; strcpy(best, fd.cFileName); }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (!best[0]) return;
    char src[MAX_PATH * 3], dst[MAX_PATH * 2];
    snprintf(src, sizeof src, "%s\\SUPERHOT_Team\\SUPERHOT_VR\\Crashes\\%s\\error.log", tmp, best);
    snprintf(dst, sizeof dst, "%sunity_crash_error.log", g_dir);
    CopyFileA(src, dst, FALSE);
    snprintf(src, sizeof src, "%s\\SUPERHOT_Team\\SUPERHOT_VR\\Crashes\\%s\\Player.log", tmp, best);
    snprintf(dst, sizeof dst, "%sunity_crash_player.log", g_dir);
    CopyFileA(src, dst, FALSE);
}
#endif

static DWORD WINAPI watchdog_thread(LPVOID arg) {
    (void)arg;
    int reported = 0;
    for (;;) {
        Sleep(1000);
        int64_t last = g_lastEndFrame;
        if (!last) continue;
        double secs = (now_ns() - last) / 1e9;
        if (secs > 3.0 && !reported) {
            reported = 1;
            logmsg("ATENCIÓN: el juego lleva %.1f s sin entregar un cuadro. Último lugar: %s", secs, (const char *)g_inside);
#ifdef _WIN32
            copy_unity_logs(1);   /* queda como unity_actual.log */
#endif
        } else if (secs < 1.0 && reported) {
            reported = 0;
            logmsg("El juego volvió a entregar cuadros");
        } else if (reported && ((int)secs) % 10 == 0) {
            logmsg("Sigue trabado (%.0f s). Lugar: %s", secs, (const char *)g_inside);
        }
    }
    return 0;
}

static volatile LONG g_initState = 0;   /* 0 = sin iniciar, 1 = iniciando, 2 = listo */
#ifndef _WIN32
static void init_once(void) {
    if (InterlockedCompareExchange(&g_initState, 1, 0) != 0) {
        while (g_initState != 2) Sleep(1);
        return;
    }
    /* (la biblioteca nunca se descarga —se compila con -z nodelete—: el loader de OpenXR la descarga al cerrar la
     *  instancia, y nuestros hilos siguen andando) */
    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_sendlock);
    /* El registro, al lado de la biblioteca (el del juego anterior queda como vrmin_openxr-previous.log) */
    Dl_info di;
    if (dladdr((void *)&init_once, &di) && di.dli_fname && strrchr(di.dli_fname, '/')) {
        int dir = (int)(strrchr(di.dli_fname, '/') - di.dli_fname) + 1;
        char path[MAX_PATH], prev[MAX_PATH];
        snprintf(path, sizeof path, "%.*svrmin_openxr.log", dir, di.dli_fname);
        snprintf(prev, sizeof prev, "%.*svrmin_openxr-previous.log", dir, di.dli_fname);
        rename(path, prev);
        g_logf = fopen(path, "w");
    }
    g_frameEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, send_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
    /* Dar un momento para conectar y recibir la configuración */
    for (int i = 0; i < 20 && !g_connected; i++) Sleep(25);
    logmsg("VRmin OpenXR runtime for Linux loaded (%s) · process %lu", g_connected ? "connected to VRmin Host" : "not connected to VRmin Host yet",
           (unsigned long)GetCurrentProcessId());
    InterlockedExchange(&g_initState, 2);
}
#else
static void init_once(void) {
    /* Unity llama al runtime desde varios hilos a la vez al arrancar: esto debe correr UNA sola vez */
    if (InterlockedCompareExchange(&g_initState, 1, 0) != 0) {
        while (g_initState != 2) Sleep(1);
        return;
    }
    /* Unity carga, descarga y vuelve a cargar este DLL al arrancar. Si se descarga con
     * nuestros hilos vivos, la segunda carga crea otro juego de hilos que pisan la misma
     * memoria (cuelgues y crashes). Lo fijamos: FreeLibrary ya no lo puede descargar. */
    HMODULE pinned = NULL;
    BOOL pinOk = GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                    (LPCSTR)&init_once, &pinned);
    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_sendlock);
    InitializeCriticalSection(&g_gpuLock);
    QueryPerformanceFrequency(&g_qpf);
    timeBeginPeriod(1);
    char path[MAX_PATH];
    HMODULE self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&init_once, &self);
    if (GetModuleFileNameA(self, path, MAX_PATH)) {
        char *slash = strrchr(path, '\\');
        if (slash) {
            slash[1] = 0; strcpy(g_dir, path);
            /* (el del juego anterior queda como questvrbridge_log_anterior.txt) */
            char prev[MAX_PATH];
            strcpy(prev, path); strcpy(prev + (slash + 1 - path), "questvrbridge_log_anterior.txt");
            strcpy(slash + 1, "questvrbridge_log.txt");
            MoveFileExA(path, prev, MOVEFILE_REPLACE_EXISTING);
            g_logf = fopen(path, "w");
        }
    }
    g_frameEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, send_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
    /* Dar un momento para conectar y recibir la configuración */
    for (int i = 0; i < 20 && !g_connected; i++) Sleep(25);
    logmsg("QuestVRBridge OpenXR runtime cargado (%s) · proceso %lu · módulo %p %s",
           g_connected ? "conectado a la Mac" : "todavía sin conexión con la Mac",
           (unsigned long)GetCurrentProcessId(), (void *)pinned, pinOk ? "fijado en memoria" : "NO SE PUDO FIJAR");
    copy_unity_logs(0);
    copy_last_crash();
    /* El ajuste de D3D11 ya no hace falta: el modo multi-pass se configura en los datos del juego.
     * Se puede volver a activar con la variable QVRB_AJUSTE_D3D11=1. */
    if (getenv("QVRB_AJUSTE_D3D11")) install_d3d11_hook();
    InterlockedExchange(&g_initState, 2);
}
#endif

EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo *loaderInfo, XrNegotiateRuntimeRequest *req) {
    init_once();
    if (!loaderInfo || !req ||
        loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        req->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST ||
        loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_RUNTIME_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_RUNTIME_VERSION) {
        logmsg("Negociación con el loader falló");
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    req->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    req->runtimeApiVersion = XR_MAKE_VERSION(1, 0, 34);
    req->getInstanceProcAddr = rt_xrGetInstanceProcAddr;
    logmsg("Negociación con el loader OK");
    return XR_SUCCESS;
}

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) {
    (void)h;
    if (reason == DLL_PROCESS_DETACH && r == NULL && g_logf) {
        fprintf(g_logf, "AVISO: se intentó descargar el runtime (no debería pasar si está fijado)\n");
        fflush(g_logf);
    }
    return TRUE;
}
#endif
