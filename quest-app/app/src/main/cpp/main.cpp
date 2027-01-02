#include "wrist_gate.h"
// QuestVRBridge · cliente nativo para Meta Quest (OpenXR + MediaCodec + AAudio)
//
// - Encuentra la Mac sola (aviso UDP en el puerto 9101) y se conecta por TCP (9100).
// - Cada cuadro manda la pose de la cabeza, las manos y los botones (mismo formato que la página web).
// - Decodifica el video H.264 con el chip del Quest y lo muestra con la pose para la que la Mac lo dibujó:
//   el compositor del Quest corrige solo el movimiento de la cabeza (timewarp).
// - Reproduce el sonido del juego.
// - En la sala, la lista de juegos y el escritorio de la Mac llegan aparte y se muestran como capas
//   propias del Quest (a resolución completa, nítidas para leer); el juego usa su propia resolución.

#include <android_native_app_glue.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/hardware_buffer.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkImageReader.h>
#include <aaudio/AAudio.h>
#include <cstdint>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <jni.h>
#include <zlib.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <arpa/inet.h>
#include <android/multinetwork.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <dlfcn.h>
#include <unwind.h>

#include <atomic>
#include <dirent.h>
#include <map>
#include <array>
#include <cerrno>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <set>
#include <vector>

#define LOG_TAG "QVB"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#include "cam.h"
#include "red.h"
#include "kbdetect.h"

static const int NATIVE_PORT = 9100;
static const int BEACON_PORT = 9101;

static double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------
// Estado compartido
// ---------------------------------------------------------------------------
struct EyeSnap { XrPosef pose; XrFovf fov; };
struct PoseSnap { uint32_t id = 0; EyeSnap eye[2]; double at = 0; };
// Indicador de rendimiento
static std::atomic<uint64_t> g_bytesIn{0};       // todo lo que llega de la Mac
static std::atomic<uint32_t> g_rendered{0};      // cuadros dibujados en el visor
static std::atomic<float> g_latency{0};          // desde que se mandó la pose hasta que su imagen se muestra (juegos)

static const int HIST = 1024;
static PoseSnap g_hist[HIST];
static std::mutex g_histLock;

static std::atomic<int> g_sock{-1};
static std::mutex g_sendLock;
static std::atomic<bool> g_running{true};
static std::atomic<int> g_backgroundPct{0};
static std::atomic<int> g_targetFps{90}, g_pwrHz{0};
static std::atomic<bool> g_saver{false};   // VRmin OS: ahorro de batería (fuera de los juegos, el visor a 72 Hz)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetSaver(JNIEnv *, jclass, jboolean on) { g_saver = on; }
static std::atomic<bool> g_distanceScale{false};
static std::atomic<int> g_glassTint{0xaaa9a6};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeDistanceScale(JNIEnv *, jclass, jboolean on) { g_distanceScale = on; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeGlassTint(JNIEnv *, jclass, jint rgb) { g_glassTint = rgb & 0xffffff; }
static std::atomic<bool> g_needKey{true};
static std::atomic<uint32_t> g_framesIn{0}, g_framesDecoded{0}, g_framesDropped{0}, g_audioChunks{0};
static std::string g_serverName;

// ---------------------------------------------------------------------------
// Red
// ---------------------------------------------------------------------------
static bool sendPacketLocked(const std::string &s) {
    int fd = g_sock.load();
    if (fd < 0) return false;
    uint32_t len = htonl((uint32_t)s.size());
    std::string buf((const char *)&len, 4);
    buf += s;
    // (sin lugar para empezar, se descarta esta pose; un mensaje a medias más de 20 ms corta la conexión, para no
    //  mezclar el siguiente con una trama parcial)
    return red_mandar(fd, buf.data(), buf.size(), 20) > 0;
}

static bool sendPacket(const std::string &s) {
    std::lock_guard<std::mutex> lk(g_sendLock);
    return sendPacketLocked(s);
}

static double lastKeyRequest=-1000;
static void requestKey() {
    lastKeyRequest=nowMs();
    g_needKey = true;
    sendPacket("{\"type\":\"key\"}");
}

static void sendLog(const char *fmt, ...) {
    char msg[512];
    va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    LOGI("%s", msg);
    std::string s = "{\"type\":\"log\",\"msg\":\"";
    for (const char *p = msg; *p; p++) {
        if ((unsigned char)*p < 0x20) { s += ' '; continue; }   // (un tab o un salto no valen dentro de un texto JSON)
        if (*p == '"' || *p == '\\') s += '\\';
        s += *p;
    }
    s += "\"}";
    sendPacket(s);
}

/// Espera el aviso de la Mac en la red local. Devuelve la IP (y el puerto) o vacío.
// Macs que se anuncian en la red; la sala VR se conecta solo a la que elegiste en «Computadoras»
struct MacSeen { std::string ip; int port = NATIVE_PORT; bool idle = false; double seen = 0; bool usb = false; bool tls = false; };
// Cable USB-C (Horizon OS 2.5+): la red que pidió la parte Java (0 = no hay) y su interfaz (por ejemplo ncm0)
static std::atomic<uint64_t> g_usbNet{0};
static std::mutex g_usbLock;
static std::string g_usbIf;
// Direcciones de la Mac en el cable (fe80::…, sin la interfaz): las manda la Mac en su aviso por Wi-Fi y en el estado.
// Sirven para conectarse por el cable aunque la pregunta a todos (ff02::1) no tenga respuesta.
static std::mutex g_llLock;
static std::vector<std::string> g_macLL;
static uint64_t g_selectedUsb = 0;   // protegido por g_macLock, válido solo para esta conexión USB
// Only recover an already authenticated session on the SAME attached network.
// All accesses under g_macLock. Never start a sleeping Host or fall back to Wi-Fi.
struct CableRetry {
    double until = 0;
    bool begin(double now, uint64_t chosen, uint64_t current, bool pinned) {
        until = pinned && chosen && chosen == current ? now + 8000 : 0;
        return until != 0;
    }
    bool allows(double now, bool usb) const { return !until || (usb && now < until); }
};
static CableRetry g_retry;
static std::atomic<bool> g_cableOnly{false};    // ajuste: solo por cable
static void parseLL(const char *js) {
    const char *p = strstr(js, "\"ll\":[");
    if (!p) return;
    p += 6;
    std::vector<std::string> v;
    while (*p && *p != ']') {
        const char *q = strchr(p, '"'); if (!q) break;
        const char *e = strchr(q + 1, '"'); if (!e) break;
        v.emplace_back(q + 1, e - q - 1);
        p = e + 1;
    }
    std::lock_guard<std::mutex> lk(g_llLock);
    g_macLL = v;
}
static std::mutex g_macLock;
static std::map<std::string, MacSeen> g_macs;
static std::string g_target;          // nombre de la Mac elegida ("" = ninguna)
static void javaMacs(const std::string &json);

/// Dirección «fe80::…%ncm0» (por el cable) → sockaddr_in6 con su interfaz
static bool v6addr(const std::string &ip, int port, sockaddr_in6 &a) {
    a = sockaddr_in6{}; a.sin6_family = AF_INET6; a.sin6_port = htons(port);
    std::string host = ip, scope;
    size_t pc = ip.find('%');
    if (pc != std::string::npos) { host = ip.substr(0, pc); scope = ip.substr(pc + 1); }
    if (inet_pton(AF_INET6, host.c_str(), &a.sin6_addr) != 1) return false;
    if (!scope.empty()) a.sin6_scope_id = if_nametoindex(scope.c_str());
    return true;
}

static void askStart(const std::string &ip) {
    if (ip.find(':') != std::string::npos) {   // por el cable USB
        int u = socket(AF_INET6, SOCK_DGRAM, 0);
        if (u < 0) return;
        uint64_t nh = g_usbNet.load();
        if (nh) android_setsocknetwork((net_handle_t)nh, u);
        sockaddr_in6 a;
        const char *m = "{\"qvb\":\"start\"}";
        if (v6addr(ip, 9102, a)) sendto(u, m, strlen(m), 0, (sockaddr *)&a, sizeof a);
        close(u);
        return;
    }
    int u = socket(AF_INET, SOCK_DGRAM, 0);
    if (u < 0) return;
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(9102);
    inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
    const char *m = "{\"qvb\":\"start\"}";
    sendto(u, m, strlen(m), 0, (sockaddr *)&a, sizeof a);
    close(u);
}

static std::string discoverMac(int &port) {
    int u = socket(AF_INET, SOCK_DGRAM, 0);
    if (u < 0) return "";
    int one = 1;
    setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(u, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(BEACON_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(u, (sockaddr *)&a, sizeof a) != 0) { close(u); sleep(1); return ""; }
    timeval tv{1, 0};
    setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char buf[512];
    double until = nowMs() + 1200;
    while (nowMs() < until) {
        sockaddr_in from{}; socklen_t fl = sizeof from;
        ssize_t n = recvfrom(u, buf, sizeof buf - 1, 0, (sockaddr *)&from, &fl);
        if (n <= 0) break;
        buf[n] = 0;
        if (!strstr(buf, "\"qvb\"")) continue;
        parseLL(buf);
        MacSeen m;
        const char *pp = strstr(buf, "\"port\":");
        m.port = pp ? atoi(pp + 7) : NATIVE_PORT;
        if (m.port <= 0) m.port = NATIVE_PORT;
        m.idle = strstr(buf, "\"idle\":true") != nullptr;
        m.tls = strstr(buf, "\"tls\":1") != nullptr;
        std::string name = "Mac";
        const char *np = strstr(buf, "\"name\": \"");
        if (np) { np += 9; const char *e = strchr(np, '"'); if (e) name.assign(np, e - np); }
        char ip[64];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        m.ip = ip; m.seen = nowMs();
        std::lock_guard<std::mutex> lk(g_macLock);
        auto it = g_macs.find(name);
        // si hace poco se vio el servidor encendido, no pisarlo con el aviso de "apagado" de la app
        if (m.idle && it != g_macs.end() && !it->second.idle && m.seen - it->second.seen < 2500) it->second.seen = m.seen;
        else if (it != g_macs.end() && it->second.usb && m.seen - it->second.seen < 4000) { }   // por cable gana al Wi-Fi
        else g_macs[name] = m;
    }
    close(u);
    // Por el cable USB-C: preguntar a todos (ff02::1) en el puerto 9103; la app de la Mac contesta con su nombre
    uint64_t nh = g_usbNet.load();
    std::string ifn;
    { std::lock_guard<std::mutex> lk(g_usbLock); ifn = g_usbIf; }
    if (nh && !ifn.empty()) {
        int v = socket(AF_INET6, SOCK_DGRAM, 0);
        if (v >= 0 && android_setsocknetwork((net_handle_t)nh, v) == 0) {
            timeval tv6{0, 150000};
            setsockopt(v, SOL_SOCKET, SO_RCVTIMEO, &tv6, sizeof tv6);
            sockaddr_in6 all{}; all.sin6_family = AF_INET6; all.sin6_port = htons(9103);
            inet_pton(AF_INET6, "ff02::1", &all.sin6_addr);
            all.sin6_scope_id = if_nametoindex(ifn.c_str());
            const char *q = "{\"qvb\":\"probe\"}";
            sendto(v, q, strlen(q), 0, (sockaddr *)&all, sizeof all);
            double until6 = nowMs() + 350;
            while (nowMs() < until6) {
                sockaddr_in6 from{}; socklen_t fl = sizeof from;
                ssize_t n = recvfrom(v, buf, sizeof buf - 1, 0, (sockaddr *)&from, &fl);
                if (n <= 0) continue;
                buf[n] = 0;
                if (!strstr(buf, "\"qvb\"")) continue;
                MacSeen m;
                const char *pp = strstr(buf, "\"port\":");
                m.port = pp ? atoi(pp + 7) : NATIVE_PORT;
                if (m.port <= 0) m.port = NATIVE_PORT;
                m.idle = strstr(buf, "\"idle\":true") != nullptr;
                m.tls = strstr(buf, "\"tls\":1") != nullptr;
                std::string name = "Mac";
                const char *np = strstr(buf, "\"name\": \"");
                if (np) { np += 9; const char *e = strchr(np, '"'); if (e) name.assign(np, e - np); }
                char ip[80];
                inet_ntop(AF_INET6, &from.sin6_addr, ip, sizeof ip);
                m.ip = std::string(ip) + "%" + ifn; m.seen = nowMs(); m.usb = true;
                std::lock_guard<std::mutex> lk(g_macLock);
                g_macs[name] = m;
            }
        }
        if (v >= 0) close(v);
    }
    // Avisarle a la interfaz qué Macs hay, y decidir si conectar
    std::string json = "[", ip;
    {
        std::lock_guard<std::mutex> lk(g_macLock);
        double now = nowMs();
        for (auto it = g_macs.begin(); it != g_macs.end();) { if (now - it->second.seen > 6000) it = g_macs.erase(it); else ++it; }
        for (auto &kv : g_macs) {
            if (json.size() > 1) json += ",";
            json += "{\"name\":\"" + kv.first + "\",\"ip\":\"" + kv.second.ip + "\",\"idle\":" + (kv.second.idle ? "true" : "false")
                  + ",\"usb\":" + (kv.second.usb ? "true" : "false") + "}";
        }
        if (g_retry.until && now >= g_retry.until) {
            g_target.clear(); g_selectedUsb = 0; g_retry = {};
        }
        auto t = g_macs.find(g_target);
        if (!g_target.empty() && t != g_macs.end() && g_retry.allows(now, t->second.usb) &&
            !(g_retry.until && t->second.idle) && (!t->second.usb || (g_selectedUsb && g_selectedUsb == g_usbNet.load()))) {
            if (t->second.idle) askStart(t->second.ip);   // la app de la Mac está abierta: que encienda el servidor
            else { ip = t->second.ip; port = t->second.port; g_serverName = g_target; }
        }
    }
    javaMacs(json + "]");
    return ip;
}

static int connectTo(const std::string &ip, int port) {
    int fd;
    if (ip.find(':') != std::string::npos) {   // por el cable USB (IPv6 de la interfaz del cable)
        sockaddr_in6 a6;
        if (!v6addr(ip, port, a6)) return -1;
        fd = socket(AF_INET6, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        uint64_t nh = g_usbNet.load();
        if (nh) android_setsocknetwork((net_handle_t)nh, fd);
        if (connect(fd, (sockaddr *)&a6, sizeof a6) != 0) { close(fd); return -1; }
    } else {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port);
        inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
        if (connect(fd, (sockaddr *)&a, sizeof a) != 0) { close(fd); return -1; }
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    int rcv = 8 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof rcv);
    // VRmin OS: marcado como video: el Wi-Fi (WMM) lo atiende antes que lo demás de la red —lo que manda el visor: el
    // movimiento de tu cabeza, el mouse, el teclado—
    int tos = 0xA0;   // (CS5)
    if (ip.find(':') != std::string::npos) setsockopt(fd, IPPROTO_IPV6, IPV6_TCLASS, &tos, sizeof tos);
    else setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof tos);
    return fd;
}

/// La conexión actual con la Mac va por el cable (IPv6 de la interfaz USB)
static std::atomic<bool> g_connUsb{false};
/// Prueba conectarse por el cable a cada dirección que dio la Mac (TCP, medio segundo cada una). Devuelve la que anduvo.
static std::string tryCableLL() {
    uint64_t nh = g_usbNet.load();
    std::string ifn;
    { std::lock_guard<std::mutex> lk(g_usbLock); ifn = g_usbIf; }
    if (!nh || ifn.empty()) return "";
    std::vector<std::string> ll;
    { std::lock_guard<std::mutex> lk(g_llLock); ll = g_macLL; }
    for (const std::string &a : ll) {
        std::string ip = a + "%" + ifn;
        sockaddr_in6 a6;
        if (!v6addr(ip, NATIVE_PORT, a6)) continue;
        int fd = socket(AF_INET6, SOCK_STREAM, 0);
        if (fd < 0) continue;
        android_setsocknetwork((net_handle_t)nh, fd);
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        bool ok = false;
        if (connect(fd, (sockaddr *)&a6, sizeof a6) == 0) ok = true;
        else if (errno == EINPROGRESS) {
            pollfd pf{fd, POLLOUT, 0};
            if (poll(&pf, 1, 500) == 1) { int err = 0; socklen_t el = sizeof err; getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el); ok = err == 0; }
        }
        close(fd);
        if (ok) return ip;
    }
    return "";
}

static bool readExact(int fd, uint8_t *p, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t r = red_recibir(fd, p + off, n - off, -1);
        if (r <= 0) return false;
        off += (size_t)r;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Video: MediaCodec -> AImageReader (memoria de GPU) -> textura externa
// ---------------------------------------------------------------------------
static AMediaCodec *g_codec = nullptr;
static AImageReader *g_reader = nullptr;
// Input and output can run concurrently. Only lifecycle changes take both locks.
static std::mutex g_codecLock, g_outputLock;
static std::atomic<uint32_t> g_waitKeyFrames{0}, g_decodeErrors{0};
static int g_vw = 0, g_vh = 0;   // tamaño del video (2 ojos lado a lado)

/// Se crea cuando la Mac avisa la resolución (mensaje de configuración).
/// El lector de imágenes se crea una sola vez con el tamaño más grande posible
/// para no liberarlo mientras la GPU lo usa; el decodificador sí se recrea.
// Foveated encoding: la Mac achica el borde de cada ojo antes de codificar; acá se vuelve a estirar al mostrarlo.
// La cuenta es la misma que en la Mac (densidad 1 en el centro, que baja suave hasta «m» en el borde).
struct FovParams { int level = 0, size = 1; float cx[2] = {0.5f, 0.5f}, cy = 0.5f; };
static std::mutex g_fovLock;
static FovParams g_fovP;
static std::atomic<int> g_fovVer{0};
static std::atomic<float> g_fovC[3] = {{0.5f}, {0.5f}, {0.5f}};   // centro óptico de cada ojo (x izq, x der, y) en la imagen
/// De la imagen del juego (0..1) a la codificada (0..1): 1024 valores
static void fovInverse(const FovParams &P, float c, float *out) {
    const float ms[4] = {1, 0.62f, 0.48f, 0.36f};
    const float r0s[3] = {0.10f, 0.16f, 0.24f}, r1s[3] = {0.30f, 0.38f, 0.46f};
    const double m = ms[std::max(0, std::min(3, P.level))], r0 = r0s[std::max(0, std::min(2, P.size))], r1 = r1s[std::max(0, std::min(2, P.size))];
    const int n = 2048;
    static double E[2049];
    double acc = 0; E[0] = 0;
    for (int i = 0; i < n; i++) {
        double t = (i + 0.5) / n, d = fabs(t - c);
        double x = std::max(0.0, std::min(1.0, (d - r0) / (r1 - r0))), sm = x * x * (3 - 2 * x);
        acc += (1 - (1 - m) * sm) / n;
        E[i + 1] = acc;
    }
    for (int i = 0; i < 1024; i++) {
        double sv = i / 1023.0 * n;
        int j = std::min(n - 1, (int)sv);
        double k = sv - j;
        out[i] = (float)((E[j] + (E[j + 1] - E[j]) * k) / acc);
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeFovCenters(JNIEnv *e, jclass) {
    char b[64]; snprintf(b, sizeof b, "%.4f,%.4f,%.4f", g_fovC[0].load(), g_fovC[1].load(), g_fovC[2].load());
    return e->NewStringUTF(b);
}

static bool g_hevc = false;   // códec de los juegos que manda la Mac (HEVC o H.264)
static std::atomic<double> g_videoAt{0};   // (cuándo llegó el último cuadro de un juego)
/// La Mac dice cómo va a ser el video. El decodificador se abre recién con el primer cuadro completo (decoderOpen): antes
/// quedaba prendido, a la máxima velocidad y con un hilo mirándolo 100 veces por segundo, toda la sesión sin ningún juego
// Obelisk FX (SpecialOperations/VRmin) identified the excessive Qualcomm decoder
// budget. Use our negotiated cadence and keep the pose ID reversible for VRtice.
static std::atomic<bool> gameCodecFailed{false};
static std::atomic<int> gameCodecHz{90};
static void decoderCreate(int w, int h, bool hevc) {
    std::lock_guard<std::mutex> lk(g_codecLock);
    const int hz = g_targetFps.load();
    if (w == g_vw && h == g_vh && hevc == g_hevc && hz == gameCodecHz.load()) return;
    std::lock_guard<std::mutex> output(g_outputLock);
    gameCodecFailed = false;
    g_needKey = true;
    if (g_codec) { AMediaCodec_stop(g_codec); AMediaCodec_delete(g_codec); g_codec = nullptr; }
    g_vw = w; g_vh = h; g_hevc = hevc; gameCodecHz = hz;
}

// (con g_codecLock tomado)
static void decoderOpen() {
    std::lock_guard<std::mutex> output(g_outputLock);
    const int w = g_vw, h = g_vh;
    if (w <= 0 || h <= 0) return;
    const char *mime = g_hevc ? "video/hevc" : "video/avc";
    if (!g_reader) {
        if (AImageReader_newWithUsage(w, h, AIMAGE_FORMAT_PRIVATE, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 6, &g_reader) != AMEDIA_OK) {
            LOGE("No se pudo crear AImageReader"); g_reader = nullptr; return;
        }
    }
    ANativeWindow *win = nullptr;
    AImageReader_getWindow(g_reader, &win);
    g_codec = AMediaCodec_createDecoderByType(mime);
    if (!g_codec) { LOGE("No hay decodificador %s", mime); return; }
    AMediaFormat *f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, w);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, h);
    AMediaFormat_setInt32(f, "low-latency", 1);
    AMediaFormat_setInt32(f, "vendor.qti-ext-dec-low-latency.enable", 1);
    AMediaFormat_setInt32(f, "vendor.qti-ext-dec-picture-order.enable", 1);
    AMediaFormat_setInt32(f, "priority", 0);
    const int hz = gameCodecHz.load();
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, hz);
    AMediaFormat_setInt32(f, "operating-rate", std::max(hz, 120));
    media_status_t st = AMediaCodec_configure(g_codec, f, win, nullptr, 0);
    AMediaFormat_delete(f);
    if (st != AMEDIA_OK || AMediaCodec_start(g_codec) != AMEDIA_OK) {
        LOGE("No se pudo iniciar el decodificador (%d)", (int)st);
        AMediaCodec_delete(g_codec); g_codec = nullptr; return;
    }
    LOGI("Decodificador %s listo (%dx%d, %d fps, operating-rate %d)", mime,w,h,hz,std::max(hz,120));
}

// MediaCodec takes microseconds, AImageReader returns nanoseconds.
static uint64_t gamePtsUs(uint32_t pose, int hz) {
    return (uint64_t(pose) * 1000000ULL + hz/2) / hz;
}
static uint32_t gamePoseId(int64_t ns, int hz) {
    return ns <= 0 ? 0 : uint32_t(((uint64_t(ns)/1000) * hz + 500000ULL) / 1000000ULL);
}

static void decoderDestroy() {
    std::lock_guard<std::mutex> lk(g_codecLock);
    std::lock_guard<std::mutex> output(g_outputLock);
    gameCodecFailed = false;
    g_needKey = true;
    if (g_codec) { AMediaCodec_stop(g_codec); AMediaCodec_delete(g_codec); g_codec = nullptr; }
}

static void decodeFrame(const uint8_t *p, size_t n) {
    // cabecera: [1][poseId u32][key u8][ms u16] + H.264 Annex-B
    if (n < 9) return;
    uint32_t pid = (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4];
    bool key = p[5] == 1;
    g_framesIn++;
    g_videoAt = nowMs();
    std::lock_guard<std::mutex> lk(g_codecLock);
    // Only the input owner rebuilds a failed decoder. Keep lock order and
    // wait for a complete frame before feeding the replacement.
    if (gameCodecFailed) {
        std::lock_guard<std::mutex> output(g_outputLock);
        if (g_codec) { AMediaCodec_stop(g_codec); AMediaCodec_delete(g_codec); g_codec = nullptr; }
        gameCodecFailed = false;
        g_needKey = true;
    }
    if (g_needKey && !key) { ++g_waitKeyFrames; return; }
    if (!g_codec) decoderOpen();
    if (!g_codec) return;
    ssize_t idx = AMediaCodec_dequeueInputBuffer(g_codec, 8000);
    if (idx < 0) { g_framesDropped++; g_needKey = true; return; }
    size_t cap = 0;
    uint8_t *buf = AMediaCodec_getInputBuffer(g_codec, (size_t)idx, &cap);
    size_t len = n - 8;
    if (!buf || len > cap) { ++g_framesDropped; ++g_decodeErrors; AMediaCodec_queueInputBuffer(g_codec, (size_t)idx, 0, 0, 0, 0); g_needKey = true; return; }
    memcpy(buf, p + 8, len);
    if (AMediaCodec_queueInputBuffer(g_codec,(size_t)idx,0,len,gamePtsUs(pid,gameCodecHz.load()),0)!=AMEDIA_OK) {
        ++g_framesDropped; ++g_decodeErrors; g_needKey=true; return;
    }
    if (key) g_needKey = false;
}

static void decoderOutputLoop() {
    while (g_running) {
        std::unique_lock<std::mutex> output(g_outputLock);
        if (!g_codec) { output.unlock(); usleep(50000); continue; }
        if (nowMs() - g_videoAt > 10000) {   // (el juego terminó: mientras carga, la Mac repite el último cuadro)
            output.unlock(); decoderDestroy(); sendLog("Decodificador del juego cerrado: ya no llega video"); continue;
        }
        if (gameCodecFailed) { output.unlock(); usleep(5000); continue; }
        AMediaCodecBufferInfo info{};
        ssize_t idx = AMediaCodec_dequeueOutputBuffer(g_codec, &info, 10000);   // (contesta apenas hay una: no agrega demora)
        if (idx >= 0) {
            bool display=(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)==0;
            if(AMediaCodec_releaseOutputBuffer(g_codec,(size_t)idx,display)!=AMEDIA_OK) {
                ++g_decodeErrors; ++g_framesDropped; gameCodecFailed = true;
            } else if(display) ++g_framesDecoded;
        } else if(idx==AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            output.unlock();
            usleep(200);
        } else if(idx!=AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED && idx!=AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            ++g_decodeErrors; gameCodecFailed = true;
            output.unlock();
            usleep(5000);
        }
    }
}

// ---------------------------------------------------------------------------
// Sonido: PCM 16 bits estéreo -> AAudio
// ---------------------------------------------------------------------------
// Colchón de sonido sin bloqueos (un hilo escribe —la red— y otro lee —el parlante—), con:
//  · colchón adaptable: empieza en 60 ms y crece si la red viene a los saltos (hasta 160 ms)
//  · compensación de relojes: si se llena o se vacía de a poco, se reproduce apenas más rápido o más lento
//    (±0,6 %, inaudible) en vez de tirar pedazos o quedarse sin sonido
//  · si igual se vacía, baja el volumen suave (sin clic) y vuelve a subir suave
static constexpr size_t AUD_CAP = 1 << 15;                 // cuadros estéreo (≈ 680 ms a 48 kHz)
static int16_t g_aRing[AUD_CAP * 2];
static std::atomic<uint64_t> g_aW{0}, g_aR{0};             // cuadros escritos y leídos (siempre crecen)
static std::atomic<uint64_t> g_aSkip{0};                   // la red pide tirar lo viejo (colchón demasiado lleno)
static AAudioStream *g_aStream = nullptr;
static std::atomic<int> g_aRate{0};
static std::atomic<int> g_aOutRate{0};                     // a cuánto suena de verdad el parlante (puede no ser lo pedido)
static std::atomic<bool> g_aRestart{false};
// Solo los usa el hilo del parlante
static bool g_aPrimed = false;
static double g_aFrac = 0, g_aFill = 0, g_aTarget = 0.06, g_aGain = 0;
static float g_aLast[2] = {0, 0};
static int64_t g_aCalm = 0;                                // cuadros seguidos sin quedarse sin sonido
static std::atomic<uint32_t> g_aUnder{0};                  // veces que el sonido se quedó sin colchón (un corte)
// VRmin OS, como en visionOS: el sonido de la Mac sale de su pantalla (más de un lado si está a tu izquierda o derecha, y
// un poco más bajo si está lejos). La parte de dibujo dice cuánto va a cada oído; acá se sigue suave, sin saltos.
static std::atomic<float> g_aSpatL{1.f}, g_aSpatR{1.f};
static float g_aSmL = 1.f, g_aSmR = 1.f;
static std::atomic<bool> g_spatialAudio{true};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetSpatialAudio(JNIEnv *, jclass, jboolean on) { g_spatialAudio = on; }

static aaudio_data_callback_result_t audioCb(AAudioStream *, void *, void *data, int32_t frames) {
    int16_t *out = (int16_t *)data;
    const int rate = std::max(8000, g_aRate.load());
    uint64_t r = g_aR.load(std::memory_order_relaxed), w = g_aW.load(std::memory_order_acquire);
    uint64_t skip = g_aSkip.exchange(0);
    if (skip && w - r > skip) r += skip;                    // demasiado atrasado: saltar (raro, por ejemplo después de una pausa)
    double avail = (double)(w - r);
    g_aFill = g_aFill == 0 ? avail : g_aFill * 0.98 + avail * 0.02;
    const double target = g_aTarget * rate;
    if (!g_aPrimed) {
        if (avail < target) { memset(out, 0, (size_t)frames * 4); g_aR.store(r, std::memory_order_release); return AAUDIO_CALLBACK_RESULT_CONTINUE; }
        g_aPrimed = true; g_aFrac = 0; g_aGain = 0; g_aFill = avail;
    }
    // Más lleno que el objetivo → un poquito más rápido; más vacío → un poquito más lento
    // (y si el parlante suena a otra frecuencia que la que manda la Mac, se convierte: si no, se vacía cada pocos segundos)
    const int outRate = std::max(8000, g_aOutRate.load() > 0 ? g_aOutRate.load() : rate);
    double ratio = (double)rate / outRate * (1.0 + std::max(-0.006, std::min(0.006, (g_aFill - target) / target * 0.01)));
    const double fadeStep = 1.0 / (outRate * 0.005);        // subir o bajar el volumen en 5 ms
    for (int i = 0; i < frames; i++) {
        uint64_t idx = r + (uint64_t)g_aFrac;
        if (idx + 1 >= w) {
            // Se vació: apagar suave desde el último valor y esperar a juntar colchón de nuevo
            // (si lo último era silencio no es un corte: la Mac deja de mandar cuando no suena nada)
            const bool quiet = fabsf(g_aLast[0]) < 1.f && fabsf(g_aLast[1]) < 1.f;
            for (int j = i; j < frames; j++) {
                g_aLast[0] *= 0.94f; g_aLast[1] *= 0.94f;
                out[j * 2] = (int16_t)g_aLast[0]; out[j * 2 + 1] = (int16_t)g_aLast[1];
            }
            g_aPrimed = false;
            g_aCalm = 0;
            if (!quiet) g_aUnder++;
            if (!quiet) g_aTarget = std::min(0.16, g_aTarget + 0.02);   // la red viene a los saltos: más colchón
            r += (uint64_t)g_aFrac; g_aFrac = 0;
            g_aR.store(std::min(r, w), std::memory_order_release);
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }
        double f = g_aFrac - floor(g_aFrac);
        const int16_t *s0 = &g_aRing[(idx % AUD_CAP) * 2], *s1 = &g_aRing[((idx + 1) % AUD_CAP) * 2];
        g_aGain = std::min(1.0, g_aGain + fadeStep);
        g_aSmL += (g_aSpatL.load(std::memory_order_relaxed) - g_aSmL) * 0.0005f;   // (~40 ms para acomodarse)
        g_aSmR += (g_aSpatR.load(std::memory_order_relaxed) - g_aSmR) * 0.0005f;
        for (int c = 0; c < 2; c++) {
            float v = (float)((s0[c] + (s1[c] - s0[c]) * f) * g_aGain) * (c == 0 ? g_aSmL : g_aSmR);
            g_aLast[c] = v;
            out[i * 2 + c] = (int16_t)std::max(-32768.f, std::min(32767.f, v));
        }
        g_aFrac += ratio;
    }
    r += (uint64_t)g_aFrac;
    g_aFrac -= floor(g_aFrac);
    g_aR.store(r, std::memory_order_release);
    // Si anda bien un buen rato, achicar de a poco el colchón (menos demora)
    g_aCalm += frames;
    if (g_aCalm > outRate * 20 && g_aTarget > 0.06) { g_aTarget = std::max(0.06, g_aTarget - 0.01); g_aCalm = 0; }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/// Si el parlante se desconecta (por ejemplo cambia la salida de sonido), se vuelve a abrir con el próximo paquete
static void audioErr(AAudioStream *, void *, aaudio_result_t e) { LOGE("Sonido: error %d, se vuelve a abrir", (int)e); g_aRestart = true; }

static void audioStart(int rate) {
    if (g_aStream && g_aRate == rate && !g_aRestart) return;
    if (g_aStream) { AAudioStream_requestStop(g_aStream); AAudioStream_close(g_aStream); g_aStream = nullptr; }
    g_aRestart = false;
    AAudioStreamBuilder *b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
    AAudioStreamBuilder_setSampleRate(b, rate);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, audioCb, nullptr);
    AAudioStreamBuilder_setErrorCallback(b, audioErr, nullptr);
    g_aRate = rate;
    g_aPrimed = false;
    if (AAudioStreamBuilder_openStream(b, &g_aStream) == AAUDIO_OK) {
        // Margen del lado del parlante: 4 ráfagas (si no, cualquier demora del sistema se oye como un clic)
        int32_t burst = AAudioStream_getFramesPerBurst(g_aStream);
        if (burst > 0) AAudioStream_setBufferSizeInFrames(g_aStream, burst * 4);
        g_aOutRate = AAudioStream_getSampleRate(g_aStream);
        AAudioStream_requestStart(g_aStream);
        LOGI("Sonido: %d Hz (pedido), %d Hz (real), ráfaga %d", rate, AAudioStream_getSampleRate(g_aStream), (int)burst);
        if (AAudioStream_getSampleRate(g_aStream) != rate) sendLog("Sonido: la Mac manda %d Hz y el visor suena a %d Hz (se convierte)", rate, AAudioStream_getSampleRate(g_aStream));
    } else {
        g_aStream = nullptr;
        LOGE("No se pudo abrir el sonido");
    }
    AAudioStreamBuilder_delete(b);
}

static void playAudio(const uint8_t *p, size_t n) {
    // [2][0][0][0][rate u32 BE] + PCM 16 bits estéreo intercalado (little endian)
    if (n < 12) return;
    int rate = (int)((uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7]);
    if (rate < 8000 || rate > 192000) return;
    audioStart(rate);
    g_audioChunks++;
    const int16_t *s = (const int16_t *)(p + 8);
    size_t frames = (n - 8) / 4;
    uint64_t w = g_aW.load(std::memory_order_relaxed), r = g_aR.load(std::memory_order_acquire);
    if (w - r + frames > AUD_CAP - 64) return;               // lleno (el parlante no está leyendo): tirar este pedazo
    for (size_t i = 0; i < frames; i++) {
        size_t k = ((w + i) % AUD_CAP) * 2;
        g_aRing[k] = s[i * 2]; g_aRing[k + 1] = s[i * 2 + 1];
    }
    g_aW.store(w + frames, std::memory_order_release);
    // Más de 350 ms acumulados (por ejemplo, el parlante estuvo trabado): pedirle que salte hasta el objetivo
    uint64_t have = w + frames - r;
    if (have > (uint64_t)rate * 35 / 100) g_aSkip = have - (uint64_t)rate / 10;
}

// ---------------------------------------------------------------------------
// Sala (lobby): paneles nítidos que la app dibuja como capas propias del Quest,
// a la resolución completa del visor, aparte del video del juego.
// ---------------------------------------------------------------------------
struct PanelPose { bool on = false; XrPosef pose{}; float w = 0, h = 0; };
static std::mutex g_panelLock;
static bool g_lobby = false;
static PanelPose g_pList, g_pDesk;
static std::vector<uint8_t> g_listPixels;     // RGBA, ya dada vuelta (fila 0 = abajo, como GL)
static int g_listW = 0, g_listH = 0;
static bool g_listNew = false;

static bool parseFloats(const std::string &t, size_t from, size_t to, const char *key, float *out, int n) {
    size_t k = t.find(key, from);
    if (k == std::string::npos || k >= to) return false;
    const char *p = t.c_str() + k + strlen(key);
    for (int i = 0; i < n; i++) {
        while (*p == ' ' || *p == '[' || *p == ',') p++;
        char *e = nullptr;
        out[i] = strtof(p, &e);
        if (e == p || !std::isfinite(out[i])) return false;
        p = e;
    }
    return true;
}

static PanelPose parsePanel(const std::string &t, const char *name) {
    PanelPose pp;
    size_t k = t.find(name);
    if (k == std::string::npos) return pp;
    size_t end = t.find('}', k);
    if (end == std::string::npos) return pp;
    float pos[3], rot[4], w, h;
    if (!parseFloats(t, k, end, "\"pos\":", pos, 3) || !parseFloats(t, k, end, "\"rot\":", rot, 4) ||
        !parseFloats(t, k, end, "\"w\":", &w, 1) || !parseFloats(t, k, end, "\"h\":", &h, 1)) return pp;
    float ql = sqrtf(rot[0] * rot[0] + rot[1] * rot[1] + rot[2] * rot[2] + rot[3] * rot[3]);
    if (ql < 0.5f || w <= 0 || h <= 0 || w > 10 || h > 10) return pp;
    pp.pose.position = {pos[0], pos[1], pos[2]};
    pp.pose.orientation = {rot[0] / ql, rot[1] / ql, rot[2] / ql, rot[3] / ql};
    pp.w = w; pp.h = h; pp.on = true;
    return pp;
}

static std::atomic<int> g_panelState{0};   // 0 sin datos, 1 sala visible, 2 hay un juego abierto
static std::atomic<bool> g_exitVR{false};    // volver a la ventana 2D (botón de la sala o los dos joysticks apretados)

static void receivePanels(const std::string &t) {
    bool lobby = t.find("\"lobby\":true") != std::string::npos;
    g_panelState = lobby ? 1 : 2;
    PanelPose l = lobby ? parsePanel(t, "\"list\":") : PanelPose{};
    PanelPose d = lobby ? parsePanel(t, "\"desk\":") : PanelPose{};
    std::lock_guard<std::mutex> lk(g_panelLock);
    g_lobby = lobby; g_pList = l; g_pDesk = d;
}

/// [6][0][w u16][h u16][tamaño original u32] + RGBA comprimido (deflate)
static void receiveList(const uint8_t *p, size_t n) {
    if (n < 11) return;
    int w = p[2] << 8 | p[3], h = p[4] << 8 | p[5];
    uint32_t raw = (uint32_t)p[6] << 24 | (uint32_t)p[7] << 16 | (uint32_t)p[8] << 8 | p[9];
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || raw != (uint32_t)w * (uint32_t)h * 4) return;
    std::vector<uint8_t> out(raw);
    int r = Z_DATA_ERROR;
    for (int bits : {-15, 15}) {      // deflate "crudo" (Apple) o con cabecera zlib
        z_stream z{};
        if (inflateInit2(&z, bits) != Z_OK) continue;
        z.next_in = (Bytef *)(p + 10); z.avail_in = (uInt)(n - 10);
        z.next_out = out.data(); z.avail_out = raw;
        r = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        if (r == Z_STREAM_END) break;
    }
    if (r != Z_STREAM_END) { LOGE("No pude descomprimir la lista (%d)", r); return; }
    std::vector<uint8_t> flip(raw);
    size_t row = (size_t)w * 4;
    for (int y = 0; y < h; y++) memcpy(flip.data() + (size_t)(h - 1 - y) * row, out.data() + (size_t)y * row, row);
    std::lock_guard<std::mutex> lk(g_panelLock);
    g_listPixels.swap(flip); g_listW = w; g_listH = h; g_listNew = true;
}

// Escritorio de la Mac: un segundo decodificador H.264, con su propia resolución (nítida)
static AMediaCodec *g_deskCodec = nullptr;
// Codec output belongs to the OpenXR compositor. A preview never contains
// a full frame and is only used for ambient light, reflections and bar detection.
static std::atomic<int> deskStatus{0};
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VrActivity_nativeDeskStatus(JNIEnv *,jclass) { return deskStatus.load(); }
static std::atomic<int> deskOutput{0}; // 0 waiting, 1 mono/native movie, 2 synthetic SBS
static std::mutex previewLock;
static std::vector<uint8_t> deskPreview;
static constexpr int previewW=96,previewH=64;
static void receivePreview(const uint8_t *packet,size_t n) {
    if(n!=1+previewW*previewH*4) return;
    std::lock_guard<std::mutex> lock(previewLock);
    deskPreview.assign(packet+1,packet+n);
}
static std::mutex g_deskLock;
static int g_deskW = 0, g_deskH = 0;                       // tamaño del decodificador actual
static std::atomic<uint32_t> notifiedSize{0};
static std::atomic<uint32_t> deskSize{0};    // tamaño que manda la Mac
static std::atomic<bool> g_deskNeedKey{true};
static std::atomic<double> g_typingUntil{0};   // VRmin OS: la Mac avisó que estás escribiendo en su teclado
static std::atomic<bool> g_nativeDesk{false};   // la pantalla de la Mac de VRmin OS se decodifica acá

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetNativeDesk(JNIEnv *, jclass, jboolean on) {
    notifiedSize=0;
    g_nativeDesk=on;
    if(on) g_deskNeedKey=true;
}
#include <condition_variable>
#include "solar_clock.h"
#include "desk_region.h"
#include "workspace_focus.h"
static std::mutex drainMutex;
static std::condition_variable drainSignal;
static bool drainPending=false;
static void wakeDrain() {
    { std::lock_guard<std::mutex> lock(drainMutex); drainPending=true; }
    drainSignal.notify_one();
}
static std::atomic<uint32_t> g_deskIn{0}, g_deskDecoded{0};

static void requestDeskKey() {
    static std::atomic<double> last{0};
    g_deskNeedKey=true;
    double t=nowMs(), prior=last.load();
    if(t-prior<300 || !last.compare_exchange_strong(prior,t)) return;
    sendPacket("{\"type\":\"deskkey\"}");
}

/// [7][key u8][w u16][h u16] + H.264 Annex-B
static void receiveDesk(const uint8_t *p, size_t n) {
    if (n < 7) return;
    bool key = (p[1]&1)!=0;
    int w = p[2] << 8 | p[3], h = p[4] << 8 | p[5];
    if (w < 64 || h < 64 || w > 4096 || h > 4096) return;
    deskSize=(uint32_t(w)<<16)|uint32_t(h);   // el hilo de dibujo crea el decodificador si cambió
    g_deskIn++;
    bool askKey = false;
    {
        std::lock_guard<std::mutex> lk(g_deskLock);
        if (!g_deskCodec || w != g_deskW || h != g_deskH) return;
        if (g_deskNeedKey && !key) askKey = true;   // (al volver a abrir la pantalla: pedir un cuadro completo)
        else {
        ssize_t idx = AMediaCodec_dequeueInputBuffer(g_deskCodec, 4000);
        if (idx < 0) { askKey = true; }
        else {
            size_t cap = 0;
            uint8_t *buf = AMediaCodec_getInputBuffer(g_deskCodec, (size_t)idx, &cap);
            size_t len = n - 6;
            if (!buf || len > cap) { AMediaCodec_queueInputBuffer(g_deskCodec, (size_t)idx, 0, 0, 0, 0); askKey = true; }
            else {
                memcpy(buf, p + 6, len);
                static uint64_t ts = 0;
                // Carry synthetic-stereo layout through the actual output PTS.
                ts=std::max<uint64_t>(ts+2,uint64_t(nowMs()*1000.)) & ~uint64_t(1);
                if(AMediaCodec_queueInputBuffer(g_deskCodec,idx,0,len,ts+((p[1]>>1)&1),0)==AMEDIA_OK) {
                    wakeDrain();
                    if(key) g_deskNeedKey=false;
                } else askKey=true;
            }
        }
        }
    }
    if (askKey) requestDeskKey();
}

// VRmin OS: el monitor virtual, decodificado acá como la pantalla principal (antes pasaba por una vista de Android
// dentro de la ventana, y esa vista se copiaba al visor: un par de cuadros de demora que la principal no tiene)
static std::atomic<bool> g_nativeMon{false}, g_overlayMon{false};
static std::mutex g_monLock;
static AMediaCodec *g_monCodec = nullptr;
static AImageReader *g_monReader = nullptr;
static int g_monW = 0, g_monH = 0;
static std::atomic<int> g_monWantW{0}, g_monWantH{0};
static std::atomic<bool> g_monNeedKey{true};
static const uint32_t MON_STREAM = 0x7FFF0002u;
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetNativeMon(JNIEnv *, jclass, jboolean on) { g_nativeMon = on; if (on) g_monNeedKey = true; }

static void requestMonKey() {
    static std::atomic<double> last{0};
    g_monNeedKey = true;
    const double current = nowMs();
    double prev=last.load();
    if(current-prev<300 || !last.compare_exchange_strong(prev,current)) return;
    sendPacket("{\"type\":\"winkey\",\"id\":2147418114}");
}

/// [8][id u32][key u8][w u16][h u16] + H.264 Annex-B
static void receiveMon(const uint8_t *p, size_t n) {
    if (n < 11) return;
    const bool key = p[5] == 1;
    const int w = p[6] << 8 | p[7], h = p[8] << 8 | p[9];
    if (w < 64 || h < 64 || w > 4096 || h > 4096) return;
    g_monWantW = w; g_monWantH = h;
    bool askKey = false;
    {
        std::lock_guard<std::mutex> lk(g_monLock);
        if (!g_monCodec || w != g_monW || h != g_monH) return;
        if (g_monNeedKey && !key) askKey = true;
        else {
            ssize_t idx = AMediaCodec_dequeueInputBuffer(g_monCodec, 4000);
            if (idx < 0) askKey = true;
            else {
                size_t cap = 0;
                uint8_t *buf = AMediaCodec_getInputBuffer(g_monCodec, (size_t)idx, &cap);
                const size_t len = n - 10;
                if (!buf || len > cap) { AMediaCodec_queueInputBuffer(g_monCodec, (size_t)idx, 0, 0, 0, 0); askKey = true; }
                else {
                    memcpy(buf, p + 10, len);
                    static uint64_t ts = 0;
                    ts = std::max<uint64_t>(ts+1, uint64_t(nowMs()*1000.));
                    if (AMediaCodec_queueInputBuffer(g_monCodec, (size_t)idx, 0, len, ts, 0) == AMEDIA_OK) {
                        wakeDrain();
                        if (key) g_monNeedKey = false;
                    } else askKey = true;
                }
            }
        }
    }
    if (askKey) requestMonKey();
}

// ---------------------------------------------------------------------------
// Puente con la parte Java (VrActivity): el menú y las ventanas de la sala son interfaz de Android
// dibujada en pantallas virtuales; acá se muestran como paneles y se les manda el puntero.
// ---------------------------------------------------------------------------
static JavaVM *g_vm = nullptr;
static jobject g_act = nullptr;
static jmethodID g_jPacket = nullptr, g_jConn = nullptr, g_jPointer = nullptr;
static std::atomic<bool> g_gameActive{false};
static double runtimeStartedMs=0;
static std::atomic<int64_t> gameRequestedMs{0};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeGameTiming(JNIEnv *,jclass,jboolean start) {
    gameRequestedMs.store(start ? int64_t(nowMs()) : 0,std::memory_order_relaxed);
}

static JNIEnv *jenv() {
    JNIEnv *e = nullptr;
    if (!g_vm) return nullptr;
    if (g_vm->GetEnv((void **)&e, JNI_VERSION_1_6) != JNI_OK) g_vm->AttachCurrentThread(&e, nullptr);
    return e;
}

static void javaPacket(const uint8_t *p, size_t n) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jPacket) return;
    jbyteArray arr = e->NewByteArray((jsize)n);
    if (!arr) { e->ExceptionClear(); return; }
    e->SetByteArrayRegion(arr, 0, (jsize)n, (const jbyte *)p);
    e->CallVoidMethod(g_act, g_jPacket, arr);
    if (e->ExceptionCheck()) e->ExceptionClear();
    e->DeleteLocalRef(arr);
}

static void javaConnection(bool c, const std::string &name) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jConn) return;
    jstring s = e->NewStringUTF(name.c_str());
    e->CallVoidMethod(g_act, g_jConn, (jboolean)c, s);
    if (e->ExceptionCheck()) e->ExceptionClear();
    e->DeleteLocalRef(s);
}

static jmethodID g_jInputLock = nullptr;
static jmethodID g_jLookUp = nullptr;   // VRmin OS: miraste hacia arriba (centro de control)
static jmethodID g_jClose = nullptr;    // VRmin OS: tocaste el puntito para cerrar una ventana
static jmethodID g_jFx = nullptr;       // VRmin OS: tocaste el puntito de los efectos (a la derecha de la barrita)
static jmethodID g_jTrace = nullptr, g_jMacs = nullptr, g_jWatch = nullptr, g_jAuth = nullptr, g_jTrust = nullptr, g_jKnows = nullptr, g_jGameState = nullptr, g_jGameMenu = nullptr, g_jPortalDone = nullptr;
static void javaMacs(const std::string &json) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jMacs) return;
    jstring s = e->NewStringUTF(json.c_str());
    e->CallVoidMethod(g_act, g_jMacs, s);
    if (e->ExceptionCheck()) e->ExceptionClear();
    e->DeleteLocalRef(s);
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCableOnly(JNIEnv *, jclass, jboolean on) {
    g_cableOnly = on;
    if (on && g_sock >= 0 && !g_connUsb) shutdown(g_sock, SHUT_RDWR);   // reconectar (ahora solo por el cable)
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetUsbNet(JNIEnv *env, jclass, jlong handle, jstring ifn) {
    const char *c = ifn ? env->GetStringUTFChars(ifn, nullptr) : nullptr;
    { std::lock_guard<std::mutex> lk(g_usbLock); g_usbIf = c ? c : ""; }
    if (c) env->ReleaseStringUTFChars(ifn, c);
    g_usbNet = (uint64_t)handle;
    LOGI("Cable USB: %s", handle ? g_usbIf.c_str() : "sin conexión");
    // Enchufar el cable permite descubrir Macs, nunca cambia de transporte por sí solo.
    std::lock_guard<std::mutex> lk(g_macLock);
    if (g_selectedUsb && g_selectedUsb != uint64_t(handle)) {
        g_selectedUsb = 0; g_retry = {};
        g_target.clear();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeConnectTo(JNIEnv *env, jclass, jstring name) {
    const char *c = env->GetStringUTFChars(name, nullptr);
    bool other;
    { std::lock_guard<std::mutex> lk(g_macLock); g_retry = {}; g_target = c ? c : ""; g_selectedUsb = g_usbNet.load(); other = g_target != g_serverName; }
    if (c) env->ReleaseStringUTFChars(name, c);
    int fd = g_sock.load();
    if (other && fd >= 0) shutdown(fd, SHUT_RDWR);   // estaba conectada a otra Mac
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeDisconnect(JNIEnv *, jclass) {
    { std::lock_guard<std::mutex> lk(g_macLock); g_target.clear(); g_selectedUsb = 0; g_retry = {}; }
    int fd = g_sock.load();
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
}

/// Primer mensaje para la Mac (clave guardada o código del usuario); "" = esperar el código
static std::string javaAuth(const std::string &mac) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jAuth) return "";
    jstring jn = e->NewStringUTF(mac.c_str());
    jstring r = (jstring)e->CallObjectMethod(g_act, g_jAuth, jn);
    e->DeleteLocalRef(jn);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return ""; }
    std::string out;
    if (r) { const char *c = e->GetStringUTFChars(r, nullptr); if (c) { out = c; e->ReleaseStringUTFChars(r, c); } e->DeleteLocalRef(r); }
    return out;
}

/// ¿Es la Mac de siempre? (la huella de su certificado; "" si la conexión no está cifrada). Falso: no mandarle nada
static bool javaTrust(const std::string &mac, const std::string &huella) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jTrust) return false;
    jstring a = e->NewStringUTF(mac.c_str()), b = e->NewStringUTF(huella.c_str());
    jboolean r = e->CallBooleanMethod(g_act, g_jTrust, a, b);
    e->DeleteLocalRef(a); e->DeleteLocalRef(b);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return false; }
    return r;
}
/// ¿A esta Mac ya se le habló cifrado? (entonces, nunca más sin cifrar)
static bool javaKnowsIdentity(const std::string &mac) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jKnows) return false;
    jstring a = e->NewStringUTF(mac.c_str());
    jboolean r = e->CallBooleanMethod(g_act, g_jKnows, a);
    e->DeleteLocalRef(a);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return true; }
    return r;
}

// Juego VR: menú propio (mantener el botón de menú izquierdo), ventanas que flotan durante el juego y
// manos reales dentro del juego (experimental)
static const int GAME_MENU_ID = 0x2FFFFFD0;
static const int VRTICE_NOTE_ID = 0x2FFFFFD1;
static const int GUION_ID = 0x2FFFFFD2;          // el guion para grabar: lo ve quien tiene el visor, y no sale en la grabación
static std::atomic<bool> g_guionOn{false};
static jmethodID g_jGameWrist=nullptr;
static std::atomic<int> g_wristSide{-1}, g_wristCapture{-1}, g_wristWindow{-1};
static float g_gameWristPos[3]={};
static XrPosef g_wristGrip[2]={};
static std::atomic<bool> g_gameMenu{false};      // el menú del juego está abierto (el juego no recibe los botones)
static std::atomic<bool> g_gameHands{false};     // manos reales también durante el juego (experimental)
static std::atomic<bool> g_steamVR{false};       // el juego corre con SteamVR real (lo avisa la Mac): se le mandan los dedos
static std::atomic<bool> g_handGestures{true};
// Ajuste del ángulo de las manos y el láser en los juegos (grados, se suma a lo de fábrica):
// inclinación (arriba/abajo) y giro (sobre el eje largo de la mano). Vale con manos y con controles.
static std::atomic<float> g_gripPitch[2] = {{0.f}, {0.f}}, g_gripRoll[2] = {{0.f}, {0.f}};   // [0] izquierda · [1] derecha
/// Aplica el ajuste a una pose (giro sobre su X propio y después sobre su Z propio; el giro va en espejo en la izquierda)
static XrQuaternionf adjustPose(XrQuaternionf q, float pitchDeg, float rollDeg, int side) {
    const float hA = pitchDeg * 3.14159265f / 180.f * 0.5f, rx = sinf(hA), rw = cosf(hA);
    XrQuaternionf r{q.w * rx + q.x * rw, q.y * rw + q.z * rx, -q.y * rx + q.z * rw, q.w * rw - q.x * rx};
    const float hR = (side == 0 ? -1.f : 1.f) * rollDeg * 3.14159265f / 180.f * 0.5f, rz = sinf(hR), rzw = cosf(hR);
    return {r.x * rzw + r.y * rz, -r.x * rz + r.y * rzw, r.w * rz + r.z * rzw, r.w * rzw - r.z * rz};
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandAngles(JNIEnv *, jclass, jfloat pl, jfloat rl, jfloat pr, jfloat rr) {
    g_gripPitch[0] = pl; g_gripRoll[0] = rl; g_gripPitch[1] = pr; g_gripRoll[1] = rr;
}
// El teclado se abre debajo de esta pantalla o ventana
static std::atomic<int> g_kbAnchor{-1};

// ---------------------------------------------------------------------------
// Modo Centinela: el visor queda apoyado en el escritorio mirándote, sigue los controles, y el juego se ve en la
// pantalla de la Mac. La «cabeza» que recibe el juego es virtual: a tu altura, detrás de tus manos, y (después
// de calibrar) se mueve con los controles (agacharte, inclinarte).
// ---------------------------------------------------------------------------
static std::atomic<bool> g_vigia{false};
static std::atomic<bool> g_vigiaCalReq{false};
static std::atomic<float> g_vigiaH{1.75f};   // altura de la cabeza en el Modo Centinela (m)
// Cabeza vista por la cámara de la Mac (lo que te moviste desde que se centró, en metros y radianes)
struct CamHead { double at = 0; bool ok = false; float dx = 0, dy = 0, dz = 0, yaw = 0, pitch = 0; };
static std::mutex g_camHeadLock;
static CamHead g_camHead;
// Muñecas vistas por la cámara de la Mac (en la imagen, 0 a 1; c = confianza): 0 izquierda, 1 derecha (tuyas)
struct CamHands { double at = 0; float x[2] = {0, 0}, y[2] = {0, 0}, c[2] = {0, 0}; };
static CamHands g_camHands;
/// De la imagen de la cámara de la Mac a la sala: se aprende mientras el visor ve los controles (mínimos cuadrados
/// que se van olvidando de a poco) y se usa cuando deja de verlos. pos = W · (x, y, 1)
struct CamFit {
    double A[3][3] = {}, B[3][3] = {};   // Σ f·fᵀ y Σ f·posᵀ
    double n = 0;
    void add(float x, float y, const XrVector3f &p) {
        const double f[3] = {x, y, 1}, q[3] = {p.x, p.y, p.z};
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { A[i][j] = A[i][j] * 0.997 + f[i] * f[j]; B[i][j] = B[i][j] * 0.997 + f[i] * q[j]; }
        n = n * 0.997 + 1;
    }
    bool predict(float x, float y, float out[3]) const {
        if (n < 40) return false;
        // resolver A · w = B (columna por columna), con Cramer
        auto det = [](const double m[3][3]) { return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]); };
        double D = det(A);
        if (fabs(D) < 1e-6 * n * n * n) return false;   // las muestras no alcanzan (todas en el mismo lugar)
        const double f[3] = {x, y, 1};
        for (int k = 0; k < 3; k++) {
            double w[3];
            for (int c = 0; c < 3; c++) {
                double M[3][3];
                for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) M[i][j] = j == c ? B[i][k] : A[i][j];
                w[c] = det(M) / D;
            }
            out[k] = (float)(w[0] * f[0] + w[1] * f[1] + w[2] * f[2]);
        }
        return true;
    }
};
static CamFit g_camFit[2];
static float jsonNum(const std::string &t, const char *key) {
    size_t p = t.find(key);
    return p == std::string::npos ? 0.f : (float)atof(t.c_str() + p + strlen(key));
}
/// Un número de ventana o pantalla, entero (con jsonNum, en float, los grandes —las pantallas, 0x4000_0000 + su número—
/// perdían los últimos dígitos: 1073741928 llegaba como 1073741952 y la ventana sacada no se encontraba)
static int jsonId(const std::string &t, const char *key) {
    size_t p = t.find(key);
    return p == std::string::npos ? 0 : (int)strtoll(t.c_str() + p + strlen(key), nullptr, 10);
}
// Vibración que pide el juego (llega por la red, se aplica en el próximo cuadro). dur en ms (< 0 = la mínima),
// amp 0..1 (0 = parar), freq en Hz (0 = la del control).
struct Haptic { bool pending = false; float dur = 0, amp = 0, freq = 0; };
static Haptic g_haptic[2];
static std::mutex g_hapticLock;
// Un toque suave al usar los menús de VRmin (sin pisar una vibración del juego que todavía no salió)
static std::atomic<int> g_uiHand{1};   // la mano que apunta a los menús
static void uiPulse(int h, float amp, float dur) {
    if (h < 0 || h > 1) return;
    std::lock_guard<std::mutex> lk(g_hapticLock);
    if (!g_haptic[h].pending) g_haptic[h] = {true, dur, amp, 0};
}
struct Vigia {
    bool calibrated = false;
    float calMid[3] = {0, 0, 0}, calHead[3] = {0, 0, 0};
    float fwd[2] = {0, -1};         // hacia dónde mirás (hacia el visor), en el piso
    float yawOff = 0;               // giro con el joystick derecho
    float head[3] = {0, 1.64f, 0};  // cabeza (suavizada)
    float mid[3] = {0, 1.2f, 0};    // punto medio de los controles (suavizado)
    bool haveMid = false;
    double calAt = 0;               // cuenta regresiva para calibrar
    double lastMsg = 0;
    bool turned = false;
    // Marco del juego: se gira y se corre todo (cabeza y controles) para que mires hacia adelante del juego (−Z)
    // parado en el centro, aunque el visor esté apoyado en cualquier dirección. Se toma al empezar, al calibrar
    // y al recentrar (botón de Meta).
    std::atomic<bool> needFrame{true};
    float c[2] = {0, 0}, yaw0 = 0;
    bool haveFrame = false;
    float yOff = 0;   // corrimiento de altura de la sala (se saca: el juego recibe alturas reales)
    // Corrección del piso: con el visor apoyado, el Quest a veces calcula mal dónde está el piso (las manos le
    // quedan muy arriba o muy abajo). Se mide con los controles: al calibrar (delante del pecho) siempre, y al
    // empezar solo si la diferencia es grande.
    float corr = 0;
    bool calNow = false, didStartFloor = false;
    bool handOk[2] = {true, true};   // la posición de cada control es creíble este cuadro
    bool headTracked = true;
    bool camOn = false;               // la cámara de la Mac está siguiendo tu cabeza
    float camYaw = 0, camPitch = 0;         // el visor sabe dónde está (si no, los controles quedan «adivinados» cerca suyo)
    double untrackedSince = 0;
    float lastHand[2][3] = {{0, 0, 0}, {0, 0, 0}};
    double handStillSince[2] = {0, 0};
    // Cuerpo: manos promediadas (lentas) y su referencia (al centrar), con la cabeza de referencia (x, z)
    float slow[3] = {0, 0, 0}, ref[3] = {0, 0, 0}, refHead[2] = {0, 0};
    bool haveSlow = false, haveRef = false;
    // Mirar alrededor con el pulgar apoyado en el joystick derecho
    bool looking = false;
    float lookY0 = 0, lookP0 = 0, lookYaw = 0, lookPitch = 0;
};
static Vigia g_vg;
/// Lleva una pose del espacio de la sala al marco del Modo Centinela
static void vigiaXf(XrPosef &p) {
    p.position.y -= g_vg.yOff;
    if (!g_vg.haveFrame) return;
    const float th = -g_vg.yaw0, cs = cosf(th), sn = sinf(th);
    const float x = p.position.x - g_vg.c[0], z = p.position.z - g_vg.c[1];
    p.position.x = x * cs + z * sn;
    p.position.z = -x * sn + z * cs;
    const float s = sinf(th * 0.5f), w = cosf(th * 0.5f);
    const XrQuaternionf b = p.orientation;
    p.orientation = {w * b.x + s * b.z, w * b.y + s * b.w, w * b.z - s * b.x, w * b.w - s * b.y};
    // Giro del cuerpo (pulgar en el joystick derecho): todo gira alrededor de la cabeza
    const float ly = g_vg.lookYaw;
    if (ly != 0.f) {
        const float hx0 = g_vg.head[0] - g_vg.c[0], hz0 = g_vg.head[2] - g_vg.c[1];
        const float px = hx0 * cs + hz0 * sn, pz = -hx0 * sn + hz0 * cs;   // la cabeza en el marco del juego
        const float c2 = cosf(ly), s2 = sinf(ly);
        const float rx = p.position.x - px, rz = p.position.z - pz;
        p.position.x = px + rx * c2 + rz * s2;
        p.position.z = pz - rx * s2 + rz * c2;
        const float s3 = sinf(ly * 0.5f), w3 = cosf(ly * 0.5f);
        const XrQuaternionf o = p.orientation;
        p.orientation = {w3 * o.x + s3 * o.z, w3 * o.y + s3 * o.w, w3 * o.z - s3 * o.x, w3 * o.w - s3 * o.y};
    }
}
// Recentrar en un juego (botón del menú del juego): el juego pasa a creer que estás en el centro, mirando hacia
// adelante. Se corre todo lo que se le manda (cabeza, controles, manos), como hace el Modo Centinela; la imagen que
// vuelve se muestra con tu pose real (la del historial), así que no hay que deshacer nada. Se olvida al cerrar el juego
// y con el recentrado de Meta (ese cambia el espacio del visor).
struct GameRc { bool on = false; float c[2] = {0, 0}, yaw0 = 0; };
static GameRc g_rc;
static std::atomic<bool> g_rcWant{false};
static void rcXf(XrPosef &p) {
    if (!g_rc.on) return;
    const float th = -g_rc.yaw0, cs = cosf(th), sn = sinf(th);
    const float x = p.position.x - g_rc.c[0], z = p.position.z - g_rc.c[1];
    p.position.x = x * cs + z * sn;
    p.position.z = -x * sn + z * cs;
    const float s = sinf(th * 0.5f), w = cosf(th * 0.5f);
    const XrQuaternionf b = p.orientation;
    p.orientation = {w * b.x + s * b.z, w * b.y + s * b.w, w * b.z - s * b.x, w * b.w - s * b.y};
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeGameRecenter(JNIEnv *, jclass) { g_rcWant = true; }
static void vigiaSay(const char *msg) {
    std::string t = "{\"type\":\"vigia\",\"msg\":\"";
    t += msg; t += "\"}";
    sendPacket(t);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetVigia(JNIEnv *, jclass, jboolean on) {
    g_vigia = on;
    if (on) { g_vg.calibrated = false; g_vg.haveMid = false; g_vg.yawOff = 0; g_vg.calAt = 0; g_vg.haveFrame = false; g_vg.needFrame = true; g_vg.corr = 0; g_vg.calNow = false; g_vg.didStartFloor = false; g_vg.haveSlow = false; g_vg.haveRef = false; }
    sendPacket(on ? "{\"type\":\"vigia\",\"on\":true}" : "{\"type\":\"vigia\",\"on\":false}");
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetVigiaHeight(JNIEnv *, jclass, jfloat m) { g_vigiaH = m > 1.0f && m < 2.3f ? m : 1.75f; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeVigiaCalibrate(JNIEnv *, jclass) { g_vigiaCalReq = true; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetKeyboardAnchor(JNIEnv *, jclass, jint id) { g_kbAnchor = id; }
static std::atomic<int> g_frameGenMode{0};       // generación de cuadros: 0 apagada, 1 completar hasta los Hz del visor, 2 mitad (Meta)
static std::atomic<bool> g_frameGenOn{false};    // (este cuadro se están generando cuadros: para el indicador)
static std::atomic<bool> g_frameGenSent{false};  // ya se le avisó a la Mac el estado actual   // en los juegos, la mano sin control hace de control con gestos
static bool g_inGameNow = false;                 // este cuadro se ve un juego
static char g_appVersion[32] = "?";              // versión de la app (para el registro)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetVersion(JNIEnv *env, jclass, jstring v) {
    const char *c = env->GetStringUTFChars(v, nullptr);
    if (c) { snprintf(g_appVersion, sizeof g_appVersion, "%s", c); env->ReleaseStringUTFChars(v, c); }
}

// ---------------------------------------------------------------- Cierres inesperados
// Si la parte nativa se cae, se guarda en un archivo qué señal fue y la pila (biblioteca + desplazamiento); la próxima vez
// que abre la app, la parte Java lo lee y se manda al registro de la Mac al conectar (nativeSetCrashNote).
static int g_crashFd = -1;
static struct sigaction g_oldSig[32];
struct CrashBt { uintptr_t pc[40]; int n; };
static _Unwind_Reason_Code crashStep(struct _Unwind_Context *c, void *arg) {
    CrashBt *b = (CrashBt *)arg;
    uintptr_t pc = _Unwind_GetIP(c);
    if (pc && b->n < 40) b->pc[b->n++] = pc;
    return b->n < 40 ? _URC_NO_REASON : _URC_END_OF_STACK;
}
static void crashWrite(const char *s) { if (g_crashFd >= 0) { ssize_t r = write(g_crashFd, s, strlen(s)); (void)r; } }
static void crashHandler(int sig, siginfo_t *si, void *uc) {
    char line[320];
    snprintf(line, sizeof line, "Señal %d (código %d) en %p · hilo %d\n", sig, si ? si->si_code : 0, si ? si->si_addr : nullptr, gettid());
    crashWrite(line);
    CrashBt b{}; _Unwind_Backtrace(crashStep, &b);
    for (int i = 0; i < b.n; i++) {
        Dl_info d{};
        if (dladdr((void *)b.pc[i], &d) && d.dli_fname) {
            const char *f = strrchr(d.dli_fname, '/');
            snprintf(line, sizeof line, "#%02d %s+0x%lx %s\n", i, f ? f + 1 : d.dli_fname, (unsigned long)(b.pc[i] - (uintptr_t)d.dli_fbase),
                     d.dli_sname ? d.dli_sname : "");
        } else snprintf(line, sizeof line, "#%02d 0x%lx\n", i, (unsigned long)b.pc[i]);
        crashWrite(line);
    }
    if (g_crashFd >= 0) { close(g_crashFd); g_crashFd = -1; }
    sigaction(sig, &g_oldSig[sig], nullptr);   // el sistema sigue con lo suyo (su propio informe)
    raise(sig);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCrashFile(JNIEnv *env, jclass, jstring path) {
    const char *c = env->GetStringUTFChars(path, nullptr);
    if (!c) return;
    g_crashFd = open(c, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    env->ReleaseStringUTFChars(path, c);
    struct sigaction sa{};
    sa.sa_sigaction = crashHandler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) sigaction(s, &sa, &g_oldSig[s]);
}
static std::mutex g_crashNoteLock;
static std::string g_crashNote;   // lo que pasó la última vez (se manda al conectar)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCrashNote(JNIEnv *env, jclass, jstring note) {
    const char *c = env->GetStringUTFChars(note, nullptr);
    if (!c) return;
    std::lock_guard<std::mutex> lk(g_crashNoteLock);
    g_crashNote = c;
    env->ReleaseStringUTFChars(note, c);
}

static void javaBool(jmethodID m, bool v) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !m) return;
    e->CallVoidMethod(g_act, m, (jboolean)v);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPanelInGame(JNIEnv *, jclass, jint id, jboolean on);
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetGameHands(JNIEnv *, jclass, jboolean on) { g_gameHands = on; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCloseGameMenu(JNIEnv *, jclass) { g_gameMenu = false; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandGestures(JNIEnv *, jclass, jboolean on) { g_handGestures = on; }
// Altura en la sala y en los juegos (0 = la real del visor). Se mide al elegirla y al recentrar.
static std::atomic<float> g_heightM{1.75f};
static std::atomic<bool> g_heightDirty{true};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHeight(JNIEnv *, jclass, jfloat m) { g_heightM = m; g_heightDirty = true; }
// Moverse por la sala con las manos (puño con el pulgar encima: adelante = teletransporte, a los costados = girar)
static std::atomic<bool> g_handMove{true};
// Controles y manos en pausa (para mirar algo y comer o usar el celular sin tocar nada): A+B, X+Y o pulgar con meñique derecho
static std::atomic<bool> g_inputLock{false}, g_inputLockReq{false};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeToggleInputLock(JNIEnv *, jclass) { g_inputLockReq = true; }   // (el botón de la barra)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandMove(JNIEnv *, jclass, jboolean on) { g_handMove = on; }
// Movimiento en la sala: giro (0 por saltos, 1 suave), grados por salto, velocidad del giro suave (°/s),
// desplazamiento (0 teletransporte, 1 joystick, 2 los dos), velocidad al caminar (m/s) y viñeta al moverte
static std::atomic<int> g_turnMode{0}, g_snapDeg{30}, g_turnSpeed{120}, g_moveMode{0};
static std::atomic<float> g_moveSpeed{2.0f};
static std::atomic<bool> g_vignette{true};
static float g_vigAmt = 0;   // (hilo de dibujo) cuánto se oscurecen los bordes ahora
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLocomotion(JNIEnv *, jclass, jint turnMode, jint snapDeg, jint turnSpeed, jint moveMode, jfloat moveSpeed, jboolean vignette) {
    g_turnMode = turnMode; g_snapDeg = std::max(5, (int)snapDeg); g_turnSpeed = std::max(10, (int)turnSpeed);
    g_moveMode = moveMode; g_moveSpeed = moveSpeed; g_vignette = vignette;
}
// «Traer todo al frente»: gira la sala y las ventanas para que queden delante de donde mirás
static std::atomic<bool> g_recenter{false};
// Recentrar con el botón de Meta: el espacio de la sala (STAGE) no gira con el recentrado, así que la sala quedaba
// donde estaba (a veces a un costado): unos cuadros después (con la pose ya nueva) se trae todo al frente
static std::atomic<int> g_recenterIn{0};
static std::atomic<int64_t> g_recenterAt{0};   // VRmin OS: cuándo cambia de verdad el espacio al recentrar con el botón de Meta
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeRecenter(JNIEnv *, jclass) { g_recenter = true; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetFrameGen(JNIEnv *, jclass, jint mode) { g_frameGenMode = std::max(0, std::min(2, (int)mode)); g_frameGenSent = false; }

/// VRmin OS: el puntito de una ventana se tocó
static void javaClose(int id) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jClose) return;
    e->CallVoidMethod(g_act, g_jClose, (jint)id);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// VRmin OS: el puntito de los efectos de una ventana se tocó (abre su menú: 3D y curva)
static void javaFx(int id) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jFx) return;
    e->CallVoidMethod(g_act, g_jFx, (jint)id);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// VRmin OS: mirar hacia arriba un momento muestra la flechita del centro de control; bajar la vista la saca
static void lookUpCheck(const float fwd[3], float dt, bool nearButton) {
    static bool up = false;
    static float held = 0;
    const bool now = up ? (nearButton || fwd[1] > 0.30f) : fwd[1] > 0.50f;   // (~30° para que aparezca; vuelve a bajar cerca de ~17°)
    held = now != up ? held + dt : 0;
    if (held < (now ? 0.35f : 0.6f)) return;
    up = now; held = 0;
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jLookUp) return;
    e->CallVoidMethod(g_act, g_jLookUp, (jboolean)up);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// VRmin OS: mirar hacia abajo un momento muestra la píldora que mueve todas las ventanas juntas; levantar la vista la saca
static jmethodID g_jLookDown = nullptr;
static bool g_moveAllHeld = false;   // (arrastrando la píldora: no se va aunque levantes la vista)
static void lookDownCheck(const float fwd[3], float dt) {
    static bool down = false;
    static float held = 0;
    if (g_moveAllHeld) { held = 0; return; }
    const bool now = down ? fwd[1] < -0.30f : fwd[1] < -0.50f;   // (~30° para que aparezca; se va arriba de ~17°)
    held = now != down ? held + dt : 0;
    if (held < (now ? 0.35f : 0.9f)) return;
    down = now; held = 0;
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jLookDown) return;
    e->CallVoidMethod(g_act, g_jLookDown, (jboolean)down);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// El guion para grabar: 1 sigue, -1 vuelve
static jmethodID g_jGuion = nullptr;
static void javaGuion(int d) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jGuion) return;
    e->CallVoidMethod(g_act, g_jGuion, (jint)d);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
/// Miraste el reloj: abrir o cerrar el menú
static void javaWatch() {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jWatch) return;
    e->CallVoidMethod(g_act, g_jWatch);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
/// VRmin OS: el clic suave al tocar un botón, desde donde está (pan: -1 izquierda … 1 derecha; vol: 0 a 1)
static jmethodID g_jClick = nullptr;
static void javaClick(float pan, float vol) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jClick) return;
    e->CallVoidMethod(g_act, g_jClick, (jfloat)pan, (jfloat)vol);
    if (e->ExceptionCheck()) e->ExceptionClear();
}
/// VRmin OS: el botón para conectarte a la Mac, arriba de tu notebook (aparece o se va)
static jmethodID g_jMacBtn = nullptr;
static void javaMacButton(bool show) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jMacBtn) return;
    e->CallVoidMethod(g_act, g_jMacBtn, (jboolean)show);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// VRmin OS: una ventana de tamaño libre cambió de tamaño (Java acomoda su contenido)
static jmethodID g_jPanelCrop = nullptr;
static void javaPanelCrop(int id, int cw, int ch) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jPanelCrop) return;
    e->CallVoidMethod(g_act, g_jPanelCrop, (jint)id, (jint)cw, (jint)ch);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// VRmin OS: la perilla cambió con los controles
static jmethodID g_jEnvBlend = nullptr;
static void javaEnvBlend(float b) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jEnvBlend) return;
    e->CallVoidMethod(g_act, g_jEnvBlend, (jfloat)b);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

/// El portal quedó listo: el cartel de cómo dibujarlo se va
static void javaPortalDone() {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jPortalDone) return;
    e->CallVoidMethod(g_act, g_jPortalDone);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

static void javaPointer(int id, int action, float u, float v, float scroll) {
    JNIEnv *e = jenv();
    if (!e || !g_act || !g_jPointer) return;
    e->CallVoidMethod(g_act, g_jPointer, (jint)id, (jint)action, u, v, scroll);
    if (e->ExceptionCheck()) e->ExceptionClear();
}

struct UiHeld { AImage *img; EGLImageKHR egl; };
constexpr int ORBIT_ENV=19, CAVE=23, SIROCO=24, CITY=28, STUDIO=29, TRAIN=30;   // (del 25 al 27, tus VRtice)

struct UndoPanel { int id; XrPosef pose; float wm, hm, curve; int glue; float gx, gy; bool follow=false; };
struct UiPanel {
    struct Theater {
        UndoPanel base{};
        XrPosef target{};
        bool active=false;
        float blend=0, mpp=0, enlarge=1;
        double time=0;
    } theater;
    bool softImage=false;
    double sleepDrainMs=-500;
    bool noticeExpanded=false, arcInitialized=false;
    bool stereoReady=false, swapEyes=false;
    GLuint mirrorTex = 0, mirrorFbo = 0;
    double mirrorTime = -1000, lastPaintMs=-1000;
    float focusShade = 0;
    bool mirrorDirty = true;
    int id = 0, w = 0, h = 0;
    float wm = 1, hm = 1;        // tamaño en metros
    bool tv = false, dead = false, placed = false, ready = false;
    AImageReader *reader = nullptr;
    XrPosef pose{};
    std::deque<UiHeld> held;
    AImage *late = nullptr;      // la última imagen que llegó mientras no la mirabas (se dibuja al volver a verla)
    double sightAt = 0;          // cuándo estuvo a la vista por última vez
    // swapchain (se crea en el hilo de dibujo)
    XrSwapchain sc = XR_NULL_HANDLE;
    int mips = 1;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
    std::vector<GLuint> fbos;
    int parent = 0;              // barra de botones de otro panel (va pegada arriba a la izquierda de él)
    bool curved = false;         // curvada (como un monitor curvo)
    float radius = 0;            // radio de la curva (la distancia a la que estabas al curvarla)
    double hotUntil = 0;         // hasta cuándo se ve su barra de botones (aparece al apuntarle)
    float baseW = 0, baseH = 0;  // tamaño original de una barra de botones (crece con la distancia para que se pueda usar)
    int dock = 0;                // barra de botones: 0 arriba a la izquierda (por fuera), 1 abajo a la derecha
    int dockAt = 0;              // VRmin OS (dock 3, los consejos): debajo de 0 la píldora, 1 cerrar, 2 los efectos, 3 la esquina
    float growK = 0, growAt[3] = {0, 0, 0};   // cuánto creció la barra y dónde estaba su ventana (no cambia al mover la cabeza)
    bool noTouch = false;        // el láser no toca esta pantalla (los botones de su barra sí)
    int lastImg = -1;            // la imagen más nueva del swapchain (para el 3D)
    bool fresh = false;          // cambió desde la última vez que se armó el 3D
    // 3D: una imagen por ojo
    XrSwapchain sc3[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::vector<XrSwapchainImageOpenGLESKHR> images3[2];
    std::vector<GLuint> fbos3[2];
    // 3D de una ventana (la TV usa el 3D general del escritorio)
    int mode3d = 0;                  // 0 apagado, 1 IA, 2 SBS, 3 arriba/abajo
    // 3D real (SBS, arriba/abajo): sin las barras negras del video, y ampliado (puede pasarse de los bordes)
    float zoom = 1;                  // 1 = el tamaño del video en la pantalla
    float crop[4] = {0, 0, 1, 1};    // lo que es video (sin barras), en la imagen de un ojo
    double cropAt = 0;
    bool direct=false;
    int directMode=0;
    bool fillOn = false;             // este cuadro se muestra solo el video (recortado y ampliado)
    float fillOff[2] = {0, 0}, fillSize[2] = {1, 1};   // dónde va y de qué tamaño (en metros, respecto de la pantalla)
    int lastMode = -1;
    bool hud = false;                // indicador de rendimiento: va pegado a la vista
    bool savedBeforeGame = false;
    XrPosef beforeGamePose{};
    int beforeGameGlue = 0;
    float beforeGameW = 0, beforeGameH = 0;
    bool inGame = false;             // se ve durante un juego VR (el menú del juego y las ventanas abiertas desde él)
    float curveAmt = 0;              // cuánto se curva (0 = plana, 1 = muy curva)
    float flatFrom = 0;              // (la curva que tenía antes de poner plano su grupo: vuelve al curvarlo)
    float baseWm = 0;                // tamaño original (el control de tamaño es relativo a esto)
    uint32_t imgVer = 0;             // ajustes de imagen con los que se armó la última copia
    bool follow = false, folInit = false;   // fijada a la vista: te sigue suavemente cuando girás
    bool resizedDesk=false;
    double openAt = 0, closeAt = 0;         // animaciones: cuándo apareció (y cuándo se empezó a cerrar)
    bool restore = false;                   // VRmin OS: vuelve a abrirse al entrar: donde la habías dejado
    float barK = 0, grabK = 0;              // barrita: 0 quieta · 0,5 apuntada · 1 agarrada; ventana «levantada» al moverla
    bool closable = false;                  // VRmin OS: un puntito al lado de la barrita la cierra (como en visionOS)
    bool fromLayout = false;                // VRmin OS: volvió a donde lo habías dejado (no se corre)
    bool freeform = false; int cw = 0, ch = 0; float mpp = 0;   // VRmin OS: tamaño libre (se ve solo el centro de cw × ch píxeles)
    bool freeResize = false;                // (ancho y alto por separado; si no, las esquinas mantienen la forma)
    double cropSentAt = 0;
    float dotK = 0;                         // el puntito: 0 quieto · 1 apuntado
    bool fxable = false; float fxK = 0;
    bool macScreen = false;                 // VRmin OS: muestra una pantalla de la Mac (monitor virtual u otra): el láser no la toca     // VRmin OS: el puntito de los efectos, a la derecha de la barrita (0 quieto · 1 apuntado)
    float cornerK = 0;                      // las esquinas para cambiar el tamaño: 0 escondidas · 1 a la vista
    float cornerPx = 0;                     // el redondeo de su vidrio, en píxeles de su imagen (0 = no se sabe)
    bool pinned = false;                    // posición protegida
    int glue = 0;                           // VRmin OS: pegada a otras (mismo número = mismo grupo; 0 = suelta)
    float gx = 0, gy = 0;                   // (dónde está en su grupo, estirado: metros desde la ventana de referencia)
    float liftX = 0, liftV = 0;             // agarrada: se acerca; al soltarla vuelve con un resorte (posición y velocidad)
    float folOff[3] = {0, 0, 0};            // dónde está respecto de tu cabeza (derecha, arriba, adelante)
    float str3d = 0.009f;
    float vrect[4] = {0, 0, 1, 1};   // dónde está la imagen de la Mac dentro de la ventana
    bool vset = false;               // (VRmin OS: tiene imagen de la Mac —opaca—: el lugar no se dibuja detrás)
    GLuint depthTex = 0;
    bool depthReady = false;
    double depthSeenAt = 0;          // cuándo se subió la última profundidad a su textura
    float lastStr = -1;
};
#include "display_stretch.h"
static DisplayStretch displayStretch;
static std::atomic<double> stretchUntil{0};
static std::mutex g_uiLock;
static std::atomic<bool> g_pointClickable{false};   // el láser está sobre algo que se puede tocar (botón, lista…)

// 3D automático del escritorio: profundidad calculada por una IA en la Mac
static std::atomic<int> g_3dMode{0};
static std::atomic<int> g_handModel{0};        // 0 control remoto, 1 celular, 2 banana, 3 lápiz
static std::atomic<int> g_handColor{1};        // tono de piel: 0 (muy clara) … 5 (muy oscura)
static std::atomic<int> g_tzMin{INT32_MIN};    // diferencia horaria del Quest en minutos (la manda Java; si no, la del sistema)
static std::atomic<bool> g_realHands{true};   // ver las manos (y los controles) reales
static float g_palmDot[3] = {0, 0, 0};          // dónde dibujar el puntito de progreso (mirando el borde de la mano)
static std::atomic<bool> g_watchOn{true};       // reloj en la muñeca izquierda (mirarlo abre o cierra el menú)
static std::atomic<float> g_watchProg{0};        // cuánto falta para que se abra el menú (0 a 1), mientras lo mirás
static float g_watchWorld[3] = {0, 1.2f, -0.4f};   // dónde estaba el reloj cuando lo miraste (para poner el menú encima)
static const int KEYBOARD_ID = 0x2FFFFFC0;          // el teclado para escribir en la Mac
static const int LOCK_NOTE_ID = 0x2FFFFFB1;         // el aviso de «controles y manos en pausa» (va donde el teclado)
static const int PORTAL_HINT_ID = 0x2FFFFFB0;       // el aviso de cómo dibujar un portal
static const int WRIST_MENU_ID = 0x2FFFFFE0;        // el menú que aparece sobre el reloj
static std::atomic<bool> g_wristFollow{true};       // el menú del reloj lo sigue (o quedó suelto, como una ventana)
static std::atomic<bool> g_menuAtDock{false};       // VRmin OS: el menú se abrió desde el dock (va delante tuyo, arriba de los widgets)
static float g_watchNow[3] = {0, 1.2f, -0.4f};      // dónde está el reloj ahora
static bool g_watchNowOk = false;
static std::atomic<int> g_laserColor{0};       // 0 ámbar (el clásico), 1 blanco, 2 celeste, 3 verde, 4 rojo, 5 violeta, 6 rosa, 7 amarillo
// VRmin OS: el color de todo (el del láser, que se elige en Ajustes › Apariencia)
static const float ACCENT_RGB[8][3] = {{0.90f, 0.66f, 0.29f}, {0.94f, 0.94f, 0.95f}, {0.35f, 0.75f, 1.0f}, {0.35f, 0.95f, 0.55f},
                                       {1.0f, 0.33f, 0.30f}, {0.72f, 0.45f, 1.0f}, {1.0f, 0.45f, 0.75f}, {0.95f, 0.92f, 0.35f}};
static const float *accentRGB() {
    const int c=g_laserColor.load();
    if(c>=0) return ACCENT_RGB[std::min(7,c)];
    static thread_local float rgb[3];
    for(int i=0;i<3;i++) rgb[i]=((uint32_t(c)>>(16-8*i))&255)/255.f;
    return rgb;
}
static std::atomic<float> g_laserGain{1.f};    // intensidad del láser (0,15 a 1,7; 1 = normal)
// Ajustes de imagen (filtros): brillo, contraste, saturación, nitidez, calidez
static std::mutex g_imgLock;
static float g_img[5] = {1, 1, 1, 0, 0};
static std::atomic<uint32_t> g_imgVer{0};
static std::atomic<bool> g_sgsr{false}, g_sgsrActive{false}, g_lockDisplay{true};
static std::atomic<bool> g_mixedHands{false}, g_companion{false};
static std::atomic<int> g_simulState{0};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeLiveVR(JNIEnv *, jclass, jboolean lock, jboolean mixed, jboolean companion) {
    g_lockDisplay = lock; g_mixedHands = mixed; g_companion = companion;
}
static std::atomic<float> g_3dStrength{0.008f};
static std::atomic<bool> g_leds{true};
static std::atomic<float> g_lightGain{1.0f};   // brillo de la pantalla y de las luces de atrás
constexpr int AURORA_ENV = 18;
// Los paisajes con día y noche propios: 90 Hz, su presupuesto de placa y la luz de la pantalla encima
static bool sunny(int env) { return env==AURORA_ENV || env==SIROCO || env==CAVE || env==CITY || env==ORBIT_ENV || env==STUDIO || env==TRAIN; }
static bool mirrors(int env) { return env==AURORA_ENV || env==CAVE || env==CITY; }   // (tienen agua que refleja las ventanas)
static std::atomic<int> g_env{0};              // 0 living, 1 espacio, 2 cine, 3 passthrough (tu cuarto real, sin moverte), 4 carga (el vacío de la pantalla de carga)
static std::atomic<bool> g_envChanged{false};
static std::atomic<int> g_envUser{0};          // la sala elegida (g_env es la que se dibuja: cambia en la mitad de la transición)
// Pantalla de carga: mientras se abre un juego (la pide la parte Java) se va a la sala «carga» con su panel adelante
static std::atomic<bool> g_loading{false};
static bool g_loadingNow = false;              // (hilo de dibujo) se está viendo la pantalla de carga
static const int LOADING_ID = 0x2FFFFFA0;
static float g_loadBar[4] = {0, 0, 0, 0};   // (dónde va su barrita en el panel, de 0 a 1: x, y, ancho, alto; con g_uiLock)
static const int WIDGET_BASE_ID = 0x2E000000;   // widgets de VRmin OS (Widgets.java)
static float g_homeDir[3] = {0, 0, -1}, g_headPosNow[3] = {0, 1.6f, 0};   // VRmin OS: dónde estaba el Inicio (y la cabeza)
static double g_homeClosedAt = 0;
/// Ambientes con la pantalla principal fija (living: sobre su mueble; cine: la pantalla grande).
/// Ahí la pantalla principal no se mueve, no cambia de tamaño y no se curva. Solo en el espacio flota libre.
/// Cualquier ambiente nuevo es "fijo" salvo que se agregue acá.
// XR_EXT_interaction_profile_battery_state_display (el encabezado de OpenXR que usamos todavía no lo trae)
struct BatteryStateDisplay { XrStructureType type; void *next; XrFlags64 stateFlags; float batteryLevel; };
static bool fixedScreenEnv() { return g_env != 1 && g_env != 3 && g_env != 4 && g_env < 5; }   // (5 en adelante: los lugares de VRmin OS)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLight(JNIEnv *, jclass, jfloat g) { g_lightGain = std::min(2.f, std::max(0.f, (float)g)); }
/// La perilla: cuánto del ambiente se ve encima de tu cuarto real (1 = todo el ambiente, 0 = solo tu cuarto)
static std::atomic<float> g_envBlend{1.f};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetEnvBlend(JNIEnv *, jclass, jfloat b) { g_envBlend = std::min(1.f, std::max(0.f, (float)b)); }
// VRmin OS: con la perilla a medias, mientras tu cuarto queda fuera de la vista el ambiente pasa al 100 % sin que se
// note y el passthrough de Meta se pausa (es de lo que más gasta); al girar hacia tu cuarto vuelve antes de que se vea
static std::atomic<bool> g_dialHidden{false};
static double g_dialGaugeAt = 0;      // (la última vez que se giró la perilla: para el indicador)
static bool g_dialPt = true;          // (la perilla necesita el passthrough: tu cuarto se ve o está por verse)
static bool g_dialHolding = false;    // (girando la perilla con el control: ahí no se oculta nada)
static float dialShown() {
    if (g_saver.load() && !g_inGameNow && g_env != 3) return 1.f;   // (ahorro de batería: el lugar entero, sin passthrough)
    return g_dialHidden.load() ? 1.f : g_envBlend.load();
}
// VRmin OS: el brillo del lugar y de tu cuarto (Centro de control), para ver una película. Las ventanas, tus manos y tu
// teclado no cambian
static std::atomic<bool> g_quietMotion{false}, g_screenGlow{false}, g_lakeEcho{false};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeVisuals(JNIEnv *,jclass,jboolean quiet,jboolean glow,jboolean mirror) {
    g_quietMotion=quiet;
    g_screenGlow=glow;
    g_lakeEcho=mirror;
}
static std::atomic<float> g_focusStrength{0}, g_pinStrength{.65f};
static std::atomic<int> g_pinWindow{-1};
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VrActivity_nativeFocus(JNIEnv *,jclass,jint id,jint strength){
    if(strength>0) g_pinStrength=std::clamp(strength*.01f,.2f,1.f);
    if(id>=-1) g_pinWindow=id;
    return g_pinWindow.load();
}
static std::atomic<bool> g_restEnabled{true}, g_restActive{false};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeWorkspace(JNIEnv *,jclass,jint focus,jboolean rest) {
    g_focusStrength=std::clamp(float(focus)*.01f,0.f,1.f);
    g_restEnabled=rest;
}
// A temporary multiplier keeps the saved per-space brightness intact.
static std::atomic<bool> cinemaOn{false};
static bool cinemaActive() { return cinemaOn.load(); }
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VrActivity_nativeToggleCinema(JNIEnv *,jclass) {
    const bool on=!cinemaActive();
    cinemaOn=on;
    return on;
}
static std::atomic<float> g_envDim{1.f};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetEnvDim(JNIEnv *, jclass, jfloat b) { g_envDim = std::min(1.f, std::max(0.05f, (float)b)); }
// Pico (de EugeneVM, #42): juegos en realidad mixta: el color de fondo del juego se vuelve transparente y se ve el cuarto
static std::atomic<bool> g_mrOn{false};
static std::atomic<int> g_mrRgb{0x00FF00};   // 0xRRGGBB, tal como lo elige el usuario (sRGB)
// Ajustes finos del recorte: parecido, suavidad del borde, quitar el halo de color y opacidad
static std::atomic<float> g_mrSim{0.10f}, g_mrSoft{0.07f}, g_mrSpill{0.8f}, g_mrOpa{1.f};
static std::atomic<bool> g_picoMode{false};   // el visor mezcla con el cuarto real: mostrar los ajustes MR en la app
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VrActivity_nativeIsPico(JNIEnv *, jclass) { return g_picoMode.load() ? JNI_TRUE : JNI_FALSE; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetMr(JNIEnv *, jclass, jboolean on, jint r, jint g, jint b,
                                                      jfloat sim, jfloat soft, jfloat spill, jfloat opa) {
    g_mrOn = (bool)on;
    g_mrRgb = ((r & 255) << 16) | ((g & 255) << 8) | (b & 255);
    g_mrSim = sim; g_mrSoft = soft; g_mrSpill = spill; g_mrOpa = opa;
}
// VRmin OS: la ventanita de aviso va debajo de esta pantalla (0: delante tuyo), así se toca con el mouse
static std::atomic<int> g_dialogUnder{0};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetDialogUnder(JNIEnv *, jclass, jint id) { g_dialogUnder = id; }
// Quest Pro: permiso para seguir los ojos (foveated rendering que sigue tu mirada)
static std::atomic<bool> g_eyeAllowed{false};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetEyeAllowed(JNIEnv *, jclass, jboolean on) { g_eyeAllowed = on; }
// La batería de cada control (0-100; -1: no se sabe) y si se está cargando
static std::atomic<int> g_ctlBat[2] = {{-1}, {-1}};
static std::atomic<bool> g_ctlChg[2] = {{false}, {false}};
static std::atomic<bool> g_ctlBatExt{false};   // (el Quest tiene cómo contarla)
extern "C" JNIEXPORT jintArray JNICALL
Java_org_questvrbridge_client_VrActivity_nativeControllerBattery(JNIEnv *env, jclass) {
    jint v[5] = {g_ctlBat[0].load(), g_ctlBat[1].load(), g_ctlChg[0].load() ? 1 : 0, g_ctlChg[1].load() ? 1 : 0, g_ctlBatExt.load() ? 1 : 0};
    jintArray a = env->NewIntArray(5);
    env->SetIntArrayRegion(a, 0, 5, v);
    return a;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetEnvironment(JNIEnv *, jclass, jint e) {
    g_envUser = e >= 0 && e <= 63 ? (int)e : 0;   // (el cambio, con su transición, lo hace el hilo de dibujo; una sala que ya no existe vuelve al living)
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeLoadingBar(JNIEnv *, jclass, jfloat x, jfloat y, jfloat w, jfloat h) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    const float v[4] = {x, y, w, h}; std::copy_n(v, 4, g_loadBar);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLoading(JNIEnv *, jclass, jboolean on) { g_loading = on; }
/// Durante la pantalla de carga solo se ven su panel, el menú del reloj y el teclado (lo demás de la sala vuelve después)
static bool hiddenByLoading(const UiPanel *p);
static float g_homeK = 0;   // VRmin OS: cuánto está abierto el Inicio (0 a 1): las ventanas se desvanecen y se alejan
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSet3DStrength(JNIEnv *, jclass, jfloat s) { g_3dStrength = std::min(0.04f, std::max(0.f, (float)s)); }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLeds(JNIEnv *, jclass, jboolean on) { g_leds = on; }
static std::mutex g_depthLock;
/// Profundidad que manda la Mac: la clave 0 es el escritorio (TV); las demás, el número de cada ventana
struct DepthBuf { std::vector<uint8_t> px; int w = 0, h = 0; double at = 0; };
static std::map<uint32_t, DepthBuf> g_depth;
static float g_deskRect[4] = {0, 0, 1, 1};
static std::atomic<bool> g_deskVisible{false};
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCinemaActive(JNIEnv *,jclass) {
    return g_deskVisible && cinemaActive() && g_env!=3;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSet3DMode(JNIEnv *, jclass, jint m) { g_3dMode = std::min(3, std::max(0, (int)m)); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandModel(JNIEnv *, jclass, jint m) { g_handModel = std::min(3, std::max(0, (int)m)); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandColor(JNIEnv *, jclass, jint c) { g_handColor = std::min(5, std::max(0, (int)c)); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetTimeZone(JNIEnv *, jclass, jint minutes) { g_tzMin = minutes; }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetWatch(JNIEnv *, jclass, jboolean on) { g_watchOn = on; }

/// Ver tus manos y controles reales en la sala (passthrough proyectado)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetRealHands(JNIEnv *, jclass, jboolean on) { g_realHands = on; }

/// El menú del reloj sigue al reloj (true) o queda suelto donde está, como una ventana más (false)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetWristFollow(JNIEnv *, jclass, jboolean on) { g_wristFollow = on; }

/// El láser está sobre algo que se puede tocar (el punto crece un poco)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPointClickable(JNIEnv *, jclass, jboolean on) { g_pointClickable = on; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeUiTick(JNIEnv *, jclass) { uiPulse(g_uiHand.load(), 0.12f, -1); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLaser(JNIEnv *, jclass, jint color, jfloat gain) {
    g_laserColor = (uint32_t(color)>>24)==255 ? int(color) : std::clamp(int(color),0,7);
    g_laserGain = std::min(1.7f, std::max(0.15f, (float)gain));
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetImage(JNIEnv *, jclass, jfloat b, jfloat c, jfloat sat, jfloat sh, jfloat w) {
    std::lock_guard<std::mutex> lk(g_imgLock);
    g_img[0] = b; g_img[1] = c; g_img[2] = sat; g_img[3] = sh; g_img[4] = w;
    g_imgVer++;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetSgsr(JNIEnv *, jclass, jboolean on) { g_sgsr = on; }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeDeskRect(JNIEnv *, jclass, jboolean vis, jfloat x0, jfloat y0, jfloat x1, jfloat y1) {
    std::lock_guard<std::mutex> lk(g_depthLock);
    g_deskRect[0] = x0; g_deskRect[1] = y0; g_deskRect[2] = x1; g_deskRect[3] = y1;
    g_deskVisible = vis;
    if(!vis) cinemaOn=false;
}

/// [9][0][w u16][h u16][tamaño u32] + profundidad de 8 bits comprimida (fila 0 = arriba): el escritorio.
/// [9][1][ventana u32][w u16][h u16][tamaño u32] + lo mismo: una ventana.
static void receiveDepth(const uint8_t *p, size_t n) {
    if (n < 11) return;
    uint32_t key = 0;
    if (p[1] == 1) {
        if (n < 15) return;
        key = (uint32_t)p[2] << 24 | (uint32_t)p[3] << 16 | (uint32_t)p[4] << 8 | p[5];
        p += 4; n -= 4;
    }
    int w = p[2] << 8 | p[3], h = p[4] << 8 | p[5];
    uint32_t raw = (uint32_t)p[6] << 24 | (uint32_t)p[7] << 16 | (uint32_t)p[8] << 8 | p[9];
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || raw != (uint32_t)(w * h)) return;
    std::vector<uint8_t> out(raw);
    z_stream z{};
    if (inflateInit2(&z, -15) != Z_OK) return;
    z.next_in = (Bytef *)(p + 10); z.avail_in = (uInt)(n - 10);
    z.next_out = out.data(); z.avail_out = raw;
    int r = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    if (r != Z_STREAM_END || z.total_out!=raw) return;
    std::lock_guard<std::mutex> lk(g_depthLock);
    // No guardar mapas huérfanos al recibir el último paquete de una ventana cerrada.
    if(g_depth.size()>=12) {
        const double cutoff=nowMs()-2200;
        for(auto it=g_depth.begin();it!=g_depth.end();) {
            if(it->second.at<cutoff) it=g_depth.erase(it); else ++it;
        }
    }
    DepthBuf &d = g_depth[key];
    d.px.swap(out); d.w = w; d.h = h; d.at = nowMs();
}

static std::vector<UiPanel *> g_ui;
static constexpr int ARC_ID=WIDGET_BASE_ID+0x8F;
static std::atomic<bool> arcRequested{false};

/// 3D de una ventana: prendido o apagado, e intensidad
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPanel3D(JNIEnv *, jclass, jint id, jint mode, jfloat s) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->mode3d = std::min(3, std::max(0, (int)mode)); p->str3d = std::min(0.04f, std::max(0.f, (float)s)); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSwapEyes(JNIEnv *,jclass,jint id,jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for(auto *p:g_ui) if(p->id==id && !p->dead && p->closeAt==0) p->swapEyes=on;
}

/// Ampliar el video en 3D real (SBS o arriba/abajo): 1 = su tamaño en la pantalla; más, se pasa de los bordes
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetZoom(JNIEnv *, jclass, jint id, jfloat z) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->zoom = std::min(6.f, std::max(1.f, (float)z)); p->fresh = true; }
}

/// Indicador de rendimiento: el panel va pegado a la vista (abajo), no se apunta ni se mueve
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHud(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->hud = true; p->placed = true; if (id == GUION_ID) g_guionOn = true; }
}

/// Tamaño de una ventana relativo al original (el control de tamaño de la barra)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSizePanel(JNIEnv *, jclass, jint id, jfloat f) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->parent && !(p->tv && fixedScreenEnv())) {
        if (p->baseWm <= 0) p->baseWm = p->wm;
        float nw = std::min(10.f, std::max(0.3f, p->baseWm * (float)f));
        p->hm *= nw / p->wm; p->wm = nw;
    }
}

/// Números para el indicador de rendimiento (se piden una vez por segundo)
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeStats(JNIEnv *env, jclass) {
    static double lastT = 0;
    static uint64_t lastBytes = 0;
    static uint32_t lastR = 0, lastIn = 0, lastDec = 0, lastDesk = 0, lastDrop = 0;
    double t = nowMs();
    double secs = lastT > 0 ? std::max(0.2, (t - lastT) / 1000.0) : 1.0;
    uint64_t b = g_bytesIn;
    uint32_t r = g_rendered, in = g_framesIn, dec = g_framesDecoded, desk = g_deskIn, drop = g_framesDropped;
    char out[512];
    float shownFps = (r - lastR) / secs * (g_frameGenOn && g_frameGenMode == 2 ? 2.f : 1.f);   // con el modo de Meta, el visor muestra el doble
    snprintf(out, sizeof out, "{\"hz\":%d,\"pantalla\":%.0f,\"generando\":%s,\"visor\":%.0f,\"juego\":%.0f,\"decod\":%.0f,\"escritorio\":%.0f,\"mbps\":%.1f,\"lat\":%.0f,\"perdidos\":%u,\"conectado\":%s,\"enJuego\":%s,\"usb\":%s,\"fondo\":%d,\"lectura\":%s,\"sgsrActive\":%s,\"mixedStatus\":%d}",
             g_pwrHz.load(), shownFps, g_frameGenOn ? "true" : "false", (r - lastR) / secs, (in - lastIn) / secs, (dec - lastDec) / secs, (desk - lastDesk) / secs,
             (b - lastBytes) * 8.0 / 1e6 / secs, (double)g_latency.load(), drop - lastDrop,
             g_sock >= 0 ? "true" : "false", g_gameActive ? "true" : "false", g_connUsb ? "true" : "false",
             g_backgroundPct.load(),g_restActive.load()?"true":"false",g_sgsrActive?"true":"false",g_simulState.load());
    lastT = t; lastBytes = b; lastR = r; lastIn = in; lastDec = dec; lastDesk = desk; lastDrop = drop;
    return env->NewStringUTF(out);
}

// VRmin OS: dónde dejaste cada cosa (la pantalla de la Mac, los widgets, el dock, el menú). Se guarda en el espacio de
// la habitación (STAGE), así al volver a ese cuarto todo aparece donde estaba.
static std::mutex g_layoutLock;
static std::string g_layoutPath;
static std::map<int, XrPosef> g_layout;
// (y si estaba pegada a otras: su grupo, su lugar en el grupo y la curva del grupo; al volver a abrir quedan pegadas)
struct LayoutGlue { int glue; float gx, gy, R; };
static std::map<int, LayoutGlue> g_layoutGlue;
static int g_glueNext = 1;
static std::map<int, float> g_groupR;       // (el radio de la curva de cada grupo; 0 = plano)
static std::map<int, float> g_groupEye;     // (la altura del medio del grupo: ahí no se inclinan; arriba y abajo, hacia el medio)
static bool layoutKeeps(const UiPanel *p) {
    if (p->parent || p->hud) return false;
    if (p->tv) return !fixedScreenEnv();
    if (p->id >= WIDGET_BASE_ID + 0x82 && p->id <= WIDGET_BASE_ID + 0x8F) return false;   // (el inicio, el centro de control y las ventanitas aparecen adonde mirás)
    if (p->id >= WIDGET_BASE_ID + 0x90 && p->id <= WIDGET_BASE_ID + 0x9F) return true;    // (las apps: para volver a abrirlas donde estaban)
    return (p->id >= WIDGET_BASE_ID && p->id < WIDGET_BASE_ID + 0x100) || (p->id == WRIST_MENU_ID && g_menuAtDock);
}
// ---------------------------------------------------------------------------
// VRmin OS: deshacer (⌘Z con el mouse en el visor). Se guarda cómo estaba todo antes de cada acción —mover una ventana o un
// grupo, cambiarle el tamaño, cerrarla— y ⌘Z vuelve atrás la última (hasta 20).
// ---------------------------------------------------------------------------

struct UndoOp { int kind = 0; std::vector<UndoPanel> ps; };   // kind: 0 mover o tamaño · 1 cerrar
static std::vector<UndoOp> g_undo;
static std::map<int, UndoPanel> g_undoRestore;   // (las que se vuelven a abrir: al aparecer, van a donde estaban)
static UndoPanel undoSnap(const UiPanel *p) { if(p->theater.active) return p->theater.base; return {p->id, p->pose, p->wm, p->hm, p->curveAmt, p->glue, p->gx, p->gy, p->follow}; }
// Always restore the logical layout before changing format, projection or session.
// Called with g_uiLock held. No layout writes or undo records for Cinema.
static void restoreTheater(UiPanel *p) {
    auto &t=p->theater;
    if(!t.active) return;
    const auto &b=t.base;
    p->pose=b.pose; p->wm=b.wm; p->hm=b.hm; p->curveAmt=b.curve;
    p->glue=b.glue; p->gx=b.gx; p->gy=b.gy; p->follow=b.follow;
    p->mpp=t.mpp;
    t={};
}
static void resetTheater() {
    for(auto *p:g_ui) restoreTheater(p);
}
static void undoPush(int kind, std::vector<UndoPanel> ps) {
    if (ps.empty()) return;
    g_undo.push_back({kind, std::move(ps)});
    if (g_undo.size() > 20) g_undo.erase(g_undo.begin());
}
/// (al soltar: si no cambió nada —un toque sin mover—, no cuenta como acción)
static void undoKeepIfChanged() {
    if (g_undo.empty() || g_undo.back().kind != 0) return;
    for (const UndoPanel &u : g_undo.back().ps)
        for (UiPanel *p : g_ui) if (p->id == u.id && !p->dead) {
            const float dx = p->pose.position.x - u.pose.position.x, dy = p->pose.position.y - u.pose.position.y, dz = p->pose.position.z - u.pose.position.z;
            if (dx * dx + dy * dy + dz * dz > 0.01f * 0.01f || fabsf(p->wm - u.wm) > 0.005f || p->glue != u.glue) return;
        }
    g_undo.pop_back();
}

static void saveLayout(const UiPanel *p);
/// ⌘Z: deshace la última acción. Devuelve qué fue (para el registro), o "" si no había nada.
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeUndo(JNIEnv *env, jobject act) {
    UndoOp op;
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        if (g_undo.empty()) return env->NewStringUTF("");
        op = g_undo.back(); g_undo.pop_back();
        if (op.kind == 0) {
            for (const UndoPanel &u : op.ps) for (UiPanel *p : g_ui) if (p->id == u.id && !p->dead) {
                p->pose = u.pose; p->wm = u.wm; p->hm = u.hm; p->curveAmt = u.curve; p->glue = u.glue; p->gx = u.gx; p->gy = u.gy; p->follow=u.follow;
                saveLayout(p);
            }
            return env->NewStringUTF(op.ps.size() > 1 ? "mover el grupo" : "mover o cambiar el tamaño");
        }
    }
    // (cerrada: la parte Java la vuelve a abrir —sin el candado: crear una ventana lo usa— y, al aparecer, va a donde estaba)
    jclass c = env->GetObjectClass(act);
    jmethodID m = env->GetMethodID(c, "reopenForUndo", "(I)Z");
    const int id = op.ps[0].id;
    const bool ok = m && env->CallBooleanMethod(act, m, (jint)id);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (ok) { std::lock_guard<std::mutex> lk(g_uiLock); g_undoRestore[id] = op.ps[0]; }
    return env->NewStringUTF(ok ? "cerrar una ventana" : "");
}

static void saveLayout(const UiPanel *p) {
    if (p->theater.active || !layoutKeeps(p)) return;
    std::lock_guard<std::mutex> lk(g_layoutLock);
    g_layout[p->id] = p->pose;
    if (p->glue) g_layoutGlue[p->id] = {p->glue, p->gx, p->gy, g_groupR.count(p->glue) ? g_groupR[p->glue] : 0.f};
    else g_layoutGlue.erase(p->id);
    if (g_layoutPath.empty()) return;
    FILE *f = fopen((g_layoutPath + ".nuevo").c_str(), "w");
    if (!f) return;
    for (auto &kv : g_layout) {
        const XrPosef &q = kv.second;
        fprintf(f, "%d %.4f %.4f %.4f %.5f %.5f %.5f %.5f", kv.first, q.position.x, q.position.y, q.position.z,
                q.orientation.x, q.orientation.y, q.orientation.z, q.orientation.w);
        auto g = g_layoutGlue.find(kv.first);
        if (g != g_layoutGlue.end()) fprintf(f, " %d %.4f %.4f %.4f", g->second.glue, g->second.gx, g->second.gy, g->second.R);
        fprintf(f, "\n");
    }
    fclose(f);
    rename((g_layoutPath + ".nuevo").c_str(), g_layoutPath.c_str());
}
static bool savedLayout(const UiPanel *p, XrPosef &out) {
    if (!layoutKeeps(p)) return false;
    std::lock_guard<std::mutex> lk(g_layoutLock);
    auto it = g_layout.find(p->id);
    if (it == g_layout.end()) return false;
    out = it->second;
    return true;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLayoutFile(JNIEnv *env, jclass, jstring path) {
    const char *c = env->GetStringUTFChars(path, nullptr);
    std::lock_guard<std::mutex> lk(g_layoutLock);
    g_layoutPath = c ? c : "";
    env->ReleaseStringUTFChars(path, c);
    g_layout.clear(); g_layoutGlue.clear();
    FILE *f = fopen(g_layoutPath.c_str(), "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        int id; XrPosef q; LayoutGlue gl{};
        const int n = sscanf(line, "%d %f %f %f %f %f %f %f %d %f %f %f", &id, &q.position.x, &q.position.y, &q.position.z,
                             &q.orientation.x, &q.orientation.y, &q.orientation.z, &q.orientation.w, &gl.glue, &gl.gx, &gl.gy, &gl.R);
        if (n < 8) continue;
        g_layout[id] = q;
        if (n == 12 && gl.glue > 0) { g_layoutGlue[id] = gl; g_glueNext = std::max(g_glueNext, gl.glue + 1); }
    }
    fclose(f);
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeRestorePanel(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->placed) p->restore = true;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetClosable(JNIEnv *, jclass, jint id, jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->closable = on;
}

/// VRmin OS: el redondeo del vidrio de una ventana (en píxeles de su imagen): las esquinas para el tamaño lo siguen
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCorner(JNIEnv *, jclass, jint id, jfloat px) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->cornerPx = px;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetMenuAtDock(JNIEnv *, jclass, jboolean on) { g_menuAtDock = on; }

/// Los mismos números para los widgets (con su propia cuenta: así no le cambian los valores al indicador de rendimiento)
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeWidgetStats(JNIEnv *env, jclass) {
    static double lastT = 0;
    static uint64_t lastBytes = 0;
    static uint32_t lastR = 0, lastDeskDecoded = 0,lastDeskReceived=0;
    static char previous[256]={};
    uint32_t received=g_deskIn.load();
    uint32_t decoded=g_deskDecoded.load();
    double t = nowMs();
    if(lastT>0 && t-lastT<450) return env->NewStringUTF(previous);
    double secs = lastT > 0 ? std::max(0.2, (t - lastT) / 1000.0) : 1.0;
    uint64_t b = g_bytesIn;
    uint32_t r = g_rendered;
    char out[256];
    snprintf(out, sizeof out, "{\"hz\":%d,\"macFps\":%.0f,\"received\":%.0f,\"fps\":%.0f,\"latency\":%.0f,\"mbps\":%.1f,\"connected\":%s,\"inGame\":%s,\"usb\":%s}",
             g_pwrHz.load(), lastT>0 ? (decoded-lastDeskDecoded)/secs : 0., lastT>0?(received-lastDeskReceived)/secs:0.,
             lastT>0 ? (r-lastR)/secs : 0., (double)g_latency.load(), lastT>0 && b>=lastBytes ? (b-lastBytes)*8.0/1e6/secs : 0.,
             g_sock >= 0 ? "true" : "false", g_gameActive ? "true" : "false", g_connUsb ? "true" : "false");
    lastT = t; lastBytes = b; lastR = r; lastDeskDecoded=decoded;lastDeskReceived=received;
    snprintf(previous,sizeof previous,"%s",out);
    return env->NewStringUTF(out);
}

/// Dónde está la imagen de la Mac dentro de una ventana (el resto es fondo y no se corre)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativePanelRect(JNIEnv *, jclass, jint id, jfloat x0, jfloat y0, jfloat x1, jfloat y1) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->vrect[0] = x0; p->vrect[1] = y0; p->vrect[2] = x1; p->vrect[3] = y1; p->vset = true; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCreatePanel(JNIEnv *env, jclass, jint id, jint w, jint h, jfloat meters, jboolean tv) {
    UiPanel *p = new UiPanel();
    p->id = id; p->w = w; p->h = h; p->tv = tv;
    p->wm = meters; p->hm = meters * (float)h / (float)w;
    if (AImageReader_newWithUsage(w, h, AIMAGE_FORMAT_RGBA_8888, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 4, &p->reader) != AMEDIA_OK) {
        LOGE("Panel %d: no se pudo crear el lector de imágenes", id);
        delete p;
        return nullptr;
    }
    ANativeWindow *win = nullptr;
    AImageReader_getWindow(p->reader, &win);
    jobject surf = ANativeWindow_toSurface(env, win);
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *q : g_ui) if (q->id == id && q->closeAt > 0) q->dead = true;   // (la que se estaba cerrando con el mismo número)
    g_ui.push_back(p);
    if(id==ARC_ID) arcRequested=true;
    return surf;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeWristWindow(JNIEnv *, jclass, jint id) { g_wristWindow=id; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPanelInGame(JNIEnv *, jclass, jint id, jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->dead) {
        if (on && !p->inGame && p->placed) {
            p->savedBeforeGame = true;
            p->beforeGamePose = p->pose;
            p->beforeGameGlue = p->glue; p->glue = 0;
            p->beforeGameW = p->wm; p->beforeGameH = p->hm;
        }
        if (!on && p->savedBeforeGame) {
            p->pose = p->beforeGamePose; p->placed = true;
            p->glue = p->beforeGameGlue; p->savedBeforeGame = false;
            p->wm = p->beforeGameW; p->hm = p->beforeGameH;
        }
        p->inGame = on;
        if (uint32_t(id)==MON_STREAM) g_overlayMon=on;
        if (on && g_inGameNow) p->placed = false;
    }   // durante el juego: delante tuyo
}

// ---------------------------------------------------------------- VRmin OS: el mouse de la Mac en el visor
// Como en visionOS: el mouse sale por un borde de la pantalla de la Mac y sigue en las ventanas del visor. El puntero es
// un rayo desde tu cabeza que el mouse gira (y un puntito donde toca); el botón izquierdo hace clic como el gatillo.
static std::atomic<bool> g_mouseOn{false};
static std::atomic<bool> g_gaze{false};   // VRmin OS: mirar y pellizcar (Ajustes › Manos y controles)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetGaze(JNIEnv *, jclass, jboolean on) { g_gaze = on; }
static std::atomic<int> g_mouseBtn{0};
static std::mutex g_mouseLock;
static float g_orbitDelta=0;
static std::atomic<int> g_swipePanel{-1};   // (la ventana que se queda con el deslizar del trackpad: una foto en grande)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSwipePanel(JNIEnv *, jclass, jint id) { g_swipePanel = id; }
static float g_mouseDX = 0, g_mouseDY = 0, g_mouseScroll = 0, g_mouseU = 0.5f, g_mouseV = 0.5f;
static bool g_mouseEnterReq = false;
// VRmin OS: una ventana de la Mac que arrastraste al visor: su ventana de VRmin aparece ya agarrada por el mouse
static std::atomic<int> g_tearId{-1};
static std::atomic<int> g_tearX{500};   // milésimas del ancho, desde la izquierda
static std::atomic<long long> g_tearUntil{0};
// VRmin OS: el puntero del mouse de la Mac, dibujado acá (no viene en el video: así no tiene su demora)
struct MacCursor { double movedAt = 0; bool on = false; float u = 0, v = 0; int win = 0; float ww = 0; int w = 0, h = 0; float hx = 0, hy = 0, pw = 0, dw = 1; std::vector<uint8_t> px; bool dirty = false; };
static MacCursor g_cur;
static std::mutex g_curLock;
static void curMessage(const std::string &t) {
    std::lock_guard<std::mutex> lk(g_curLock);
    if (t.find("\"type\":\"curimg\"") == std::string::npos) {
        g_cur.on = jsonNum(t, "\"on\":") > 0.5f;
        if (g_cur.on) {
            const float u = jsonNum(t, "\"u\":"), v = jsonNum(t, "\"v\":");
            if (u != g_cur.u || v != g_cur.v) g_cur.movedAt = nowMs();   // (estás usando el mouse de la Mac)
            g_cur.u = u; g_cur.v = v;
            g_cur.win = jsonId(t, "\"win\":"); g_cur.ww = jsonNum(t, "\"ww\":");   // (en una ventana sacada: su número y su ancho en puntos)
            if(g_cur.win==0 && g_cur.ww>=100.f) g_cur.dw=g_cur.ww;
        }
        return;
    }
    const int w = (int)jsonNum(t, "\"w\":"), h = (int)jsonNum(t, "\"h\":");
    size_t a = t.find("\"px\":\"");
    if (w <= 0 || h <= 0 || w > 128 || h > 128 || a == std::string::npos) return;
    a += 6;
    size_t b = t.find('"', a);
    if (b == std::string::npos) return;
    static int8_t dec[256]; static bool init = false;
    if (!init) {
        memset(dec, -1, sizeof dec);
        const char *al = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++) dec[(uint8_t)al[i]] = (int8_t)i;
        init = true;
    }
    std::vector<uint8_t> out; out.reserve((b - a) * 3 / 4);
    uint32_t acc = 0; int bits = 0;
    for (size_t i = a; i < b; i++) {
        const int8_t d = dec[(uint8_t)t[i]];
        if (d < 0) continue;
        acc = acc << 6 | (uint32_t)d; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(acc >> bits)); }
    }
    if ((int)out.size() < w * h * 4) return;
    out.resize(w * h * 4);
    g_cur.w = w; g_cur.h = h; g_cur.px.swap(out); g_cur.dirty = true;
    g_cur.hx = jsonNum(t, "\"hx\":"); g_cur.hy = jsonNum(t, "\"hy\":");
    g_cur.pw = jsonNum(t, "\"pw\":"); g_cur.dw = std::max(100.f, jsonNum(t, "\"dw\":"));
}
static int g_mouseWin = 0;          // VRmin OS: o por una ventana sacada de la Mac (su número; 0 = no)
static std::mutex g_tornLock;
static std::set<int> g_torn;        // VRmin OS: las ventanas sacadas de la Mac: el mouse entra en ellas como en el monitor virtual
static bool g_mouseOnMon = false;   // VRmin OS: el mouse sale (o vuelve) por el monitor virtual, no por la pantalla de la Mac
static const int MONITOR_PANEL = 0x7FFF0002;   // (la ventana del monitor virtual: WindowUi.MONITOR_ID)
static float g_mouseDeskW = 1600;   // (ancho de la pantalla de la Mac en puntos: el puntero va a la misma velocidad que en la Mac)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeMouse(JNIEnv *, jclass, jint kind, jfloat a, jfloat b) {
    std::lock_guard<std::mutex> lk(g_mouseLock);
    if(g_gameActive && kind!=4) return;
    if (kind == 0) { g_mouseU = a; g_mouseV = b; g_mouseEnterReq = true; g_mouseDX = g_mouseDY = g_mouseScroll = g_orbitDelta = 0; g_mouseBtn = 0; g_mouseOn = true; }
    else if (kind == 1) { g_mouseDX += a; g_mouseDY += b; }
    else if (kind == 2) { int bit = (int)a == 2 ? 2 : 1; if (b > 0.5f) g_mouseBtn |= bit; else g_mouseBtn &= ~bit; }
    else if (kind == 3) g_mouseScroll += a;
    else if (kind == 4) { g_mouseOn = false; g_mouseBtn = 0; }   // (se cerró la pantalla de la Mac)
}
/// El mouse vuelve a la Mac (en u, v de su pantalla; o del monitor virtual, si volvió por su ventana)
static void mouseBack(float u, float v, bool mon = false, int win = 0) {
    g_mouseOn = false; g_mouseBtn = 0;
    char w[32] = ""; if (win > 0) snprintf(w, sizeof w, ",\"win\":%d", win);
    char m[192]; snprintf(m, sizeof m, "{\"type\":\"vmouse\",\"back\":true,\"u\":%.4f,\"v\":%.4f%s%s}", u, v, mon ? ",\"mon\":true" : "", w);
    sendPacket(m);
    sendLog("VRmin OS: el mouse volvió a la Mac%s", mon ? " (monitor virtual)" : win > 0 ? " (ventana sacada)" : "");
}

/// VRmin OS: ventana de tamaño libre (como Safari en visionOS). El buffer es grande; se ve solo un rectángulo del medio
/// de cw × ch píxeles, que cambia al tirar de las esquinas (y Java acomoda su contenido a ese rectángulo).
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetFreeform(JNIEnv *, jclass, jint id, jint cw, jint ch) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->dead) {
        if (!p->freeform) { p->mpp = p->wm / (float)p->w; p->freeform = true; }
        p->freeResize = true;
        p->cw = std::min(p->w, std::max(64, (int)cw)) & ~1; p->ch = std::min(p->h, std::max(64, (int)ch)) & ~1;
        p->wm = p->cw * p->mpp; p->hm = p->ch * p->mpp;
    }
}

/// VRmin OS: alto de una ventana en metros (0 si no existe)
extern "C" JNIEXPORT jfloat JNICALL
Java_org_questvrbridge_client_VrActivity_nativePanelHeight(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->dead) return p->theater.active?p->theater.base.hm:p->hm;
    return 0.f;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeExpandNotice(JNIEnv *,jclass) {
    std::lock_guard<std::mutex> lock(g_uiLock);
    for(auto *p:g_ui) if(p->id==WIDGET_BASE_ID+0x86 && !p->dead && !p->closeAt) p->noticeExpanded=true;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeStretchDisplay(JNIEnv *,jclass,jfloat aspect) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for(auto *p:g_ui) if(p->tv && !p->closeAt && !p->dead && p->placed && !fixedScreenEnv() && p->hm>.01f) {
        if(g_quietMotion) { displayStretch={}; stretchUntil=0; return; }
        stretchUntil=nowMs()+10000.;
        displayStretch.begin(nowMs(),p->wm/p->hm,p->curveAmt,aspect,p->theater.active?p->theater.base.hm:p->hm);
        return;
    }
}
static void restoreStationSize(UiPanel *p);
static void reflowDisplay(UiPanel *p,float oldW,float oldH);
static struct {
    int id=-1;
    UndoPanel panel{};
    bool pinned=false, flat=false;
} displaySwap;
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativePrepareDisplaySwap(JNIEnv *,jclass,jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    resetTheater();
    displaySwap.id=-1;
    for(auto *p:g_ui) if(p->tv && p->id==id && p->placed && !p->dead && !p->closeAt) {
        displaySwap={id,undoSnap(p),p->pinned,p->glue && p->flatFrom>.01f};
        break;
    }
}
/// VRmin OS: la pantalla de la Mac toma la forma de su imagen (sin espacio vacío alrededor: la barrita queda pegada abajo).
/// widthM: el ancho en metros (0: el que tenía); curve: cuánto se curva (las ultrawide te rodean, como en visionOS).
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCrop(JNIEnv *, jclass, jint id, jint cw, jint ch, jfloat widthM, jfloat curve) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->dead && !p->closeAt) {
        if(p->tv) resetTheater();
        float oldW=p->wm, oldH=p->hm;
        const bool keepFlat=p->tv && curve>.01f && (displaySwap.id==id?displaySwap.flat:p->glue && p->flatFrom>.01f);
        if(p->tv && displaySwap.id==id) {
            p->resizedDesk=true;
            auto &old=displaySwap.panel;
            p->pose=old.pose; p->placed=true; p->glue=old.glue; p->gx=old.gx; p->gy=old.gy;
            p->pinned=displaySwap.pinned; p->follow=old.follow;
            oldW=old.wm; oldH=old.hm; displaySwap.id=-1;
            p->openAt=nowMs();
        }
        if (!p->freeform) { p->mpp = p->wm / (float)p->w; p->freeform = true; }
        p->cw = std::min(p->w, std::max(64, (int)cw)) & ~1; p->ch = std::min(p->h, std::max(64, (int)ch)) & ~1;
        if (widthM > 0.1f) p->mpp = widthM / (float)p->cw;
        p->wm = p->cw * p->mpp; p->hm = p->ch * p->mpp;
        p->curveAmt = std::min(1.f, std::max(0.f, (float)curve));
        if(keepFlat) { p->flatFrom=p->curveAmt; p->curveAmt=0; }   // (su grupo está plano: queda plana)
        if(p->tv) {
            restoreStationSize(p);
            if(p->hm>.01f) displayStretch.confirm(nowMs(),p->wm/p->hm,p->curveAmt);
        }
        if(p->placed && p->glue && (fabsf(oldW-p->wm)>.0001f || fabsf(oldH-p->hm)>.0001f))
            reflowDisplay(p,oldW,oldH);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeAttachPanel(JNIEnv *, jclass, jint child, jint parent) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == child) p->parent = parent;
}

/// Dónde va una barra de botones: 0 arriba a la izquierda, 1 abajo a la derecha
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetMacScreen(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->macScreen = true;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetFxDot(JNIEnv *, jclass, jint id, jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->fxable = on;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetDock(JNIEnv *, jclass, jint id, jint dock) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->dock = dock;
}
/// VRmin OS: un consejo pegado a una ventana: qué parte señala (0 la píldora, 1 cerrar, 2 los efectos, 3 la esquina)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetDockAt(JNIEnv *, jclass, jint id, jint at) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->dock = 3; p->dockAt = at; }
}

/// El láser toca (hace clic en) esta pantalla o no; los botones de su barra siempre se pueden usar
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPanelNoTouch(JNIEnv *, jclass, jint id, jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->noTouch = on;
}

/// Agrandar o achicar una ventana en la sala (la imagen mantiene su resolución)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeScalePanel(JNIEnv *, jclass, jint id, jfloat f) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !(p->tv && fixedScreenEnv())) {   // la pantalla principal fija no cambia de tamaño
        float nw = std::min(8.f, std::max(0.4f, p->wm * f));
        p->hm *= nw / p->wm; p->wm = nw;
    }
}

/// Curvar o enderezar una ventana
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeCurvePanel(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !(p->tv && fixedScreenEnv())) p->curveAmt = p->curveAmt > 0.01f ? 0.f : 0.5f;
}

/// Cuánto curvar una ventana (0 = plana … 1 = muy curva): el control de la barra
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCurve(JNIEnv *, jclass, jint id, jfloat a) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id && !p->parent && !p->hud && !(p->tv && fixedScreenEnv())) { p->curveAmt = std::min(1.f, std::max(0.f, (float)a)); p->flatFrom = 0; }
}

/// VRmin OS: cuánto está curvada ahora una ventana (0–1; la ancha y la ultra ancha se curvan solas): para el menú de efectos
extern "C" JNIEXPORT jfloat JNICALL
Java_org_questvrbridge_client_VrActivity_nativeGetCurve(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) return p->curveAmt;
    return 0.f;
}

/// Volver a poner la ventana en su lugar (delante tuyo; la TV, sobre su mueble)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeResetPanel(JNIEnv *, jclass, jint id) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) p->placed = false;
}

/// Fijar una ventana a la vista (te sigue cuando girás la cabeza) o soltarla
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetFollow(JNIEnv *, jclass, jint id, jboolean on) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    for (UiPanel *p : g_ui) if (p->id == id) { p->follow = on; p->folInit = false; }
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeDestroyPanel(JNIEnv *, jclass, jint id) {
    if(id==ARC_ID) arcRequested=false;
    if(uint32_t(id)==MON_STREAM) g_overlayMon=false;
    int expected=id; g_pinWindow.compare_exchange_strong(expected,-1);
    expected=id; g_swipePanel.compare_exchange_strong(expected,-1);
    std::lock_guard<std::mutex> lk(g_uiLock);
    { std::lock_guard<std::mutex> tl(g_tornLock); g_torn.erase(id); }
    { std::lock_guard<std::mutex> dl(g_depthLock);
      for(auto *p:g_ui) if(p->id==id && !p->dead && !p->parent)
          g_depth.erase(p->tv?0u:uint32_t(id)); }
    int closing = id;
    g_tearId.compare_exchange_strong(closing, -1);
    for(auto *p:g_ui) if(p->id==id && p->theater.active) restoreTheater(p);
    // Se achica y se desvanece (≈ 0,18 s) y recién ahí se borra; si nunca se vio, se borra ya
    for (UiPanel *p : g_ui) if (p->id == id && !p->dead && p->closeAt == 0) {
        if (id == WIDGET_BASE_ID + 0x82 && p->placed) {   // VRmin OS: el Inicio se va; la app que se abra aparece ahí
            float dx = p->pose.position.x - g_headPosNow[0], dz = p->pose.position.z - g_headPosNow[2], l = sqrtf(dx * dx + dz * dz);
            if (l > 0.05f) { g_homeDir[0] = dx / l; g_homeDir[2] = dz / l; g_homeClosedAt = nowMs(); }
        }
        if (p->ready && p->placed && !p->hud) p->closeAt = nowMs(); else p->dead = true;
    }
}

// VRmin OS: una ventana que queda agarrada por el mouse hasta que soltás el botón (Archivos, al traer un archivo de la Mac)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeMouseGrab(JNIEnv *, jclass, jint id) {
    g_tearX = 500;
    g_tearUntil = (long long)nowMs() + 4000;
    g_tearId = (int)id;
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSend(JNIEnv *env, jclass, jstring js) {
    const char *c = env->GetStringUTFChars(js, nullptr);
    if (c) { sendPacket(c); env->ReleaseStringUTFChars(js, c); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeExitVR(JNIEnv *, jclass) { g_exitVR = true; }

// ---------------------------------------------------------------------------
// Hilo de red: descubrir la Mac, conectarse y recibir video/sonido/config
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Micrófono del visor: cuando la Mac lo pide (hay un juego abierto y en VRmin Host se eligió el del visor), se graba
// y se le manda en pedazos de 10 ms: [0x0B] + PCM de 16 bits, 48 kHz, mono. La Mac lo saca por «VRmin Mic».
// ---------------------------------------------------------------------------
static std::atomic<bool> g_micWant{false}, g_micAsked{false}, g_micThread{false};
static std::atomic<unsigned> g_micSession{0};
static std::atomic<int> g_micAllowed{-1};   // permiso de grabar: -1 sin preguntar, 0 no, 1 sí
static jmethodID g_jAskMic = nullptr;
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetMicAllowed(JNIEnv *, jclass, jboolean ok) {
    if (g_micAllowed.exchange(ok ? 1 : 0) != (ok ? 1 : 0)) ++g_micSession;
}
// AAudio can lose its input when Horizon starts another capture. Try shared
// unprocessed input (Obelisk FX compatibility approach) only after an error.
// Never interpret valid silent PCM as a fault: the user may have muted it.
struct MicRecovery {
    int failures = 0, emptyReads = 0, stableFrames = 0;
    bool compatibility = false;
    double nextAttempt = 0;
    void failed(double now) {
        compatibility = !compatibility;
        emptyReads = stableFrames = 0;
        nextAttempt = now + (250 << std::min(failures, 4));
        failures = std::min(failures + 1, 4);
    }
    bool stalled(int frames, int rate) {
        if (frames < 0) return true;
        if (!frames) return ++emptyReads >= 5;
        emptyReads = 0;
        if (stableFrames < rate && (stableFrames += frames) >= rate) failures = 0;
        return false;
    }
};
static void micLoop() {
    AAudioStream *st = nullptr;
    int rate = 48000;
    bool warned = false;
    MicRecovery recovery;
    unsigned session = 0;
    std::vector<int16_t> in(960);
    std::string pkt;
    auto closeStream = [&]() { if (st) { AAudioStream_requestStop(st); AAudioStream_close(st); st = nullptr; sendLog("Micrófono del visor: apagado"); } };
    while (g_running) {
        const unsigned current = g_micSession.load();
        if (current != session) {
            closeStream(); session = current; recovery = {}; warned = false;
        }
        if (!g_micWant || g_sock < 0) { closeStream(); usleep(100000); continue; }
        if (g_micAllowed != 1) {
            closeStream();
            if (!g_micAsked.exchange(true)) {   // (lo pide la parte Java: aparece el permiso en el visor)
                JNIEnv *e = jenv();
                if (e && g_act && g_jAskMic) { e->CallVoidMethod(g_act, g_jAskMic); if (e->ExceptionCheck()) e->ExceptionClear(); }
            }
            if (g_micAllowed == 0 && !warned) { warned = true; sendLog("Micrófono del visor: sin permiso para grabar (se pide en el visor)"); }
            usleep(200000);
            continue;
        }
        if (!st) {
            if (nowMs() < recovery.nextAttempt) { usleep(50000); continue; }
            AAudioStreamBuilder *b = nullptr;
            if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) { recovery.failed(nowMs()); continue; }
            AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_INPUT);
            AAudioStreamBuilder_setSampleRate(b, 48000);
            AAudioStreamBuilder_setChannelCount(b, 1);
            AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
            AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
            AAudioStreamBuilder_setPerformanceMode(b, recovery.compatibility ?
                AAUDIO_PERFORMANCE_MODE_NONE : AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
            AAudioStreamBuilder_setInputPreset(b, recovery.compatibility ?
                AAUDIO_INPUT_PRESET_UNPROCESSED : AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
            aaudio_result_t r = AAudioStreamBuilder_openStream(b, &st);
            AAudioStreamBuilder_delete(b);
            if (r == AAUDIO_OK && st) r = AAudioStream_requestStart(st);
            if (r != AAUDIO_OK || !st) {
                closeStream();
                if (!warned) { warned = true; sendLog("Micrófono del visor: no se pudo iniciar (%d)", (int)r); }
                recovery.failed(nowMs());
                continue;
            }
            rate = AAudioStream_getSampleRate(st);
            sendLog("Micrófono del visor: grabando (%d Hz, %s)", rate, recovery.compatibility ? "compatible" : "voz");
        }
        const int want = std::max(1, rate / 100);   // 10 ms
        if ((int)in.size() < want) in.resize(want);
        aaudio_result_t n = AAudioStream_read(st, in.data(), want, 200000000LL);
        if (recovery.stalled(n, rate)) { closeStream(); recovery.failed(nowMs()); continue; }
        if (n == 0) { usleep(10000); continue; }
        pkt.assign(1, (char)0x0B);
        if (rate == 48000) pkt.append((const char *)in.data(), (size_t)n * 2);
        else {   // (otra frecuencia: se pasa a 48 kHz, lineal)
            int m = (int)((int64_t)n * 48000 / rate);
            for (int i = 0; i < m; i++) {
                float x = (float)i * rate / 48000.f; int a = (int)x; float f = x - a;
                int16_t v = (int16_t)(in[std::min<int>(a, n - 1)] * (1 - f) + in[std::min<int>(a + 1, n - 1)] * f);
                pkt.append((const char *)&v, 2);
            }
        }
        std::lock_guard<std::mutex> lk(g_sendLock);
        if (session == g_micSession.load() && g_micWant && g_micAllowed == 1 && g_running)
            sendPacketLocked(pkt);
    }
    closeStream();
}
static void micSet(bool on) {
    if (g_micWant.exchange(on) != on) ++g_micSession;
    if (on && !g_micThread.exchange(true)) std::thread(micLoop).detach();
}

static void networkLoop() {
    jenv();   // este hilo también le habla a la parte Java
    while (g_running) {
        int port = NATIVE_PORT;
        std::string ip = discoverMac(port);
        if (ip.empty()) continue;
        auto selected = [&]() {
            std::lock_guard<std::mutex> lk(g_macLock);
            return !g_target.empty() && g_target == g_serverName &&
                   g_retry.allows(nowMs(), ip.find(':') != std::string::npos) &&
                   (ip.find(':') == std::string::npos || (g_selectedUsb && g_selectedUsb == g_usbNet.load()));
        };
        if (!selected()) continue;
        if (ip.find(':') == std::string::npos && g_cableOnly) {
            bool allowed;
            { std::lock_guard<std::mutex> lk(g_macLock); allowed = g_selectedUsb && g_selectedUsb == g_usbNet.load(); }
            if (!allowed) continue;
            ip = tryCableLL();
            if (ip.empty()) continue;
            port = NATIVE_PORT;
        }
        // Emparejado: la clave guardada o el código que escribió el usuario (si falta el código, esperar)
        std::string auth = javaAuth(g_serverName);
        if (auth.empty()) { usleep(400000); continue; }
        int fd = connectTo(ip, port);
        if (fd < 0) {
            LOGE("No pude conectar con %s:%d", ip.c_str(), port);

            sleep(1); continue;
        }
        if (!selected()) { close(fd); continue; }
        // Cifrar, y mirar que sea la Mac de siempre, antes de mandar la clave o el código
        bool tls, recovering;
        {
            std::lock_guard<std::mutex> lk(g_macLock);
            auto it = g_macs.find(g_serverName);
            tls = it != g_macs.end() && it->second.tls;
            recovering = g_retry.until != 0;
        }
        if (recovering && !javaKnowsIdentity(g_serverName)) { close(fd); sleep(1); continue; }
        char huella[RED_HUELLA] = "";
        if ((recovering || tls || javaKnowsIdentity(g_serverName)) && red_cifrar(fd, 5000, huella) != 0) {
            LOGE("No se pudo cifrar la conexión con %s", ip.c_str());
            close(fd); sleep(1); continue;
        }
        if (!selected()) { red_cerrar(fd); continue; }
        if (!javaTrust(g_serverName, huella)) { red_cerrar(fd); sleep(1); continue; }
        if (!selected()) { red_cerrar(fd); continue; }
        LOGI("Conectado a la Mac %s (%s)", ip.c_str(), g_serverName.c_str());
        {   // lo primero que recibe la Mac (antes que cualquier otro mensaje)
            uint32_t len = htonl((uint32_t)auth.size());
            std::string b((const char *)&len, 4); b += auth;
            red_mandar(fd, b.data(), b.size(), -1);
        }
        g_connUsb = ip.find(':') != std::string::npos;
        { std::lock_guard<std::mutex> send(g_sendLock); g_sock=fd; }
        if (!selected()) { std::lock_guard<std::mutex> send(g_sendLock); g_sock=-1; red_cerrar(fd); continue; }
        sendPacket("{\"type\":\"hello\",\"mode\":\"vr2\"}");   // sala con el menú y las ventanas dibujados acá
        bool authed = false;
        std::vector<uint8_t> buf(1 << 20);
        while (g_running) {
            uint8_t h[4];
            if (!readExact(fd, h, 4)) break;
            uint32_t n = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
            if (n == 0 || n > (64u << 20)) break;
            if (n > buf.size()) buf.resize(n);
            if (!readExact(fd, buf.data(), n)) break;
            g_bytesIn += n + 4;
            switch (buf[0]) {
                case 1:
                    decodeFrame(buf.data(),n);
                    // Sólo el hilo receptor pide IDR. Reintentar tras un descarte,
                    // sin pedir un cuadro completo por cada delta que llega.
                    if(g_needKey && nowMs()-lastKeyRequest>=500) requestKey();
                    break;
                case 2: playAudio(buf.data(), n); break;
                case 6: receiveList(buf.data(), n); break;
                case 75: if(g_nativeDesk) receivePreview(buf.data(),n); break;
                case 7:   // el escritorio: si está la pantalla de VRmin OS lo decodifica acá (sin pasar por la vista de Android, menos demora)
                    if (g_nativeDesk) {
                        receiveDesk(buf.data(),n);
                        uint32_t size=deskSize.load();
                        if(n>=7 && size && notifiedSize.exchange(size)!=size) javaPacket(buf.data(),7);
                    }
                    else javaPacket(buf.data(), n);
                    break;
                case 8:   // ventanas: las muestra la interfaz Java (el monitor virtual, acá: a Java solo el tamaño)
                    if (g_nativeMon && n > 10 && ((uint32_t)buf[1] << 24 | (uint32_t)buf[2] << 16 | (uint32_t)buf[3] << 8 | buf[4]) == MON_STREAM) {
                        receiveMon(buf.data(), n); javaPacket(buf.data(), 10);
                    } else javaPacket(buf.data(), n);
                    break;
                case 9: receiveDepth(buf.data(), n); break;          // profundidad para el 3D
                case 10: javaPacket(buf.data(), n); break;           // VRmin OS: fotos de la Mac (las muestra la app Fotos)
                case 3: {
                    std::string t((const char *)buf.data() + 1, n - 1);
                    if (t.find("\"type\":\"auth\"") != std::string::npos) {
                        javaPacket(buf.data(), n);   // la parte Java guarda la clave o pide el código
                        if (!authed && t.find("\"ok\":true") != std::string::npos) {
                            authed = true;
                            { std::lock_guard<std::mutex> lk(g_macLock); g_retry = {}; }
                            g_frameGenSent = false;   // decirle a la Mac si el juego dibuja la mitad de cuadros
                            javaConnection(true, g_serverName.empty() ? ip : g_serverName);
                            requestKey();
                            sendLog("App nativa conectada (Quest) · versión %s", g_appVersion);
                            {
                                std::string note;
                                { std::lock_guard<std::mutex> lk(g_crashNoteLock); note.swap(g_crashNote); }
                                size_t a = 0;
                                for (int k = 0; a < note.size() && k < 60; k++) {   // una línea del registro por línea
                                    size_t b = note.find('\n', a);
                                    if (b == std::string::npos) b = note.size();
                                    if (b > a) sendLog("Cierre inesperado anterior: %s", note.substr(a, std::min<size_t>(b - a, 400)).c_str());
                                    a = b + 1;
                                }
                            }
                            if (g_vigia) sendPacket("{\"type\":\"vigia\",\"on\":true}");   // (Modo Centinela pedido antes de conectar)
                        }
                    }
                    else if (t.find("\"lobby2d\"") != std::string::npos) {
                        parseLL(t.c_str());
                        g_gameActive = t.find("\"game\":true") != std::string::npos;
                        javaPacket(buf.data(), n);
                    }
                    else if (t.find("\"type\":\"svr\"") != std::string::npos) javaPacket(buf.data(), n);   // la pantalla de controles de SteamVR
                    else if (t.find("\"vkey\"") != std::string::npos) javaPacket(buf.data(), n);   // VRmin OS: el teclado de la Mac escribe en el visor
                    else if (t.find("\"type\":\"typing\"") != std::string::npos) g_typingUntil = nowMs() + 2500;   // VRmin OS: escribís en la Mac: se ve tu teclado real
                    else if (t.find("\"type\":\"photos\"") != std::string::npos) javaPacket(buf.data(), n);
                    else if (t.find("\"type\":\"notif\"") != std::string::npos) javaPacket(buf.data(), n);   // VRmin OS: una notificación de la Mac   // VRmin OS: la lista de fotos de la Mac
                    else if (t.find("\"clip\"") != std::string::npos) javaPacket(buf.data(), n);   // VRmin OS: lo que copiaste en la Mac
                    // VRmin OS: las notas y la música de la Mac, y una ventana de la Mac que arrastraste al visor (las
                    // maneja la parte Java; antes estas no le llegaban: las notas y la música nunca se veían)
                    else if (t.find("\"type\":\"notes\"") != std::string::npos || t.find("\"type\":\"music\"") != std::string::npos
                             || t.find("\"type\":\"tear\"") != std::string::npos || t.find("\"type\":\"files\"") != std::string::npos
                             ) {
                        if (t.find("\"type\":\"tear\"") != std::string::npos) {
                            const int sid = jsonId(t, "\"id\":");
                            std::lock_guard<std::mutex> tl(g_tornLock);
                            if (t.find("\"failed\":true") != std::string::npos) {
                                g_torn.erase(sid);
                                int closing = sid;
                                g_tearId.compare_exchange_strong(closing, -1);
                            } else {
                                g_torn.insert(sid);
                                g_tearX = t.find("\"grabX\":") == std::string::npos ? 500 : jsonId(t, "\"grabX\":");
                                g_tearUntil = nowMs() + 4000;
                                g_tearId = sid;
                            }
                        }
                        javaPacket(buf.data(), n);
                    }
                    else if (t.find("\"type\":\"cur") != std::string::npos) { if(!g_gameActive) curMessage(t); }
                    else if (t.find("\"vmouse\"") != std::string::npos) {
                        // VRmin OS: el mouse de la Mac manejando el visor (movimiento, botones, rueda) o la Mac lo recuperó
                        std::lock_guard<std::mutex> lk(g_mouseLock);
                        if(g_gameActive) { g_mouseOn=false; g_mouseBtn=0; }
                        else if (t.find("\"off\":true") != std::string::npos) { g_mouseOn = false; g_mouseBtn = 0; }
                        else if (t.find("\"enter\":true") != std::string::npos) {   // salió por un borde de la pantalla de la Mac
                            g_mouseU = (float)jsonNum(t, "\"u\":"); g_mouseV = (float)jsonNum(t, "\"v\":");
                            g_mouseDeskW = std::max(100.f, (float)jsonNum(t, "\"w\":"));
                            g_mouseOnMon = t.find("\"mon\":true") != std::string::npos;
                            g_mouseWin = t.find("\"win\":") != std::string::npos ? jsonId(t, "\"win\":") : 0;
                            g_mouseEnterReq = true; g_mouseDX = g_mouseDY = g_mouseScroll = g_orbitDelta = 0; g_mouseBtn = 0; g_mouseOn = true;
                            LOGI("VRmin OS mouse: entra u=%.3f v=%.3f w=%.0f", g_mouseU, g_mouseV, g_mouseDeskW);
                            sendLog("VRmin OS: el mouse entró al visor (u %.2f, v %.2f)", g_mouseU, g_mouseV);
                        }
                        else if (t.find("\"btn\"") != std::string::npos) {
                            const int b = (int)jsonNum(t, "\"btn\":"), bit = b == 3 ? 4 : b == 2 ? 2 : 1;   // (3: el del medio)
                            if (t.find("\"down\":true") != std::string::npos) g_mouseBtn |= bit; else g_mouseBtn &= ~bit;
                        } else if(t.find("\"orbit\"")!=std::string::npos) {
                            if(g_mouseOn && !g_mouseBtn) g_orbitDelta+=float(jsonNum(t,"\"orbit\":"));
                        } else if (t.find("\"scroll\"") != std::string::npos) g_mouseScroll += (float)jsonNum(t, "\"scroll\":");
                        else { g_mouseDX += (float)jsonNum(t, "\"dx\":"); g_mouseDY += (float)jsonNum(t, "\"dy\":"); }
                    }
                    else if (t.find("\"vigiahands\"") != std::string::npos) {
                        CamHands c;
                        c.at = nowMs();
                        c.x[0] = jsonNum(t, "\"lx\":"); c.y[0] = jsonNum(t, "\"ly\":"); c.c[0] = jsonNum(t, "\"lc\":");
                        c.x[1] = jsonNum(t, "\"rx\":"); c.y[1] = jsonNum(t, "\"ry\":"); c.c[1] = jsonNum(t, "\"rc\":");
                        std::lock_guard<std::mutex> lk(g_camHeadLock);
                        g_camHands = c;
                    }
                    else if (t.find("\"vigiahead\"") != std::string::npos) {
                        CamHead c;
                        c.ok = t.find("\"ok\":true") != std::string::npos;
                        c.at = nowMs();
                        c.dx = jsonNum(t, "\"dx\":"); c.dy = jsonNum(t, "\"dy\":"); c.dz = jsonNum(t, "\"dz\":");
                        c.yaw = jsonNum(t, "\"yaw\":"); c.pitch = jsonNum(t, "\"pitch\":");
                        std::lock_guard<std::mutex> lk(g_camHeadLock);
                        g_camHead = c;
                    }
                    else if (t.find("\"type\":\"steamvr\"") != std::string::npos) {
                        const bool on = t.find("\"on\":true") != std::string::npos;
                        if (on != g_steamVR.exchange(on)) sendLog(on ? "SteamVR real: el juego recibe tus dedos (seguimiento de manos)" : "SteamVR real cerrado");
                    }
                    else if (t.find("\"panels\"") != std::string::npos) receivePanels(t);
                    else if (t.find("\"exitvr\"") != std::string::npos) g_exitVR = true;
                    else if (t.find("\"type\":\"haptic\"") != std::string::npos) {
                        int h = (int)jsonNum(t, "\"hand\":");
                        if (h == 0 || h == 1) {
                            std::lock_guard<std::mutex> lk(g_hapticLock);
                            g_haptic[h] = {true, jsonNum(t, "\"dur\":"), jsonNum(t, "\"amp\":"), jsonNum(t, "\"freq\":")};
                        }
                    }
                    else if (t.find("\"type\":\"mic\"") != std::string::npos) micSet(t.find("\"on\":true") != std::string::npos);
                    else if (t.find("\"config\"") != std::string::npos) {
                        size_t q = t.find("\"fps\":");
                        if (q != std::string::npos) { int f = atoi(t.c_str() + q + 6); if (f >= 60 && f <= 144) g_targetFps = f; }
                        size_t e = t.find("\"eye\":");
                        int eye = e != std::string::npos ? atoi(t.c_str() + e + 6) : 1024;
                        if (eye < 256 || eye > 4096) eye = 1024;
                        // tamaño de lo que se codifica (con foveated encoding es más chico que lo que dibuja el juego)
                        int vw = (int)jsonNum(t, "\"vw\":"), vh = (int)jsonNum(t, "\"vh\":");
                        if (vw < 256 || vw > 8192 || vh < 256 || vh > 8192) { vw = eye * 2; vh = eye; }
                        {
                            FovParams P;
                            size_t f = t.find("\"fov\":\"");
                            if (f != std::string::npos) {
                                float v[5] = {0, 1, 0.5f, 0.5f, 0.5f};
                                int nv = sscanf(t.c_str() + f + 7, "%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4]);
                                if (nv >= 1) P.level = (int)v[0];
                                if (nv >= 2) P.size = (int)v[1];
                                if (nv >= 5) { P.cx[0] = v[2]; P.cx[1] = v[3]; P.cy = v[4]; }
                            }
                            std::lock_guard<std::mutex> lk(g_fovLock);
                            g_fovP = P;
                            g_fovVer++;
                            sendLog(P.level > 0 ? "Foveated encoding: nivel %d (video %dx%d)" : "Foveated encoding: apagado (video %dx%d)", P.level > 0 ? P.level : vw, P.level > 0 ? vw : vh, vh);
                        }
                        decoderCreate(vw, vh, t.find("\"codec\":\"hevc\"") != std::string::npos);
                        requestKey();
                    }
                    break;
                }
                default: break;
            }
        }
        LOGI("Se cortó la conexión con la Mac");
        { std::lock_guard<std::mutex> send(g_sendLock); g_sock=-1; }
        if (authed && g_connUsb) {
            std::lock_guard<std::mutex> lk(g_macLock);
            if (g_target == g_serverName) {
                if (!g_retry.begin(nowMs(), g_selectedUsb, g_usbNet.load(), huella[0] && g_running && !g_exitVR)) {
                    g_target.clear(); g_selectedUsb = 0;
                } else LOGI("USB-C: reintentando la sesión cifrada en el mismo cable (8 s)");
            }
        }
        micSet(false);
        red_cerrar(fd);
        decoderDestroy();
        { std::lock_guard<std::mutex> lk(g_panelLock); g_lobby = false; }
        g_panelState = 0;
        deskSize=0; notifiedSize=0;
        g_deskNeedKey = true;
        g_gameActive = false;
        javaConnection(false, "");
    }
}

// ---------------------------------------------------------------------------
// Matemática
// ---------------------------------------------------------------------------
static void quatToMat(const XrQuaternionf &q, float m[9]) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    m[0] = 1 - 2 * (y * y + z * z); m[3] = 2 * (x * y - z * w);     m[6] = 2 * (x * z + y * w);
    m[1] = 2 * (x * y + z * w);     m[4] = 1 - 2 * (x * x + z * z); m[7] = 2 * (y * z - x * w);
    m[2] = 2 * (x * z - y * w);     m[5] = 2 * (y * z + x * w);     m[8] = 1 - 2 * (x * x + y * y);
}

// Matriz de vista (inversa de la pose del ojo), column-major como WebGL
static void viewMatrix(const XrPosef &p, float out[16]) {
    float r[9]; quatToMat(p.orientation, r);
    // R^T
    out[0] = r[0]; out[4] = r[1]; out[8] = r[2];
    out[1] = r[3]; out[5] = r[4]; out[9] = r[5];
    out[2] = r[6]; out[6] = r[7]; out[10] = r[8];
    out[3] = 0; out[7] = 0; out[11] = 0;
    const XrVector3f &t = p.position;
    out[12] = -(out[0] * t.x + out[4] * t.y + out[8] * t.z);
    out[13] = -(out[1] * t.x + out[5] * t.y + out[9] * t.z);
    out[14] = -(out[2] * t.x + out[6] * t.y + out[10] * t.z);
    out[15] = 1;
}

static void projMatrix(const XrFovf &f, float out[16]) {
    float l = tanf(f.angleLeft), r = tanf(f.angleRight), d = tanf(f.angleDown), u = tanf(f.angleUp);
    float n = 0.05f, fa = 100.f;
    memset(out, 0, 16 * sizeof(float));
    out[0] = 2 / (r - l); out[5] = 2 / (u - d);
    out[8] = (r + l) / (r - l); out[9] = (u + d) / (u - d);
    out[10] = -(fa + n) / (fa - n); out[11] = -1;
    out[14] = -2 * fa * n / (fa - n);
}

static void appendNum(std::string &s, float v) {
    char b[32];
    if (!std::isfinite(v)) v = 0;
    snprintf(b, sizeof b, "%.5g", v);
    s += b;
}

// ---------------------------------------------------------------------------
// OpenXR + EGL
// ---------------------------------------------------------------------------
#define XRCHK(x) do { XrResult _r = (x); if (XR_FAILED(_r)) { LOGE("%s falló: %d (línea %d)", #x, (int)_r, __LINE__); } } while (0)

struct Swapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    int32_t w = 0, h = 0, mips = 1;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
    std::vector<GLuint> fbos;
};

struct HandInput {
    float trigger = 0, squeeze = 0, tx = 0, ty = 0;
    bool tclick = false, a = false, b = false, ttouch = false, thtouch = false, atouch = false, btouch = false, menu = false;
};

#include "aurora_mesh.h"
static GLuint compileShader(GLenum type, const char *src);
#include "scene_light.h"
#include "soft_look.h"
#include "astc_tex.h"
struct Sala {   // un lugar horneado (sala.h)
    GLuint sky=0,room[2][2]{},vao[2]{},vbo[2]{},tex[13]{},fbo=0,depth=0;
    GLuint plain[5]{},dress[2]{},dressFbo[2]{};   // (el Estudio: el jardín sin la hora puesta, y con qué se le pone)
    SolarClock clock; SceneLight sun; float dressed=-1,fall=0; int undone=0,part=0; bool soft=false;
    std::vector<AuroraMesh::Part> parts[2];
    uint32_t count=0;
    double time=0,road=0;   // (road: por dónde va el Tren; se frena y arranca con speed)
    float speed=1.f,blurred=-1.f;
    float glow=1.f,mirrored=-1.f;
    int stale=0;
    bool failed=false;
};
struct App {
    struct {
        GLuint prog=0,vao=0,vbo=0,surface=0,boatIndices=0;
        bool indexedBoat=false;
        std::vector<AuroraMesh::Part> parts;
        GLint daylight=-1,eye=-1,aperture=-1;
        int id=-1,total=0,baseCount=0;
        GLint vp=-1,base=-1,front=-1,phase=-1,linear=-1,grain=-1,spill=-1;
    } place;
    struct {
        GLuint sky=0,land[2]={0,0},rock[2]={0,0},tex[6]={0,0,0,0,0,0},vao[3]={0,0,0},vbo[4]={0,0,0,0};
        std::vector<AuroraMesh::Part> landParts,rockParts;
        bool failed=false;
        SolarClock clock; SceneLight sun;
    } siroco;
    struct {
        GLuint sky=0,rock[2]={0,0},props[2]={0,0},pool[2]={0,0},tex[8]={0,0,0,0,0,0,0,0},vao[2]={0,0},vbo[3]={0,0,0},beam=0,beams=0,beamFbo=0;
        uint32_t solid=0,water=0;
        float box[4]={0,0,0,1},beamEye[3]={0,0,0},beamMinute=-1; int slice=0;
        std::vector<AuroraMesh::Part> parts[2];
        bool failed=false;
        SolarClock clock; SceneLight sun;
    } cueva;
    struct {
        GLuint sky=0,city[2]={0,0},here[2]={0,0},rail[2]={0,0},car[2]={0,0},autos[2]={0,0},koi[2]={0,0},tube[2]={0,0},tex[7]={0,0,0,0,0,0,0},vao[4]={0,0,0,0},vbo[5]={0,0,0,0,0},fbo=0,depth=0;
        uint32_t solid=0,count=0;
        uint32_t model[5]={0,0,0,0,0}; int many[5]={0,0,0,0,0},flat=0,firstFlat=0;   // (los autos: ver traffic)
        struct { int id=-1; float at[3]={}; } heard[4];   // (los más cercanos, para el sonido)
        std::vector<AuroraMesh::Part> parts[2];
        int next=0,stale=6,tick=0,wait=0; float mirrored=-1;
        bool failed=false;
        SolarClock clock; SceneLight sun;
    } ciudad;
    uint32_t layerLimit=16;
    unsigned compositionRecovery=0; // reset with this XR session
    android_app *android = nullptr;
    bool resumed = false;

    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool sessionRunning = false;
    bool exitRequested = false;
    Swapchain sc[2];
    bool srgb = false;

    XrActionSet actionSet = XR_NULL_HANDLE;
    XrAction aGrip, aAim, aTrigger, aSqueeze, aStick, aStickClick, aStickTouch, aTrigTouch,
             aA, aB, aATouch, aBTouch, aMenu, aHaptic;
    XrPath hand[2];
    XrSpace gripSpace[2], aimSpace[2];
    // Quest Pro: hacia dónde miran tus ojos (para mirar y pellizcar, como en visionOS)
    bool hasEyeGazeExt = false; XrAction aGaze = XR_NULL_HANDLE; XrSpace gazeSpace = XR_NULL_HANDLE;

    bool hasRefresh = false;
    PFN_xrRequestDisplayRefreshRateFB xrRequestDisplayRefreshRateFB = nullptr;
    PFN_xrEnumerateDisplayRefreshRatesFB xrEnumerateDisplayRefreshRatesFB = nullptr;
    int appliedFps = 0;
    double refreshRetry=0,perfRetry=0;
    int retryTarget=0;
    PFN_xrPerfSettingsSetPerformanceLevelEXT xrPerfSettingsSetPerformanceLevelEXT = nullptr;   // VRmin OS: ahorro de batería (procesador y gráficos)
    int appliedPerf = -1;

    GLuint prog = 0, vao = 0, tex = 0;
    GLint uDeskInset = -1, uOff = -1, uOffY = -1, uSrgb = -1, uTex = -1, uFlow = -1, uFlowK = -1, uFovLut = -1, uFovOn = -1, uFovRow = -1;
    GLuint fovTex = 0; int fovVer = -1; bool fovOn = false;
    GLint uSgsrSize = -1;
    int32_t sgsrEyeWidth = 0, sgsrHeight = 0;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC getClientBuffer = nullptr;
    PFNEGLCREATEIMAGEKHRPROC createImage = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTarget = nullptr;

    // Imágenes en uso (se liberan con demora para no pisar a la GPU)
    struct Held { AImage *img; EGLImageKHR egl; };
    std::deque<Held> held;
    bool haveFrame = false;
    bool vrtMatched=false,vrtReadable=true;
    bool fovImages=true;   // (el visor acepta crear imágenes con foveated rendering)
    struct {
        GLuint fbo=0,rb=0,program=0,tex=0;
        GLint basis=-1,tan=-1,linear=-1,eye=-1,offset=-1,hasRelief=-1;
        int id=-1;
        bool relief=false; float base[3]{};   // (dónde estaba tu cabeza al abrirlo)
        GLuint vao=0,vbo[2]{}; bool solid=false; std::vector<AuroraMesh::Part> parts[3];   // (el lugar en 3D)
    } vrt;
    PoseSnap shown;
    double lastFrameMs = 0;

    uint32_t poseId = 0;
    double lastStats = 0;
    uint32_t rendered = 0;

    // Sala: capas propias del Quest (nítidas) + rayos de los controles
    int64_t scFormat = GL_RGBA8;
    bool hasDeskFlip = false;
    bool hasLayerSettings = false, hasAutoFilter = false, hasMetrics = false, hasMask = false, hasSecure = false;
    bool hasCylinder = false;
    bool hasBlend = false;        // (recortar de verdad las esquinas del video de la Mac)
    bool hasColorScale = false;   // para que la TV y las ventanas aparezcan y desaparezcan de a poco
    // Foveated rendering de la sala (Meta): el borde de la imagen se dibuja con menos detalle (la lente igual lo ve borroso)
    bool hasFoveation = false;
    PFN_xrCreateFoveationProfileFB xrCreateFoveationProfileFB = nullptr;
    PFN_xrDestroyFoveationProfileFB xrDestroyFoveationProfileFB = nullptr;
    PFN_xrUpdateSwapchainFB xrUpdateSwapchainFB = nullptr;
    XrFoveationProfileFB fovRoom = XR_NULL_HANDLE, fovNone = XR_NULL_HANDLE, fovLake=XR_NULL_HANDLE, fovDeep=XR_NULL_HANDLE;
    bool fovOk=false;   // (el nivel quedó puesto)
    int fovState = -1;            // 1: la sala con foveated rendering · 0: sin (el video del juego)
    // Quest Pro: el detalle sigue a tus ojos (donde mirás, nítido; el resto, con menos detalle)
    bool hasEyeFovExt = false, eyeFovSupported = false, eyeFovTried = false;
    XrFoveationProfileFB fovEye = XR_NULL_HANDLE;
    // La batería de los controles (si el Quest la cuenta)
    bool hasBatteryExt = false;
    double pressAt[2] = {0, 0};   // cuándo apretó cada mano sobre un panel (el punto del láser «late»)
    double gameTransAt = 0;       // cuándo se entró o se salió de un juego (lo nuevo crece desde una ventana: applyWindowOpen)
    Swapchain listSc, overlay[2];
    PFN_xrCreateSwapchainAndroidSurfaceKHR makeDesk=nullptr;
    XrSwapchain deskSurface=XR_NULL_HANDLE;
    XrSwapchain previousDesk=XR_NULL_HANDLE;
    int previousW=0,previousH=0;
    double previousUntil=0;
    double deskRetry=0, deskStart=0;
    int directLayout=0;
    bool directSupported=false;
    bool listReady=false;
    bool monReady = false, monNew = false;   // VRmin OS: el monitor virtual (decodificado acá)
    float monSx = 1, monSy = 1, monOx = 0, monOy = 0;
    GLuint monTex = 0;
    std::deque<Held> monHeld;
    GLuint lineProg = 0, lineVao = 0, lineVbo = 0;
    GLint uVP = -1, uCol = -1, uRound = -1, uAspect = -1, uSoft = -1;
    GLint uSx = -1, uSy = -1, uKeepA = -1, uCorner = -1, uCRect = -1, uHole = -1;
    GLint uKeyOn = -1, uKeyColor = -1, uKeyTol = -1, uKeySoft = -1, uKeySpill = -1, uKeyOpa = -1;   // (Pico: realidad mixta)
    GLint uFilt = -1, uRect = -1, uAdj = -1, uWarm = -1, uTexel = -1, uStereo = -1;
    GLint u3Mode = -1;
    XrSpace viewSpace = XR_NULL_HANDLE;   // pegado a la cabeza (indicador de rendimiento)
    double sticksSince = 0;

    // Sala VR con interfaz Java
    GLuint uiTex = 0;
    bool anchor = false;
    float anc[3] = {0, 0, 0}, fwd[3] = {0, 0, -1}, eyeH = 1.5f;
    int placedWindows = 0;
    struct HandPtr { int hover = -1; int down = -1; int grab = -1; bool trig = false; float grabT = 1, off[3] = {0, 0, 0}; int tick = 0;
                     int resize = -1; float resW0 = 0, resL0 = 0, resR0 = 0;        // VRmin OS: cambiando el tamaño desde una esquina
                     float grabT0 = 0, reach0 = 0, gw0 = 0, gh0 = 0, gd0 = 0;       // VRmin OS: al agarrar (para empujar, tirar y la escala)
                     // VRmin OS: ventanas pegadas. grabGroup: se agarró la píldora del grupo (gpv: su punto, que se mueve);
                     // snapTo/snapSide: dónde se está pegando la ventana que movés
                     bool grabGroup = false; int glue = 0; float gpv[3] = {0, 0, 0}; XrQuaternionf gpq{0, 0, 0, 1};
                     float gMid[3] = {0, 0, 0}; XrQuaternionf gpq0{0, 0, 0, 1};   // (desde dónde te mira el grupo, respecto de la píldora, y cómo estaba al agarrarlo)
                     float snapOff[2] = {0, 0}, gUp = 0;
                     std::vector<std::pair<int, XrPosef>> gRel;
                     std::vector<UndoPanel> groupInitial;
                     float groupRadius=0,groupScale=1,minScale=1,maxScale=1;
                     int snapTo = -1, snapSide = 0;
                     } hp[2];
    int lastHover = -1;   // panel que recibió el último "hover" (para avisarle cuando el puntero se va)
    // 3D: imagen de cada ojo armada desde la TV + la profundidad
    // Teletransporte (joystick derecho hacia abajo)
    float headPos[3] = {0, 1.2f, 0};
    float headFwd[3] = {0, 0, -1};   // hacia dónde mirás (para poner el menú del juego delante)
    float push[2] = {0, 0}, pushed[2] = {0, 0};   // (cuánto se corrió el lugar porque ibas a pasar una pared, y cuánto las ventanas: holdInside)
    // Dónde empezaste y hacia dónde mirabas: ahí van las ventanas. anc y fwd son del lugar, que se puede girar (turnPlace)
    float home[2] = {0, 0}, face[3] = {0, 0, -1};
    int seat = 0;             // (el asiento del Tren: limites.h)
    float worldY = 0;   // altura del piso donde estás parado respecto del piso real (gradas del cine)
    bool tpByHand = false;   // el arco del teletransporte sale de la mano (pistola) y no del joystick
    float heightOff = 0, lastEyeY = 0;   // altura elegida: cuánto se sube (o baja) todo respecto del piso real
    bool haveEye = false, stageSpace = false;
    XrReferenceSpaceType spaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    // Transición tipo Vision Pro: el ambiente "llena" el lugar de a poco desde adelante (y al salir, al revés)
    bool hasPassthrough = false;
    bool hasAlphaBlend = false;      // (Pico) el visor mezcla él solo con el cuarto real: no hace falta la capa de Meta
    bool hasTriMesh = false, hasHandTracking = false, hasHandMesh = false, hasHandAim = false;   // manos reales
    bool hasRenderModel = false, hasTimespec = false, hasSimul = false, hasHandHz = false;
    bool hasSpaceWarp = false;           // generación de cuadros de Meta (Application SpaceWarp)
    uint32_t frameSeq = 0;               // cuántos cuadros nuevos del juego llegaron   // modelo del control, reloj de la cámara, manos y controles a la vez
    XrPassthroughFB pt = XR_NULL_HANDLE;
    XrPassthroughLayerFB ptLayer = XR_NULL_HANDLE;
    PFN_xrPassthroughStartFB ptStart = nullptr;
    PFN_xrPassthroughPauseFB ptPause = nullptr;
    bool ptRunning = false;
    double revealStart = 0, exitStart = 0;
    double envSwitchStart = 0;   // cambio de sala: la nueva aparece sobre la vieja con el borde de la transición
    int envSwitchTo = 0, envFrom = 0;
    bool envSwitched = false;
    bool envSwitchPT = false;    // (con el passthrough de por medio: la sala vieja se cierra a tu cuarto y se abre la nueva)
    GLuint xTex[2] = {0, 0}, xFbo[2] = {0, 0}, xDepth[2] = {0, 0};   // la sala que se va, dibujada aparte
    int xW[2] = {0, 0}, xH[2] = {0, 0};
    GLuint blitProg = 0; GLint bTex = -1;
    double anchorAt = 0;   // cuándo se tomó el punto de referencia (la transición espera a que todo esté listo)
    float revealFwd[3] = {0, 0, -1};
    GLuint maskProg = 0, glowProg = 0;
    GLint gTan = -1, gRot = -1, gFwd = -1, gAng = -1, gStr = -1;
    // Entrar o salir de un juego (como una app de visionOS que pasa a ocupar todo): lo nuevo aparece en una ventana
    // delante tuyo y la ventana crece hasta rodearte; afuera, el vacío oscuro, y el borde brilla en ámbar
    GLuint winProg = 0;
    GLint wTan = -1, wRot = -1, wFwd = -1, wRgt = -1, wHalf = -1, wRad = -1, wStr = -1, wFill = -1, wAppear = -1;
    float transFwd[3] = {0, 0, -1};   // hacia dónde mirabas al empezar la transición (la ventana queda ahí)
    GLint mTan = -1, mRot = -1, mFwd = -1, mAng = -1;
    GLuint lakeProg = 0; GLint lTan = -1, lRot = -1, lFwd = -1, lRgt = -1, lTime = -1, lEye = -1;   // VRmin OS: el lago
    struct {
        GLuint program = 0, terrain = 0, shore = 0;
        GLuint skyTex=0, skyFbo=0, lighting=0;
        GLint lightKeys=-1;
        GLint bake=-1,useSky=-1;
        double skyAt=-1;
        float skyPhase=-1, skyMinute=-1;
        bool skyDisabled=false;
        GLint meshOn=-1, eye = -1, basis = -1, tan = -1, phase = -1, linear = -1, daylight = -1, solar = -1, moon = -1;
        bool failed = false;
        struct Echo { GLuint tex; float pos[4], size[2], right[3], up[3]; } echo[2]{};
        GLint centers=-1, sizes=-1, echoRight=-1, echoUp=-1;
        GLint spill=-1,spillAt=-1,aperture=-1;
    } aurora;
    Sala orbit,studio,train;
    float daylight = -1.f, solar[3]={};
    SolarClock clock;
    float moonFade=-1;
    double lastPanelMs = -1000, largeSinceMs = -1, lastLargeMs = -1000;
    WorkspaceFocus workspace;
    float landscapeScale = 1.f, roomBrightness=-1.f;
    double environmentMs = 0;   // Un único instante para los dos ojos.
    float dialFwd[3] = {0, 0, -1};   // VRmin OS: hacia dónde se abre el ambiente con la perilla
    bool tpAim = false, tpOk = false;
    float tpTgt[3] = {0, 0, 0};
    std::vector<float> tpArc;
    GLuint prog3d = 0, depthTex = 0;
    GLint u3Crop = -1, u3Fill = -1;
    GLint u3Src = -1, u3Dep = -1, u3Rect = -1, u3Eye = -1, u3Str = -1;
    bool depthReady = false;

    // Living con la TV (lo dibuja el Quest; la Mac no manda video mientras no haya juego)
    GLuint roomProg = 0, cubeVao = 0, cubeVbo = 0, depth[2] = {0, 0};
    GLuint instVbo = 0;           // cajas del cine en una sola llamada (una «instancia» por caja)
    GLint rL = -1, rInst = -1;
    std::vector<float> inst;      // por caja: centro (3), tamaño (3), color (3), material (1)
    GLuint skyCube = 0, skyBakeProg = 0;   // la parte quieta del cielo del espacio, dibujada una vez
    GLint rSkyCube = -1, rSkyBaked = -1;
    bool skyBaked = false;
    double roomMsSum = 0; int roomMsN = 0, roomEnvLog = -1;   // cuánto tarda la sala por cuadro (para el registro)
    // Manos: un objeto en cada mano (control remoto, celular, banana o lápiz) y el láser solo en una
    GLuint handProg = 0, ovDepth[2] = {0, 0};
    GLint hVP = -1, hM = -1, hCol = -1, hEye = -1, hEmit = -1, hSkin = -1, hScl = -1;
    GLuint handVao = 0, handVbo = 0;
    int shFirst[16] = {}, shCount[16] = {};
    int activeHand = 1;   // la mano con el láser (empieza la derecha)
    GLint rEye = -1, rVP = -1, rM = -1, rN = -1, rCol = -1, rMat = -1, rLight = -1, rLamp = -1, rAnc = -1, rRx = -1, rFz = -1,
          rLedP = -1, rLedD = -1, rLedC = -1, rLedOn = -1, rAmb = -1, rScrP = -1, rScrN = -1, rScrC = -1, rGain = -1, rTime = -1, rScrK = -1, rScrR = -1, rScrU = -1, rScrH = -1, rScrG = -1;
    float led[12][3] = {};      // tiras de luz detrás de la TV: 3 tramos por lado (izq, der, arriba, abajo)
    float scrGrid[9][3] = {};   // la imagen de la pantalla en 3x3 zonas (la pantalla ilumina con esos colores)
    bool ledReady = false;
    double glowSample=-1000, waterTime=0;
    float spill[3]={}, spillAt[2]={};
};

static void initEGL(App &app) {
    app.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(app.display, nullptr, nullptr);
    const EGLint cfgAttr[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                               EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
    EGLint num = 0;
    eglChooseConfig(app.display, cfgAttr, &app.config, 1, &num);
    const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    app.context = eglCreateContext(app.display, app.config, EGL_NO_CONTEXT, ctxAttr);
    const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    app.surface = eglCreatePbufferSurface(app.display, app.config, pb);
    eglMakeCurrent(app.display, app.surface, app.surface, app.context);

    app.getClientBuffer = (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
    app.createImage = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    app.destroyImage = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    app.imageTarget = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    LOGI("EGL listo (%s)", (const char *)glGetString(GL_RENDERER));
}

static GLuint compileShader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, nullptr, log); LOGE("Shader: %s", log); }
    return s;
}

static void initGL(App &app) {
    const char *vs = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    uv = vec2((p.x + 1.0) * 0.5, (1.0 - p.y) * 0.5);   // la fila 0 de la imagen es la de arriba
    gl_Position = vec4(p, 0.0, 1.0);
})";
    const char *fs = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES tex;
uniform highp float deskInset;
uniform highp float off;
uniform highp float offY;   // (dónde empieza la imagen dentro del búfer del decodificador, de arriba)
// Pico: juegos en realidad mixta: quitar el color de fondo (comparando la imagen cruda, antes de los filtros)
uniform float keyOn;
uniform vec3 keyColor;
uniform float keyTol;     // parecido: distancia al color de fondo que ya se quita
uniform float keySoft;    // suavidad: ancho del borde entre fondo y objeto
uniform float keySpill;   // quitar el halo del color de fondo en los bordes
uniform float keyOpa;     // opacidad: 1 = el fondo desaparece del todo
uniform highp float sx;
uniform highp float sy;
uniform float srgb;
uniform float keepAlpha;
// Ajustes de imagen: solo dentro de rect (la imagen de la Mac), no sobre los menús
uniform float filt;
uniform vec4 rect;
uniform vec4 adj;      // brillo, contraste, saturación, nitidez
uniform float warm;    // calidez (-1 fría … +1 cálida)
uniform highp vec2 texel;
uniform bool stereo;
uniform highp sampler2D flow;   // completar cuadros: movimiento de cada zona (píxeles chicos por cuadro, y hacia arriba)
uniform vec2 flowK;             // x: activado, y: cuánto adelantar (fracción de cuadro / tamaño chico)
uniform highp sampler2D fovLut; // foveated encoding: de la imagen del juego a la codificada (fila 0/1: x de cada ojo, 2: y)
uniform float fovOn;
uniform float fovRow;
uniform vec2 corner;            // VRmin OS: la pantalla de la Mac, redondeada con su borde de vidrio (radio y borde en píxeles; 0 = no)
uniform vec4 crect;             // (dónde está la imagen de la Mac)
uniform vec4 hole;              // VRmin OS: lo que va a tapar la imagen directa del decodificador (acá, transparente; x0 = -1: nada)
in highp vec2 uv;
out vec4 color;
highp float fl(highp float s, int row) {
    highp float f = clamp(s, 0.0, 1.0) * 1023.0;
    int i = min(int(f), 1022);
    highp float t = f - float(i);
    return mix(texelFetch(fovLut, ivec2(i, row), 0).r, texelFetch(fovLut, ivec2(i + 1, row), 0).r, t);
}
vec4 videoSample(highp vec2 tc) {
    if (stereo) {
        // The two eyes share a texture; keep bilinear taps inside this eye.
        highp float halfTexel = 0.5 * texel.x;
        tc.x = clamp(tc.x, off + halfTexel, off + sx - halfTexel);
    }
    return texture(tex, tc);
}
)"
#include "sgsr1_glsl.inc"
R"(
void main() {
    highp vec2 u2 = uv;
    if (fovOn > 0.5) u2 = vec2(fl(uv.x, int(fovRow)), fl(uv.y, 2));
    if (flowK.x > 0.5) { vec2 m = texture(flow, u2).xy; u2 = clamp(u2 - vec2(m.x, -m.y) * flowK.y, 0.0, 1.0); }
    bool sgsr = sgsrSize.x > 0.0 && fovOn < 0.5;
    highp vec2 tc = vec2(off + u2.x * sx, offY + u2.y * sy);
    if (sgsr) {
        highp vec2 halfTexel = vec2(0.25, 0.5) / sgsrSize;
        tc = clamp(tc, vec2(off, 0.0) + halfTexel, vec2(off + sx, sy) - halfTexel);
    } else if (!stereo) {
        // (el búfer del decodificador es más grande que la imagen —se redondea a múltiplos de 16— y lo que sobra es
        //  verde: en el último píxel de la imagen, el filtro mezclaba esa fila verde y se veía un borde. El color va a
        //  la mitad de resolución: hace falta un píxel entero de margen, no medio —con medio, arriba seguía verde—)
        // (arriba, en la muesca de las MacBook, la Mac manda las dos primeras filas sin color —verde—: se usa la
        //  tercera; no se nota, es la parte de arriba de la barra de menú)
        // (VRmin OS: también a los costados llega un píxel sin color: con lo negro de la Mac al borde, el vidrio se veía
        //  con una línea verde —medido en un video del visor: el último píxel verde, el siguiente bien—)
        highp vec2 h = 1.0 / vec2(textureSize(tex, 0));
        highp vec2 guardBand = h * (2.5 + deskInset);
        tc = clamp(tc, vec2(off, offY) + guardBand, vec2(off + sx, offY + sy) - guardBand);
    }
    vec4 t4 = videoSample(tc);
    float ka = 1.0;
    if (keyOn > 0.5) {
        vec3 kd = abs(t4.rgb - keyColor);
        ka = smoothstep(keyTol, keyTol + max(keySoft, 0.001), max(max(kd.r, kd.g), kd.b));
        ka = mix(1.0, ka, keyOpa);
    }
    vec3 c = sgsr ? sgsrFilter(u2, t4.rgb) : t4.rgb;
    if (filt > 0.5 && uv.x >= rect.x && uv.x <= rect.z && uv.y >= rect.y && uv.y <= rect.w) {
        if (!sgsr && adj.w > 0.0) {
            vec3 b = (videoSample(tc + vec2(texel.x, 0.0)).rgb + videoSample(tc - vec2(texel.x, 0.0)).rgb
                    + videoSample(tc + vec2(0.0, texel.y)).rgb + videoSample(tc - vec2(0.0, texel.y)).rgb) * 0.25;
            c += (c - b) * adj.w;
        }
        c = (c - 0.5) * adj.y + 0.5;
        c *= adj.x;
        float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
        c = mix(vec3(l), c, adj.z);
        c *= vec3(1.0 + warm * 0.08, 1.0 + warm * 0.01, 1.0 - warm * 0.1);
        c = clamp(c, 0.0, 1.0);
    }
    // (Pico, realidad mixta: quitar el halo: el canal dominante del color de fondo no debe superar a los demás)
    if (keyOn > 0.5 && keySpill > 0.001) {
        float kmin = min(min(keyColor.r, keyColor.g), keyColor.b);
        vec3 kw = max(vec3(0.0), keyColor - kmin);
        float kmax = max(max(kw.r, kw.g), kw.b);
        if (kmax > 0.001) {
            kw /= kmax;
            float other = max(max(c.r * (1.0 - kw.r), c.g * (1.0 - kw.g)), c.b * (1.0 - kw.b));
            c -= max(vec3(0.0), c - vec3(other)) * kw * keySpill;
        }
    }
    if (srgb > 0.5) c = pow(c, vec3(2.2));   // el video ya viene en sRGB: evitar aplicarlo dos veces
    float a = keyOn > 0.5 ? ka : keepAlpha > 0.5 ? t4.a : 1.0;
    if (keyOn > 0.5) c *= ka;
    if (corner.x > 0.0) {
        // como en visionOS: esquinas redondas y un borde finito blanco
        highp vec2 px = 1.0 / texel, p = uv * px, lo = crect.xy * px, hi = crect.zw * px;
        highp vec2 q = abs(p - (lo + hi) * 0.5) - (hi - lo) * 0.5 + corner.x;
        highp float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - corner.x;   // (negativo adentro)

        float inside = clamp(0.5 - d, 0.0, 1.0);
        // (un borde fino siempre blanco: semitransparente dejaba ver los colores del borde de la imagen —con un video a
        //  pantalla completa se veía verde, rojo o azul— en vez de blanco)
        // VRmin OS: como el vidrio de las otras ventanas: el borde brilla más arriba y apenas a los costados y abajo
        highp float ty = clamp((uv.y - crect.y) / max(1e-4, crect.w - crect.y), 0.0, 1.0);
        float shine = ty < 0.3 ? mix(0.72, 0.26, ty / 0.3) : ty < 0.75 ? mix(0.26, 0.17, (ty - 0.3) / 0.45) : mix(0.17, 0.36, (ty - 0.75) / 0.25);
        // (afuera el brillo; un poco más adentro, el tinte del vidrio que se va apagando)
        // (VRmin OS: el vidrio ya no va en esta capa: con una línea clara pegada al borde y lo negro de la Mac al lado, el
        //  Quest, al componer la capa, mostraba una línea verde. Se dibuja en la capa de encima —ver drawTvRim—)
        float rim = 0.0 * shine;
        c = mix(c, vec3(1.0), rim) * inside;
        a *= inside;
    }
    // (debajo de la imagen directa: transparente; si no, en alguna fila del borde se veía lo de abajo, verde)
    if (hole.x > -0.5 && uv.x >= hole.x && uv.x <= hole.z && uv.y >= hole.y && uv.y <= hole.w) { c = vec3(0.0); a = 0.0; }
    color = vec4(c, a);
})";
    app.prog = glCreateProgram();
    glAttachShader(app.prog, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.prog, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(app.prog);
    app.uOff = glGetUniformLocation(app.prog, "off");
    app.uOffY = glGetUniformLocation(app.prog, "offY");
    app.uDeskInset = glGetUniformLocation(app.prog, "deskInset");
    app.uSrgb = glGetUniformLocation(app.prog, "srgb");
    app.uTex = glGetUniformLocation(app.prog, "tex");
    app.uSx = glGetUniformLocation(app.prog, "sx");
    app.uSy = glGetUniformLocation(app.prog, "sy");
    app.uKeepA = glGetUniformLocation(app.prog, "keepAlpha");
    app.uCorner = glGetUniformLocation(app.prog, "corner"); app.uCRect = glGetUniformLocation(app.prog, "crect"); app.uHole = glGetUniformLocation(app.prog, "hole");
    app.uKeyOn = glGetUniformLocation(app.prog, "keyOn"); app.uKeyColor = glGetUniformLocation(app.prog, "keyColor");
    app.uKeyTol = glGetUniformLocation(app.prog, "keyTol"); app.uKeySoft = glGetUniformLocation(app.prog, "keySoft");
    app.uKeySpill = glGetUniformLocation(app.prog, "keySpill"); app.uKeyOpa = glGetUniformLocation(app.prog, "keyOpa");
    app.uFilt = glGetUniformLocation(app.prog, "filt");
    app.uRect = glGetUniformLocation(app.prog, "rect");
    app.uAdj = glGetUniformLocation(app.prog, "adj");
    app.uWarm = glGetUniformLocation(app.prog, "warm");
    app.uTexel = glGetUniformLocation(app.prog, "texel");
    app.uStereo = glGetUniformLocation(app.prog, "stereo");
    app.uSgsrSize = glGetUniformLocation(app.prog, "sgsrSize");
    app.uFlow = glGetUniformLocation(app.prog, "flow");
    app.uFlowK = glGetUniformLocation(app.prog, "flowK");
    app.uFovLut = glGetUniformLocation(app.prog, "fovLut"); app.uFovOn = glGetUniformLocation(app.prog, "fovOn"); app.uFovRow = glGetUniformLocation(app.prog, "fovRow");
    glUseProgram(app.prog);
    glUniform1i(app.uFovLut, 2);   // (cada tipo de textura en su unidad: la 0 es la del video)
    glUniform1f(app.uFovOn, 0.f);
    glUseProgram(0);
    // "flow" (sampler2D) siempre en la unidad 1: si quedara en la 0 junto a "tex" (externa), ningún dibujo con este programa funciona
    glUseProgram(app.prog); glUniform1i(app.uFlow, 1); glUniform2f(app.uFlowK, 0.f, 0.f); glUniform4f(app.uHole, -1.f, 0.f, 0.f, 0.f); glUseProgram(0);
    glGenVertexArrays(1, &app.vao);
    for (GLuint *t : {&app.tex, &app.uiTex, &app.monTex}) {
        glGenTextures(1, t);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, *t);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // Rayos y puntero de los controles (capa transparente encima de los paneles)
    const char *lvs = R"(#version 300 es
layout(location = 0) in vec3 pos;
layout(location = 1) in vec2 uvIn;
uniform mat4 VP;
out vec2 uv;
void main() { uv = uvIn; gl_Position = VP * vec4(pos, 1.0); })";
    const char *lfs = R"(#version 300 es
precision mediump float;
uniform vec4 col;
uniform float roundShape;
uniform float aspect;   // (VRmin OS: largo / alto de la píldora)
uniform float soft;     // (VRmin OS: 0 = borde nítido; más = borde suave, para la sombra)
in vec2 uv;
out vec4 color;
void main() {
    float a = col.a;
    if (roundShape>8.5) {   // (un rectángulo de esquinas redondas, lleno: aspect = ancho / alto, soft = radio / medio alto)
        vec2 q=max(abs(uv*2.0-1.0)*vec2(aspect,1.0)-vec2(aspect,1.0)+soft,0.0);
        float d=length(q)-soft;
        a*=1.0-smoothstep(-max(fwidth(d),1e-4),0.0,d);
        color=vec4(col.rgb*a,a); return;
    }
    if (roundShape>7.5) {
        float d=length(uv);
        float aa=max(fwidth(d),.001);
        float opacity=smoothstep(1.-aa,1.+aa,d);
        float sheen=.88+.12*(1.-uv.y);
        color=vec4(col.rgb*sheen*opacity,opacity);
        return;
    }
    if (roundShape > 6.5) {   // (VRmin OS: el indicador de la perilla: un anillo difuminado que se llena desde arriba, como
                              //  las agujas del reloj, hasta soft; adentro, un vidrio oscuro muy suave)
        vec2 p = uv * 2.0 - 1.0;
        float r = length(p), turn = fract(atan(p.x, p.y) / 6.2831853 + 1.0);
        float fill = soft > 0.995 ? 1.0 : 1.0 - smoothstep(soft - 0.035, soft + 0.035, turn);
        // (el anillo, a media distancia del borde del cuadrado: su luz se apaga del todo antes de llegar; si no, se
        //  cortaba contra un borde invisible)
        float ring = exp(-pow((r - 0.45) / 0.065, 2.0));
        float glow = exp(-pow((r - 0.45) / 0.16, 2.0)) * 0.4 * fill;
        float lit = clamp((0.16 + 0.84 * fill) * ring + glow, 0.0, 1.0);
        float dark = 0.28 * (1.0 - smoothstep(0.15, 0.6, r));
        color = vec4(col.rgb * lit, lit + dark * (1.0 - lit)) * a; return;
    }
    if (roundShape > 5.5) {   // (VRmin OS: el vidrio: claro afuera, se apaga hacia adentro; el borde de afuera, suave —soft es dónde está—)
        float k = clamp((uv.y - soft) / (1.0 - soft), 0.0, 1.0);
        a *= smoothstep(0.0, soft, uv.y) * (exp(-k * 4.0) - 0.0183) / 0.9817;   // (filo de luz: cae rápido hacia adentro)
        color = vec4(col.rgb * a, a); return;
    }
    if (roundShape > 3.5) {
        // VRmin OS: la esquina para el tamaño, de una pieza (de abajo hacia el costado, puntas redondas): aspect es el
        // radio y soft el medio grosor
        vec2 q = uv * 2.0 - 1.0;
        float d = (q.x >= 0.0 && q.y <= 0.0) ? abs(length(q) - aspect) : min(length(q - vec2(0.0, -aspect)), length(q - vec2(aspect, 0.0)));
        d -= soft;
        float w = max(fwidth(d), 1e-4);
        a *= 1.0 - smoothstep(-w, w * 0.5, d);
    } else if (roundShape > 2.5) {
        // VRmin OS: una píldora de bordes limpios (como la barrita, el puntito y las esquinas de visionOS)
        vec2 p = (uv * 2.0 - 1.0) * vec2(aspect, 1.0);
        float d = length(vec2(max(abs(p.x) - (aspect - 1.0), 0.0), p.y)) - 1.0;
        float w = max(fwidth(d), 1e-4) + soft;
        a *= 1.0 - smoothstep(-w, w * 0.5, d);
    } else if (roundShape > 1.5) {
        // barrita para mover la ventana (bordes suaves)
        a *= 1.0 - smoothstep(0.55, 1.0, abs(uv.y * 2.0 - 1.0));
        a *= 1.0 - smoothstep(0.93, 1.0, abs(uv.x * 2.0 - 1.0));
    } else if (roundShape > 0.5) {
        float r = length(uv - 0.5) * 2.0;
        if (r > 1.0) discard;
        a *= 1.0 - smoothstep(0.7, 1.0, r);
    } else {
        a *= 1.0 - 0.65 * uv.y;                       // se desvanece hacia la punta
        a *= 1.0 - smoothstep(0.6, 1.0, abs(uv.x * 2.0 - 1.0));
    }
    color = vec4(col.rgb * a, a);
})";
    app.lineProg = glCreateProgram();
    glAttachShader(app.lineProg, compileShader(GL_VERTEX_SHADER, lvs));
    glAttachShader(app.lineProg, compileShader(GL_FRAGMENT_SHADER, lfs));
    glLinkProgram(app.lineProg);
    app.uVP = glGetUniformLocation(app.lineProg, "VP");
    app.uCol = glGetUniformLocation(app.lineProg, "col");
    app.uRound = glGetUniformLocation(app.lineProg, "roundShape");
    app.uAspect = glGetUniformLocation(app.lineProg, "aspect");
    app.uSoft = glGetUniformLocation(app.lineProg, "soft");
    glGenVertexArrays(1, &app.lineVao);
    glGenBuffers(1, &app.lineVbo);
    glBindVertexArray(app.lineVao);
    glBindBuffer(GL_ARRAY_BUFFER, app.lineVbo);
    glBufferData(GL_ARRAY_BUFFER, 20 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(3 * sizeof(float)));
    glBindVertexArray(0);
}

/// Crea (o vuelve a crear) un swapchain con su framebuffer por imagen.
/// La profundidad solo sirve mientras se dibuja: que la placa no la guarde en la memoria al terminar
static void dropDepth() { const GLenum d = GL_DEPTH_ATTACHMENT; glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &d); }
static bool createSwapchain(App &app, Swapchain &s, int w, int h, int mips, bool fixed = false) {
    if (s.handle != XR_NULL_HANDLE) {
        if (!s.fbos.empty()) glDeleteFramebuffers((GLsizei)s.fbos.size(), s.fbos.data());
        xrDestroySwapchain(s.handle);
        s = Swapchain();
    }
    XrSwapchainCreateInfo sw{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sw.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    const bool gameEye=&s==&app.sc[0] || &s==&app.sc[1];
    if(gameEye && app.vrtReadable) sw.usageFlags|=XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
    sw.format = app.scFormat; sw.sampleCount = 1; sw.width = (uint32_t)w; sw.height = (uint32_t)h;
    sw.faceCount = 1; sw.arraySize = 1; sw.mipCount = (uint32_t)mips;
    if (fixed) sw.createFlags = XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT;   // (VRmin OS: una sola imagen, que no cambia)
    // El foveated rendering hay que pedirlo al crear la imagen: sin esto se elegía el nivel pero la placa dibujaba igual
    // todos los píxeles del borde, siempre
    XrSwapchainCreateInfoFoveationFB fov{XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB};
    fov.flags = XR_SWAPCHAIN_CREATE_FOVEATION_SCALED_BIN_BIT_FB;
    if (gameEye && app.hasFoveation && app.fovImages) sw.next = &fov;
    if (XR_FAILED(xrCreateSwapchain(app.session, &sw, &s.handle))) {
        if(sw.next) {
            app.fovImages=false;
            return createSwapchain(app,s,w,h,mips,fixed);
        }
        if(gameEye && app.vrtReadable){
            app.vrtReadable=false;
            return createSwapchain(app,s,w,h,mips,fixed);
        }
        if (mips == 1) { LOGE("No se pudo crear un swapchain %dx%d", w, h); s.handle = XR_NULL_HANDLE; return false; }
        return createSwapchain(app, s, w, h, 1, fixed);          // sin mipmaps
    }
    s.w = w; s.h = h; s.mips = mips;
    uint32_t ic = 0;
    xrEnumerateSwapchainImages(s.handle, 0, &ic, nullptr);
    s.images.assign(ic, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    xrEnumerateSwapchainImages(s.handle, ic, &ic, (XrSwapchainImageBaseHeader *)s.images.data());
    s.fbos.resize(ic);
    glGenFramebuffers((GLsizei)ic, s.fbos.data());
    for (uint32_t i = 0; i < ic; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, s.fbos[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.images[i].image, 0);
        if (mips > 1) {
            glBindTexture(GL_TEXTURE_2D, s.images[i].image);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

static int mipLevels(int w, int h) { int m = 1; while ((w | h) >> m) m++; return std::min(m, 6); }

static bool hasExt(const std::vector<XrExtensionProperties> &exts, const char *name) {
    for (auto &e : exts) if (strcmp(e.extensionName, name) == 0) return true;
    return false;
}

static XrPath path(App &app, const char *s) { XrPath p = XR_NULL_PATH; xrStringToPath(app.instance, s, &p); return p; }

static XrAction makeAction(App &app, const char *name, XrActionType type) {
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    strncpy(ci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
    strncpy(ci.localizedActionName, name, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    ci.actionType = type;
    ci.countSubactionPaths = 2;
    ci.subactionPaths = app.hand;
    XrAction a = XR_NULL_HANDLE;
    XRCHK(xrCreateAction(app.actionSet, &ci, &a));
    return a;
}

static void realHandsInit(App &app);   // (más abajo: manos reales)

// (las extensiones de OpenXR que tiene este visor: van una vez al registro de la Mac, para saber qué se puede usar)
static std::mutex g_xrExtsLock;
static std::string g_xrExts;
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeXrExtensions(JNIEnv *env, jclass) {
    std::lock_guard<std::mutex> lk(g_xrExtsLock);
    return env->NewStringUTF(g_xrExts.c_str());
}

// ---------------------------------------------------------------------------
// VRmin OS: tu teclado real, encontrado por el visor (rastreo de objetos de Meta, Quest 3 y 3S con el sistema v72 o
// más nuevo). El visor lo busca con sus propias cámaras —no gasta las de VRmin ni el passthrough— y lo sigue si lo
// movés. Teclados sueltos y de notebook. Hay que activarlo en Configuración → Dispositivos → Teclado.
// (los tipos de XR_META_dynamic_object_tracker y XR_META_dynamic_object_keyboard, escritos acá: no vienen en los
//  encabezados de Khronos)
// ---------------------------------------------------------------------------
XR_DEFINE_HANDLE(XrDynamicObjectTrackerMETA)
typedef int32_t XrDynamicObjectClassMETA;
struct XrDynTrackerCreateInfo { XrStructureType type; const void *next; };
struct XrDynClassesSetInfo { XrStructureType type; const void *next; uint32_t classCount; const XrDynamicObjectClassMETA *classes; };
struct XrDynObjectData { XrStructureType type; void *next; XrDynamicObjectClassMETA classType; };
struct XrDynEventResult { XrStructureType type; const void *next; XrDynamicObjectTrackerMETA handle; XrResult result; };
struct XrDynSystemProps { XrStructureType type; void *next; XrBool32 supported; };
static const XrStructureType XR_TYPE_DYN_TRACKER_CREATE_INFO = (XrStructureType)1000288001;
static const XrStructureType XR_TYPE_DYN_CLASSES_SET_INFO = (XrStructureType)1000288002;
static const XrStructureType XR_TYPE_DYN_OBJECT_DATA = (XrStructureType)1000288003;
static const XrStructureType XR_TYPE_DYN_EVENT_CREATE = (XrStructureType)1000288004;
static const XrStructureType XR_TYPE_DYN_EVENT_CLASSES = (XrStructureType)1000288005;
static const XrStructureType XR_TYPE_DYN_SYSTEM_PROPS = (XrStructureType)1000288006;
static const XrSpaceComponentTypeFB XR_COMPONENT_DYN_OBJECT_DATA = (XrSpaceComponentTypeFB)1000288007;
static const XrDynamicObjectClassMETA XR_DYN_CLASS_KEYBOARD = 1000587000;
static const XrStructureType XR_TYPE_DYN_KEYBOARD_SYSTEM_PROPS = (XrStructureType)1000587001;

struct KbTrack {
    bool ext = false, ok = false;   // (las extensiones están · el visor lo tiene)
    int state = 0;                  // 0 sin armar · 1 armándose · 2 eligiendo teclados · 3 buscando y siguiendo · -1 esperando para probar otra vez
    XrDynamicObjectTrackerMETA tr = XR_NULL_HANDLE;
    XrAsyncRequestIdFB query = 0;
    XrSpace space = XR_NULL_HANDLE;
    XrRect3DfFB box{}; bool boxOk = false;
    double retryAt = 0, nextQuery = 0, seenAt = 0, boxAt = 0;
    bool found = false;             // (para el registro: ya lo encontró alguna vez)
    float pos[3] = {0, 0, 0}, yaw = 0, w = 0.4f, d = 0.14f;
    XrResult (*destroyTracker)(XrDynamicObjectTrackerMETA) = nullptr;
    XrResult (*create)(XrSession, const XrDynTrackerCreateInfo *, XrDynamicObjectTrackerMETA *) = nullptr;
    XrResult (*setClasses)(XrDynamicObjectTrackerMETA, const XrDynClassesSetInfo *) = nullptr;
    XrResult (*objData)(XrSpace, XrDynObjectData *) = nullptr;
    PFN_xrQuerySpacesFB querySpaces = nullptr;
    PFN_xrRetrieveSpaceQueryResultsFB retrieve = nullptr;
    PFN_xrSetSpaceComponentStatusFB setStatus = nullptr;
    PFN_xrGetSpaceComponentStatusFB getStatus = nullptr;
    PFN_xrGetSpaceBoundingBox3DFB getBox = nullptr;
};
static KbTrack g_kbt;
static bool roomPinExt=false;

static void kbTrackInit(App &app) {
    XrDynSystemProps kp{XR_TYPE_DYN_KEYBOARD_SYSTEM_PROPS, nullptr, XR_FALSE};
    XrDynSystemProps tp{XR_TYPE_DYN_SYSTEM_PROPS, &kp, XR_FALSE};
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    sp.next = &tp;
    const bool got = XR_SUCCEEDED(xrGetSystemProperties(app.instance, app.system, &sp));
    auto fn = [&](const char *n, void *dst) { xrGetInstanceProcAddr(app.instance, n, (PFN_xrVoidFunction *)dst); return *(void **)dst != nullptr; };
    fn("xrDestroyDynamicObjectTrackerMETA", &g_kbt.destroyTracker);
    bool f = fn("xrCreateDynamicObjectTrackerMETA", &g_kbt.create) & fn("xrSetDynamicObjectTrackedClassesMETA", &g_kbt.setClasses)
           & fn("xrGetSpaceDynamicObjectDataMETA", &g_kbt.objData) & fn("xrQuerySpacesFB", &g_kbt.querySpaces)
           & fn("xrRetrieveSpaceQueryResultsFB", &g_kbt.retrieve) & fn("xrSetSpaceComponentStatusFB", &g_kbt.setStatus)
           & fn("xrGetSpaceComponentStatusFB", &g_kbt.getStatus) & fn("xrGetSpaceBoundingBox3DFB", &g_kbt.getBox);
    g_kbt.ok = got && tp.supported && kp.supported && f;
    LOGI("Rastreo de teclados de Meta: %s (sistema %d, teclados %d, funciones %d)", g_kbt.ok ? "sí" : "no", (int)tp.supported, (int)kp.supported, (int)f);
}

/// Los avisos del visor: el rastreo quedó armado, ya busca teclados, y lo que encontró
static bool kbTrackEvent(App &app, const XrEventDataBuffer &ev) {
    if (!g_kbt.ok) return false;
    if (ev.type == XR_TYPE_DYN_EVENT_CREATE || ev.type == XR_TYPE_DYN_EVENT_CLASSES) {
        const auto *r = (const XrDynEventResult *)&ev;
        if (r->handle != g_kbt.tr) return true;
        if (XR_FAILED(r->result)) {
            // (XR_ERROR_INITIALIZATION_FAILED: está apagado en Configuración; se prueba de nuevo en un rato)
            static XrResult lastErr = XR_SUCCESS;
            if (r->result != lastErr) { lastErr = r->result; sendLog("[teclado] El visor no busca teclados (%d): Configuración → Dispositivos → Teclado → rastreo (se sigue probando cada 20 s)", (int)r->result); }
            g_kbt.tr = XR_NULL_HANDLE; g_kbt.state = -1; g_kbt.retryAt = nowMs() + 20000;
            return true;
        }
        if (ev.type == XR_TYPE_DYN_EVENT_CREATE) {
            const XrDynamicObjectClassMETA cls = XR_DYN_CLASS_KEYBOARD;
            XrDynClassesSetInfo si{XR_TYPE_DYN_CLASSES_SET_INFO, nullptr, 1, &cls};
            XrResult e = g_kbt.setClasses(g_kbt.tr, &si);
            if (XR_FAILED(e)) { sendLog("[teclado] No se pudo pedir que busque teclados (%d)", (int)e); g_kbt.state = -1; g_kbt.retryAt = nowMs() + 20000; }
            else g_kbt.state = 2;
        } else { g_kbt.state = 3; sendLog("[teclado] El visor ya busca tu teclado"); }
        return true;
    }
    if (ev.type == XR_TYPE_EVENT_DATA_SPACE_QUERY_RESULTS_AVAILABLE_FB) {
        const auto *qa = (const XrEventDataSpaceQueryResultsAvailableFB *)&ev;
        if (qa->requestId != g_kbt.query) return false;
        XrSpaceQueryResultsFB qr{XR_TYPE_SPACE_QUERY_RESULTS_FB};
        if (XR_FAILED(g_kbt.retrieve(app.session, qa->requestId, &qr))) return true;
        std::vector<XrSpaceQueryResultFB> res(qr.resultCountOutput);
        qr.resultCapacityInput = (uint32_t)res.size(); qr.results = res.data();
        if (res.empty() || XR_FAILED(g_kbt.retrieve(app.session, qa->requestId, &qr))) return true;
        for (const XrSpaceQueryResultFB &q : res) {
            XrDynObjectData d{XR_TYPE_DYN_OBJECT_DATA, nullptr, 0};
            const bool kb = XR_SUCCEEDED(g_kbt.objData(q.space, &d)) && d.classType == XR_DYN_CLASS_KEYBOARD;
            if (!kb || (g_kbt.space != XR_NULL_HANDLE && g_kbt.seenAt > 0 && nowMs() - g_kbt.seenAt < 2000)) {
                if (q.space != g_kbt.space) xrDestroySpace(q.space);
                continue;
            }
            if (g_kbt.space != XR_NULL_HANDLE && g_kbt.space != q.space) xrDestroySpace(g_kbt.space);
            g_kbt.space = q.space; g_kbt.boxOk = false; g_kbt.boxAt = 0;
            // (que el visor diga dónde está: hay que pedirlo)
            XrSpaceComponentStatusFB st{XR_TYPE_SPACE_COMPONENT_STATUS_FB};
            if (XR_SUCCEEDED(g_kbt.getStatus(q.space, XR_SPACE_COMPONENT_TYPE_LOCATABLE_FB, &st)) && !st.enabled && !st.changePending) {
                XrSpaceComponentStatusSetInfoFB si{XR_TYPE_SPACE_COMPONENT_STATUS_SET_INFO_FB};
                si.componentType = XR_SPACE_COMPONENT_TYPE_LOCATABLE_FB; si.enabled = XR_TRUE; si.timeout = 0;
                XrAsyncRequestIdFB rid; g_kbt.setStatus(q.space, &si, &rid);
            }
        }
        return true;
    }
    if (ev.type == XR_TYPE_EVENT_DATA_SPACE_QUERY_COMPLETE_FB) {
        if (((const XrEventDataSpaceQueryCompleteFB *)&ev)->requestId != g_kbt.query) return false;
        g_kbt.query = 0;
        return true;
    }
    return false;
}

/// Cada cuadro: arma el rastreo, busca el teclado si no lo tiene, y lo ubica. Devuelve si sabe dónde está ahora.
static void pauseKeyboardTracker() {
    // Do not destroy a tracker with an asynchronous request still pending.
    if (g_kbt.state!=3 || g_kbt.query || !g_kbt.destroyTracker) return;
    if (g_kbt.space!=XR_NULL_HANDLE) { xrDestroySpace(g_kbt.space); g_kbt.space=XR_NULL_HANDLE; }
    if(XR_SUCCEEDED(g_kbt.destroyTracker(g_kbt.tr))) {
        g_kbt.tr=XR_NULL_HANDLE; g_kbt.state=0; g_kbt.found=false;
        g_kbt.seenAt=g_kbt.nextQuery=0; g_kbt.boxOk=false;
    }
}
static bool kbTrackUpdate(App &app, XrTime t) {
    if (!g_kbt.ok || app.session == XR_NULL_HANDLE || !app.sessionRunning) return false;
    const double now = nowMs();
    if (g_kbt.state == 0 || (g_kbt.state == -1 && now > g_kbt.retryAt)) {
        XrDynTrackerCreateInfo ci{XR_TYPE_DYN_TRACKER_CREATE_INFO, nullptr};
        XrResult e = g_kbt.create(app.session, &ci, &g_kbt.tr);
        if (XR_FAILED(e)) { sendLog("[teclado] No se pudo armar el rastreo de teclados (%d)", (int)e); g_kbt.state = -1; g_kbt.retryAt = now + 20000; }
        else g_kbt.state = 1;
        return false;
    }
    if (g_kbt.state != 3) return false;
    // (sin teclado, o perdido hace un rato: se busca otra vez, una por segundo)
    if ((g_kbt.space == XR_NULL_HANDLE || now - g_kbt.seenAt > 2000) && g_kbt.query == 0 && now > g_kbt.nextQuery) {
        g_kbt.nextQuery = now + 1000;
        XrSpaceStorageLocationFilterInfoFB loc{XR_TYPE_SPACE_STORAGE_LOCATION_FILTER_INFO_FB, nullptr, XR_SPACE_STORAGE_LOCATION_LOCAL_FB};
        XrSpaceComponentFilterInfoFB comp{XR_TYPE_SPACE_COMPONENT_FILTER_INFO_FB, &loc, XR_COMPONENT_DYN_OBJECT_DATA};
        XrSpaceQueryInfoFB qi{XR_TYPE_SPACE_QUERY_INFO_FB, nullptr, XR_SPACE_QUERY_ACTION_LOAD_FB, 16, XR_NO_DURATION,
                              (XrSpaceFilterInfoBaseHeaderFB *)&comp, nullptr};
        if (XR_FAILED(g_kbt.querySpaces(app.session, (XrSpaceQueryInfoBaseHeaderFB *)&qi, &g_kbt.query))) g_kbt.query = 0;
    }
    if (g_kbt.space == XR_NULL_HANDLE) return false;
    XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
    const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (XR_FAILED(xrLocateSpace(g_kbt.space, app.space, t, &l)) || (l.locationFlags & need) != need) return false;
    if (now - g_kbt.boxAt > 1000) {   // (su tamaño, cada segundo)
        g_kbt.boxAt = now;
        XrRect3DfFB b;
        if (XR_SUCCEEDED(g_kbt.getBox(app.session, g_kbt.space, &b)) && b.extent.width > 0.05f) { g_kbt.box = b; g_kbt.boxOk = true; }
    }
    if (!g_kbt.boxOk) return false;
    g_kbt.seenAt = now;
    // el centro de la caja, en la sala; la cara de arriba (las teclas); el lado más largo, el ancho
    float m[9]; quatToMat(l.pose.orientation, m);
    const XrRect3DfFB &b = g_kbt.box;
    const float ext[3] = {b.extent.width, b.extent.height, b.extent.depth};
    const float cl[3] = {b.offset.x + ext[0] / 2, b.offset.y + ext[1] / 2, b.offset.z + ext[2] / 2};
    float c[3];
    for (int k = 0; k < 3; k++) c[k] = (&l.pose.position.x)[k] + m[k] * cl[0] + m[3 + k] * cl[1] + m[6 + k] * cl[2];
    int up = 0;
    for (int a = 1; a < 3; a++) if (fabsf(m[3 * a + 1]) > fabsf(m[3 * up + 1])) up = a;
    c[1] += fabsf(m[3 * up + 1]) * ext[up] / 2;
    const int o1 = (up + 1) % 3, o2 = (up + 2) % 3, wa = ext[o1] >= ext[o2] ? o1 : o2;
    float r[2] = {m[3 * wa], m[3 * wa + 2]};
    const float hr[2] = {-app.headFwd[2], app.headFwd[0]};   // (tu derecha)
    if (r[0] * hr[0] + r[1] * hr[1] < 0) { r[0] = -r[0]; r[1] = -r[1]; }
    for (int k = 0; k < 3; k++) g_kbt.pos[k] = c[k];
    g_kbt.yaw = atan2f(-r[1], r[0]);
    g_kbt.w = ext[wa] + 0.06f;
    g_kbt.d = ext[wa == o1 ? o2 : o1] / 2 + 0.03f;
    if (!g_kbt.found) {
        g_kbt.found = true;
        sendLog("[teclado] El visor encontró tu teclado: %.0f × %.0f cm, a %.0f cm de tus ojos", ext[wa] * 100, ext[wa == o1 ? o2 : o1] * 100,
                sqrtf((c[0] - app.headPos[0]) * (c[0] - app.headPos[0]) + (c[1] - app.headPos[1]) * (c[1] - app.headPos[1]) + (c[2] - app.headPos[2]) * (c[2] - app.headPos[2])) * 100);
    }
    return true;
}

static bool initXR(App &app) {
    PFN_xrInitializeLoaderKHR initLoader = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *)&initLoader);
    if (initLoader) {
        XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        li.applicationVM = app.android->activity->vm;
        li.applicationContext = app.android->activity->clazz;
        initLoader((XrLoaderInitInfoBaseHeaderKHR *)&li);
    }
    uint32_t n = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
    std::vector<XrExtensionProperties> exts(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, exts.data());
    { std::lock_guard<std::mutex> lk(g_xrExtsLock); g_xrExts.clear(); for (auto &e : exts) { if (!g_xrExts.empty()) g_xrExts += " "; g_xrExts += e.extensionName; } }

    std::vector<const char *> enable = { XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME };
    if (hasExt(exts, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) { enable.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME); app.hasRefresh = true; }
    if (hasExt(exts, "XR_BD_controller_interaction")) enable.push_back("XR_BD_controller_interaction");
    const bool hasPerf = hasExt(exts, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    if (hasPerf) enable.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    // Supermuestreo del compositor para las capas con texto (lista y escritorio)
    if (hasExt(exts, XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME)) { enable.push_back(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME); app.hasLayerSettings = true;
        if (hasExt(exts, XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME)) { enable.push_back(XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME); app.hasAutoFilter = true; }
    }
    // (cuánto trabajan el procesador, la placa y el compositor del visor: para el registro de la batería)
    if (hasExt(exts, XR_KHR_VISIBILITY_MASK_EXTENSION_NAME)) { enable.push_back(XR_KHR_VISIBILITY_MASK_EXTENSION_NAME); app.hasMask = true; }
    if (hasExt(exts, XR_META_PERFORMANCE_METRICS_EXTENSION_NAME)) { enable.push_back(XR_META_PERFORMANCE_METRICS_EXTENSION_NAME); app.hasMetrics = true; }
    // Ver tu cuarto real durante la transición de entrada y salida
    if (hasExt(exts, XR_FB_PASSTHROUGH_EXTENSION_NAME)) { enable.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME); app.hasPassthrough = true; }
    // Manos reales: seguimiento de manos de Meta, su malla, su rayo, y passthrough proyectado sobre una malla
    if (hasExt(exts, XR_FB_TRIANGLE_MESH_EXTENSION_NAME)) { enable.push_back(XR_FB_TRIANGLE_MESH_EXTENSION_NAME); app.hasTriMesh = true; }
    if (hasExt(exts, XR_EXT_HAND_TRACKING_EXTENSION_NAME)) { enable.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME); app.hasHandTracking = true; }
    if (app.hasHandTracking && hasExt(exts, XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME)) { enable.push_back(XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME); app.hasHandMesh = true; }
    if (app.hasHandTracking && hasExt(exts, XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME)) { enable.push_back(XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME); app.hasHandAim = true; }
    // Forma de los controles (modelo de Meta), reloj de las cámaras y ver las manos también con los controles en la mano
    if (hasExt(exts, XR_FB_SPACE_WARP_EXTENSION_NAME)) { enable.push_back(XR_FB_SPACE_WARP_EXTENSION_NAME); app.hasSpaceWarp = true; }
    if (hasExt(exts, XR_FB_RENDER_MODEL_EXTENSION_NAME)) { enable.push_back(XR_FB_RENDER_MODEL_EXTENSION_NAME); app.hasRenderModel = true; }
    if (hasExt(exts, "XR_KHR_convert_timespec_time")) { enable.push_back("XR_KHR_convert_timespec_time"); app.hasTimespec = true; }
    if (app.hasHandTracking && hasExt(exts, "XR_META_simultaneous_hands_and_controllers")) { enable.push_back("XR_META_simultaneous_hands_and_controllers"); app.hasSimul = true; }
    if (app.hasHandTracking && hasExt(exts, "XR_META_hand_tracking_frequency_hint")) { enable.push_back("XR_META_hand_tracking_frequency_hint"); app.hasHandHz = true; }
    // Ventanas curvas
    if(hasExt(exts,XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME)) {
        enable.push_back(XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME);
        app.hasDeskFlip=true;
    }
    if(hasExt(exts,XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME)) {
        enable.push_back(XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME);
        app.directSupported=true;
    }
    if (hasExt(exts, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME)) { enable.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME); app.hasCylinder = true; }
    // Foveated rendering de la sala
    if (hasExt(exts, XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME) && hasExt(exts, XR_FB_FOVEATION_EXTENSION_NAME) && hasExt(exts, XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME)) {
        enable.push_back(XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME); enable.push_back(XR_FB_FOVEATION_EXTENSION_NAME);
        enable.push_back(XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME); app.hasFoveation = true;
        if (hasExt(exts, XR_META_FOVEATION_EYE_TRACKED_EXTENSION_NAME)) { enable.push_back(XR_META_FOVEATION_EYE_TRACKED_EXTENSION_NAME); app.hasEyeFovExt = true; }
    }
    // Quest Pro: los ojos (mirar y pellizcar)
    if (hasExt(exts, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME)) { enable.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME); app.hasEyeGazeExt = true; }
    // La batería de los controles
    if (hasExt(exts, "XR_EXT_interaction_profile_battery_state_display")) { enable.push_back("XR_EXT_interaction_profile_battery_state_display"); app.hasBatteryExt = true; }
    // Transparencia por capa (aparecer y desaparecer suave)
    if (hasExt(exts, XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME)) { enable.push_back(XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME); app.hasBlend = true; }
    if (hasExt(exts, XR_FB_COMPOSITION_LAYER_SECURE_CONTENT_EXTENSION_NAME)) { enable.push_back(XR_FB_COMPOSITION_LAYER_SECURE_CONTENT_EXTENSION_NAME); app.hasSecure = true; }
    if (hasExt(exts, XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME)) { enable.push_back(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME); app.hasColorScale = true; }
    // VRmin OS: tu teclado real, encontrado por el visor (rastreo de objetos de Meta: Quest 3 y 3S)
    if (hasExt(exts, "XR_META_dynamic_object_tracker") && hasExt(exts, "XR_META_dynamic_object_keyboard") && hasExt(exts, XR_FB_SPATIAL_ENTITY_EXTENSION_NAME)
        && hasExt(exts, XR_FB_SPATIAL_ENTITY_QUERY_EXTENSION_NAME) && hasExt(exts, XR_FB_SCENE_EXTENSION_NAME)) {
        for (const char *e : {XR_FB_SPATIAL_ENTITY_EXTENSION_NAME, XR_FB_SPATIAL_ENTITY_QUERY_EXTENSION_NAME, XR_FB_SCENE_EXTENSION_NAME,
                              "XR_META_dynamic_object_tracker", "XR_META_dynamic_object_keyboard"}) enable.push_back(e);
        g_kbt.ext = true;
    }

    roomPinExt=hasExt(exts,XR_FB_SPATIAL_ENTITY_EXTENSION_NAME) &&
        hasExt(exts,XR_FB_SPATIAL_ENTITY_QUERY_EXTENSION_NAME) &&
        hasExt(exts,XR_FB_SPATIAL_ENTITY_STORAGE_EXTENSION_NAME);
    if(roomPinExt){
        if(!g_kbt.ext){
            enable.push_back(XR_FB_SPATIAL_ENTITY_EXTENSION_NAME);
            enable.push_back(XR_FB_SPATIAL_ENTITY_QUERY_EXTENSION_NAME);
        }
        enable.push_back(XR_FB_SPATIAL_ENTITY_STORAGE_EXTENSION_NAME);
    }
    XrInstanceCreateInfoAndroidKHR ai{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    ai.applicationVM = app.android->activity->vm;
    ai.applicationActivity = app.android->activity->clazz;
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &ai;
    strcpy(ci.applicationInfo.applicationName, "QuestVRBridge");
    ci.applicationInfo.applicationVersion = 1;
    strcpy(ci.applicationInfo.engineName, "QuestVRBridge");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 34);
    ci.enabledExtensionCount = (uint32_t)enable.size();
    ci.enabledExtensionNames = enable.data();
    if (XR_FAILED(xrCreateInstance(&ci, &app.instance))) { LOGE("No se pudo crear la instancia OpenXR"); return false; }

    XrSystemGetInfo sg{XR_TYPE_SYSTEM_GET_INFO};
    sg.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (XR_FAILED(xrGetSystem(app.instance, &sg, &app.system))) { LOGE("No hay visor"); return false; }
    XrSystemProperties limits{XR_TYPE_SYSTEM_PROPERTIES};
    if(XR_SUCCEEDED(xrGetSystemProperties(app.instance,app.system,&limits)) && limits.graphicsProperties.maxLayerCount>=4)
        app.layerLimit=std::min(24u,limits.graphicsProperties.maxLayerCount);
    {   // (de EugeneVM, #42) Pico mezcla él solo con el cuarto real; Quest necesita la capa de XR_FB_passthrough
        uint32_t bmN = 0;
        xrEnumerateEnvironmentBlendModes(app.instance, app.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &bmN, nullptr);
        std::vector<XrEnvironmentBlendMode> bm(bmN);
        if (XR_SUCCEEDED(xrEnumerateEnvironmentBlendModes(app.instance, app.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, bmN, &bmN, bm.data())))
            for (auto m : bm) if (m == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) app.hasAlphaBlend = true;
        // (en el Quest el passthrough va con la capa de Meta, que además deja pausarlo. Se decide por el runtime
        //  y no por la extensión: el Pico 4 también ofrece XR_FB_passthrough, pero ahí va su alpha blend — #47)
        XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
        xrGetInstanceProperties(app.instance, &ip);
        bool meta = strstr(ip.runtimeName, "Oculus") || strstr(ip.runtimeName, "Meta");
        if (meta) app.hasAlphaBlend = false;
        else if (app.hasAlphaBlend) app.hasPassthrough = true;
        g_picoMode = app.hasAlphaBlend;   // (la parte Java muestra los ajustes de realidad mixta solo así)
        LOGI("Passthrough: %s (runtime %s)", app.hasAlphaBlend ? "el visor mezcla con el cuarto (alpha blend)" : "capa de Meta", ip.runtimeName);
    }

    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReq = nullptr;
    if(app.directSupported) xrGetInstanceProcAddr(app.instance,"xrCreateSwapchainAndroidSurfaceKHR",
        reinterpret_cast<PFN_xrVoidFunction*>(&app.makeDesk));
    xrGetInstanceProcAddr(app.instance, "xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction *)&getReq);
    XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (getReq) getReq(app.instance, app.system, &req);

    if (hasPerf) xrGetInstanceProcAddr(app.instance, "xrPerfSettingsSetPerformanceLevelEXT", (PFN_xrVoidFunction *)&app.xrPerfSettingsSetPerformanceLevelEXT);
    if (app.hasRefresh) {
        xrGetInstanceProcAddr(app.instance, "xrRequestDisplayRefreshRateFB", (PFN_xrVoidFunction *)&app.xrRequestDisplayRefreshRateFB);
        xrGetInstanceProcAddr(app.instance, "xrEnumerateDisplayRefreshRatesFB", (PFN_xrVoidFunction *)&app.xrEnumerateDisplayRefreshRatesFB);
    }

    XrGraphicsBindingOpenGLESAndroidKHR gb{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    gb.display = app.display;
    gb.config = app.config;
    gb.context = app.context;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb;
    sci.systemId = app.system;
    if (XR_FAILED(xrCreateSession(app.instance, &sci, &app.session))) { LOGE("No se pudo crear la sesión"); return false; }
    if (app.hasPassthrough && !app.hasAlphaBlend) {
        PFN_xrCreatePassthroughFB cpt = nullptr;
        PFN_xrCreatePassthroughLayerFB cpl = nullptr;
        xrGetInstanceProcAddr(app.instance, "xrCreatePassthroughFB", (PFN_xrVoidFunction *)&cpt);
        xrGetInstanceProcAddr(app.instance, "xrCreatePassthroughLayerFB", (PFN_xrVoidFunction *)&cpl);
        xrGetInstanceProcAddr(app.instance, "xrPassthroughStartFB", (PFN_xrVoidFunction *)&app.ptStart);
        xrGetInstanceProcAddr(app.instance, "xrPassthroughPauseFB", (PFN_xrVoidFunction *)&app.ptPause);
        XrPassthroughCreateInfoFB pci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        pci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        if (!cpt || XR_FAILED(cpt(app.session, &pci, &app.pt))) app.hasPassthrough = false;
        else {
            XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
            lci.passthrough = app.pt;
            lci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
            lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
            if (!cpl || XR_FAILED(cpl(app.session, &lci, &app.ptLayer))) app.hasPassthrough = false;
            else app.ptRunning = true;
        }
        LOGI("Passthrough para la transición: %s", app.hasPassthrough ? "sí" : "no");
    }

    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    rs.poseInReferenceSpace.orientation.w = 1;
    if (XR_FAILED(xrCreateReferenceSpace(app.session, &rs, &app.space))) {
        rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        XRCHK(xrCreateReferenceSpace(app.session, &rs, &app.space));
    }
    app.stageSpace = rs.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE;
    app.spaceType = rs.referenceSpaceType;
    {
        XrReferenceSpaceCreateInfo vs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        vs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        vs.poseInReferenceSpace.orientation.w = 1;
        if (XR_FAILED(xrCreateReferenceSpace(app.session, &vs, &app.viewSpace))) app.viewSpace = XR_NULL_HANDLE;
    }
    // Manos reales: después de crear el espacio de la sala (las formas se ubican respecto de él)
    realHandsInit(app);

    // Swapchains (uno por ojo)
    uint32_t vc = 0;
    xrEnumerateViewConfigurationViews(app.instance, app.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &vc, nullptr);
    std::vector<XrViewConfigurationView> views(vc, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xrEnumerateViewConfigurationViews(app.instance, app.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, vc, &vc, views.data());
    uint32_t fc = 0;
    xrEnumerateSwapchainFormats(app.session, 0, &fc, nullptr);
    std::vector<int64_t> fmts(fc);
    xrEnumerateSwapchainFormats(app.session, fc, &fc, fmts.data());
    app.scFormat = GL_RGBA8;
    for (int64_t f : fmts) if (f == GL_SRGB8_ALPHA8) { app.scFormat = f; app.srgb = true; break; }
    for (int e = 0; e < 2 && e < (int)vc; e++) {
        int w = (int)views[e].recommendedImageRectWidth, h = (int)views[e].recommendedImageRectHeight;
        createSwapchain(app, app.sc[e], w, h, 1);
        // rayos de los controles en la sala, y las barritas y puntitos de las ventanas: con un 30 % más de resolución
        // (son finitos: a la del ojo se veían algo borrosos)
        createSwapchain(app, app.overlay[e], std::min(w * 13 / 10, (int)views[e].maxImageRectWidth),
                        std::min(h * 13 / 10, (int)views[e].maxImageRectHeight), 1);
    }
    LOGI("Swapchains %dx%d por ojo (%s)", app.sc[0].w, app.sc[0].h, app.srgb ? "sRGB" : "RGBA8");
    if (app.hasFoveation) {
        xrGetInstanceProcAddr(app.instance, "xrCreateFoveationProfileFB", (PFN_xrVoidFunction *)&app.xrCreateFoveationProfileFB);
        xrGetInstanceProcAddr(app.instance, "xrDestroyFoveationProfileFB", (PFN_xrVoidFunction *)&app.xrDestroyFoveationProfileFB);
        xrGetInstanceProcAddr(app.instance, "xrUpdateSwapchainFB", (PFN_xrVoidFunction *)&app.xrUpdateSwapchainFB);
        if (app.xrCreateFoveationProfileFB && app.xrUpdateSwapchainFB) {
            for (int k = 0; k < 4; k++) {
                XrFoveationLevelProfileCreateInfoFB lv{XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB};
                // (bajo: en medio todavía se veía el borde de la zona de menos detalle, como una sombra recta)
                lv.level = k==3 ? XR_FOVEATION_LEVEL_HIGH_FB : k==2 ? XR_FOVEATION_LEVEL_MEDIUM_FB : k == 0 ? XR_FOVEATION_LEVEL_LOW_FB : XR_FOVEATION_LEVEL_NONE_FB;
                lv.verticalOffset = 0;
                lv.dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB;
                XrFoveationProfileCreateInfoFB pc{XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB};
                pc.next = &lv;
                auto *profile=k==3 ? &app.fovDeep : k==2 ? &app.fovLake : k==0 ? &app.fovRoom : &app.fovNone;
                if(XR_FAILED(app.xrCreateFoveationProfileFB(app.session,&pc,profile))) {
                    *profile=XR_NULL_HANDLE;
                    if(k<2) app.hasFoveation=false;
                }
            }
        } else app.hasFoveation = false;
        if (app.hasFoveation && app.hasEyeFovExt) {
            XrSystemFoveationEyeTrackedPropertiesMETA ep{XR_TYPE_SYSTEM_FOVEATION_EYE_TRACKED_PROPERTIES_META};
            XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
            sp.next = &ep;
            app.eyeFovSupported = XR_SUCCEEDED(xrGetSystemProperties(app.instance, app.system, &sp)) && ep.supportsFoveationEyeTracked;
        }
        LOGI("Foveated rendering de la sala: %s%s", app.hasFoveation ? "sí" : "no disponible", app.eyeFovSupported ? " (puede seguir los ojos)" : "");
    }

    // Controles
    XrActionSetCreateInfo as{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(as.actionSetName, "main");
    strcpy(as.localizedActionSetName, "main");
    XRCHK(xrCreateActionSet(app.instance, &as, &app.actionSet));
    app.hand[0] = path(app, "/user/hand/left");
    app.hand[1] = path(app, "/user/hand/right");
    app.aGrip = makeAction(app, "grip", XR_ACTION_TYPE_POSE_INPUT);
    app.aAim = makeAction(app, "aim", XR_ACTION_TYPE_POSE_INPUT);
    app.aTrigger = makeAction(app, "trigger", XR_ACTION_TYPE_FLOAT_INPUT);
    app.aSqueeze = makeAction(app, "squeeze", XR_ACTION_TYPE_FLOAT_INPUT);
    app.aStick = makeAction(app, "stick", XR_ACTION_TYPE_VECTOR2F_INPUT);
    app.aStickClick = makeAction(app, "stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aStickTouch = makeAction(app, "stick_touch", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aTrigTouch = makeAction(app, "trigger_touch", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aA = makeAction(app, "button_a", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aB = makeAction(app, "button_b", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aATouch = makeAction(app, "touch_a", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aBTouch = makeAction(app, "touch_b", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aMenu = makeAction(app, "menu", XR_ACTION_TYPE_BOOLEAN_INPUT);
    app.aHaptic = makeAction(app, "haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT);

    auto suggestProfile = [&](const char *profile) {
        std::vector<XrActionSuggestedBinding> b;
        auto sug = [&](XrAction act, const char *pth) { b.push_back({act, path(app, pth)}); };
        for (const char *h : {"left", "right"}) {
            std::string base = std::string("/user/hand/") + h;
            sug(app.aGrip, (base + "/input/grip/pose").c_str());
            sug(app.aAim, (base + "/input/aim/pose").c_str());
            sug(app.aHaptic, (base + "/output/haptic").c_str());
            sug(app.aTrigger, (base + "/input/trigger/value").c_str());
            sug(app.aTrigTouch, (base + "/input/trigger/touch").c_str());
            sug(app.aSqueeze, (base + "/input/squeeze/value").c_str());
            sug(app.aStick, (base + "/input/thumbstick").c_str());
            sug(app.aStickClick, (base + "/input/thumbstick/click").c_str());
            sug(app.aStickTouch, (base + "/input/thumbstick/touch").c_str());
        }
        sug(app.aA, "/user/hand/left/input/x/click");
        sug(app.aB, "/user/hand/left/input/y/click");
        sug(app.aATouch, "/user/hand/left/input/x/touch");
        sug(app.aBTouch, "/user/hand/left/input/y/touch");
        sug(app.aMenu, "/user/hand/left/input/menu/click");
        sug(app.aA, "/user/hand/right/input/a/click");
        sug(app.aB, "/user/hand/right/input/b/click");
        sug(app.aATouch, "/user/hand/right/input/a/touch");
        sug(app.aBTouch, "/user/hand/right/input/b/touch");
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = path(app, profile);
        sb.countSuggestedBindings = (uint32_t)b.size();
        sb.suggestedBindings = b.data();
        XrResult r = xrSuggestInteractionProfileBindings(app.instance, &sb);
        if (XR_FAILED(r)) LOGE("Bindings %s: %d", profile, (int)r);
        else LOGI("Bindings %s: OK", profile);
    };

    suggestProfile("/interaction_profiles/oculus/touch_controller");
    suggestProfile("/interaction_profiles/bytedance/pico4_controller");
    suggestProfile("/interaction_profiles/bytedance/pico_neo3_controller");
    if (g_kbt.ext) kbTrackInit(app);
    // Quest Pro: hacia dónde mirás (sin mano: su propia acción, sin «subaction»)
    if (app.hasEyeGazeExt) {
        XrSystemEyeGazeInteractionPropertiesEXT ep{XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
        XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
        sp.next = &ep;
        if (XR_SUCCEEDED(xrGetSystemProperties(app.instance, app.system, &sp)) && ep.supportsEyeGazeInteraction) {
            XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
            strcpy(ci.actionName, "eye_gaze"); strcpy(ci.localizedActionName, "eye gaze");
            ci.actionType = XR_ACTION_TYPE_POSE_INPUT;
            if (XR_SUCCEEDED(xrCreateAction(app.actionSet, &ci, &app.aGaze))) {
                XrActionSuggestedBinding gb{app.aGaze, path(app, "/user/eyes_ext/input/gaze_ext/pose")};
                XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
                sb.interactionProfile = path(app, "/interaction_profiles/ext/eye_gaze_interaction");
                sb.countSuggestedBindings = 1; sb.suggestedBindings = &gb;
                if (XR_FAILED(xrSuggestInteractionProfileBindings(app.instance, &sb))) app.aGaze = XR_NULL_HANDLE;
            }
        }
    }
    // (sin el «control simple» de Khronos: el Quest lo usa para hacer pasar tus manos por controles, y entonces VRmin
    //  creía que tenías controles en la mano —dibujaba controles en vez de tus manos y no andaban los gestos—)
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1;
    at.actionSets = &app.actionSet;
    XRCHK(xrAttachSessionActionSets(app.session, &at));
    for (int h = 0; h < 2; h++) {
        XrActionSpaceCreateInfo sc{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        sc.subactionPath = app.hand[h];
        sc.poseInActionSpace.orientation.w = 1;
        sc.action = app.aGrip; XRCHK(xrCreateActionSpace(app.session, &sc, &app.gripSpace[h]));
        sc.action = app.aAim;  XRCHK(xrCreateActionSpace(app.session, &sc, &app.aimSpace[h]));
    }
    if (app.aGaze) {
        XrActionSpaceCreateInfo sc{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        sc.action = app.aGaze; sc.poseInActionSpace.orientation.w = 1;
        if (XR_FAILED(xrCreateActionSpace(app.session, &sc, &app.gazeSpace))) app.gazeSpace = XR_NULL_HANDLE;
    }
    LOGI("Mirar con los ojos: %s", app.gazeSpace ? "sí (Quest Pro)" : "no (al centro de la vista)");
    return true;
}

// ---------------------------------------------------------------------------
// Manos reales. El seguimiento de manos de Meta da la posición de cada articulación y una malla con la forma de tu
// mano; el control tiene su modelo (también de Meta). Dos maneras de mostrarlos:
//  · Con la cámara (Passthrough Camera API): la imagen de la cámara del Quest se proyecta sobre esa malla y se
//    dibuja en nuestra capa, con el borde difuminado.
//  · De respaldo (sin permiso de cámara): passthrough proyectado de Meta sobre la malla (bordes duros).
// ---------------------------------------------------------------------------
static void rotate(const XrQuaternionf &q, const float v[3], float out[3]);

#include "phone_grip.h"
typedef XrResult (XRAPI_PTR *PFN_convTimespecToXr)(XrInstance, const struct timespec *, XrTime *);
struct SimulResumeInfo { XrStructureType type; const void *next; };
typedef XrResult (XRAPI_PTR *PFN_simulResume)(XrSession, const SimulResumeInfo *);

struct RealHands {
    bool ok = false;                 // hay passthrough proyectado (respaldo)
    bool tracking = false;           // hay seguimiento de manos
    XrPassthroughLayerFB layer = XR_NULL_HANDLE;
    // El borde suave: la misma forma, un poco más grande y más transparente, en dos capas debajo de la entera (de afuera hacia adentro)
    XrPassthroughLayerFB soft[2] = {};
    PFN_xrCreateTriangleMeshFB createMesh = nullptr;
    PFN_xrTriangleMeshBeginVertexBufferUpdateFB beginVB = nullptr;
    PFN_xrTriangleMeshGetVertexBufferFB getVB = nullptr;
    PFN_xrTriangleMeshEndVertexBufferUpdateFB endVB = nullptr;
    PFN_xrTriangleMeshBeginUpdateFB beginUpd = nullptr;
    PFN_xrTriangleMeshGetIndexBufferFB getIB = nullptr;
    PFN_xrTriangleMeshEndUpdateFB endUpd = nullptr;
    PFN_xrCreateGeometryInstanceFB createGeo = nullptr;
    PFN_xrDestroyGeometryInstanceFB dropGeo = nullptr;
    PFN_xrDestroyTriangleMeshFB dropMesh = nullptr;
    PFN_xrGeometryInstanceSetTransformFB setGeo = nullptr;
    PFN_xrCreateHandTrackerEXT createTracker = nullptr;
    PFN_xrLocateHandJointsEXT locate = nullptr;
    PFN_xrGetHandMeshFB getMesh = nullptr;
    PFN_xrEnumerateRenderModelPathsFB enumModels = nullptr;
    PFN_xrGetRenderModelPropertiesFB modelProps = nullptr;
    PFN_xrLoadRenderModelFB loadModel = nullptr;
    PFN_convTimespecToXr toXrTime = nullptr;
    bool hasAim = false;
    bool modelPaths = false;
    struct Hand {
        XrHandTrackerEXT tracker = XR_NULL_HANDLE;
        XrTriangleMeshFB mesh = XR_NULL_HANDLE, softMesh[2] = {};
        XrGeometryInstanceFB geo = XR_NULL_HANDLE, softGeo[2] = {}, cmSoft[2] = {}, phoneSoft[2] = {};    // la mano (y los bordes suaves de la mano, el control y el celular)
        XrGeometryInstanceFB ctl = XR_NULL_HANDLE;    // forma redondeada alrededor del control (si no hay modelo)
        std::vector<XrVector3f> basePos, baseNrm;     // malla de la mano en reposo y sus normales
        std::vector<XrVector4sFB> bi;
        std::vector<XrVector4f> bw;
        std::vector<XrPosef> bind;                    // pose de reposo de cada articulación
        std::vector<uint32_t> idx;
        bool active = false;                          // la mano se está siguiendo
        bool aimValid = false;                        // hay rayo para apuntar con la mano
        XrPosef aim{};
        float pinch = 0;
        bool handShown = false, ctlShown = false;     // (respaldo) formas visibles
        bool edgeOk = false;                          // borde de la palma del lado del meñique (para abrir el menú)
        float edge[3] = {0, 0, 0}, edgeDir[3] = {0, 0, 0};
        float palmN[3] = {0, 1, 0};                   // normal de la palma (el signo no importa)
        bool tipOk = false; float tip[3] = {0, 0, 0}; // punta del índice (para dibujar el portal)
        // Gestos como control (para los juegos): valores de 0 a 1 y botones
        float gTrig = 0, gGrip = 0, gPinchMid = 0, gPinchRing = 0, gPinchLittle = 0;
        bool gStickClick = false, gStickOn = false;
        float gStick[2] = {0, 0};
        float gPalm[3] = {0, 0, 0}, gStickOrigin[3] = {0, 0, 0};
        XrPosef gGripPose{};                          // pose de agarre como la de un control (para los juegos)
        bool gPoint = false, gShot = false;           // «pistola»: índice estirado y los otros tres cerrados · pulgar abajo
        float gPointO[3] = {0, 0, 0}, gPointD[3] = {0, 0, -1};   // punta del índice y hacia dónde apunta
        bool gGripOk = false;
        XrVector3f wrist{}; bool wristOk=false;
        XrPosef palmPose{}; bool palmOk = false;      // la palma (para la calibración con los controles)
        // Gestos configurables (ver g_gm): valor de cada gesto (0 a 1), joystick virtual y el control que resulta
        float gv[9] = {0};
        bool joyOn = false; float joyAnchor[3] = {0, 0, 0};
        struct VCtl { float trig = 0, grip = 0, sx = 0, sy = 0; bool a = false, b = false, click = false, menu = false, joy = false; } v, vo;   // vo: lo que esta mano aprieta en el OTRO control (macros)
        // antebrazo (hasta la mitad): un tubo ovalado que sigue a la muñeca, con el final difuminado
        std::vector<float> armV;
        GLuint avbo = 0, aibo = 0;
        bool armDraw = false;
        float armP[3] = {0, 0, 0}, armD[3] = {0, 0, 1};
        // con la cámara
        std::vector<float> camV;                      // posición y normal de cada vértice, ya en la sala
        bool camDraw = false;
        GLuint vbo = 0, ibo = 0;
        // modelo del control (agrandado 1,5 mm)
        std::vector<float> cmPN;                      // posición y normal
        std::vector<uint32_t> cmIdx;
        bool cmLoaded = false;
        int cmTries = 0;
        XrTriangleMeshFB cmMesh = XR_NULL_HANDLE;
        XrGeometryInstanceFB cmGeo = XR_NULL_HANDLE;
        bool cmShown = false;
        GLuint cvbo = 0, cibo = 0;
        bool ctlCamDraw = false, ctlCamBlob = false;
        XrPosef ctlPose{};
        // El celular en la mano: un rectángulo de su tamaño, con las cámaras del Quest (va pegado a la palma)
        PhoneGrip phone;
        XrGeometryInstanceFB phoneGeo = XR_NULL_HANDLE;
        XrPosef phoneAt{}, phoneIn{};                 // en la sala · respecto de la palma
        float phoneSize = 0; double phoneMs = 0; bool phoneShown = false;
    } h[2];
    // VRmin OS, como en visionOS: con las manos en posición de escribir, se ve tu teclado real (passthrough en un
    // rectángulo debajo de tus manos, donde está el teclado)
    double kbTrackedUntil = 0; float kbScale = 1.f; bool kbShown = false; double kbUntil = 0; bool kbInit = false; float kbFade = 0; double kbFadeAt = 0;
    double kbWaitAt = 0;   // Desde cuándo ambas manos permanecen en posición de escritura.
    float kbPos[3] = {0, 0, 0}, kbYaw = 0, kbW = 0.4f;
    float kbD = 0.14f;   // VRmin OS: la mitad del fondo (hacia adelante); encontrado el teclado, el suyo; si no, 14 cm
    XrTriangleMeshFB blob = XR_NULL_HANDLE;           // forma redondeada (si no hay modelo del control)
    std::vector<float> blobPN;                        // la misma, para dibujarla con la cámara
    std::vector<uint32_t> blobIdx;
    GLuint bvbo = 0, bibo = 0;
    int simul = 0;                                    // manos y controles a la vez: 0 no pedido, 1 sí, <0 error
};
static RealHands g_rh;
// 0 automatic, 1 key events only, 2 keep detected keyboard with desktop, 3 hidden.
static std::atomic<int> kbPolicy{0};
static std::atomic<bool> kbWide{false}, kbManual{false};
static std::atomic<int> kbPlacement{0}; // 0 unset, 1 armed, 2 held, 3 placed
static std::atomic<int> kbProgress{0};
static std::atomic<bool> kbRearm{false};
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VrActivity_nativePlaceKeyboard(JNIEnv *,jclass,jboolean arm) {
    if(arm) kbRearm=true;
    int state=kbPlacement.load();
    if(!g_deskVisible && state!=3) return 0;
    return state==2 ? 100+kbProgress.load() : state;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeKeyboardView(JNIEnv *,jclass,jint mode,jboolean wide,jboolean manual) {
    if(kbManual.exchange(manual)!=bool(manual)) kbRearm=true;
    kbPolicy=(mode>=0 && mode<=3)?mode:0;
    kbWide=wide;
}
static bool g_kbWant = false;   // VRmin OS: estás escribiendo: hace falta el passthrough para ver tu teclado
// VRmin OS: tus manos (y el teclado) con el passthrough de Meta en vez de las cámaras de VRmin: sin límite, todo el campo
static bool g_handsMeta = false;
static bool g_handsWanted = false;   // (tus manos, sin contar el teclado)
static bool g_camWanted = false;   // (tus manos se deberían ver ahora)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeTyping(JNIEnv *, jclass) { g_typingUntil = nowMs() + 2500; }
/// El control virtual de una mano: sus gestos + lo que las macros de la otra mano aprietan en este control
static RealHands::Hand::VCtl vctl(int h) {
    RealHands::Hand::VCtl v = g_rh.h[h].active ? g_rh.h[h].v : RealHands::Hand::VCtl{};
    const RealHands::Hand &o = g_rh.h[1 - h];
    if (o.active) {
        const RealHands::Hand::VCtl &x = o.vo;
        v.trig = std::max(v.trig, x.trig); v.grip = std::max(v.grip, x.grip);
        v.a |= x.a; v.b |= x.b; v.click |= x.click; v.menu |= x.menu;
    }
    return v;
}
#include "hand_source.h"
static HandSource handSource[2];
static float getFloat(App &app, XrAction a, int h);
static bool getBool(App &app, XrAction a, int h);
static bool g_ctlHere[2] = {false, false};   // (cada control: el visor sabe dónde está)
static XrVector3f g_ctlAt[2]{};
static bool g_ctlInUse = false;               // hay un control en uso (entonces no se usan las manos)
static bool freeHand(int side) {
    return !g_ctlInUse || (g_mixedHands && g_simulState == 1 && !g_ctlHere[side]);
}
static std::atomic<bool> g_handsOff{false};   // seguimiento de manos apagado del todo (solo controles)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandTracking(JNIEnv *, jclass, jboolean on) { g_handsOff = !on; }
static std::atomic<bool> g_laserNoTouch{false};   // el láser no toca las pantallas (solo el menú)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetLaserNoTouch(JNIEnv *, jclass, jboolean on) { g_laserNoTouch = on; }
static char g_rhStatus[240] = "sin iniciar";   // estado de las manos reales (va en el registro que se manda a la Mac)
static int g_rhErr = 0;                       // último error de OpenXR al prepararlas
static int g_rhE[5] = {0, 0, 0, 0, 0};        // errores por paso: forma del control, su instancia, malla de mano, su llenado, su instancia
static int g_rhSent = 0;                      // cuántas veces se mandó la capa de las manos (para el registro)
static std::atomic<int> g_camAllowed{-1};     // permiso de cámara del visor: -1 sin respuesta, 0 no, 1 sí
static bool g_camMode = false;                // este cuadro las manos se dibujan con la cámara
static bool g_camFresh[2] = {};   // misma decisión para ambos ojos, una vez por cuadro
static XrTime g_camT = 0;                     // cuándo se tomó la última imagen de la cámara
static int g_camDrawn = 0;                    // cuadros dibujados con la cámara (para el registro)
static std::atomic<float> g_edgeSoft{0.6f};   // suavidad del borde de las manos (0 a 1)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetEdgeSoft(JNIEnv *, jclass, jfloat v) { g_edgeSoft = std::max(0.f, std::min(1.f, (float)v)); }

/// Respuesta al permiso de cámara del visor (lo pide la parte Java)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetCameraAllowed(JNIEnv *, jclass, jboolean on) {
    g_camAllowed = on ? 1 : 0;
    if (!on) snprintf(g_camStatus, sizeof g_camStatus, "sin permiso de cámara (se usa el passthrough de Meta)");
}

template <class T> static void xrProc(App &app, const char *name, T &fn) { xrGetInstanceProcAddr(app.instance, name, (PFN_xrVoidFunction *)&fn); }

/// Prepara el seguimiento de manos, sus mallas y el passthrough proyectado de respaldo (después de crear el espacio de la sala)
static void realHandsInit(App &app) {
    xrProc(app, "xrCreateTriangleMeshFB", g_rh.createMesh);
    xrProc(app, "xrTriangleMeshBeginVertexBufferUpdateFB", g_rh.beginVB);
    xrProc(app, "xrTriangleMeshGetVertexBufferFB", g_rh.getVB);
    xrProc(app, "xrTriangleMeshEndVertexBufferUpdateFB", g_rh.endVB);
    xrProc(app, "xrTriangleMeshBeginUpdateFB", g_rh.beginUpd);
    xrProc(app, "xrTriangleMeshGetIndexBufferFB", g_rh.getIB);
    xrProc(app, "xrTriangleMeshEndUpdateFB", g_rh.endUpd);
    xrProc(app, "xrCreateGeometryInstanceFB", g_rh.createGeo);
    xrProc(app, "xrDestroyGeometryInstanceFB", g_rh.dropGeo);
    xrProc(app, "xrDestroyTriangleMeshFB", g_rh.dropMesh);
    xrProc(app, "xrGeometryInstanceSetTransformFB", g_rh.setGeo);
    if (app.hasRenderModel) {
        xrProc(app, "xrEnumerateRenderModelPathsFB", g_rh.enumModels);
        xrProc(app, "xrGetRenderModelPropertiesFB", g_rh.modelProps);
        xrProc(app, "xrLoadRenderModelFB", g_rh.loadModel);
    }
    if (app.hasTimespec) xrProc(app, "xrConvertTimespecTimeToTimeKHR", g_rh.toXrTime);

    // Forma redondeada para los controles (una esfera de radio 0,5 que se estira con la escala)
    std::vector<XrVector3f> bv;
    {
        const int ST = 10, SL = 16;
        bv.push_back({0, 0, 0.5f});                      // polo de arriba (0)
        for (int i = 1; i < ST; i++)
            for (int j = 0; j < SL; j++) {
                float t = 3.14159265f * i / ST, p = 6.2831853f * j / SL;
                bv.push_back({0.5f * sinf(t) * cosf(p), 0.5f * sinf(t) * sinf(p), 0.5f * cosf(t)});
            }
        bv.push_back({0, 0, -0.5f});                     // polo de abajo
        const uint32_t S = (uint32_t)bv.size() - 1;
        auto ring = [&](int i, int j) { return (uint32_t)(1 + (i - 1) * SL + (j % SL)); };
        std::vector<uint32_t> &idx = g_rh.blobIdx;
        for (int j = 0; j < SL; j++) idx.insert(idx.end(), {0u, ring(1, j + 1), ring(1, j)});
        for (int i = 1; i < ST - 1; i++)
            for (int j = 0; j < SL; j++) {
                uint32_t a = ring(i, j), b = ring(i, j + 1), c = ring(i + 1, j), d = ring(i + 1, j + 1);
                idx.insert(idx.end(), {a, b, c, b, d, c});
            }
        for (int j = 0; j < SL; j++) idx.insert(idx.end(), {S, ring(ST - 1, j), ring(ST - 1, j + 1)});
        for (auto &v : bv) { float l = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z) * 2; g_rh.blobPN.insert(g_rh.blobPN.end(), {v.x, v.y, v.z, v.x / l, v.y / l, v.z / l}); }
    }

    // Passthrough proyectado de Meta (respaldo si no hay permiso de cámara)
    PFN_xrCreatePassthroughLayerFB cpl = nullptr;
    xrProc(app, "xrCreatePassthroughLayerFB", cpl);
    if (app.hasPassthrough && app.pt && app.hasTriMesh && cpl && g_rh.createMesh && g_rh.createGeo && g_rh.setGeo) {
        XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
        lci.passthrough = app.pt;
        lci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_PROJECTED_FB;
        XrResult r = cpl(app.session, &lci, &g_rh.layer);
        if (XR_FAILED(r)) { g_rh.layer = XR_NULL_HANDLE; g_rhErr = (int)r; }
        else {
            PFN_xrPassthroughLayerSetStyleFB style = nullptr;
            xrProc(app, "xrPassthroughLayerSetStyleFB", style);
            for (int k = 0; k < 2 && style; k++) {
                XrPassthroughStyleFB st{XR_TYPE_PASSTHROUGH_STYLE_FB};
                st.textureOpacityFactor = k ? .52f : .27f;
                if (XR_FAILED(cpl(app.session, &lci, &g_rh.soft[k])) || XR_FAILED(style(g_rh.soft[k], &st))) { g_rh.soft[k] = XR_NULL_HANDLE; break; }
            }
            sendLog("Manos: borde suave %s", g_rh.soft[1] ? "sí" : "no");
            XrTriangleMeshCreateInfoFB mci{XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB};
            mci.windingOrder = XR_WINDING_ORDER_UNKNOWN_FB;   // (como el ejemplo oficial de Meta)
            mci.vertexCount = (uint32_t)bv.size(); mci.vertexBuffer = bv.data();
            mci.triangleCount = (uint32_t)g_rh.blobIdx.size() / 3; mci.indexBuffer = g_rh.blobIdx.data();
            r = g_rh.createMesh(app.session, &mci, &g_rh.blob);
            if (XR_FAILED(r)) { g_rh.blob = XR_NULL_HANDLE; g_rhErr = (int)r; g_rhE[0] = (int)r; }
            g_rh.ok = true;
        }
    }
    auto makeGeo = [&](XrTriangleMeshFB mesh, XrGeometryInstanceFB &out, int step, XrPassthroughLayerFB on = XR_NULL_HANDLE) {
        if (!g_rh.layer || !mesh) return;
        XrGeometryInstanceCreateInfoFB gci{XR_TYPE_GEOMETRY_INSTANCE_CREATE_INFO_FB};
        gci.layer = on ? on : g_rh.layer; gci.mesh = mesh; gci.baseSpace = app.space;
        gci.pose.orientation.w = 1; gci.pose.position = {0, -1000, 0};   // escondida hasta que haga falta
        gci.scale = {1, 1, 1};
        XrResult r = g_rh.createGeo(app.session, &gci, &out);
        if (XR_FAILED(r)) { out = XR_NULL_HANDLE; g_rhErr = (int)r; g_rhE[step] = (int)r; }
    };
    for (int s = 0; s < 2; s++) makeGeo(g_rh.blob, g_rh.h[s].ctl, 1);
    if (g_rh.layer) {   // el celular: 10 × 19 cm con las esquinas redondas (con margen: no se sabe cuál es el tuyo)
        std::vector<XrVector3f> pv{{0, 0, 0}};
        std::vector<uint32_t> pi;
        for (int i = 0; i < 32; i++) {
            const float a = 6.2831853f * (i / 8 * 8 + i % 8 * 8.f / 7) / 32;
            pv.push_back({(i / 8 == 0 || i / 8 == 3 ? .03f : -.03f) + .02f * cosf(a), (i < 16 ? .075f : -.075f) + .02f * sinf(a), 0});
            pi.insert(pi.end(), {0u, uint32_t(1 + i), uint32_t(1 + (i + 1) % 32)});
        }
        XrTriangleMeshCreateInfoFB mci{XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB};
        mci.windingOrder = XR_WINDING_ORDER_UNKNOWN_FB;
        mci.vertexCount = (uint32_t)pv.size(); mci.vertexBuffer = pv.data();
        mci.triangleCount = (uint32_t)pi.size() / 3; mci.indexBuffer = pi.data();
        XrTriangleMeshFB mesh = XR_NULL_HANDLE;
        if (XR_SUCCEEDED(g_rh.createMesh(app.session, &mci, &mesh)))
            for (int s = 0; s < 2; s++) { makeGeo(mesh, g_rh.h[s].phoneGeo, 1); for (int k = 0; k < 2; k++) if (g_rh.soft[1]) makeGeo(mesh, g_rh.h[s].phoneSoft[k], 1, g_rh.soft[k]); }
    }

    // Seguimiento de manos y la malla de cada mano
    if (app.hasHandTracking) {
        xrProc(app, "xrCreateHandTrackerEXT", g_rh.createTracker);
        xrProc(app, "xrLocateHandJointsEXT", g_rh.locate);
        xrProc(app, "xrGetHandMeshFB", g_rh.getMesh);
        g_rh.hasAim = app.hasHandAim;
        for (int s = 0; s < 2 && g_rh.createTracker && g_rh.locate; s++) {
            RealHands::Hand &H = g_rh.h[s];
            XrHandTrackerCreateInfoEXT tci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
            tci.hand = s == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
            tci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
            {
                XrResult r = g_rh.createTracker(app.session, &tci, &H.tracker);
                if (XR_FAILED(r)) { H.tracker = XR_NULL_HANDLE; g_rhErr = (int)r; continue; }
            }
            g_rh.tracking = true;
            if (!g_rh.getMesh || !app.hasHandMesh) continue;
            XrHandTrackingMeshFB m{XR_TYPE_HAND_TRACKING_MESH_FB};
            {
                XrResult r = g_rh.getMesh(H.tracker, &m);
                if (XR_FAILED(r) || m.vertexCountOutput == 0) { g_rhErr = (int)r; continue; }
            }
            std::vector<XrPosef> bind(m.jointCountOutput);
            std::vector<float> radii(m.jointCountOutput);
            std::vector<XrHandJointEXT> parents(m.jointCountOutput);
            std::vector<XrVector3f> pos(m.vertexCountOutput), nrm(m.vertexCountOutput);
            std::vector<XrVector2f> uv(m.vertexCountOutput);
            std::vector<XrVector4sFB> bi(m.vertexCountOutput);
            std::vector<XrVector4f> bw(m.vertexCountOutput);
            std::vector<int16_t> ind(m.indexCountOutput);
            m.jointCapacityInput = m.jointCountOutput; m.jointBindPoses = bind.data(); m.jointRadii = radii.data(); m.jointParents = parents.data();
            m.vertexCapacityInput = m.vertexCountOutput; m.vertexPositions = pos.data(); m.vertexNormals = nrm.data(); m.vertexUVs = uv.data();
            m.vertexBlendIndices = bi.data(); m.vertexBlendWeights = bw.data();
            m.indexCapacityInput = m.indexCountOutput; m.indices = ind.data();
            if (XR_FAILED(g_rh.getMesh(H.tracker, &m))) continue;
            std::vector<uint32_t> idx;
            for (int16_t k : ind) idx.push_back((uint32_t)(uint16_t)k);
            H.basePos = pos; H.baseNrm = nrm; H.bi = bi; H.bw = bw; H.bind = bind; H.idx = idx;
            if (!g_rh.layer) continue;
            // Respaldo: malla que cambia en cada cuadro (se crea vacía y se llena aparte)
            XrTriangleMeshCreateInfoFB mci{XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB};
            mci.flags = XR_TRIANGLE_MESH_MUTABLE_BIT_FB;
            mci.windingOrder = XR_WINDING_ORDER_UNKNOWN_FB;
            mci.vertexCount = (uint32_t)pos.size(); mci.vertexBuffer = nullptr;
            mci.triangleCount = (uint32_t)idx.size() / 3; mci.indexBuffer = nullptr;
            {
                XrResult r = g_rh.createMesh(app.session, &mci, &H.mesh);
                if (XR_FAILED(r)) { H.mesh = XR_NULL_HANDLE; g_rhErr = (int)r; g_rhE[2] = (int)r; continue; }
            }
            bool filled = true;
            for (int n = 0; n < (g_rh.soft[1] ? 3 : 1); n++) {   // (la entera, y las dos del borde)
                if (n && XR_FAILED(g_rh.createMesh(app.session, &mci, &H.softMesh[n - 1]))) { H.softMesh[n - 1] = XR_NULL_HANDLE; break; }
                const XrTriangleMeshFB mesh = n ? H.softMesh[n - 1] : H.mesh;
                XrVector3f *vb = nullptr;
                uint32_t *ib = nullptr;
                XrResult r = g_rh.beginUpd ? g_rh.beginUpd(mesh) : XR_ERROR_FUNCTION_UNSUPPORTED;
                if (XR_SUCCEEDED(r) && g_rh.getVB) r = g_rh.getVB(mesh, &vb);
                if (XR_SUCCEEDED(r) && g_rh.getIB) r = g_rh.getIB(mesh, &ib);
                if (XR_SUCCEEDED(r) && vb && ib) {
                    for (size_t i = 0; i < pos.size(); i++) vb[i] = pos[i];
                    for (size_t i = 0; i < idx.size(); i++) ib[i] = idx[i];
                    r = g_rh.endUpd(mesh, (uint32_t)pos.size(), (uint32_t)idx.size() / 3);
                }
                if (XR_FAILED(r) || !vb || !ib) { g_rhErr = (int)r; g_rhE[3] = XR_FAILED(r) ? (int)r : -99; if (n) H.softMesh[n - 1] = XR_NULL_HANDLE; else filled = false; break; }
                if (n) makeGeo(mesh, H.softGeo[n - 1], 4, g_rh.soft[n - 1]); else makeGeo(mesh, H.geo, 4);
            }
            if (!filled) continue;
        }
    }
    snprintf(g_rhStatus, sizeof g_rhStatus, "respaldo de Meta %s · seguimiento %s (ext %d, malla %d, rayo %d) · mallas de manos %s%s · modelos de control %s · errores %d/%d/%d/%d/%d",
             g_rh.ok ? "sí" : "no", g_rh.tracking ? "sí" : "no",
             (int)app.hasHandTracking, (int)app.hasHandMesh, (int)app.hasHandAim,
             g_rh.h[0].basePos.empty() ? "-" : "I", g_rh.h[1].basePos.empty() ? "-" : "D", app.hasRenderModel ? "pedibles" : "no",
             g_rhE[0], g_rhE[1], g_rhE[2], g_rhE[3], g_rhE[4]);
    LOGI("Manos reales: %s", g_rhStatus);
}

/// Modelo de cada control (lo da Meta como .glb): se intenta cada tanto hasta tenerlo
static void ctlModelsTry(App &app) {
    if (!g_rh.enumModels || !g_rh.modelProps || !g_rh.loadModel) return;
    static double next = 0;
    double now = nowMs();
    if (now < next) return;
    next = now + 1500;
    if (g_rh.h[0].cmLoaded && g_rh.h[1].cmLoaded) return;
    uint32_t n = 0;
    if (XR_FAILED(g_rh.enumModels(app.session, 0, &n, nullptr)) || !n) return;
    std::vector<XrRenderModelPathInfoFB> paths(n, {XR_TYPE_RENDER_MODEL_PATH_INFO_FB});
    if (XR_FAILED(g_rh.enumModels(app.session, n, &n, paths.data()))) return;
    for (int s = 0; s < 2; s++) {
        RealHands::Hand &H = g_rh.h[s];
        if (H.cmLoaded || H.cmTries > 20) continue;
        H.cmTries++;
        const char *want = s == 0 ? "/model_fb/controller/left" : "/model_fb/controller/right";
        for (auto &pi : paths) {
            char buf[256]; uint32_t len = 0;
            if (XR_FAILED(xrPathToString(app.instance, pi.path, sizeof buf, &len, buf)) || strncmp(buf, want, strlen(want))) continue;
            XrRenderModelPropertiesFB prop{XR_TYPE_RENDER_MODEL_PROPERTIES_FB};
            if (XR_FAILED(g_rh.modelProps(app.session, pi.path, &prop)) || prop.modelKey == XR_NULL_RENDER_MODEL_KEY_FB) continue;
            XrRenderModelLoadInfoFB li{XR_TYPE_RENDER_MODEL_LOAD_INFO_FB};
            li.modelKey = prop.modelKey;
            XrRenderModelBufferFB rb{XR_TYPE_RENDER_MODEL_BUFFER_FB};
            if (XR_FAILED(g_rh.loadModel(app.session, &li, &rb)) || !rb.bufferCountOutput) continue;
            std::vector<uint8_t> glb(rb.bufferCountOutput);
            rb.buffer = glb.data(); rb.bufferCapacityInput = (uint32_t)glb.size();
            if (XR_FAILED(g_rh.loadModel(app.session, &li, &rb))) continue;
            std::vector<float> p, gp, gn; std::vector<uint32_t> idx;
            if (!glbLoad(glb, p, idx)) { sendLog("Modelo del control %s: no se pudo leer (%u bytes)", s ? "der." : "izq.", (unsigned)glb.size()); continue; }
            smoothGrow(p, idx, 0.0015f, gp, gn);   // 1,5 mm más grande que el control
            H.cmPN.clear();
            for (size_t i = 0; i < gp.size() / 3; i++) H.cmPN.insert(H.cmPN.end(), {gp[i * 3], gp[i * 3 + 1], gp[i * 3 + 2], gn[i * 3], gn[i * 3 + 1], gn[i * 3 + 2]});
            H.cmIdx = idx;
            H.cmLoaded = true;
            // para el respaldo de Meta: una malla fija con esa forma
            if (g_rh.layer && g_rh.createMesh && g_rh.createGeo) {
                std::vector<XrVector3f> v(gp.size() / 3);
                for (size_t i = 0; i < v.size(); i++) v[i] = {gp[i * 3], gp[i * 3 + 1], gp[i * 3 + 2]};
                XrTriangleMeshCreateInfoFB mci{XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB};
                mci.windingOrder = XR_WINDING_ORDER_UNKNOWN_FB;
                mci.vertexCount = (uint32_t)v.size(); mci.vertexBuffer = v.data();
                mci.triangleCount = (uint32_t)idx.size() / 3; mci.indexBuffer = idx.data();
                if (XR_SUCCEEDED(g_rh.createMesh(app.session, &mci, &H.cmMesh))) {
                    XrGeometryInstanceCreateInfoFB gci{XR_TYPE_GEOMETRY_INSTANCE_CREATE_INFO_FB};
                    gci.layer = g_rh.layer; gci.mesh = H.cmMesh; gci.baseSpace = app.space;
                    gci.pose.orientation.w = 1; gci.pose.position = {0, -1000, 0};
                    gci.scale = {1, 1, 1};
                    if (XR_FAILED(g_rh.createGeo(app.session, &gci, &H.cmGeo))) H.cmGeo = XR_NULL_HANDLE;
                    for (int k = 0; k < 2 && g_rh.soft[1]; k++) { gci.layer = g_rh.soft[k]; if (XR_FAILED(g_rh.createGeo(app.session, &gci, &H.cmSoft[k]))) H.cmSoft[k] = XR_NULL_HANDLE; }
                } else H.cmMesh = XR_NULL_HANDLE;
            }
            sendLog("Modelo del control %s: %u vértices, %u triángulos", s ? "der." : "izq.", (unsigned)(gp.size() / 3), (unsigned)(idx.size() / 3));
            break;
        }
    }
}

static void qmul(const XrQuaternionf &q, const float v[3], float o[3]) { rotate(q, v, o); }
static XrQuaternionf qconj(const XrQuaternionf &q) { return {-q.x, -q.y, -q.z, q.w}; }

static void geoPose(XrGeometryInstanceFB g, XrSpace space, XrTime t, const XrPosef &p, XrVector3f scale) {
    if (!g || !g_rh.setGeo) return;
    XrGeometryInstanceTransformFB tf{XR_TYPE_GEOMETRY_INSTANCE_TRANSFORM_FB};
    tf.baseSpace = space; tf.time = t; tf.pose = p; tf.scale = scale;
    g_rh.setGeo(g, &tf);
}
static void geoHide(XrGeometryInstanceFB g, XrSpace space, XrTime t, bool &shown, const XrGeometryInstanceFB *soft = nullptr) {
    if (!shown) return;
    XrPosef away{}; away.orientation.w = 1; away.position = {0, -1000, 0};
    geoPose(g, space, t, away, {1, 1, 1});
    for (int k = 0; soft && k < 2; k++) geoPose(soft[k], space, t, away, {1, 1, 1});
    shown = false;
}

/// Deforma la malla de la mano con sus articulaciones (pose actual · inversa de la de reposo).
/// outPos: solo posiciones (agrandadas `grow`), outPN: posición y normal intercaladas. Todo ya en la sala.
static bool skinHand(const RealHands::Hand &H, const XrHandJointLocationEXT *jl, float grow, XrVector3f *outPos, float *outPN) {
    for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++)
        if (!(jl[j].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) || !(jl[j].locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) return false;
    float M[XR_HAND_JOINT_COUNT_EXT][12];
    size_t nj = std::min((size_t)XR_HAND_JOINT_COUNT_EXT, H.bind.size());
    for (size_t j = 0; j < nj; j++) {
        XrQuaternionf ib = qconj(H.bind[j].orientation);
        const XrQuaternionf &a = jl[j].pose.orientation, &b = ib;
        XrQuaternionf q{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
        float R[9]; quatToMat(q, R);
        const float bp[3] = {H.bind[j].position.x, H.bind[j].position.y, H.bind[j].position.z};
        float rb[3]; for (int r = 0; r < 3; r++) rb[r] = R[r] * bp[0] + R[3 + r] * bp[1] + R[6 + r] * bp[2];
        for (int k = 0; k < 9; k++) M[j][k] = R[k];
        M[j][9] = jl[j].pose.position.x - rb[0]; M[j][10] = jl[j].pose.position.y - rb[1]; M[j][11] = jl[j].pose.position.z - rb[2];
    }
    size_t vc = H.basePos.size();
    for (size_t i = 0; i < vc; i++) {
        const XrVector3f &bn = H.baseNrm[i];
        const XrVector3f p{H.basePos[i].x + bn.x * grow, H.basePos[i].y + bn.y * grow, H.basePos[i].z + bn.z * grow};
        const int16_t idx[4] = {H.bi[i].x, H.bi[i].y, H.bi[i].z, H.bi[i].w};
        const float w[4] = {H.bw[i].x, H.bw[i].y, H.bw[i].z, H.bw[i].w};
        float o[3] = {0, 0, 0}, n[3] = {0, 0, 0};
        for (int k = 0; k < 4; k++) {
            if (w[k] <= 0 || idx[k] < 0 || (size_t)idx[k] >= nj) continue;
            const float *m = M[idx[k]];
            for (int r = 0; r < 3; r++) {
                o[r] += (m[r] * p.x + m[3 + r] * p.y + m[6 + r] * p.z + m[9 + r]) * w[k];
                n[r] += (m[r] * bn.x + m[3 + r] * bn.y + m[6 + r] * bn.z) * w[k];
            }
        }
        if (outPos) outPos[i] = {o[0], o[1], o[2]};
        if (outPN) {
            float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l < 1e-6f) l = 1;
            float *d = outPN + i * 6;
            d[0] = o[0]; d[1] = o[1]; d[2] = o[2]; d[3] = n[0] / l; d[4] = n[1] / l; d[5] = n[2] / l;
        }
    }
    return true;
}

static void hideHand(RealHands::Hand &H, XrSpace space, XrTime t) {
    geoHide(H.geo, space, t, H.handShown, H.softGeo);
}

/// Antebrazo hasta la mitad (unos 13 cm desde la muñeca): tubo ovalado, más ancho hacia el codo
static void buildForearm(RealHands::Hand &H, const XrHandJointLocationEXT *jl) {
    H.armDraw = false;
    const XrHandJointLocationEXT &wr = jl[XR_HAND_JOINT_WRIST_EXT], &mp = jl[XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT],
                                 &im = jl[XR_HAND_JOINT_INDEX_METACARPAL_EXT], &lm = jl[XR_HAND_JOINT_LITTLE_METACARPAL_EXT];
    float d[3] = {wr.pose.position.x - mp.pose.position.x, wr.pose.position.y - mp.pose.position.y, wr.pose.position.z - mp.pose.position.z};
    float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (dl < 1e-3f) return;
    for (float &k : d) k /= dl;                               // hacia el codo
    float x[3] = {lm.pose.position.x - im.pose.position.x, lm.pose.position.y - im.pose.position.y, lm.pose.position.z - im.pose.position.z};
    float xd = x[0] * d[0] + x[1] * d[1] + x[2] * d[2];
    for (int k = 0; k < 3; k++) x[k] -= d[k] * xd;
    float xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    if (xl < 1e-4f) return;
    for (float &k : x) k /= xl;                               // ancho del brazo
    float y[3] = {d[1] * x[2] - d[2] * x[1], d[2] * x[0] - d[0] * x[2], d[0] * x[1] - d[1] * x[0]};   // grosor
    const int N = 8, S = 18;
    const float L = 0.06f, start = -0.025f;
    H.armV.resize(N * S * 6);
    const float w0[3] = {wr.pose.position.x, wr.pose.position.y, wr.pose.position.z};
    for (int i = 0; i < N; i++) {
        float t = (float)i / (N - 1);
        float along = start + t * (L - start);
        float tt = std::max(0.f, along / L);
        float a = 0.029f + 0.003f * tt, b = 0.020f + 0.0035f * tt;   // semiejes (ancho y grosor)
        for (int j = 0; j < S; j++) {
            float ang = 6.2831853f * j / S, c = cosf(ang), sn = sinf(ang);
            float *v = &H.armV[(i * S + j) * 6];
            float nn[3];
            for (int k = 0; k < 3; k++) {
                v[k] = w0[k] + d[k] * along + x[k] * a * c + y[k] * b * sn;
                nn[k] = x[k] * c / a + y[k] * sn / b;
            }
            float nl = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
            for (int k = 0; k < 3; k++) v[3 + k] = nn[k] / nl;
        }
    }
    if (!H.avbo) {
        std::vector<uint32_t> idx;
        for (int i = 0; i < N - 1; i++)
            for (int j = 0; j < S; j++) {
                uint32_t a0 = i * S + j, a1 = i * S + (j + 1) % S, b0 = (i + 1) * S + j, b1 = (i + 1) * S + (j + 1) % S;
                idx.insert(idx.end(), {a0, a1, b0, a1, b1, b0});
            }
        glGenBuffers(1, &H.avbo); glGenBuffers(1, &H.aibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, H.aibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, H.avbo);
    glBufferData(GL_ARRAY_BUFFER, H.armV.size() * 4, H.armV.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int k = 0; k < 3; k++) { H.armP[k] = w0[k]; H.armD[k] = d[k]; }
    H.armDraw = true;
}

// ---------------------------------------------------------------------------
// Gestos configurables: cada gesto de cada mano activa uno o varios botones (macro), y un joystick virtual,
// con un perfil para la sala VR y otro para los juegos (se eligen en el menú, con dibujos)
// ---------------------------------------------------------------------------
enum { G_PI, G_PM, G_PR, G_PL, G_FIST, G_GRAB, G_POINT, G_THUMBPALM, G_THUMBUP, G_N };
enum { A_TRIG = 1, A_GRIP = 2, A_A = 4, A_B = 8, A_CLICK = 16, A_MENU = 32 };
// [perfil 0 sala / 1 juego][mano 0 izq / 1 der][gesto … , G_N = modo del joystick (0 nada, 1 puño + pulgar,
//  2 pellizco del mayor y arrastrar como VRChat, 3 puño y mover la mano)]
static int g_gm[2][2][G_N + 1] = {
    {{0, 0, 0, A_MENU, 0, 0, 0, 0, 0, 1}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 1}},
    {{A_TRIG, A_B, A_A, A_MENU, 0, A_GRIP, 0, A_CLICK, 0, 1}, {A_TRIG, A_B, A_A, 0, 0, A_GRIP, 0, A_CLICK, 0, 1}}};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetGestureMap(JNIEnv *env, jclass, jint profile, jint hand, jintArray arr) {
    if (profile < 0 || profile > 1 || hand < 0 || hand > 1 || !arr) return;
    jsize n = env->GetArrayLength(arr);
    jint *v = env->GetIntArrayElements(arr, nullptr);
    for (int i = 0; i < std::min((int)n, G_N + 1); i++) g_gm[profile][hand][i] = v[i];
    env->ReleaseIntArrayElements(arr, v, JNI_ABORT);
}

/// Gestos de la mano → botones de un control (como ALVR):
///  pellizco índice = gatillo · cerrar mayor, anular y meñique = agarre · pellizco mayor = B/Y · pellizco anular = A/X
///  pellizco meñique (izquierda) = menú · pulgar sobre la palma = apretar el joystick
///  joystick: puño cerrado (los cuatro dedos) con el pulgar encima → mover la mano desde ahí es mover el joystick
// Calibrar las manos para jugar con ellas: con los controles en la mano, el visor sigue a la vez las manos y los
// controles (por un momento). Lo que hay de la palma a cada control (giro y lugar, del agarre y del rayo) queda
// guardado por mano: después, sin controles, el juego recibe tu mano como si tuviera el control agarrado.
struct HandMap { bool ok = false; XrQuaternionf g{0, 0, 0, 1}, a{0, 0, 0, 1}; float gp[3] = {0, 0, 0}, ap[3] = {0, 0, 0}; };
static std::mutex g_handCalLock;
static HandMap g_hmap[2];
static std::atomic<bool> g_handCalReq{false};
static double g_handCalStart = 0;     // >0: midiendo desde este momento
static float g_calQ[2][2][4], g_calP[2][2][3]; static int g_calN[2];
static int g_handCalStatus = 0;       // -1 midiendo · bit 0: izquierda lista · bit 1: derecha lista · 8: el visor no puede las dos cosas a la vez
static XrQuaternionf qmulq(const XrQuaternionf &a, const XrQuaternionf &b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
struct SimulPauseInfo { XrStructureType type; const void *next; };
typedef XrResult (XRAPI_PTR *PFN_simulPause)(XrSession, const SimulPauseInfo *);
static bool locateJoints(RealHands::Hand &H, XrSpace space, XrTime t, XrHandJointLocationEXT *jl, XrHandTrackingAimStateFB *aim);
/// (hilo de dibujo, cada cuadro) la calibración: prende el seguimiento de manos y controles a la vez, mide y lo apaga
static void handCalTick(App &app, XrTime t) {
    auto simul = [&](bool on) -> bool {
        if (!app.hasSimul) return false;
        PFN_xrVoidFunction f = nullptr;
        xrGetInstanceProcAddr(app.instance, on ? "xrResumeSimultaneousHandsAndControllersTrackingMETA" : "xrPauseSimultaneousHandsAndControllersTrackingMETA", &f);
        if (!f) return false;
        const SimulResumeInfo ri{(XrStructureType)1000532002, nullptr};
        const SimulPauseInfo pi{(XrStructureType)1000532003, nullptr};
        XrResult r = on ? ((PFN_simulResume)f)(app.session, &ri) : ((PFN_simulPause)f)(app.session, &pi);
        g_rh.simul = XR_SUCCEEDED(r) ? (on ? 1 : 0) : (int)r;
        return XR_SUCCEEDED(r);
    };
    const bool mixed = g_mixedHands && !g_handsOff && app.hasSimul;
    if (!g_handCalStart && app.session && app.sessionRunning && g_rh.simul >= 0 && mixed != (g_rh.simul == 1))
        simul(mixed);
    g_simulState = !app.hasSimul ? -1 : g_rh.simul;
    if (g_handCalReq.exchange(false)) {
        std::lock_guard<std::mutex> lk(g_handCalLock);
        memset(g_calQ, 0, sizeof g_calQ); memset(g_calP, 0, sizeof g_calP); g_calN[0] = g_calN[1] = 0;
        if (g_rh.simul == 1 || simul(true)) { g_handCalStart = nowMs(); g_handCalStatus = -1; }
        else { g_handCalStart = 0; g_handCalStatus = 8; sendLog("Calibrar las manos: el visor no siguió manos y controles a la vez (%d)", g_rh.simul); }
        return;
    }
    if (g_handCalStart <= 0) return;
    const double el = nowMs() - g_handCalStart;
    if (el > 400 && el < 2200) {   // (al principio el visor todavía está empezando a seguir las manos)
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        for (int h = 0; h < 2; h++) {
            RealHands::Hand &H = g_rh.h[h];
            if (!H.tracker || !g_rh.locate) continue;
            XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
            if (!locateJoints(H, app.space, t, jl, nullptr) || (jl[XR_HAND_JOINT_PALM_EXT].locationFlags & need) != need) continue;
            XrSpaceLocation g{XR_TYPE_SPACE_LOCATION}, a{XR_TYPE_SPACE_LOCATION};
            if (XR_FAILED(xrLocateSpace(app.gripSpace[h], app.space, t, &g)) || (g.locationFlags & need) != need) continue;
            if (XR_FAILED(xrLocateSpace(app.aimSpace[h], app.space, t, &a)) || (a.locationFlags & need) != need) continue;
            const XrPosef &pl = jl[XR_HAND_JOINT_PALM_EXT].pose;
            const XrQuaternionf ip = qconj(pl.orientation);
            const XrPosef *ps[2] = {&g.pose, &a.pose};
            std::lock_guard<std::mutex> lk(g_handCalLock);
            for (int k = 0; k < 2; k++) {
                XrQuaternionf c = qmulq(ip, ps[k]->orientation);
                float *q = g_calQ[h][k];
                if (q[0] * c.x + q[1] * c.y + q[2] * c.z + q[3] * c.w < 0) { c.x = -c.x; c.y = -c.y; c.z = -c.z; c.w = -c.w; }
                q[0] += c.x; q[1] += c.y; q[2] += c.z; q[3] += c.w;
                const float d[3] = {ps[k]->position.x - pl.position.x, ps[k]->position.y - pl.position.y, ps[k]->position.z - pl.position.z};
                float o[3]; rotate(ip, d, o);
                for (int i = 0; i < 3; i++) g_calP[h][k][i] += o[i];
            }
            g_calN[h]++;
        }
    }
    if (el >= 2200) {
        if (!mixed) simul(false);
        std::lock_guard<std::mutex> lk(g_handCalLock);
        g_handCalStart = 0;
        int st = 0;
        for (int h = 0; h < 2; h++) {
            if (g_calN[h] < 20) continue;   // esa mano no se vio bien con su control: queda como estaba
            HandMap m; m.ok = true;
            XrQuaternionf *qs[2] = {&m.g, &m.a};
            float *pv[2] = {m.gp, m.ap};
            for (int k = 0; k < 2; k++) {
                const float *q = g_calQ[h][k];
                const float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                if (l < 1e-4f) { m.ok = false; break; }
                *qs[k] = {q[0] / l, q[1] / l, q[2] / l, q[3] / l};
                for (int i = 0; i < 3; i++) pv[k][i] = g_calP[h][k][i] / g_calN[h];
            }
            if (m.ok) { g_hmap[h] = m; st |= 1 << h; }
        }
        g_handCalStatus = st;
        sendLog("Calibrar las manos: listo (izquierda %s, derecha %s)", (st & 1) ? "sí" : "no", (st & 2) ? "sí" : "no");
    }
}
/// La pose de una mano para el juego según la calibración (k 0: agarre, 1: rayo). false: esa mano no está calibrada
static bool handCalApply(int h, int k, const RealHands::Hand &H, XrPosef &p) {
    if (!H.palmOk) return false;
    std::lock_guard<std::mutex> lk(g_handCalLock);
    const HandMap &m = g_hmap[h];
    if (!m.ok) return false;
    p.orientation = qmulq(H.palmPose.orientation, k == 0 ? m.g : m.a);
    float o[3]; rotate(H.palmPose.orientation, k == 0 ? m.gp : m.ap, o);
    p.position = {H.palmPose.position.x + o[0], H.palmPose.position.y + o[1], H.palmPose.position.z + o[2]};
    return true;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeHandCalibrate(JNIEnv *, jclass) {
    std::lock_guard<std::mutex> lk(g_handCalLock);
    g_handCalStatus = -1;
    g_handCalReq = true;
}
/// [estado, y por mano (izquierda, derecha): ok, agarre x y z w, px py pz, rayo x y z w, px py pz]; estado -1 mientras mide
extern "C" JNIEXPORT jfloatArray JNICALL
Java_org_questvrbridge_client_VrActivity_nativeHandCalResult(JNIEnv *e, jclass) {
    std::lock_guard<std::mutex> lk(g_handCalLock);
    float o[31] = {(float)g_handCalStatus};
    for (int h = 0; h < 2; h++) {
        const HandMap &m = g_hmap[h];
        float *v = o + 1 + h * 15;
        v[0] = m.ok ? 1.f : 0.f;
        v[1] = m.g.x; v[2] = m.g.y; v[3] = m.g.z; v[4] = m.g.w; v[5] = m.gp[0]; v[6] = m.gp[1]; v[7] = m.gp[2];
        v[8] = m.a.x; v[9] = m.a.y; v[10] = m.a.z; v[11] = m.a.w; v[12] = m.ap[0]; v[13] = m.ap[1]; v[14] = m.ap[2];
    }
    jfloatArray a = e->NewFloatArray(31);
    e->SetFloatArrayRegion(a, 0, 31, o);
    return a;
}
/// Lo guardado (30 valores, como en el resultado sin el estado); vacío = sin calibrar
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandCal(JNIEnv *e, jclass, jfloatArray a) {
    std::lock_guard<std::mutex> lk(g_handCalLock);
    g_hmap[0] = HandMap{}; g_hmap[1] = HandMap{};
    if (!a || e->GetArrayLength(a) < 30) return;
    float o[30]; e->GetFloatArrayRegion(a, 0, 30, o);
    for (int h = 0; h < 2; h++) {
        const float *v = o + h * 15;
        if (v[0] < 0.5f) continue;
        HandMap m; m.ok = true;
        const float lg = sqrtf(v[1] * v[1] + v[2] * v[2] + v[3] * v[3] + v[4] * v[4]), la = sqrtf(v[8] * v[8] + v[9] * v[9] + v[10] * v[10] + v[11] * v[11]);
        if (lg < 1e-4f || la < 1e-4f) continue;
        m.g = {v[1] / lg, v[2] / lg, v[3] / lg, v[4] / lg}; m.gp[0] = v[5]; m.gp[1] = v[6]; m.gp[2] = v[7];
        m.a = {v[8] / la, v[9] / la, v[10] / la, v[11] / la}; m.ap[0] = v[12]; m.ap[1] = v[13]; m.ap[2] = v[14];
        g_hmap[h] = m;
    }
}

static void handGestures(RealHands::Hand &H, int side, const XrHandJointLocationEXT *jl, const XrHandTrackingAimStateFB &aim, const float headFwd[3]) {
    auto P = [&](int j) { return &jl[j].pose.position.x; };
    auto dist = [](const float *a, const float *b) { float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; return sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); };
    const float *palm = P(XR_HAND_JOINT_PALM_EXT);
    for (int k = 0; k < 3; k++) H.gPalm[k] = palm[k];
    // qué tan cerrado está cada dedo: punta cerca de la palma = 1
    auto curl = [&](int tip) { return std::min(1.f, std::max(0.f, 1.f - (dist(P(tip), palm) - 0.035f) / 0.05f)); };
    float cIdx = curl(XR_HAND_JOINT_INDEX_TIP_EXT), cMid = curl(XR_HAND_JOINT_MIDDLE_TIP_EXT),
          cRing = curl(XR_HAND_JOINT_RING_TIP_EXT), cLit = curl(XR_HAND_JOINT_LITTLE_TIP_EXT);
    float three = (cMid + cRing + cLit) / 3.f;
    float thumbToIdx = dist(P(XR_HAND_JOINT_THUMB_TIP_EXT), P(XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT));
    float thumbToPalm = dist(P(XR_HAND_JOINT_THUMB_TIP_EXT), palm);
    bool fist = three > 0.75f && cIdx > 0.7f;
    bool stick = fist && thumbToIdx < 0.03f;
    if (stick && !H.gStickOn) for (int k = 0; k < 3; k++) H.gStickOrigin[k] = palm[k];
    H.gStickOn = stick;
    if (stick) {
        // derecha y adelante según hacia dónde mirás (en el piso)
        float f[2] = {headFwd[0], headFwd[2]}, fl = sqrtf(f[0] * f[0] + f[1] * f[1]);
        if (fl < 1e-3f) { f[0] = 0; f[1] = -1; fl = 1; }
        f[0] /= fl; f[1] /= fl;
        float r[2] = {-f[1], f[0]};
        float d[2] = {palm[0] - H.gStickOrigin[0], palm[2] - H.gStickOrigin[2]};
        auto ax = [](float v) { v /= 0.06f; if (fabsf(v) < 0.15f) return 0.f; return std::max(-1.f, std::min(1.f, v)); };
        H.gStick[0] = ax(d[0] * r[0] + d[1] * r[1]);
        H.gStick[1] = ax(d[0] * f[0] + d[1] * f[1]);
    } else { H.gStick[0] = H.gStick[1] = 0; }
    H.gTrig = stick ? 0.f : aim.pinchStrengthIndex;
    H.gGrip = stick ? 0.f : (cIdx < 0.6f ? std::min(1.f, std::max(0.f, (three - 0.4f) / 0.4f)) : 0.f);
    H.gPinchMid = aim.pinchStrengthMiddle; H.gPinchRing = aim.pinchStrengthRing; H.gPinchLittle = aim.pinchStrengthLittle;
    H.gStickClick = !fist && three < 0.3f && thumbToPalm < 0.04f;
    // «Pistola» (para moverte por la sala): índice estirado, mayor/anular/meñique cerrados; «disparo» = bajar el pulgar
    {
        const float *ip = P(XR_HAND_JOINT_INDEX_PROXIMAL_EXT), *it = P(XR_HAND_JOINT_INDEX_TIP_EXT);
        float d[3] = {it[0] - ip[0], it[1] - ip[1], it[2] - ip[2]};
        float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        H.gPoint = cIdx < 0.35f && three > 0.6f && dl > 0.03f;
        if (H.gPoint) for (int k = 0; k < 3; k++) { H.gPointD[k] = d[k] / dl; H.gPointO[k] = it[k]; }
        float tPress = std::min(dist(P(XR_HAND_JOINT_THUMB_TIP_EXT), P(XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT)),
                                dist(P(XR_HAND_JOINT_THUMB_TIP_EXT), P(XR_HAND_JOINT_INDEX_PROXIMAL_EXT)));
        // con margen (entra a 2,5 cm, sale a 4 cm) para que no tiemble
        H.gShot = H.gPoint && (H.gShot ? tPress < 0.04f : tPress < 0.025f);
    }
    // ---- gestos configurables ----
    {
        const int prof = g_inGameNow ? 1 : 0;
        const int *map = g_gm[prof][side];
        const float *tt = P(XR_HAND_JOINT_THUMB_TIP_EXT);
        float gv[G_N];
        gv[G_PI] = aim.pinchStrengthIndex; gv[G_PM] = aim.pinchStrengthMiddle;
        gv[G_PR] = aim.pinchStrengthRing; gv[G_PL] = aim.pinchStrengthLittle;
        gv[G_FIST] = fist ? 1.f : 0.f;
        gv[G_GRAB] = cIdx < 0.6f ? std::min(1.f, std::max(0.f, (three - 0.4f) / 0.4f)) : 0.f;
        gv[G_POINT] = H.gPoint ? 1.f : 0.f;
        gv[G_THUMBPALM] = H.gStickClick ? 1.f : 0.f;
        gv[G_THUMBUP] = (fist && thumbToIdx > 0.055f) ? 1.f : 0.f;
        // Joystick virtual
        const int jm = map[G_N];
        float sx = 0, sy = 0;
        bool on = false;
        float R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        const bool rOk = (jl[XR_HAND_JOINT_PALM_EXT].locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
        if (rOk) quatToMat(jl[XR_HAND_JOINT_PALM_EXT].pose.orientation, R);
        auto local = [&](const float *w, float o[3]) {   // un punto en los ejes de la palma
            float d[3] = {w[0] - palm[0], w[1] - palm[1], w[2] - palm[2]};
            for (int c = 0; c < 3; c++) o[c] = R[c * 3] * d[0] + R[c * 3 + 1] * d[1] + R[c * 3 + 2] * d[2];
        };
        auto ax = [](float v, float full) { v /= full; if (fabsf(v) < 0.15f) return 0.f; return std::max(-1.f, std::min(1.f, v)); };
        if (jm == 1 && rOk) {
            // puño cerrado con el pulgar apoyado encima: mover el pulgar es mover el joystick (como el de un control)
            const bool want = fist && (H.joyOn ? thumbToIdx < 0.06f : thumbToIdx < 0.045f);
            if (want) {
                float lt[3]; local(tt, lt);
                if (!H.joyOn) for (int k = 0; k < 3; k++) H.joyAnchor[k] = lt[k];
                on = true;
                const float dY = lt[1] - H.joyAnchor[1], dZ = lt[2] - H.joyAnchor[2];
                sx = ax(dY * (side == 1 ? 1.f : -1.f), 0.015f);
                sy = ax(-dZ, 0.015f);
            }
        } else if (jm == 2) {
            // como VRChat: pellizcá el mayor con el pulgar y arrastrá desde ahí
            const bool want = H.joyOn ? aim.pinchStrengthMiddle > 0.5f : aim.pinchStrengthMiddle > 0.85f;
            if (want) {
                if (!H.joyOn) for (int k = 0; k < 3; k++) H.joyAnchor[k] = tt[k];
                on = true;
                float f[2] = {headFwd[0], headFwd[2]}, fl = sqrtf(f[0] * f[0] + f[1] * f[1]);
                if (fl < 1e-3f) { f[0] = 0; f[1] = -1; fl = 1; }
                f[0] /= fl; f[1] /= fl;
                const float r[2] = {-f[1], f[0]}, d[2] = {tt[0] - H.joyAnchor[0], tt[2] - H.joyAnchor[2]};
                sx = ax(d[0] * r[0] + d[1] * r[1], 0.05f);
                sy = ax(d[0] * f[0] + d[1] * f[1], 0.05f);
            }
        } else if (jm == 3) {
            on = H.gStickOn; sx = H.gStick[0]; sy = H.gStick[1];
        }
        H.joyOn = on;
        for (int g = 0; g < G_N; g++) H.gv[g] = gv[g];
        // El control que resulta: con el joystick en uso, los demás gestos no cuentan
        RealHands::Hand::VCtl v, vo;
        v.joy = on; v.sx = sx; v.sy = sy;
        auto apply = [](RealHands::Hand::VCtl &c, int m, float val) {
            if (m & A_TRIG) c.trig = std::max(c.trig, val);
            if (m & A_GRIP) c.grip = std::max(c.grip, val);
            const bool pressed = val > 0.8f;
            if (m & A_A) c.a |= pressed;
            if (m & A_B) c.b |= pressed;
            if (m & A_CLICK) c.click |= pressed;
            if (m & A_MENU) c.menu |= pressed;
        };
        if (!on) {
            for (int g = 0; g < G_N; g++) {
                const int m = map[g];
                if (!m) continue;
                apply(v, m & 0xFF, gv[g]);          // botones de este control
                apply(vo, (m >> 8) & 0xFF, gv[g]);  // (macro) botones del otro control
            }
        }
        H.v = v; H.vo = vo;
    }
    // Pose de agarre como la de un control (convención de OpenXR): X = normal de la palma (afuera de la palma en
    // la izquierda, desde el dorso en la derecha: en las dos, hacia la derecha con las palmas enfrentadas);
    // -Z = del meñique al pulgar (el tubo que forman los dedos al cerrar la mano); origen un poco delante de la palma
    H.gGripOk = false;
    H.palmOk = (jl[XR_HAND_JOINT_PALM_EXT].locationFlags & (XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT))
               == (XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT);
    if (H.palmOk) H.palmPose = jl[XR_HAND_JOINT_PALM_EXT].pose;
    if ((jl[XR_HAND_JOINT_PALM_EXT].locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
        float R[9]; quatToMat(jl[XR_HAND_JOINT_PALM_EXT].pose.orientation, R);
        // +Y de la palma sale por el dorso: izquierda → afuera de la palma (−Y); derecha → desde el dorso (+Y)
        const float sg = side == 0 ? -1.f : 1.f;
        float X[3] = {sg * R[3], sg * R[4], sg * R[5]};
        const float out = -sg;   // (para correr el origen hacia el lado de la palma)
        const float *im = P(XR_HAND_JOINT_INDEX_METACARPAL_EXT), *lm = P(XR_HAND_JOINT_LITTLE_METACARPAL_EXT);
        float t[3] = {im[0] - lm[0], im[1] - lm[1], im[2] - lm[2]};   // del meñique hacia el índice/pulgar
        float tx = t[0] * X[0] + t[1] * X[1] + t[2] * X[2];
        for (int k = 0; k < 3; k++) t[k] -= X[k] * tx;
        float tl = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (tl > 1e-4f) {
            float Z[3] = {-t[0] / tl, -t[1] / tl, -t[2] / tl};
            float Y[3] = {Z[1] * X[2] - Z[2] * X[1], Z[2] * X[0] - Z[0] * X[2], Z[0] * X[1] - Z[1] * X[0]};
            // matriz (columnas X, Y, Z) → cuaternión
            float m00 = X[0], m11 = Y[1], m22 = Z[2], tr = m00 + m11 + m22;
            XrQuaternionf q;
            if (tr > 0) { float s = sqrtf(tr + 1.f) * 2; q.w = 0.25f * s; q.x = (Y[2] - Z[1]) / s; q.y = (Z[0] - X[2]) / s; q.z = (X[1] - Y[0]) / s; }
            else if (m00 > m11 && m00 > m22) { float s = sqrtf(1.f + m00 - m11 - m22) * 2; q.w = (Y[2] - Z[1]) / s; q.x = 0.25f * s; q.y = (Y[0] + X[1]) / s; q.z = (Z[0] + X[2]) / s; }
            else if (m11 > m22) { float s = sqrtf(1.f + m11 - m00 - m22) * 2; q.w = (Z[0] - X[2]) / s; q.x = (Y[0] + X[1]) / s; q.y = 0.25f * s; q.z = (Z[1] + Y[2]) / s; }
            else { float s = sqrtf(1.f + m22 - m00 - m11) * 2; q.w = (X[1] - Y[0]) / s; q.x = (Z[0] + X[2]) / s; q.y = (Z[1] + Y[2]) / s; q.z = 0.25f * s; }
            float ql = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
            q.x /= ql; q.y /= ql; q.z /= ql; q.w /= ql;
            // Con la mano abierta, «meñique → índice» apunta más arriba que el tubo de un puño cerrado sobre un control:
            // inclinar 45° hacia adelante/abajo (giro sobre el X propio) para que el láser y las manos del juego coincidan
            q = adjustPose(q, -45.f, 90.f, side);   // de fábrica: 45° hacia adelante y la palma como la de un control
            // Lo «0» de las manos sin calibrar: 85° hacia adelante y el giro de cada mano
            q = adjustPose(q, -85.f, side == 0 ? -130.f : 80.f, side);
            H.gGripPose.orientation = q;
            H.gGripPose.position = {palm[0] - R[3] * 0.035f, palm[1] - R[4] * 0.035f, palm[2] - R[5] * 0.035f};   // delante de la palma
            (void)out;
            H.gGripOk = true;
        }
    }
}

static bool locateJoints(RealHands::Hand &H, XrSpace space, XrTime t, XrHandJointLocationEXT *jl, XrHandTrackingAimStateFB *aim) {
    XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
    locs.jointCount = XR_HAND_JOINT_COUNT_EXT; locs.jointLocations = jl;
    if (aim && g_rh.hasAim) locs.next = aim;
    XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
    li.baseSpace = space; li.time = t;
    return XR_SUCCEEDED(g_rh.locate(H.tracker, &li, &locs)) && locs.isActive;
}

/// El celular en la mano (phone_grip.h): jl nulo si el visor no ve la mano. allowed: se puede mostrar ahora
static void phoneUpdate(App &app, RealHands::Hand &H, int side, const XrHandJointLocationEXT *jl, bool allowed, XrTime t) {
    const double now = nowMs();
    const bool was = H.phone.on;
    PhoneGrip::Measure m;
    if (jl && H.palmOk) {
        float j[XR_HAND_JOINT_COUNT_EXT][3], out[3];
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; i++) std::copy_n(&jl[i].pose.position.x, 3, j[i]);
        const float down[3] = {0, -1, 0};   // (la palma mira hacia -Y)
        rotate(H.palmPose.orientation, down, out);
        m = PhoneGrip::measure(j, out, app.headPos, app.headFwd);
    }
    if (!allowed) H.phone = {};
    else H.phone.step(now, m.ok ? &m : nullptr);
    if (H.phone.on && m.ok) {
        // Pegado a la palma, y suave respecto de ella: no tiembla con los dedos ni se atrasa al mover la mano
        const float *x = m.right, *y = m.up, *z = m.out;
        const float tr = x[0] + y[1] + z[2];
        XrQuaternionf q;
        if (tr > 0) { const float s = sqrtf(tr + 1) * 2; q = {(y[2] - z[1]) / s, (z[0] - x[2]) / s, (x[1] - y[0]) / s, s / 4}; }
        else if (x[0] > y[1] && x[0] > z[2]) { const float s = sqrtf(1 + x[0] - y[1] - z[2]) * 2; q = {s / 4, (y[0] + x[1]) / s, (z[0] + x[2]) / s, (y[2] - z[1]) / s}; }
        else if (y[1] > z[2]) { const float s = sqrtf(1 + y[1] - x[0] - z[2]) * 2; q = {(y[0] + x[1]) / s, s / 4, (z[1] + y[2]) / s, (z[0] - x[2]) / s}; }
        else { const float s = sqrtf(1 + z[2] - x[0] - y[1]) * 2; q = {(z[0] + x[2]) / s, (z[1] + y[2]) / s, s / 4, (x[1] - y[0]) / s}; }
        const XrQuaternionf ip = qconj(H.palmPose.orientation), in = qmulq(ip, q);
        const float d[3] = {m.at[0] - H.palmPose.position.x, m.at[1] - H.palmPose.position.y, m.at[2] - H.palmPose.position.z};
        float o[3]; rotate(ip, d, o);
        XrPosef &I = H.phoneIn;
        const float k = was ? .08f : 1.f, sg = in.x * I.orientation.x + in.y * I.orientation.y + in.z * I.orientation.z + in.w * I.orientation.w < 0 ? -1.f : 1.f;
        for (int i = 0; i < 3; i++) (&I.position.x)[i] += (o[i] - (&I.position.x)[i]) * k;
        float l = 0;
        for (int i = 0; i < 4; i++) { float &v = (&I.orientation.x)[i]; v += ((&in.x)[i] * sg - v) * k; l += v * v; }
        l = sqrtf(l);
        for (int i = 0; i < 4; i++) (&I.orientation.x)[i] /= l;
        H.phoneAt.orientation = qmulq(H.palmPose.orientation, I.orientation);
        const float at[3] = {I.position.x, I.position.y, I.position.z};
        rotate(H.palmPose.orientation, at, o);
        H.phoneAt.position = {H.palmPose.position.x + o[0], H.palmPose.position.y + o[1], H.palmPose.position.z + o[2]};
    }
    if (was != H.phone.on)
        sendLog("Celular en la mano %s: %s (%s, dedos %.0f°, pulgar a %.1f cm, palma %.2f)", side ? "derecha" : "izquierda",
                H.phone.on ? "se ve" : "se va", !allowed ? "ahora no" : m.ok ? "mano a la vista" : "no se ve la mano", m.bend, m.gap * 100, m.facing);
    // (aparece y se va creciendo o achicándose un poco, en 0,15 s)
    const float dt = (float)std::min(50.0, now - H.phoneMs) / 150.f;
    H.phoneMs = now;
    H.phoneSize = !allowed ? 0.f : H.phone.on ? std::min(1.f, H.phoneSize + dt) : std::max(0.f, H.phoneSize - dt);
    if (H.phoneSize > 0) {
        const float z = .7f + .3f * H.phoneSize * (2.f - H.phoneSize);
        geoPose(H.phoneGeo, app.space, t, H.phoneAt, {z, z, z});
        for (int k = 0; k < 2; k++) { const float w = z * (k ? 1.04f : 1.08f); geoPose(H.phoneSoft[k], app.space, t, H.phoneAt, {w, w, w}); }
        H.phoneShown = true;
    } else geoHide(H.phoneGeo, app.space, t, H.phoneShown, H.phoneSoft);
}

/// Una vez por cuadro: lee las manos (articulaciones, rayo y pellizco) y los controles, y prepara lo que se ve.
/// show = false: esconde todo (por ejemplo, durante un juego). cam: dibujar con la cámara (tc: cuándo se tomó su imagen)
struct KbSee {
    bool tried = false, loaded = false;
    GLuint fbo = 0, tex = 0, prog = 0; GLint uBase = -1, uAx = -1, uAy = -1, uS = -1;
    double lastRun = 0, logAt = 0;
    std::mutex lk;
    // lo último encontrado, en la sala (con lk)
    double at = 0; int kind = 0; float score = 0;
    float kb[3] = {0, 0, 0}, yaw = 0, w = 0.4f, d = 0.14f;   // el teclado (de la notebook o suelto): centro, giro, ancho y medio fondo
    int moved = 0;                                            // (búsquedas seguidas que lo vieron en otro lado)
    float deskUsed = 0;                                       // (la altura de la mesa con la que se ubicó)
    bool redo = false;                                        // (la mesa cambió: la próxima búsqueda lo ubica de nuevo)
    float top[3] = {0, 0, 0}; double topAt = 0;   // una notebook: arriba de su pantalla
    int runs = 0, hits = 0; double msSum = 0;
};
static KbSee g_see;
static std::atomic<bool> g_kbHandsOn{false};   // (una mano encima del teclado ahora)
static bool kbSeeGet(float p[3], float &yaw, float &w, float &d);
static float g_deskY = -100.f;          // VRmin OS: la altura de la mesa (de tus manos al escribir; si no, supuesta)
/// Cuántas veces por segundo mira tus manos el visor. Lo normal (30) es más preciso, tiembla menos, ve mejor con poca luz y deja andar
/// el rastreo del teclado y las manos junto a los controles. El modo rápido (60), solo en un juego con las manos
static void handRate(App &app) {
    static int was = 0; const int want = g_inGameNow && !g_ctlInUse && g_handGestures ? 2 : 1;   // (XrHandTrackingFrequencyHintMETA)
    if (!app.hasHandHz || want == was) return;
    static XrResult (XRAPI_PTR *hint)(XrSession, int) = nullptr;
    if (!hint) xrGetInstanceProcAddr(app.instance, "xrSetHandTrackingFrequencyHintMETA", (PFN_xrVoidFunction *)&hint);
    was = want;
    if (hint) sendLog("Seguimiento de manos: %s (respuesta %d)", want == 2 ? "rápido" : "preciso", (int)hint(app.session, want));
}
static void realHandsUpdate(App &app, XrTime t, bool show, bool cam, XrTime tc) {
    handRate(app);
    const bool meta = show && !cam && g_rh.ok && app.ptRunning;   // respaldo: passthrough proyectado de Meta
    const bool mixed = g_mixedHands && !g_handsOff && g_simulState == 1 && !g_handCalStart;
    XrHandJointLocationEXT sample[2][XR_HAND_JOINT_COUNT_EXT];
    XrHandTrackingAimStateFB sampledAim[2] = {{XR_TYPE_HAND_TRACKING_AIM_STATE_FB},{XR_TYPE_HAND_TRACKING_AIM_STATE_FB}};
    bool sampled[2] = {};
    g_ctlInUse = false;
    for (int side = 0; side < 2; side++) {
        XrSpaceLocation g{XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        bool valid=XR_SUCCEEDED(xrLocateSpace(app.gripSpace[side], app.space, t, &g)) && (g.locationFlags & need)==need;
        auto &hand=g_rh.h[side];
        bool tracked=false, touched=false;
        float d2=0;
        if (valid && mixed && hand.tracker && g_rh.locate) {
            touched=getBool(app,app.aTrigTouch,side) || getBool(app,app.aStickTouch,side) ||
                    getFloat(app,app.aSqueeze,side)>.1f || getFloat(app,app.aTrigger,side)>.1f;
            if (!touched && locateJoints(hand,app.space,t,sample[side],&sampledAim[side])) {
                sampled[side]=true;
                const auto &palm=sample[side][XR_HAND_JOINT_PALM_EXT];
                tracked=(palm.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)!=0;
                if (tracked) {
                    const auto &p=palm.pose.position, &q=g.pose.position;
                    float x=p.x-q.x,y=p.y-q.y,z=p.z-q.z;
                    d2=x*x+y*y+z*z;
                }
            }
        }
        g_ctlHere[side]=handSource[side].controller(valid,mixed,touched,tracked,d2,nowMs());
        if (g_ctlHere[side]) { g_ctlInUse=true; g_ctlAt[side]=g.pose.position; g_wristGrip[side]=g.pose; }
    }
    for (int s = 0; s < 2; s++) {
        RealHands::Hand &H = g_rh.h[s];
        H.active = false; H.aimValid = false; H.camDraw = false; H.ctlCamDraw = false; H.edgeOk = false; H.armDraw = false; H.tipOk = false;
        const bool available = freeHand(s) && !g_handsOff;
        const bool phoneOk = available && meta && H.phoneGeo && !g_inGameNow;
        const XrHandJointLocationEXT *seen = nullptr;
        if (!available) hideHand(H, app.space, t);
        if (H.tracker && g_rh.locate && available) {
            auto &jl=sample[s];
            auto &aim=sampledAim[s];
            if (sampled[s] || locateJoints(H, app.space, t, jl, &aim)) {
                H.active = true; seen = jl;
                H.wristOk=(jl[XR_HAND_JOINT_WRIST_EXT].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)!=0;
                if(H.wristOk) H.wrist=jl[XR_HAND_JOINT_WRIST_EXT].pose.position;
                if (jl[XR_HAND_JOINT_INDEX_TIP_EXT].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
                    const XrVector3f &tp = jl[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position;
                    H.tip[0] = tp.x; H.tip[1] = tp.y; H.tip[2] = tp.z; H.tipOk = true;
                }
                if (g_rh.hasAim && (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB) && !(aim.status & XR_HAND_TRACKING_AIM_SYSTEM_GESTURE_BIT_FB)) {
                    H.aimValid = true; H.aim = aim.aimPose; H.pinch = aim.pinchStrengthIndex;
                }
                handGestures(H, s, jl, aim, app.headFwd);
                // Borde de la palma del lado del meñique: entre la base del meñique y su nudillo, un poco hacia afuera
                {
                    const XrHandJointLocationEXT &ip = jl[XR_HAND_JOINT_INDEX_PROXIMAL_EXT], &lp = jl[XR_HAND_JOINT_LITTLE_PROXIMAL_EXT],
                                                 &im = jl[XR_HAND_JOINT_INDEX_METACARPAL_EXT], &lm = jl[XR_HAND_JOINT_LITTLE_METACARPAL_EXT];
                    const XrSpaceLocationFlags pv = XR_SPACE_LOCATION_POSITION_VALID_BIT;
                    if ((ip.locationFlags & pv) && (lp.locationFlags & pv) && (im.locationFlags & pv) && (lm.locationFlags & pv)) {
                        // hacia afuera: del índice al meñique (promedio de los nudillos y de la base)
                        float d[3];
                        for (int k = 0; k < 3; k++) d[k] = ((&lp.pose.position.x)[k] - (&ip.pose.position.x)[k]) + ((&lm.pose.position.x)[k] - (&im.pose.position.x)[k]);
                        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        if (l > 1e-3f) {
                            for (int k = 0; k < 3; k++) {
                                H.edgeDir[k] = d[k] / l;
                                H.edge[k] = (&lm.pose.position.x)[k] * 0.5f + (&lp.pose.position.x)[k] * 0.5f + H.edgeDir[k] * 0.012f;
                            }
                            H.edgeOk = true;
                            // normal de la palma: perpendicular al ancho de la mano y a los dedos
                            const XrHandJointLocationEXT &wr = jl[XR_HAND_JOINT_WRIST_EXT], &mp = jl[XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT];
                            float f[3] = {mp.pose.position.x - wr.pose.position.x, mp.pose.position.y - wr.pose.position.y, mp.pose.position.z - wr.pose.position.z};
                            float n[3] = {H.edgeDir[1] * f[2] - H.edgeDir[2] * f[1], H.edgeDir[2] * f[0] - H.edgeDir[0] * f[2], H.edgeDir[0] * f[1] - H.edgeDir[1] * f[0]};
                            float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                            if (nl > 1e-6f) for (int k = 0; k < 3; k++) H.palmN[k] = n[k] / nl;
                        }
                    }
                }
                const XrHandJointLocationEXT *use = jl;
                if (show && cam && !H.basePos.empty()) {
                    // con la cámara: la mano como estaba cuando se tomó la imagen (así la imagen calza con la forma)
                    static XrHandJointLocationEXT jc[2][XR_HAND_JOINT_COUNT_EXT];
                    if (tc && tc != t && locateJoints(H, app.space, tc, jc[s], nullptr)) use = jc[s];
                    H.camV.resize(H.basePos.size() * 6);
                    const float grow = -0.0005f + 0.003f * g_edgeSoft.load();
                    if (skinHand(H, use, grow, nullptr, H.camV.data())) {   // (el tamaño de antes; el difuminado del borde es más fino)
                        if (!H.vbo) {
                            glGenBuffers(1, &H.vbo); glGenBuffers(1, &H.ibo);
                            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, H.ibo);
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER, H.idx.size() * 4, H.idx.data(), GL_STATIC_DRAW);
                            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
                        }
                        glBindBuffer(GL_ARRAY_BUFFER, H.vbo);
                        glBufferData(GL_ARRAY_BUFFER, H.camV.size() * 4, H.camV.data(), GL_STREAM_DRAW);
                        glBindBuffer(GL_ARRAY_BUFFER, 0);
                        H.camDraw = true;
                        buildForearm(H, use);
                    }
                }
                // Passthrough proyectado de Meta: solo, o (con la cámara) por debajo y un poco más chico, para que la mano
                // se siga viendo donde la cámara no llega (por ejemplo, muy abajo en la vista)
                if (meta && H.mesh && H.geo && g_rh.beginVB && g_rh.getVB && g_rh.endVB) {
                    uint32_t vc = 0;
                    XrVector3f *vb = nullptr;
                    XrResult rb = g_rh.beginVB(H.mesh, &vc);
                    if (XR_FAILED(rb)) g_rhErr = (int)rb;
                    else {
                        // Fixed silhouette. Speed-dependent dilation distorted the hand during gestures.
                        constexpr float grow = .002f;
                        bool okSkin = XR_SUCCEEDED(g_rh.getVB(H.mesh, &vb)) && vb && vc == H.basePos.size() && skinHand(H, use, grow, vb, nullptr);
                        g_rh.endVB(H.mesh);
                        if (okSkin) {
                            XrPosef id{}; id.orientation.w = 1;
                            geoPose(H.geo, app.space, t, id, {1, 1, 1});   // los vértices ya están en la sala
                            for (int k = 0; k < 2; k++) if (H.softGeo[k] && XR_SUCCEEDED(g_rh.beginVB(H.softMesh[k], &vc))) {   // (el borde suave: 6 mm y 3 mm más afuera)
                                const bool good = XR_SUCCEEDED(g_rh.getVB(H.softMesh[k], &vb)) && vb && vc == H.basePos.size() && skinHand(H, use, grow + (k ? .003f : .006f), vb, nullptr);
                                g_rh.endVB(H.softMesh[k]);
                                if (good) geoPose(H.softGeo[k], app.space, t, id, {1, 1, 1});
                            }
                            H.handShown = true;
                        } else hideHand(H, app.space, t);
                    }
                } else hideHand(H, app.space, t);
            } else hideHand(H, app.space, t);
        }
        phoneUpdate(app, H, s, seen, phoneOk, t);
        if (H.phone.on) { H.aimValid = false; H.pinch = 0; }   // (tocar el celular con el pulgar no es hacer clic)
        // Control: su forma (1,5 mm más grande) en la pose de agarre; sin modelo, una forma redondeada
        bool ctlOk = false, cmOk = false;
        if (show && g_realHands) {
            XrSpaceLocation g{XR_TYPE_SPACE_LOCATION}, a{XR_TYPE_SPACE_LOCATION};
            const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            XrTime when = cam && tc ? tc : t;
            bool gOk = XR_SUCCEEDED(xrLocateSpace(app.gripSpace[s], app.space, when, &g)) && (g.locationFlags & need) == need;
            if (gOk && H.cmLoaded) {
                if (cam) { H.ctlPose = g.pose; H.ctlCamDraw = true; H.ctlCamBlob = false; }
                else if (meta && H.cmGeo) { geoPose(H.cmGeo, app.space, t, g.pose, {1, 1, 1}); for (int q = 0; q < 2; q++) { const float z = q ? 1.05f : 1.10f; geoPose(H.cmSoft[q], app.space, t, g.pose, {z, z, z}); } H.cmShown = true; cmOk = true; }
            } else if (gOk && !H.active && XR_SUCCEEDED(xrLocateSpace(app.aimSpace[s], app.space, when, &a)) && (a.locationFlags & need) == need) {
                XrPosef p = g.pose;
                p.position = {g.pose.position.x + (a.pose.position.x - g.pose.position.x) * 0.3f,
                              g.pose.position.y + (a.pose.position.y - g.pose.position.y) * 0.3f,
                              g.pose.position.z + (a.pose.position.z - g.pose.position.z) * 0.3f};
                if (cam) { H.ctlPose = p; H.ctlCamDraw = true; H.ctlCamBlob = true; }
                else if (meta && H.ctl) { geoPose(H.ctl, app.space, t, p, {0.125f, 0.14f, 0.2f}); H.ctlShown = true; ctlOk = true; }
            }
        }
        if (!ctlOk) geoHide(H.ctl, app.space, t, H.ctlShown);
        if (!cmOk) geoHide(H.cmGeo, app.space, t, H.cmShown, H.cmSoft);
        // buffers del modelo del control (una vez)
        if (H.cmLoaded && !H.cvbo) {
            glGenBuffers(1, &H.cvbo); glGenBuffers(1, &H.cibo);
            glBindBuffer(GL_ARRAY_BUFFER, H.cvbo);
            glBufferData(GL_ARRAY_BUFFER, H.cmPN.size() * 4, H.cmPN.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, H.cibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, H.cmIdx.size() * 4, H.cmIdx.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        }
    }
    if (cam && !g_rh.bvbo && !g_rh.blobPN.empty()) {
        glGenBuffers(1, &g_rh.bvbo); glGenBuffers(1, &g_rh.bibo);
        glBindBuffer(GL_ARRAY_BUFFER, g_rh.bvbo);
        glBufferData(GL_ARRAY_BUFFER, g_rh.blobPN.size() * 4, g_rh.blobPN.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_rh.bibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, g_rh.blobIdx.size() * 4, g_rh.blobIdx.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    // VRmin OS: tu teclado real, como en visionOS: mientras escribís en el teclado de la Mac (ella avisa con cada tecla),
    // se ve debajo de tus manos (y un rato más, para poder mirarlo). Apoyar las manos en una mesa no lo prende.
    {
        const RealHands::Hand &L = g_rh.h[0], &R = g_rh.h[1];
        bool typing = false;
        // (VRmin OS: si el visor encontró tu teclado, va justo ahí, y lo sigue si lo movés; las manos, solo si no)
        // (o, si no, nuestro detector con las cámaras de VRmin)
        const int policy=kbPolicy.load();
        const bool manual=kbManual.load();
        const bool enabled=policy!=3 && !g_inGameNow && !g_gameActive && g_deskVisible;
        if(manual || !enabled) pauseKeyboardTracker();
        if(!enabled) { g_rh.kbUntil=0; g_rh.kbWaitAt=0; }
        bool metaKb = enabled && !manual && kbTrackUpdate(app, t);
        float kp[3] = {g_kbt.pos[0], g_kbt.pos[1], g_kbt.pos[2]}, ky = g_kbt.yaw, kw = g_kbt.w, kd = g_kbt.d;
        // Reutilizar una localización verificada, nunca proyectar el teclado desde la mirada.
        const double kbNow=nowMs();
        const bool tracking=enabled && !manual;
        if(!tracking) g_rh.kbTrackedUntil=0;
        auto reachable=[&](const float *v) {
            float x=v[0]-app.headPos[0],z=v[2]-app.headPos[2],y=app.headPos[1]-v[1];
            return y>.12f && y<1.15f && x*x+z*z<1.44f;
        };
        // Coordinates are valid only in this XR reference space. An explicit
        // placement request is the only way to move an existing manual anchor.
        static double heldAt=0;
        static float start[3]={},startYaw=0;
        if(kbRearm.exchange(false)) {
            kbPlacement=manual?1:0; heldAt=0; g_rh.kbInit=false;
            g_rh.kbUntil=g_rh.kbTrackedUntil=0;
        }
        if(manual && kbPlacement!=3) {
            const auto &a=L.palmPose.position, &b=R.palmPose.position;
            float dx=b.x-a.x, dz=b.z-a.z, sep=hypotf(dx,dz);
            float pos[]={(a.x+b.x)*.5f,(a.y+b.y)*.5f-.035f,(a.z+b.z)*.5f};
            float yaw=atan2f(-dz,dx);
            if(L.tipOk && R.tipOk) {
                pos[0]=pos[0]*.5f+(L.tip[0]+R.tip[0])*.25f;
                pos[2]=pos[2]*.5f+(L.tip[2]+R.tip[2])*.25f;
            }
            bool ready=enabled && L.active && R.active && L.palmOk && R.palmOk &&
                sep>.095f && sep<.48f && fabsf(a.y-b.y)<.055f && reachable(pos) &&
                app.headPos[1]-pos[1]>.21f && L.pinch<.55f && R.pinch<.55f;
            if(!ready) { heldAt=0; kbPlacement=1; kbProgress=0; }
            else if(!heldAt || hypotf(pos[0]-start[0],pos[2]-start[2])>.027f ||
                    fabsf(pos[1]-start[1])>.021f || fabsf(remainderf(yaw-startYaw,6.2831853f))>.18f) {
                heldAt=kbNow; kbProgress=0; startYaw=yaw; std::copy_n(pos,3,start); kbPlacement=2;
            } else if(kbNow-heldAt>=2000.) {
                std::copy_n(start,3,g_rh.kbPos); g_rh.kbYaw=startYaw;
                g_rh.kbW=std::clamp(sep+.24f,.40f,.60f); g_rh.kbD=.14f;
                g_rh.kbInit=true; g_rh.kbUntil=kbNow+5000.; kbPlacement=3;
                sendLog("[teclado] Posición manual confirmada");
            } else kbProgress=int((kbNow-heldAt)/20.);
        }
        if(manual && enabled && kbPlacement==3 && g_rh.kbInit) {
            std::copy_n(g_rh.kbPos,3,kp);
            ky=g_rh.kbYaw; kw=g_rh.kbW; kd=g_rh.kbD; metaKb=true;
        }
        const bool heldPose=tracking && g_rh.kbInit && kbNow<g_rh.kbTrackedUntil && reachable(g_rh.kbPos);
        if(tracking && !metaKb && !heldPose) metaKb=kbSeeGet(kp,ky,kw,kd);
        if(metaKb && !reachable(kp)) metaKb=false;
        if(metaKb && heldPose) {
            const float dx=kp[0]-g_rh.kbPos[0], dz=kp[2]-g_rh.kbPos[2];
            if(dx*dx+dz*dz>.0324f || fabsf(kp[1]-g_rh.kbPos[1])>.10f) metaKb=false;
        }
        if(metaKb && tracking) g_rh.kbTrackedUntil=kbNow+30000;
        if(!metaKb && heldPose) {
            std::copy_n(g_rh.kbPos,3,kp);
            ky=g_rh.kbYaw; kw=g_rh.kbW; kd=g_rh.kbD;
            metaKb=true;
        }
        // (lo más seguro: la Mac avisa cuando apretás una tecla; las manos dicen dónde está el teclado)
        if(!metaKb) g_kbHandsOn=false;
        const bool macTyping = enabled && nowMs() < g_typingUntil.load();
        if (!manual && macTyping && L.active && R.active && L.palmOk && R.palmOk) {   // (con cualquier forma de ver las manos)
            const XrVector3f &a = L.palmPose.position, &b = R.palmPose.position;
            float dx = b.x - a.x, dz = b.z - a.z, sep = sqrtf(dx * dx + dz * dz);
            float midY = (a.y + b.y) / 2, below = app.headPos[1] - midY;
            typing = sep > 0.06f && sep < 0.6f && fabsf(a.y - b.y) < 0.12f && below > 0.2f && below < 1.0f;
            if(typing && !metaKb) {
                if(g_rh.kbWaitAt<=0) g_rh.kbWaitAt=kbNow;
                typing=kbNow-g_rh.kbWaitAt>=280;
            } else g_rh.kbWaitAt=0;
            if (typing && !metaKb) {
                const float desk = midY - 0.045f;
                if (g_deskY < -50.f) g_deskY = desk; else g_deskY += (desk - g_deskY) * 0.05f;
                std::lock_guard<std::mutex> sl(g_see.lk);
                if (g_see.at > 0 && fabsf(g_see.deskUsed - g_deskY) > 0.03f) g_see.redo = true;
            }
            if (typing && metaKb) g_rh.kbUntil = nowMs() + (policy==0?5000:1450);
            else if (typing) {
                // el centro: entre las palmas y las puntas de los índices (ahí están las teclas), 3 cm más abajo
                float c[3] = {(a.x + b.x) / 2, midY - 0.03f, (a.z + b.z) / 2};
                if (L.tipOk && R.tipOk) { c[0] = c[0] * 0.5f + (L.tip[0] + R.tip[0]) * 0.25f; c[2] = c[2] * 0.5f + (L.tip[2] + R.tip[2]) * 0.25f; }
                float yaw = atan2f(-dz, dx), w = sep + 0.24f;
                // (el teclado no se mueve: casi quieto, no tiembla con los dedos; pero si estaba supuesto o lejos de tus
                //  manos, va directo a su lugar: se esconde un instante y aparece ahí, sin deslizarse desde otro lado)
                const float ex = c[0] - g_rh.kbPos[0], ez = c[2] - g_rh.kbPos[2];
                const bool jump = !g_rh.kbInit || ex * ex + ez * ez > 0.2f * 0.2f;
                float k = jump ? 1.f : 0.04f;
                if (jump && g_rh.kbInit) g_rh.kbFade = 0;
                g_rh.kbWaitAt = 0;
                for (int q = 0; q < 3; q++) g_rh.kbPos[q] += (c[q] - g_rh.kbPos[q]) * k;
                g_rh.kbYaw += remainderf(yaw - g_rh.kbYaw, 6.2831853f) * k;
                g_rh.kbW += (w - g_rh.kbW) * k;
                g_rh.kbInit = true;
                if(tracking && reachable(c)) g_rh.kbTrackedUntil=kbNow+15000;
                g_rh.kbUntil = nowMs() + (policy==0?5000:1450);   // (queda un rato después de dejar de escribir: corto, prende el passthrough de Meta, que gasta batería)
            }
        }
        if (!macTyping || !L.active || !R.active || !L.palmOk || !R.palmOk) g_rh.kbWaitAt = 0;
        if (metaKb) {
            // (se desliza suave si lo movés; si estaba supuesto o lejos, va directo —se esconde un instante y aparece ahí—)
            const float ex = kp[0] - g_rh.kbPos[0], ez = kp[2] - g_rh.kbPos[2];
            const bool jump = !g_rh.kbInit || ex * ex + ez * ez > 0.3f * 0.3f;
            const float k = jump ? 1.f : 0.25f;
            if (jump && g_rh.kbInit && g_rh.kbShown) g_rh.kbFade = 0;
            for (int q = 0; q < 3; q++) g_rh.kbPos[q] += (kp[q] - g_rh.kbPos[q]) * k;
            g_rh.kbYaw += remainderf(ky - g_rh.kbYaw, 6.2831853f) * k;
            g_rh.kbW += (kw - g_rh.kbW) * k;
            g_rh.kbD += (kd - g_rh.kbD) * k;
            g_rh.kbInit = true; g_rh.kbWaitAt = 0;
            // (como en visionOS: con al menos una mano encima del teclado —la palma o la punta del índice, hasta 20 cm
            //  arriba— también se ve, aunque no estés escribiendo; al sacarla, se va al rato)
            const float yw = ky, kr[2] = {cosf(yw), -sinf(yw)}, kf[2] = {-sinf(yw), -cosf(yw)};
            auto over = [&](const float p[3]) {
                const float dx = p[0] - kp[0], dz = p[2] - kp[2], dy = p[1] - kp[1];
                return fabsf(dx * kr[0] + dz * kr[1]) < kw / 2 && fabsf(dx * kf[0] + dz * kf[1]) < kd + 0.02f && dy > -0.03f && dy < 0.14f;
            };
            bool hand = false;
            for (const RealHands::Hand *H : {&L, &R}) {
                if (!H->active) continue;
                const float pp[3] = {H->palmPose.position.x, H->palmPose.position.y, H->palmPose.position.z};
                if ((H->palmOk && over(pp)) || (H->tipOk && over(H->tip))) hand = true;
            }
            // (una pausa encima, así no se prende con una mano que pasa de largo)
            static bool handWas = false;
            static double handSince = 0;
            if (!hand) handSince = 0; else if (handSince <= 0) handSince = nowMs();
            const bool held = hand && nowMs() - handSince > 160;
            if (held != handWas) { handWas = held; sendLog("[teclado] %s", held ? "Una mano encima: se ve" : "Sin manos encima"); }
            g_kbHandsOn = hand;
            if (held && policy==0) g_rh.kbUntil = std::max(g_rh.kbUntil, nowMs() + 5000);
        }
        if(macTyping && metaKb) g_rh.kbUntil=std::max(g_rh.kbUntil,kbNow+(policy==0?5000:1450));
        // Volver a mirar una ubicación conocida no requiere una nueva búsqueda.
        if(policy==0 && metaKb && g_deskVisible && !g_inGameNow && app.headFwd[1]<-.20f) {
            const float dx=kp[0]-app.headPos[0],dy=kp[1]-app.headPos[1],dz=kp[2]-app.headPos[2];
            const float d2=dx*dx+dy*dy+dz*dz;
            const float ahead=dx*app.headFwd[0]+dy*app.headFwd[1]+dz*app.headFwd[2];
            if(ahead>0 && d2<2.25f && ahead*ahead>.91f*d2)
                g_rh.kbUntil=std::max(g_rh.kbUntil,nowMs()+1300.);
        }
        const bool pinned=policy==2 && g_deskVisible && metaKb && !g_inGameNow;
        g_kbWant = enabled && g_rh.kbInit && reachable(g_rh.kbPos) && (metaKb || typing || kbNow<g_rh.kbTrackedUntil) && (macTyping || pinned || (policy==0 && nowMs()<g_rh.kbUntil));   // (pide el passthrough aunque las manos se vean con la cámara de VRmin)
        // (se ve abriendo la sala alrededor del teclado, con el borde difuminado: ver applyKeyboard)
        // (al esconderse, el lugar se recuerda: la próxima vez aparece ahí al toque)
        // (aparece y se va despacio, sin saltos: 0,32 s para aparecer y 0,8 s para irse)
        const bool was = g_rh.kbShown;
        // En Quest el compositor reconstruye el teclado en estéreo para los dos ojos.
        const bool want = g_kbWant && g_rh.kbInit && (app.hasPassthrough ? app.ptRunning : g_camMode);
        const double tn = nowMs();
        const float dt = g_rh.kbFadeAt > 0 ? (float)std::min(0.1, (tn - g_rh.kbFadeAt) / 1000.0) : 0.f;
        g_rh.kbFadeAt = tn;
        g_rh.kbScale+=((kbWide.load()?1.25f:1.f)-g_rh.kbScale)*std::min(1.f,dt*13.f);
        g_rh.kbFade = want ? std::min(1.f, g_rh.kbFade + dt / 0.32f) : std::max(0.f, g_rh.kbFade - dt / 0.8f);
        g_rh.kbShown = g_rh.kbFade > 0.001f && g_rh.kbInit;
        if (was != g_rh.kbShown) sendLog("Teclado real: %s (manos %d %d)", g_rh.kbShown ? "se ve" : "se esconde", (int)L.active, (int)R.active);
    }
}

// ---------------------------------------------------------------------------
// Imagen de las cámaras → textura, y cómo proyectar un punto de la sala sobre esa imagen
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Portal: con la opción activada, dibujás un círculo (con la punta del índice pellizcando, o con la punta del control
// apretando el gatillo) alrededor de algo real, por ejemplo el teclado, y esa zona se ve con la cámara hasta apagarlo.
// ---------------------------------------------------------------------------
struct Portal {
    int state = 0;                  // 0 apagado · 1 esperando que dibujes · 2 visible
    int hand = -1;                  // la mano que está dibujando
    std::vector<float> trail;       // puntos del trazo (x, y, z)
    GLuint vbo = 0, ibo = 0;
    GLsizei n = 0;
    // Lo mismo para las cámaras del Quest: el medio, sin el borde difuminado, en la capa de las manos (así también se ve
    // delante de una ventana). El borde lo abre applyPortal en el lugar
    std::vector<XrVector3f> core;
    XrTriangleMeshFB mesh = XR_NULL_HANDLE;
    XrGeometryInstanceFB geo = XR_NULL_HANDLE;
};
static Portal g_portal;
// VRmin OS: tu teclado real dibujado con la cámara de VRmin (una superficie plana sobre el teclado, con el borde muy
// difuminado), en vez de abrir la sala y mostrar el passthrough de Meta: se ve igual y gasta mucho menos batería
static GLuint g_kbVbo = 0, g_kbIbo = 0;
static GLsizei g_kbN = 0;
static void kbCamMesh() {
    const int NX = 28, NY = 12;
    const float yw = g_rh.kbYaw, R[3] = {cosf(yw), 0, -sinf(yw)}, F[3] = {-sinf(yw), 0, -cosf(yw)};
    const float hx = g_rh.kbW / 2 * g_rh.kbScale, hy = g_rh.kbD * g_rh.kbScale, mx = hx + 0.10f, my = hy + 0.10f;
    const float f0 = g_rh.kbFade, f = f0 * f0 * (3.f - 2.f * f0);
    std::vector<float> v; v.reserve((NX + 1) * (NY + 1) * 7);
    for (int j = 0; j <= NY; j++) for (int i = 0; i <= NX; i++) {
        const float a = -mx + 2 * mx * i / NX, b = -my + 2 * my * j / NY;
        // (la misma forma que la abertura de antes: rectángulo bien redondeado, borde suave sobre todo hacia afuera)
        const float qx = fabsf(a) - hx + 0.12f, qy = fabsf(b) - hy + 0.12f;
        const float sd = sqrtf(std::max(qx, 0.f) * std::max(qx, 0.f) + std::max(qy, 0.f) * std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - 0.12f;
        const float t = std::min(1.f, std::max(0.f, (sd + 0.06f) / 0.16f));
        const float al = (1.f - t * t * (3.f - 2.f * t)) * f;
        v.insert(v.end(), {g_rh.kbPos[0] + R[0] * a + F[0] * b, g_rh.kbPos[1], g_rh.kbPos[2] + R[2] * a + F[2] * b, 0, 1, 0, al});
    }
    if (!g_kbVbo) {
        glGenBuffers(1, &g_kbVbo); glGenBuffers(1, &g_kbIbo);
        std::vector<uint32_t> idx;
        for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++) {
            uint32_t a = j * (NX + 1) + i, b = a + 1, c = a + NX + 1, d = c + 1;
            idx.insert(idx.end(), {a, b, c, b, d, c});
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_kbIbo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
        g_kbN = (GLsizei)idx.size();
    }
    glBindBuffer(GL_ARRAY_BUFFER, g_kbVbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * 4, v.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
static std::atomic<int> g_portalReq{-1};   // pedido desde el menú: 1 activar, 0 desactivar

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetPortal(JNIEnv *, jclass, jboolean on) { g_portalReq = on ? 1 : 0; }

/// Arma la malla del portal a partir del trazo: el plano que mejor sigue el contorno dibujado (acostado sobre la
/// mesa, parado delante tuyo o inclinado), con el borde difuminado
static bool portalBuild() {
    std::vector<float> &t = g_portal.trail;
    size_t n = t.size() / 3;
    if (n < 12) return false;
    double len = 0;
    for (size_t i = 1; i < n; i++) len += sqrt(pow(t[i * 3] - t[i * 3 - 3], 2) + pow(t[i * 3 + 1] - t[i * 3 - 2], 2) + pow(t[i * 3 + 2] - t[i * 3 - 1], 2));
    if (len < 0.3) return false;   // muy chico
    float c[3] = {0, 0, 0};
    for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) c[k] += t[i * 3 + k] / n;
    // Normal del contorno (método de Newell: funciona con lazos cerrados aunque no sean perfectos)
    float nr[3] = {0, 0, 0};
    for (size_t i = 0; i < n; i++) {
        const float *p0 = &t[i * 3], *p1 = &t[((i + 1) % n) * 3];
        nr[0] += (p0[1] - p1[1]) * (p0[2] + p1[2]);
        nr[1] += (p0[2] - p1[2]) * (p0[0] + p1[0]);
        nr[2] += (p0[0] - p1[0]) * (p0[1] + p1[1]);
    }
    float nl = sqrtf(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]);
    if (nl < 1e-5f) { nr[0] = 0; nr[1] = 1; nr[2] = 0; } else for (float &v : nr) v /= nl;
    // Ejes del plano
    float ref[3] = {fabsf(nr[1]) < 0.9f ? 0.f : 1.f, fabsf(nr[1]) < 0.9f ? 1.f : 0.f, 0};
    float U[3] = {ref[1] * nr[2] - ref[2] * nr[1], ref[2] * nr[0] - ref[0] * nr[2], ref[0] * nr[1] - ref[1] * nr[0]};
    float ul = sqrtf(U[0] * U[0] + U[1] * U[1] + U[2] * U[2]);
    for (float &v : U) v /= ul;
    float W[3] = {nr[1] * U[2] - nr[2] * U[1], nr[2] * U[0] - nr[0] * U[2], nr[0] * U[1] - nr[1] * U[0]};
    // remuestrear por ángulo alrededor del centro (así el contorno queda ordenado y cerrado), y suavizar
    const int R = 72;
    std::vector<float> rad(R, 0.f);
    std::vector<int> cnt(R, 0);
    for (size_t i = 0; i < n; i++) {
        float d[3] = {t[i * 3] - c[0], t[i * 3 + 1] - c[1], t[i * 3 + 2] - c[2]};
        float dx = d[0] * U[0] + d[1] * U[1] + d[2] * U[2], dz = d[0] * W[0] + d[1] * W[1] + d[2] * W[2];
        int b = (int)floorf((atan2f(dz, dx) + 3.14159265f) / 6.2831853f * R) % R;
        float r = sqrtf(dx * dx + dz * dz);
        if (r > rad[b]) rad[b] = r;
        cnt[b]++;
    }
    // sectores sin puntos: interpolar con los vecinos
    for (int pass = 0; pass < R; pass++) {
        bool any = false;
        for (int i = 0; i < R; i++) if (!cnt[i]) {
            int a = (i + R - 1) % R, b = (i + 1) % R;
            if (cnt[a] || cnt[b]) { rad[i] = (cnt[a] && cnt[b]) ? (rad[a] + rad[b]) * 0.5f : (cnt[a] ? rad[a] : rad[b]); cnt[i] = -1; any = true; }
        }
        for (int i = 0; i < R; i++) if (cnt[i] < 0) cnt[i] = 1;
        if (!any) break;
    }
    for (int it = 0; it < 3; it++) {
        std::vector<float> o(R);
        for (int i = 0; i < R; i++) o[i] = (rad[(i + R - 1) % R] + 2 * rad[i] + rad[(i + 1) % R]) * 0.25f;
        rad = o;
    }
    const float fade = 0.035f;   // ancho del borde difuminado
    std::vector<float> v;
    auto vert = [&](float a2, float b2, float al) {
        v.insert(v.end(), {c[0] + U[0] * a2 + W[0] * b2, c[1] + U[1] * a2 + W[1] * b2, c[2] + U[2] * a2 + W[2] * b2, nr[0], nr[1], nr[2], al});
    };
    vert(0, 0, 1.f);
    for (int i = 0; i < R; i++) {
        float ang = -3.14159265f + (i + 0.5f) * 6.2831853f / R, cs = cosf(ang), sn = sinf(ang);
        float rin = std::max(0.02f, rad[i] - fade * 0.5f), rout = rad[i] + fade * 0.5f;
        vert(cs * rin, sn * rin, 1.f);
        vert(cs * rout, sn * rout, 0.f);
    }
    std::vector<uint32_t> idx;
    for (int i = 0; i < R; i++) {
        uint32_t a = 1 + i * 2, b = 1 + ((i + 1) % R) * 2;
        idx.insert(idx.end(), {0u, a, b, a, a + 1, b, b, a + 1, b + 1});
    }
    if (!g_portal.vbo) { glGenBuffers(1, &g_portal.vbo); glGenBuffers(1, &g_portal.ibo); }
    glBindBuffer(GL_ARRAY_BUFFER, g_portal.vbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * 4, v.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_portal.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    g_portal.n = (GLsizei)idx.size();
    g_portal.core.clear();
    for (size_t i = 0; i < v.size() / 7; i++) if (v[i * 7 + 6] > 0.5f) g_portal.core.push_back({v[i * 7], v[i * 7 + 1], v[i * 7 + 2]});   // (el centro y la vuelta de adentro)
    return true;
}

/// Pedidos del menú (una vez por cuadro, en el hilo de dibujo)
static void portalUpdate(App &app) {
    int req = g_portalReq.exchange(-1);
    if (req == 1) { g_portal.state = 1; g_portal.hand = -1; g_portal.trail.clear(); g_portal.n = 0; }
    if (req == 0) { g_portal.state = 0; g_portal.hand = -1; g_portal.trail.clear(); g_portal.n = 0; }
    if (req >= 0 && g_portal.geo) {
        if (g_rh.dropGeo) g_rh.dropGeo(g_portal.geo);
        if (g_rh.dropMesh) g_rh.dropMesh(g_portal.mesh);
        g_portal.geo = XR_NULL_HANDLE; g_portal.mesh = XR_NULL_HANDLE;
    }
    if (g_portal.n > 0 && !g_portal.core.empty()) {   // recién dibujado
        std::vector<uint32_t> idx;
        const uint32_t R = (uint32_t)g_portal.core.size() - 1;
        for (uint32_t i = 0; i < R; i++) idx.insert(idx.end(), {0u, 1 + i, 1 + (i + 1) % R});
        XrTriangleMeshCreateInfoFB mci{XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB};
        mci.windingOrder = XR_WINDING_ORDER_UNKNOWN_FB;   // (se ve de los dos lados)
        mci.vertexCount = R + 1; mci.vertexBuffer = g_portal.core.data();
        mci.triangleCount = R; mci.indexBuffer = idx.data();
        XrGeometryInstanceCreateInfoFB gci{XR_TYPE_GEOMETRY_INSTANCE_CREATE_INFO_FB};
        gci.layer = g_rh.layer; gci.baseSpace = app.space; gci.pose.orientation.w = 1; gci.scale = {1, 1, 1};
        XrResult r = XR_SUCCESS;
        if (g_rh.layer && XR_SUCCEEDED(r = g_rh.createMesh(app.session, &mci, &g_portal.mesh))) {
            gci.mesh = g_portal.mesh;
            r = g_rh.createGeo(app.session, &gci, &g_portal.geo);
            if (XR_FAILED(r)) { g_portal.geo = XR_NULL_HANDLE; if (g_rh.dropMesh) g_rh.dropMesh(g_portal.mesh); }
        }
        sendLog("Portal: a la vista (cámaras del Quest, respuesta %d)", (int)r);
        g_portal.core.clear();
    }
}
static void mul4(const float a[16], const float b[16], float out[16]);
/// Abre el lugar donde está el portal, con el borde difuminado: se ve el passthrough que está debajo (como applyKeyboard)
static void applyPortal(App &app, const XrView &view) {
    static GLuint prog = 0;
    if (!prog) {
        prog = glCreateProgram();
        glAttachShader(prog, compileShader(GL_VERTEX_SHADER, "#version 300 es\nlayout(location=0) in vec3 at; layout(location=2) in float open;\nuniform mat4 VP; out float a;\nvoid main() { a = open; gl_Position = VP * vec4(at, 1.); }"));
        glAttachShader(prog, compileShader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float;\nin float a; out vec4 o;\nvoid main() { o = vec4(1. - a * a * (3. - 2. * a)); }"));
        glLinkProgram(prog);
    }
    float P[16], V[16], VP[16];
    projMatrix(view.fov, P); viewMatrix(view.pose, V); mul4(P, V, VP);
    glUseProgram(prog);
    glUniformMatrix4fv(glGetUniformLocation(prog, "VP"), 1, GL_FALSE, VP);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND); glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_portal.vbo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_portal.ibo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 28, (void *)24);
    glDrawElements(GL_TRIANGLES, g_portal.n, GL_UNSIGNED_INT, nullptr);
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

/// Dibujo del portal con una mano: true si el gesto se usó para dibujar (no es un clic)
static bool portalInput(int h, bool byHand, const float aimO[3], bool pressed, bool released, bool overPanel) {
    if (g_portal.state != 1) return false;
    if (g_portal.hand < 0) {
        if (!pressed || overPanel) return false;
        g_portal.hand = h; g_portal.trail.clear();
    }
    if (g_portal.hand != h) return false;
    float p[3];
    if (byHand && g_rh.h[h].tipOk) for (int k = 0; k < 3; k++) p[k] = g_rh.h[h].tip[k];
    else for (int k = 0; k < 3; k++) p[k] = aimO[k];
    std::vector<float> &t = g_portal.trail;
    size_t n = t.size();
    if (n < 3 || hypot(hypot(p[0] - t[n - 3], p[1] - t[n - 2]), p[2] - t[n - 1]) > 0.006) t.insert(t.end(), {p[0], p[1], p[2]});
    if (released) {
        g_portal.hand = -1;
        if (portalBuild()) { g_portal.state = 2; sendLog("Portal: listo (%u puntos)", (unsigned)(t.size() / 3)); javaPortalDone(); }
        else { t.clear(); sendLog("Portal: el trazo fue muy chico, se puede volver a dibujar"); }
    }
    return true;
}

struct CamFrame {
    GLuint tex = 0;
    std::deque<App::Held> held;
    bool have = false;
    double gotMs = 0;
    XrTime xt = 0;
    float sx = 1, sy = 1;          // parte válida de la textura
    float M[12] = {};              // sala → textura (proyectiva, 3 filas de 4, por filas)
    int frames = 0;
};
static CamFrame g_cf[2];
static bool g_camOpenTried = false;
static GLuint g_camProg = 0, g_camVao = 0;
static GLint cCam2 = -1, cTex2 = -1, cUse2 = -1, cLim2 = -1;
static GLint cOnlyOver = -1, cNRect = -1, cRc = -1, cRa = -1, cRb = -1;
static bool panelShown(const UiPanel *p);
static float revealAmount(App &app);
static bool fixedScreenEnv();
static GLint cVP = -1, cMdl = -1, cCam = -1, cEye = -1, cSrgb = -1, cDepthOnly = -1, cLim = -1, cTex = -1, cFadeP = -1, cFadeD = -1, cSat = -1, cSoft = -1, cFlat = -1;
static std::atomic<float> g_handSat{0.8f};    // saturación de las manos (ajuste del usuario)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetHandSat(JNIEnv *, jclass, jfloat s) { g_handSat = std::max(0.f, std::min(2.f, (float)s)); }

static void camInitGL() {
    const char *vs = R"(#version 300 es
layout(location = 0) in vec3 pos;
layout(location = 1) in vec3 nrm;
layout(location = 2) in float va;
uniform mat4 VP;
uniform mat4 Mdl;
uniform mat4 Cam;
uniform mat4 Cam2;
out float alphaV;
out vec3 cc;
out vec3 cc2;
out vec3 wn;
out vec3 wp;
invariant gl_Position;
void main() {
    vec4 w = Mdl * vec4(pos, 1.0);
    wp = w.xyz;
    alphaV = va;
    wn = mat3(Mdl) * nrm;
    cc = (Cam * w).xyz;
    cc2 = (Cam2 * w).xyz;
    gl_Position = VP * w;
})";
    const char *fs = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES cam;
uniform samplerExternalOES cam2;   // la otra cámara: cubre lo que la primera no ve (más campo, sin cortes)
uniform float use2;
uniform vec2 lim2;
uniform vec3 eye;
uniform float srgb;
uniform float depthOnly;   // 1: solo profundidad · 2: solo transparencia · 0: solo color
uniform vec2 lim;
uniform vec4 fadeP;        // antebrazo: desde dónde (xyz) y hasta qué largo (w) se ve
uniform vec3 fadeD;
uniform float sat;         // saturación (el usuario la ajusta)
uniform float soft;        // suavidad del borde (0 a 1)
uniform float flatSurf;    // 1: superficie plana (portal): sin borde por ángulo, solo el difuminado propio
uniform float onlyOver;    // 1: sala passthrough: solo se dibuja delante de una pantalla (afuera ya se ve tu mano real)
uniform vec3 dialFwd;      // (con la perilla a medias: donde se ve la sala, la mano sí; donde se ve tu cuarto, solo sobre una pantalla)
uniform float dialAng;
uniform float kbOn;        // VRmin OS: tu teclado real se ve: encima de él, la mano real (no la dibujada)
uniform vec3 kbC, kbR, kbF;
uniform vec2 kbH;
uniform int nRect;
uniform vec3 rc[12];       // pantallas: centro, medio ancho (eje x) y media altura (eje y)
uniform vec3 ra[12];
uniform vec3 rb[12];
in float alphaV;
in vec3 cc;
in vec3 cc2;
in vec3 wn;
in vec3 wp;
out vec4 color;
// (VRmin OS) cuánto queda de la mano dibujada en ese punto: sobre tu teclado real no se dibuja (ahí está tu mano real)
float kbKeep() {
    if (kbOn <= 0.0 || flatSurf > 0.5) return 1.0;
    vec3 dv = wp - eye;
    if (dv.y >= -0.001) return 1.0;
    vec3 p = eye + dv * ((kbC.y - eye.y) / dv.y) - kbC;
    vec2 q = abs(vec2(dot(p, kbR), dot(p, kbF))) - kbH + 0.12;
    float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.12;
    return 1.0 - (1.0 - smoothstep(-0.06, 0.10, sd)) * kbOn;
}
void main() {
    if (depthOnly > 0.5 && depthOnly < 1.5) {
        if (kbKeep() < 0.5) discard;
        color = vec4(0.0); return;
    }
    // borde de la imagen de cada cámara: se desvanece de a poco (arriba, más ancho: ahí la cámara ve menos que vos)
    vec2 uv = cc.z > 0.001 ? cc.xy / cc.z : vec2(-1.0);
    float w1 = cc.z > 0.001 ? smoothstep(0.0, 0.015 * lim.x, uv.x) * smoothstep(0.0, 0.02 * lim.y, uv.y)
                            * (1.0 - smoothstep(lim.x * 0.985, lim.x, uv.x)) * (1.0 - smoothstep(lim.y * 0.98, lim.y, uv.y)) : 0.0;
    vec2 uv2 = cc2.z > 0.001 ? cc2.xy / cc2.z : vec2(-1.0);
    float w2 = (use2 > 0.5 && cc2.z > 0.001) ? smoothstep(0.0, 0.015 * lim2.x, uv2.x) * smoothstep(0.0, 0.02 * lim2.y, uv2.y)
                            * (1.0 - smoothstep(lim2.x * 0.985, lim2.x, uv2.x)) * (1.0 - smoothstep(lim2.y * 0.98, lim2.y, uv2.y)) : 0.0;
    float inImg = max(w1, w2);
    if (inImg <= 0.001) discard;
    vec3 dirN = normalize(wp - eye);
    float placeHere = 1.0 - smoothstep(dialAng - 0.75, dialAng, acos(clamp(dot(dirN, dialFwd), -1.0, 1.0)));
    if (onlyOver > 0.5 && placeHere < 0.5) {
        // ¿hay una pantalla detrás de este punto (entre el punto y lo que está atrás)? si no, no se dibuja
        vec3 dir = wp - eye;
        bool over = false;
        for (int i = 0; i < 12; i++) {
            if (i >= nRect) break;
            vec3 nn = cross(ra[i], rb[i]);
            float den = dot(dir, nn);
            if (abs(den) < 1e-6) continue;
            float t = dot(rc[i] - eye, nn) / den;
            if (t < 1.0) continue;
            vec3 h = eye + dir * t - rc[i];
            float u = dot(h, ra[i]) / dot(ra[i], ra[i]), w = dot(h, rb[i]) / dot(rb[i], rb[i]);
            if (abs(u) <= 1.0 && abs(w) <= 1.0) { over = true; break; }
        }
        if (!over) discard;
    }
    // borde difuminado: donde la superficie se ve de costado (el contorno de la mano), se vuelve transparente
    vec3 n = normalize(wn);
    vec3 v = normalize(eye - wp);
    // (VRmin OS: apenas más suave que antes: el borde se veía muy duro)
    float ndv = abs(dot(n, v));
    float e0 = 0.0, e1 = 0.14 + 0.18 * soft + min(0.07, fwidth(ndv));
    float a = flatSurf > 0.5 ? alphaV * inImg
                             : smoothstep(e0, e1, ndv) * inImg;   // borde difuminado
    a *= 1.0 - smoothstep(fadeP.w - 0.045, fadeP.w, dot(wp - fadeP.xyz, fadeD));   // final del antebrazo, difuminado
    a *= kbKeep();   // (la misma forma que el teclado: ahí se ve tu mano real)
    if (depthOnly > 1.5) { color = vec4(0.0, 0.0, 0.0, a); return; }
    // color: mezcla de las dos cámaras según cuánto ve cada una ese punto
    // color: una sola cámara (la de este ojo); la otra solo donde la primera no ve (así no se ve doble)
    float k1 = w2 > 0.0 ? smoothstep(0.0, 0.35, w1) : 1.0;
    vec3 c = mix(w2 > 0.0 ? texture(cam2, uv2).rgb : vec3(0.0), w1 > 0.0 ? texture(cam, uv).rgb : vec3(0.0), k1);
    // la imagen de la cámara llega con el rango de colores estirado (más contraste y saturación): volverlo al real
    c = c * (219.0 / 255.0) + 16.0 / 255.0;
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    c = clamp(mix(vec3(l), c, sat), 0.0, 1.0);
    if (srgb > 0.5) c = pow(c, vec3(2.2));
    color = vec4(c, 1.0);
})";
    g_camProg = glCreateProgram();
    glAttachShader(g_camProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(g_camProg, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(g_camProg);
    GLint ok = 0; glGetProgramiv(g_camProg, GL_LINK_STATUS, &ok);
    if (!ok) { char log[512]; glGetProgramInfoLog(g_camProg, sizeof log, nullptr, log); LOGE("Programa de la cámara: %s", log); sendLog("Manos con cámara: el programa de dibujo falló (%s)", log); }
    cVP = glGetUniformLocation(g_camProg, "VP"); cMdl = glGetUniformLocation(g_camProg, "Mdl"); cCam = glGetUniformLocation(g_camProg, "Cam");
    cEye = glGetUniformLocation(g_camProg, "eye"); cSrgb = glGetUniformLocation(g_camProg, "srgb"); cDepthOnly = glGetUniformLocation(g_camProg, "depthOnly");
    cLim = glGetUniformLocation(g_camProg, "lim"); cTex = glGetUniformLocation(g_camProg, "cam");
    cSat = glGetUniformLocation(g_camProg, "sat");
    cOnlyOver = glGetUniformLocation(g_camProg, "onlyOver"); cNRect = glGetUniformLocation(g_camProg, "nRect");
    cRc = glGetUniformLocation(g_camProg, "rc"); cRa = glGetUniformLocation(g_camProg, "ra"); cRb = glGetUniformLocation(g_camProg, "rb");
    cSoft = glGetUniformLocation(g_camProg, "soft");
    cFlat = glGetUniformLocation(g_camProg, "flatSurf");
    cCam2 = glGetUniformLocation(g_camProg, "Cam2"); cTex2 = glGetUniformLocation(g_camProg, "cam2");
    cUse2 = glGetUniformLocation(g_camProg, "use2"); cLim2 = glGetUniformLocation(g_camProg, "lim2");
    cFadeP = glGetUniformLocation(g_camProg, "fadeP"); cFadeD = glGetUniformLocation(g_camProg, "fadeD");
    glGenVertexArrays(1, &g_camVao);
    for (int e = 0; e < 2; e++) {
        glGenTextures(1, &g_cf[e].tex);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, g_cf[e].tex);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
}

/// Durante un juego sin manos, las cámaras dejan de mandar imágenes (y vuelven al salir)
static double g_camActiveSince = 0;   // desde cuándo las cámaras tienen que estar mandando imágenes
static std::atomic<int> g_runningCameras{0};
static bool g_camActive = true;   // (las cámaras mandando imágenes; pausadas no gastan batería)
// (both: las dos cámaras; si no, solo la izquierda y los dos ojos la usan: con el ahorro de batería, gasta la mitad)
static void camSetActive(bool on, bool both) {
    if (on && !g_camActive) g_camActiveSince = nowMs();
    g_camActive = on;
    for (int i = 0; i < 2; i++) {
        CamEye &E = g_cam[i];
        const bool want = on && (i == 0 || both);
        if (!E.ok || !E.ses || want == E.repeating) continue;
        const auto status = want ? ACameraCaptureSession_setRepeatingRequest(E.ses, nullptr, 1, &E.req, nullptr)
                                 : ACameraCaptureSession_stopRepeating(E.ses);
        if (status == ACAMERA_OK) E.repeating = want;
    }
    g_runningCameras = int(g_cam[0].ok && g_cam[0].repeating) + int(g_cam[1].ok && g_cam[1].repeating);
}

/// Una vez por cuadro: abre las cámaras (si hay permiso), toma la última imagen de cada una y calcula su proyección
static void camFrameUpdate(App &app, XrTime now) {
    g_camMode = false;
    if (g_camAllowed.load() == 1 && !g_camOpenTried && g_realHands) {
        g_camOpenTried = true;
        camOpen();
        sendLog("Manos con cámara: %s", g_camStatus);
    }
    // Después de que el visor estuvo apagado (o lo dejaste un rato), a veces las cámaras dejan de mandar imágenes y las
    // manos no se ven más: si hace 3 s que no llega ninguna, se cierran y se vuelven a abrir (como mucho cada 5 s)
    {
        static double lastReopen = 0;
        const double t = nowMs();
        double last = std::max(g_camActiveSince, std::max(g_cf[0].gotMs, g_cf[1].gotMs));
        if (last <= 0) g_camActiveSince = last = t;
        const bool wasWorking = g_cf[0].frames > 0 || g_cf[1].frames > 0;
        if (g_camOpenTried && g_camActive && wasWorking && t - last > 3000 && t - lastReopen > 5000) {
            lastReopen = t;
            for (CamFrame &F : g_cf) {
                while (!F.held.empty()) { app.destroyImage(app.display, F.held.front().egl); AImage_delete(F.held.front().img); F.held.pop_front(); }
                F.have = false;
            }
            camClose();
            g_camOpenTried = false;
            g_camActiveSince = t;
            sendLog("Manos con cámara: las cámaras dejaron de mandar imágenes; las vuelvo a abrir");
        }
    }
    if (!g_cam[0].ok && !g_cam[1].ok) return;
    if (!g_camProg) camInitGL();
    for (int e = 0; e < 2; e++) {
        CamEye &E = g_cam[e];
        CamFrame &F = g_cf[e];
        if (!E.ok || !E.rd) continue;
        AImage *img = nullptr;
        if (AImageReader_acquireLatestImage(E.rd, &img) != AMEDIA_OK || !img) continue;
        AHardwareBuffer *hb = nullptr;
        if (AImage_getHardwareBuffer(img, &hb) != AMEDIA_OK || !hb) { AImage_delete(img); continue; }
        int64_t ts = 0;
        AImage_getTimestamp(img, &ts);
        AHardwareBuffer_Desc desc{};
        AHardwareBuffer_describe(hb, &desc);
        AImageCropRect crop{0, 0, E.w, E.h};
        AImage_getCropRect(img, &crop);
        const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
        EGLImageKHR egl = app.createImage(app.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, app.getClientBuffer(hb), attr);
        if (egl == EGL_NO_IMAGE_KHR) { AImage_delete(img); continue; }
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, F.tex);
        app.imageTarget(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)egl);
        F.held.push_back({img, egl});
        while (F.held.size() > 3) { app.destroyImage(app.display, F.held.front().egl); AImage_delete(F.held.front().img); F.held.pop_front(); }
        F.sx = desc.width ? (float)std::max(1, crop.right) / (float)desc.width : 1.f;
        F.sy = desc.height ? (float)std::max(1, crop.bottom) / (float)desc.height : 1.f;
        // cuándo se tomó (en el reloj de OpenXR)
        int64_t mono = camToMonotonic(E, ts);
        XrTime xt = mono;
        if (g_rh.toXrTime) {
            timespec tsp{}; tsp.tv_sec = (time_t)(mono / 1000000000LL); tsp.tv_nsec = (long)(mono % 1000000000LL);
            XrTime o = 0;
            if (XR_SUCCEEDED(g_rh.toXrTime(app.instance, &tsp, &o))) xt = o;
        }
        if (xt <= 0 || xt > now || now - xt > 300000000LL) xt = now;   // (si el reloj no tiene sentido, usar el de ahora)
        // dónde estaba la cabeza en ese momento
        XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if (!app.viewSpace || XR_FAILED(xrLocateSpace(app.viewSpace, app.space, xt, &hl)) || (hl.locationFlags & need) != need) {
            if (!app.viewSpace || XR_FAILED(xrLocateSpace(app.viewSpace, app.space, now, &hl)) || (hl.locationFlags & need) != need) continue;
        }
        // sala → cámara: p_cam = R(r) · (R(cabeza)ᵀ · (p − cabeza) − t)   (cámara: x a la derecha, y hacia abajo, z hacia adelante)
        float RH[9], RC[9];
        quatToMat(hl.pose.orientation, RH);
        quatToMat(XrQuaternionf{E.r[0], E.r[1], E.r[2], E.r[3]}, RC);
        float A[9];   // A = RC · RHᵀ   (column-major: A[c*3+r])
        for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) {
            float sum = 0;
            for (int k = 0; k < 3; k++) sum += RC[k * 3 + r] * RH[k * 3 + c];   // RC[r][k] · RHᵀ[k][c] = RC[r][k] · RH[c][k]
            A[c * 3 + r] = sum;
        }
        const float hp[3] = {hl.pose.position.x, hl.pose.position.y, hl.pose.position.z};
        float b[3];
        for (int r = 0; r < 3; r++) {
            float rt = RC[r] * E.t[0] + RC[3 + r] * E.t[1] + RC[6 + r] * E.t[2];
            b[r] = -(A[r] * hp[0] + A[3 + r] * hp[1] + A[6 + r] * hp[2]) - rt;
        }
        // cámara → textura: la imagen pedida es el centro del sensor, escalado
        float sc = std::min((float)E.sensW / E.w, (float)E.sensH / E.h);
        float cw = E.w * sc, ch = E.h * sc, ox = (E.sensW - cw) * 0.5f, oy = (E.sensH - ch) * 0.5f;
        const float K[3][3] = {{E.fx / cw * F.sx, E.sk / cw * F.sx, (E.cx - ox) / cw * F.sx},
                               {0, E.fy / ch * F.sy, (E.cy - oy) / ch * F.sy},
                               {0, 0, 1}};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) F.M[r * 4 + c] = K[r][0] * A[c * 3 + 0] + K[r][1] * A[c * 3 + 1] + K[r][2] * A[c * 3 + 2];
            F.M[r * 4 + 3] = K[r][0] * b[0] + K[r][1] * b[1] + K[r][2] * b[2];
        }
        F.xt = xt;
        F.have = true;
        F.gotMs = nowMs();
        F.frames++;

    }
    double t = nowMs();
    for (int i = 0; i < 2; ++i)
        g_camFresh[i] = g_cam[i].repeating && g_cf[i].have && g_cf[i].tex && t - g_cf[i].gotMs < 160;
    g_camMode = g_realHands && g_camProg && (g_camFresh[0] || g_camFresh[1]);
    g_camT = g_camFresh[0] ? g_cf[0].xt : g_camFresh[1] ? g_cf[1].xt : 0;
}

// ---------------------------------------------------------------------------
// VRmin OS: nuestro detector de teclados y notebooks (ver kbdetect.h), con las cámaras de VRmin. Una o dos veces por
// segundo se copia en chiquito (416 × 416) la imagen de la cámara, derecha (arriba es arriba), y en otro hilo se buscan
// teclados y notebooks. Cada recuadro se pasa a la sala con la proyección de esa imagen: su borde de abajo es el frente,
// apoyado en la mesa. De una notebook, el teclado está 12 cm más atrás y la pantalla arriba: ahí va el botón para
// conectarte a la Mac, como en visionOS.
// ---------------------------------------------------------------------------
static bool g_seeWant = false;          // (el detector quiere las cámaras prendidas)
static const int MAC_BTN_ID = 0x2FFFFFB5;   // el botón «Connect» arriba de tu Mac (no 0xB1: ese es el menú de efectos)
static float g_macBtnPos[3] = {0, 0, 0};
static bool g_macBtnShown = false;
static std::atomic<int64_t> macTapMs{0};
// Posición local de esta sesión. Nunca persistir coordenadas de un espacio recentrado.
static std::atomic<bool> macPinned{false};
#include "room_pins.h"
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeMacTiming(JNIEnv *, jclass, jboolean start) {
    roomPins::select(start);
    macTapMs.store(start ? (int64_t)nowMs() : 0);
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeRememberStation(JNIEnv *, jclass, jboolean closing) {
    roomPins::remember(closing);
}
static void restoreStationSize(UiPanel *p) {
    const auto &l=roomPins::layout;
    if(roomPins::active.id<0 || fixedScreenEnv() || l.height<=0 || p->hm<=0) return;
    float aspect=p->wm/p->hm;
    p->hm=l.height; p->wm=aspect*l.height;
    if(p->cw>0) p->mpp=p->wm/p->cw;
    if(fabsf(aspect-l.aspect)<.035f) p->curveAmt=l.curve;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VrActivity_nativeWallPin(JNIEnv *, jclass, jint mode) {
    if(mode<0) return roomPins::wallOn.load();
    roomPins::wallAction=mode?1:-1;
    return mode!=0;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VrActivity_nativeMacPin(JNIEnv *, jclass, jint mode) {
    if(mode<0) return macPinned.load();
    if(mode && !roomPins::hasRoom.load()) return false;
    roomPins::action=mode?1:-1;
    return mode!=0;
}

/// Un punto de la imagen (u, v de la textura) sobre un plano de la sala (n·X = d), con la proyección M de esa imagen
static bool seeOnPlane(const float M[12], float u, float v, const float n[3], float d, float out[3]) {
    float A[3][4];
    for (int k = 0; k < 4; k++) { A[0][k] = M[k] - u * M[8 + k]; A[1][k] = M[4 + k] - v * M[8 + k]; }
    A[2][0] = n[0]; A[2][1] = n[1]; A[2][2] = n[2]; A[2][3] = -d;
    auto det3 = [](float a, float b, float c, float d, float e, float f, float g, float h, float i) { return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g); };
    const float D = det3(A[0][0], A[0][1], A[0][2], A[1][0], A[1][1], A[1][2], A[2][0], A[2][1], A[2][2]);
    if (fabsf(D) < 1e-9f) return false;
    const float b0 = -A[0][3], b1 = -A[1][3], b2 = -A[2][3];
    out[0] = det3(b0, A[0][1], A[0][2], b1, A[1][1], A[1][2], b2, A[2][1], A[2][2]) / D;
    out[1] = det3(A[0][0], b0, A[0][2], A[1][0], b1, A[1][2], A[2][0], b2, A[2][2]) / D;
    out[2] = det3(A[0][0], A[0][1], b0, A[1][0], A[1][1], b1, A[2][0], A[2][1], b2) / D;
    return M[8] * out[0] + M[9] * out[1] + M[10] * out[2] + M[11] > 0;   // (delante de la cámara)
}

/// Lo que encontró el detector, si es reciente: el teclado (centro de las teclas, giro y ancho)
static bool kbSeeGet(float p[3], float &yaw, float &w, float &d) {
    std::lock_guard<std::mutex> l(g_see.lk);
    // Al trabajar, una detección vieja no debe volver a fijar una posición descartada.
    if (g_see.redo || g_see.at <= 0 || nowMs() - g_see.at > (g_deskVisible?30000:600000)) return false;
    for (int k = 0; k < 3; k++) p[k] = g_see.kb[k];
    yaw = g_see.yaw; w = g_see.w; d = g_see.d;
    return true;
}

static void kbSeeUpdate(App &app) {
    if(g_inGameNow || g_gameActive) {
        g_seeWant=false;
        if(g_macBtnShown) { g_macBtnShown=false; javaMacButton(false); }
        return;
    }
    const double now = nowMs();
    bool tvOpen = false;
    { std::lock_guard<std::mutex> l(g_uiLock); for (UiPanel *p : g_ui) if (p->tv && !p->dead) tvOpen = true; }
    // (las cámaras, para buscar: mirando hacia abajo sin la pantalla de la Mac —tu Mac, para el botón—, o escribiendo
    //  cuando el visor no encontró el teclado por su cuenta)
    const bool down = app.headFwd[1] < -0.2f;
    const bool roomSeen = g_env == 3 || g_envBlend.load() <= 0.5f;   // (con el espacio a más de la mitad, el botón no aparece)
    double seenAge; { std::lock_guard<std::mutex> l(g_see.lk); seenAge = g_see.at > 0 && !g_see.redo ? now - g_see.at : 1e12; }
    const bool sv = g_saver.load();   // (ahorro de batería: no prende las cámaras solo para buscar)
    // En el escritorio, buscar al mirar abajo y luego descansar hasta que vuelva
    // a mirar, o hasta la primera tecla. Evitar captura continua sobre una mesa vacía.
    static double downAt = 0;
    if (!down) downAt = 0;
    else if (downAt == 0) downAt = now;
    const bool search = !sv && down && now-downAt<2400 && (!tvOpen || now>=g_rh.kbTrackedUntil) && (seenAge>60000 || (!tvOpen && roomSeen));
    // Keep the separate laptop connection shortcut when the desktop is closed.
    const int policy=kbPolicy.load();
    const bool pinnedMac = macPinned.load();
    const bool scan=!(tvOpen && kbManual.load()) && search && (tvOpen || !pinnedMac) && (!tvOpen || policy==0 || policy==2);
    const bool refresh=!kbManual.load() && policy!=3 && !sv && seenAge>15000 && now>=g_rh.kbTrackedUntil &&
        down && now-downAt<2400 && (g_kbWant || now<g_typingUntil.load());
    g_seeWant = !g_inGameNow && (scan || refresh) && !(g_kbt.found && now - g_kbt.seenAt < 2000);
    // el botón de conectar: con una notebook a la vista hace poco y la pantalla de la Mac cerrada
    {
        float top[3]; double topAt;
        { std::lock_guard<std::mutex> l(g_see.lk); for (int k = 0; k < 3; k++) top[k] = g_see.top[k]; topAt = g_see.topAt; }
        const bool show = !tvOpen && !g_inGameNow && roomSeen && (pinnedMac || (topAt > 0 && now - topAt < (g_macBtnShown ? 5000 : 2500)));
        if (!pinnedMac && topAt > 0) for (int k = 0; k < 3; k++) g_macBtnPos[k] = top[k];
        if (show != g_macBtnShown) { g_macBtnShown = show; javaMacButton(show); sendLog("[teclado] Botón para conectar a la Mac: %s", show ? "se ve" : "se va"); }
    }
    // Evitar la lectura GPU y la detección cuando solo se usan las cámaras para las manos.
    if (!g_seeWant) return;
    if (!g_see.tried) {
        g_see.tried = true;
        g_see.loaded = kbDetectLoad(app.android->activity->assetManager);
        sendLog("[teclado] Detector propio: %s", g_see.loaded ? "listo" : "no se pudo cargar");
    }
    if (!g_see.loaded) return;
    if (now - g_see.logAt > 60000 && g_see.runs > 0) {
        sendLog("[teclado] Detector: %d búsquedas en el último minuto, %.0f ms cada una, encontró en %d", g_see.runs, g_see.msSum / g_see.runs, g_see.hits);
        g_see.logAt = now; g_see.runs = 0; g_see.hits = 0; g_see.msSum = 0;
    }
    const CamFrame &F = g_cf[0];
    if (!F.have || !F.tex || now - F.gotMs > 300 || (g_kbt.found && now - g_kbt.seenAt < 2000)) return;
    // Búsqueda rápida al empezar a escribir. Sin lecturas GPU mientras la ubicación siga vigente.
    const double interval = seenAge < 600000 ? (sv ? 6000 : 3000)
                          : (g_kbWant ? 750 : (sv ? 1500 : 900));
    if (now - g_see.lastRun < interval) return;
    const int S = kbDetectSize();
    if (!g_see.prog) {
        const char *vs = R"(#version 300 es
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0; gl_Position = vec4(p, 0.0, 1.0); })";
        const char *fs = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES cam;
uniform vec2 base, ax, ay;
uniform float S;
out vec4 o;
void main() { vec2 p = gl_FragCoord.xy / S; o = texture(cam, base + p.x * ax + p.y * ay); })";
        g_see.prog = glCreateProgram();
        glAttachShader(g_see.prog, compileShader(GL_VERTEX_SHADER, vs));
        glAttachShader(g_see.prog, compileShader(GL_FRAGMENT_SHADER, fs));
        glLinkProgram(g_see.prog);
        g_see.uBase = glGetUniformLocation(g_see.prog, "base"); g_see.uAx = glGetUniformLocation(g_see.prog, "ax");
        g_see.uAy = glGetUniformLocation(g_see.prog, "ay"); g_see.uS = glGetUniformLocation(g_see.prog, "S");
        glGenTextures(1, &g_see.tex);
        glBindTexture(GL_TEXTURE_2D, g_see.tex);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, S, S);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &g_see.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_see.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_see.tex, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    float M[12]; for (int k = 0; k < 12; k++) M[k] = F.M[k];
    // la imagen, derecha: hacia dónde van tu derecha y abajo en la textura
    auto proj = [&](const float P[3], float uv[2]) {
        const float z = M[8] * P[0] + M[9] * P[1] + M[10] * P[2] + M[11];
        if (z < 1e-4f) return false;
        uv[0] = (M[0] * P[0] + M[1] * P[1] + M[2] * P[2] + M[3]) / z; uv[1] = (M[4] * P[0] + M[5] * P[1] + M[6] * P[2] + M[7]) / z;
        return true;
    };
    float fh[2] = {app.headFwd[0], app.headFwd[2]}, fl = sqrtf(fh[0] * fh[0] + fh[1] * fh[1]);
    if (fl < 1e-3f) return;
    fh[0] /= fl; fh[1] /= fl;
    const float P0[3] = {app.headPos[0] + fh[0] * 0.6f, app.headPos[1] - 0.3f, app.headPos[2] + fh[1] * 0.6f};
    const float Pr[3] = {P0[0] - fh[1] * 0.1f, P0[1], P0[2] + fh[0] * 0.1f}, Pd[3] = {P0[0], P0[1] - 0.1f, P0[2]};
    float u0[2], ur[2], ud[2];
    if (!proj(P0, u0) || !proj(Pr, ur) || !proj(Pd, ud)) return;
    const float dr[2] = {ur[0] - u0[0], ur[1] - u0[1]}, dd[2] = {ud[0] - u0[0], ud[1] - u0[1]};
    float ax[2], ay[2];
    if (fabsf(dr[0]) >= fabsf(dr[1])) { ax[0] = dr[0] >= 0 ? F.sx : -F.sx; ax[1] = 0; ay[0] = 0; ay[1] = dd[1] >= 0 ? F.sy : -F.sy; }
    else { ax[0] = 0; ax[1] = dr[1] >= 0 ? F.sy : -F.sy; ay[0] = dd[0] >= 0 ? F.sx : -F.sx; ay[1] = 0; }
    const float base[2] = {(ax[0] < 0 || ay[0] < 0) ? F.sx : 0.f, (ax[1] < 0 || ay[1] < 0) ? F.sy : 0.f};
    // copiarla en chiquito y leerla
    GLint prevFbo = 0, vp[4]; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo); glGetIntegerv(GL_VIEWPORT, vp);
    glBindFramebuffer(GL_FRAMEBUFFER, g_see.fbo);
    glViewport(0, 0, S, S);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glUseProgram(g_see.prog);
    glUniform2f(g_see.uBase, base[0], base[1]); glUniform2f(g_see.uAx, ax[0], ax[1]); glUniform2f(g_see.uAy, ay[0], ay[1]);
    glUniform1f(g_see.uS, (float)S);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, F.tex);
    glUniform1i(glGetUniformLocation(g_see.prog, "cam"), 0);
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    std::vector<uint8_t> px((size_t)S * S * 4);
    glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, px.data());   // (fila 0 = arriba de la imagen)
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    g_see.lastRun = now;
    // la mesa: de tus manos al escribir; si no, donde suele estar sentado
    const float desk = g_deskY > -50.f ? g_deskY : app.headPos[1] - 0.55f;
    const float head[3] = {app.headPos[0], app.headPos[1], app.headPos[2]};
    std::array<float, 2> B = {base[0], base[1]}, AX = {ax[0], ax[1]}, AY = {ay[0], ay[1]};
    std::array<float, 12> Mc; for (int k = 0; k < 12; k++) Mc[k] = M[k];
    kbDetectStart(std::move(px), [Mc, B, AX, AY, desk, head](const std::vector<KbBox> &boxes, double ms) {
        auto uvOf = [&](float x, float y, float &u, float &v) { u = B[0] + x * AX[0] + y * AY[0]; v = B[1] + x * AX[1] + y * AY[1]; };
        const float up[3] = {0, 1, 0};
        bool got = false; float bestD = 1e9f;
        float kb[3] = {0, 0, 0}, yaw = 0, w = 0, dd = 0.14f, top[3] = {0, 0, 0}; bool hasTop = false; int kind = 0; float score = 0;
        bool anyLaptop = false;
        for (const KbBox &b : boxes) if (b.kind == 1 && b.score >= 0.4f) anyLaptop = true;
        for (const KbBox &b : boxes) {
            if (b.score < (b.kind == 1 ? 0.4f : 0.5f) || (anyLaptop && b.kind == 0)) continue;   // (VRmin OS: la notebook primero)
            float u, v, FL[3], FR[3];
            uvOf(b.x1, b.y2, u, v); if (!seeOnPlane(Mc.data(), u, v, up, desk, FL)) continue;
            uvOf(b.x2, b.y2, u, v); if (!seeOnPlane(Mc.data(), u, v, up, desk, FR)) continue;
            const float Fm[3] = {(FL[0] + FR[0]) / 2, desk, (FL[2] + FR[2]) / 2};
            const float W = sqrtf((FR[0] - FL[0]) * (FR[0] - FL[0]) + (FR[2] - FL[2]) * (FR[2] - FL[2]));
            float f[2] = {Fm[0] - head[0], Fm[2] - head[2]};
            const float dist = sqrtf(f[0] * f[0] + f[1] * f[1]);
            if (dist < 0.1f || dist > 1.3f || W < 0.18f || W > 0.7f) continue;   // (algo que no puede ser tu teclado)
            f[0] /= dist; f[1] /= dist;
            if (dist >= bestD) continue;   // (el más cercano: el que usás)
            const float r[2] = {-f[1], f[0]};
            float c[3];
            float hd;
            if (b.kind == 1) {   // notebook: teclado y trackpad, del frente hasta 21 cm atrás; su pantalla, arriba, detrás de la base
                for (int k = 0; k < 3; k += 2) c[k] = Fm[k] + f[k / 2] * 0.105f;
                hd = 0.13f;
                c[1] = desk + 0.015f;
                const float back[3] = {Fm[0] + f[0] * 0.21f, desk, Fm[2] + f[1] * 0.21f}, n[3] = {f[0], 0, f[1]};
                float T[3];
                uvOf((b.x1 + b.x2) / 2, b.y1, u, v);
                hasTop = seeOnPlane(Mc.data(), u, v, n, n[0] * back[0] + n[2] * back[2], T) && T[1] > desk + 0.1f && T[1] < desk + 0.5f;
                if (!hasTop) { T[0] = back[0]; T[1] = desk + 0.22f; T[2] = back[2]; hasTop = true; }
                for (int k = 0; k < 3; k++) top[k] = T[k];
                w = std::clamp(W + 0.025f, 0.32f, 0.40f);
            } else {             // teclado suelto: entre su frente y su fondo (los dos sobre la mesa)
                float BL[3], BR[3];
                uvOf(b.x1, b.y1, u, v); const bool okL = seeOnPlane(Mc.data(), u, v, up, desk, BL);
                uvOf(b.x2, b.y1, u, v); const bool okR = seeOnPlane(Mc.data(), u, v, up, desk, BR);
                float D = 0.13f;
                if (okL && okR) D = std::min(0.25f, std::max(0.08f, (((BL[0] + BR[0]) / 2 - Fm[0]) * f[0] + ((BL[2] + BR[2]) / 2 - Fm[2]) * f[1])));
                for (int k = 0; k < 3; k += 2) c[k] = Fm[k] + f[k / 2] * D / 2;
                c[1] = desk + 0.02f;
                w = W;
                hd = D / 2 + 0.015f;
                hasTop = false;
            }
            for (int k = 0; k < 3; k++) kb[k] = c[k];
            dd = hd;
            yaw = atan2f(-r[1], r[0]);
            kind = b.kind; score = b.score; bestD = dist; got = true;
        }
        std::lock_guard<std::mutex> l(g_see.lk);
        g_see.runs++; g_see.msSum += ms;
        if (!got) return;
        g_see.hits++;
        // (encontrado, queda quieto: se mueve solo si dos búsquedas seguidas lo ven más de 6 cm corrido o girado —lo
        //  moviste—; así no tiembla de una búsqueda a otra)
        const bool fresh = g_see.at <= 0 || nowMs() - g_see.at > 600000 || g_see.redo;
        const bool handsOn = g_kbHandsOn.load() || nowMs() < g_typingUntil.load();   // (las manos lo tapan: no se lo da por movido)
        const float ex = kb[0] - g_see.kb[0], ez = kb[2] - g_see.kb[2];
        const bool away = ex * ex + ez * ez > 0.10f * 0.10f || fabsf(remainderf(yaw - g_see.yaw, 6.2831853f)) > 0.26f;
        g_see.moved = away && !fresh && !handsOn ? g_see.moved + 1 : 0;
        if (fresh || g_see.moved >= 3) {
            if (fresh) sendLog("[teclado] El detector encontró %s (%.0f%%): %.0f × %.0f cm, a %.0f cm", kind ? "una notebook" : "un teclado", score * 100, w * 100, dd * 200, bestD * 100);
            else sendLog("[teclado] Lo moviste: ahora a %.0f cm", bestD * 100);
            for (int q = 0; q < 3; q++) g_see.kb[q] = kb[q];
            g_see.yaw = yaw; g_see.w = w; g_see.d = dd; g_see.moved = 0; g_see.deskUsed = desk; g_see.redo = false;
            if (hasTop) for (int q = 0; q < 3; q++) g_see.top[q] = top[q];
        }
        g_see.at = nowMs(); g_see.kind = kind; g_see.score = score;
        if (hasTop) g_see.topAt = nowMs();
    });
}

static void poseMatrix(const XrPosef &p, const float s[3], float out[16]) {
    float R[9]; quatToMat(p.orientation, R);
    for (int c = 0; c < 3; c++) { for (int r = 0; r < 3; r++) out[c * 4 + r] = R[c * 3 + r] * s[c]; out[c * 4 + 3] = 0; }
    out[12] = p.position.x; out[13] = p.position.y; out[14] = p.position.z; out[15] = 1;
}

/// Dibuja las manos y los controles con la imagen de la cámara (en la capa de encima, antes del láser)
static void drawCamHands(App &app, int e, const float VP[16], const float eye[3]) {
    if (!g_camMode || !g_camProg) return;
    const CamFrame &F = g_camFresh[e] ? g_cf[e] : g_cf[1 - e];
    if (!F.have) return;
    bool any = false;
    for (int s = 0; s < 2; s++) any |= g_rh.h[s].camDraw || g_rh.h[s].ctlCamDraw || g_rh.h[s].armDraw;
    any |= g_portal.vbo && g_portal.n > 0;
    const bool kbCam = !app.hasPassthrough && g_rh.kbShown && g_rh.kbInit;
    any |= kbCam;
    if (!any) return;
    if (kbCam) kbCamMesh();
    glUseProgram(g_camProg);
    float kbOnNow = 0;
    glUniformMatrix4fv(cVP, 1, GL_FALSE, VP);
    float C[16] = {F.M[0], F.M[4], F.M[8], 0, F.M[1], F.M[5], F.M[9], 0, F.M[2], F.M[6], F.M[10], 0, F.M[3], F.M[7], F.M[11], 1};
    glUniformMatrix4fv(cCam, 1, GL_FALSE, C);
    glUniform3f(cEye, eye[0], eye[1], eye[2]);
    glUniform1f(cSrgb, app.srgb ? 1.f : 0.f);
    glUniform2f(cLim, F.sx, F.sy);
    glUniform1f(cSat, g_handSat.load());
    glUniform1f(cSoft, g_edgeSoft.load());
    glUniform1f(cFlat, 0.f);
    {   // tu teclado real (si se ve): ahí la mano dibujada se aparta
        const float yw = g_rh.kbYaw, f = g_rh.kbShown ? g_rh.kbFade * g_rh.kbFade * (3.f - 2.f * g_rh.kbFade) : 0.f;
        kbOnNow = f;
        glUniform1f(glGetUniformLocation(g_camProg, "kbOn"), f);
        glUniform3f(glGetUniformLocation(g_camProg, "kbC"), g_rh.kbPos[0], g_rh.kbPos[1], g_rh.kbPos[2]);
        glUniform3f(glGetUniformLocation(g_camProg, "kbR"), cosf(yw), 0, -sinf(yw));
        glUniform3f(glGetUniformLocation(g_camProg, "kbF"), -sinf(yw), 0, -cosf(yw));
        glUniform2f(glGetUniformLocation(g_camProg, "kbH"), g_rh.kbW / 2 * g_rh.kbScale, g_rh.kbD * g_rh.kbScale);
    }
    // Sala passthrough: tus manos y controles reales ya se ven; la imagen de la cámara solo hace falta delante de las pantallas
    {
        static float RC[36], RA[36], RB[36];
        static int nR = 0;
        std::unique_lock<std::mutex> lk(g_uiLock, std::try_to_lock);
        if (lk.owns_lock()) {
            nR = 0;
            const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
            for (UiPanel *p : g_ui) {
                if (nR >= 12) break;
                if (p->dead || !p->ready || !p->placed || p->hud || !panelShown(p)) continue;
                float ax[3], ay[3];
                rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ey, ay);
                float hw = p->wm / 2, hh = p->hm / 2;
                RC[nR * 3] = p->pose.position.x; RC[nR * 3 + 1] = p->pose.position.y; RC[nR * 3 + 2] = p->pose.position.z;
                for (int k = 0; k < 3; k++) { RA[nR * 3 + k] = ax[k] * hw; RB[nR * 3 + k] = ay[k] * hh; }
                nR++;
            }
        }
        // (durante un juego el juego tapa el passthrough: ahí las manos van en todos lados, no solo sobre las pantallas)
        // tu cuarto real a la vista (passthrough, o un lugar con la perilla por debajo del 100%): ahí tus manos reales ya
        // se ven, así que la mano dibujada solo va delante de una pantalla; donde se ve el lugar, sí se dibuja
        const float bl = dialShown();
        const bool only = (g_env == 3 || bl < 0.999f) && app.hasPassthrough && !g_inGameNow;
        glUniform1f(cOnlyOver, only ? 1.f : 0.f);
        glUniform3fv(glGetUniformLocation(g_camProg, "dialFwd"), 1, app.dialFwd);
        glUniform1f(glGetUniformLocation(g_camProg, "dialAng"), g_env == 3 ? -10.f : bl * ((float)M_PI + 0.8f));

        glUniform1i(cNRect, nR);
        if (nR > 0) { glUniform3fv(cRc, nR, RC); glUniform3fv(cRa, nR, RA); glUniform3fv(cRb, nR, RB); }
    }
    glDisableVertexAttribArray(2);
    glVertexAttrib1f(2, 1.f);
    // La otra cámara (si tiene imagen reciente): completa lo que esta no ve
    const CamFrame &G = (&F == &g_cf[0]) ? g_cf[1] : g_cf[0];
    const bool use2 = g_camFresh[0] && g_camFresh[1] && std::abs(G.gotMs - F.gotMs) < 50.;
    {
        const CamFrame &S = use2 ? G : F;
        float C2[16] = {S.M[0], S.M[4], S.M[8], 0, S.M[1], S.M[5], S.M[9], 0, S.M[2], S.M[6], S.M[10], 0, S.M[3], S.M[7], S.M[11], 1};
        glUniformMatrix4fv(cCam2, 1, GL_FALSE, C2);
        glUniform2f(cLim2, S.sx, S.sy);
        glUniform1f(cUse2, use2 ? 1.f : 0.f);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, S.tex);
        glUniform1i(cTex2, 1);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, F.tex);
    glUniform1i(cTex, 0);
    glBindVertexArray(g_camVao);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    auto drawMesh = [&](GLuint vbo, GLuint ibo, GLsizei n, const float M[16]) {
        glUniformMatrix4fv(cMdl, 1, GL_FALSE, M);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void *)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
        glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_INT, nullptr);
    };
    static const float I[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    auto drawAll = [&]() {
        for (int s = 0; s < 2; s++) {
            const RealHands::Hand &H = g_rh.h[s];
            glUniform4f(cFadeP, 0, 0, 0, 1000.f); glUniform3f(cFadeD, 0, 0, 1);
            if (H.camDraw && H.vbo) drawMesh(H.vbo, H.ibo, (GLsizei)H.idx.size(), I);
            if (H.ctlCamDraw) {
                float M[16];
                if (!H.ctlCamBlob && H.cvbo) { const float one[3] = {1, 1, 1}; poseMatrix(H.ctlPose, one, M); drawMesh(H.cvbo, H.cibo, (GLsizei)H.cmIdx.size(), M); }
                else if (H.ctlCamBlob && g_rh.bvbo) { const float sc[3] = {0.125f, 0.14f, 0.2f}; poseMatrix(H.ctlPose, sc, M); drawMesh(g_rh.bvbo, g_rh.bibo, (GLsizei)g_rh.blobIdx.size(), M); }
            }
            if (H.armDraw && H.avbo) {
                glUniform4f(cFadeP, H.armP[0], H.armP[1], H.armP[2], 0.06f); glUniform3f(cFadeD, H.armD[0], H.armD[1], H.armD[2]);
                drawMesh(H.avbo, H.aibo, (GLsizei)((8 - 1) * 18 * 6), I);
            }
        }
        // Tu teclado real (como el portal: plano, con transparencia por vértice)
        if (kbCam && g_kbN > 0) {
            glUniform4f(cFadeP, 0, 0, 0, 1000.f); glUniform3f(cFadeD, 0, 0, 1);
            glUniform1f(cFlat, 1.f);
            glUniform1f(glGetUniformLocation(g_camProg, "kbOn"), 0.f);
            glUniformMatrix4fv(cMdl, 1, GL_FALSE, I);
            glBindBuffer(GL_ARRAY_BUFFER, g_kbVbo);
            glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
            glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 28, (void *)12);
            glEnableVertexAttribArray(2); glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 28, (void *)24);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_kbIbo);
            glDrawElements(GL_TRIANGLES, g_kbN, GL_UNSIGNED_INT, nullptr);
            glDisableVertexAttribArray(2); glVertexAttrib1f(2, 1.f);
            glUniform1f(cFlat, 0.f);
            glUniform1f(glGetUniformLocation(g_camProg, "kbOn"), kbOnNow);
        }
        // Portal: el pedazo del cuarto real que marcaste (posición, normal y transparencia por vértice)
        if (g_portal.vbo && g_portal.n > 0) {
            glUniform4f(cFadeP, 0, 0, 0, 1000.f); glUniform3f(cFadeD, 0, 0, 1);
            glUniform1f(cFlat, 1.f);
            glUniformMatrix4fv(cMdl, 1, GL_FALSE, I);
            glBindBuffer(GL_ARRAY_BUFFER, g_portal.vbo);
            glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
            glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 28, (void *)12);
            glEnableVertexAttribArray(2); glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 28, (void *)24);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_portal.ibo);
            glDrawElements(GL_TRIANGLES, g_portal.n, GL_UNSIGNED_INT, nullptr);
            glDisableVertexAttribArray(2); glVertexAttrib1f(2, 1.f);
            glUniform1f(cFlat, 0.f);
        }
    };
    // 1) profundidad: queda la superficie de adelante de todo (mano, dedos, brazo, control)
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glDepthMask(GL_TRUE); glDepthFunc(GL_LESS); glDisable(GL_BLEND);
    glUniform1f(cDepthOnly, 1.f);
    drawAll();
    // 2) transparencia: el máximo de todas las partes (así el borde de un dedo encima de la palma no se nota;
    //    solo se difumina el contorno de todo junto)
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glEnable(GL_BLEND); glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX); glBlendFunc(GL_ONE, GL_ONE);
    glUniform1f(cDepthOnly, 2.f);
    drawAll();
    // 3) color de la superficie de adelante, multiplicado por esa transparencia (la capa usa alfa premultiplicado)
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glBlendEquation(GL_FUNC_ADD); glBlendFuncSeparate(GL_DST_ALPHA, GL_ZERO, GL_ZERO, GL_ONE);
    glUniform1f(cDepthOnly, 0.f);
    drawAll();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    g_camDrawn++;
}

static float getFloat(App &app, XrAction a, int h) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = a; gi.subactionPath = app.hand[h];
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(app.session, &gi, &s)) && s.isActive ? s.currentState : 0.f;
}
static bool getBool(App &app, XrAction a, int h) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = a; gi.subactionPath = app.hand[h];
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(app.session, &gi, &s)) && s.isActive && s.currentState;
}
static XrVector2f getVec2(App &app, XrAction a, int h) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = a; gi.subactionPath = app.hand[h];
    XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(app.session, &gi, &s)) && s.isActive) return s.currentState;
    return {0, 0};
}

// VRmin OS: qué está gastando batería ahora (para el registro de la batería, que arma Java cada 30 s)
static std::atomic<int> g_pwrPerf{-1};
static std::atomic<int> g_pwrLayers{0}, g_pwrOverlay{0};   // (capas mandadas; cuánto de la vista ocupa la de encima, en %)
static std::mutex g_pwrLock;
static std::string g_pwrMetrics;
static std::atomic<float> g_pwrGpu{0};   // (cuánto trabaja la placa, en %)
/// Lo que mide el propio visor: procesador, placa y compositor (cada 10 s)
static void readMetrics(App &app) {
    static bool on = false, off = false; static double at = 0;
    static std::vector<std::pair<std::string, XrPath>> paths;
    static PFN_xrQueryPerformanceMetricsCounterMETA query = nullptr;
    if (!app.hasMetrics || off || nowMs() - at < 10000) return;
    at = nowMs();
    if (!on) {
        PFN_xrEnumeratePerformanceMetricsCounterPathsMETA list = nullptr; PFN_xrSetPerformanceMetricsStateMETA set = nullptr;
        xrGetInstanceProcAddr(app.instance, "xrEnumeratePerformanceMetricsCounterPathsMETA", (PFN_xrVoidFunction *)&list);
        xrGetInstanceProcAddr(app.instance, "xrSetPerformanceMetricsStateMETA", (PFN_xrVoidFunction *)&set);
        xrGetInstanceProcAddr(app.instance, "xrQueryPerformanceMetricsCounterMETA", (PFN_xrVoidFunction *)&query);
        const XrPerformanceMetricsStateMETA st{XR_TYPE_PERFORMANCE_METRICS_STATE_META, nullptr, XR_TRUE};
        uint32_t n = 0;
        if (!list || !set || !query || XR_FAILED(set(app.session, &st)) || XR_FAILED(list(app.instance, 0, &n, nullptr)) || !n) { off = true; return; }
        std::vector<XrPath> all(n); list(app.instance, n, &n, all.data());
        for (XrPath p : all) { char s[XR_MAX_PATH_LENGTH]; uint32_t l = 0; if (XR_SUCCEEDED(xrPathToString(app.instance, p, sizeof s, &l, s))) paths.push_back({s, p}); }
        on = true; return;
    }
    std::string out;
    for (auto &p : paths) {
        XrPerformanceMetricsCounterMETA c{XR_TYPE_PERFORMANCE_METRICS_COUNTER_META};
        if (XR_FAILED(query(app.session, p.second, &c)) || !(c.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_ANY_VALUE_VALID_BIT_META)) continue;
        const char *name = p.first.c_str(); if (!strncmp(name, "/perfmetrics_meta/", 18)) name += 18;
        char one[96]; snprintf(one, sizeof one, "%s%s %.1f", out.empty() ? "" : ", ", name, c.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_FLOAT_VALUE_VALID_BIT_META ? c.floatValue : float(c.uintValue));
        out += one;
        if (!strcmp(name, "device/gpu_utilization")) g_pwrGpu = c.floatValue;
    }
    std::lock_guard<std::mutex> lk(g_pwrLock); g_pwrMetrics = out;
}
/// Cuánto procesador usa cada hilo de la app desde la vez anterior (100 % = un núcleo entero), los que más primero
static std::string threadLoad() {
    static std::map<int, long> before; static double at = 0;
    std::map<int, long> now; std::vector<std::pair<long, std::string>> top; long total = 0;
    if (DIR *d = opendir("/proc/self/task")) {
        while (dirent *x = readdir(d)) {
            const int id = atoi(x->d_name); if (id <= 0) continue;
            char f[64], line[512]; snprintf(f, sizeof f, "/proc/self/task/%d/stat", id);
            FILE *h = fopen(f, "r"); if (!h) continue;
            const bool ok = fgets(line, sizeof line, h) != nullptr; fclose(h);
            char *a = ok ? strchr(line, '(') : nullptr, *b = a ? strrchr(line, ')') : nullptr;
            long u = 0, s = 0;
            if (!b || sscanf(b + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %ld %ld", &u, &s) != 2) continue;
            now[id] = u + s;
            const long used = before.count(id) ? u + s - before[id] : 0;
            if (used > 0) { total += used; top.push_back({used, std::string(a + 1, b)}); }
        }
        closedir(d);
    }
    const double secs = (nowMs() - at) / 1000, hz = double(sysconf(_SC_CLK_TCK));
    const bool first = at == 0; at = nowMs(); before.swap(now);
    if (first || secs < 1) return "";
    std::sort(top.rbegin(), top.rend());
    char one[64]; snprintf(one, sizeof one, "%.0f%% en total", total / hz / secs * 100); std::string out = one;
    for (size_t i = 0; i < top.size() && i < 8; i++) { snprintf(one, sizeof one, ", %s %.1f", top[i].second.c_str(), top[i].first / hz / secs * 100); out += one; }
    return out;
}
static std::atomic<int64_t> lastRoomFrameMs{0};
static std::atomic<bool> g_pwrPt{false}, g_pwrGame{false};
static std::atomic<float> g_calmSlack{1.f};
static bool g_roomShort = false;   // (el lugar no llega a los cuadros ni con la imagen al mínimo)
static std::atomic<unsigned> g_roomDrawn{0}, g_roomRepeated{0};   // (veces que un ojo se dibujó de nuevo, o se mostró el mismo: calm_room.h)
static std::atomic<int> g_pwrPtWhy{0};   // (por qué está prendido: 1 transición · 2 manos sin las cámaras de VRmin · 4 tu cuarto · 8 perilla · 16 teclado · 32 Pico MR · 64 portal)
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativePowerInfo(JNIEnv *env, jclass) {
    char m[512];
    const float bl = g_envBlend.load();
    char pt[48] = "no";
    if (g_pwrPt.load()) {
        const int w = g_pwrPtWhy.load();
        snprintf(pt, sizeof pt, "sí (%s%s%s%s%s%s%s)", w & 1 ? "transición " : "", w & 2 ? "manos " : "", w & 4 ? "cuarto " : "",
                 w & 8 ? "perilla " : "", w & 16 ? "teclado " : "", w & 32 ? "MR " : "", w & 64 ? "portal " : "");
    }
    if(nowMs()-lastRoomFrameMs.load()>2500.) {
        snprintf(m,sizeof m,"sin cuadros recientes de OpenXR · escritorio %u cuadros",g_deskDecoded.load());
        return env->NewStringUTF(m);
    }
    snprintf(m, sizeof m, "ritmo OpenXR %d Hz · procesador %s · lugar %s · perilla %.0f%%%s · passthrough %s · cámaras activas %d · escritorio %u cuadros · juego %s · descartes del decodificador %u (total) · escala fondo %d%% · lectura %s",
             g_pwrHz.load(), g_pwrPerf.load() == XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT ? "ahorro" : "normal",
             g_pwrGame.load() || g_env.load()==3 || bl<.001f ? "sin dibujar" : "dibujado", bl * 100, g_dialHidden.load() ? " (al 100%: tu cuarto fuera de la vista)" : "", pt,
             g_runningCameras.load(), g_deskDecoded.load(), g_pwrGame.load() ? "sí" : "no", g_framesDropped.load(), g_backgroundPct.load(), g_restActive.load()?"sí":"no");
    std::string all = m;
    snprintf(m, sizeof m, " · capas %d · capa de encima %d%%", g_pwrLayers.load(), g_pwrOverlay.load()); all += m;
    {
        static unsigned was[2]; const unsigned drawn=g_roomDrawn-was[0],again=g_roomRepeated-was[1]; was[0]+=drawn; was[1]+=again;
        if(drawn){snprintf(m,sizeof m," · paisaje repetido %u %%",100*again/(drawn+again));all+=m;}
    }
    { std::lock_guard<std::mutex> lk(g_pwrLock); if (!g_pwrMetrics.empty()) all += " · medido por el visor: " + g_pwrMetrics; }
    if (const std::string t = threadLoad(); !t.empty()) all += " · hilos: " + t;
    return env->NewStringUTF(all.c_str());
}

static void applyRefreshRate(App &app) {
    const bool lakeDesk=!g_inGameNow && (sunny(g_env)) && dialShown()>.01f;   // (también sin la Mac a la vista: es un paisaje quieto)
    g_pwrGame = g_inGameNow; g_pwrPerf = app.appliedPerf; g_pwrPt = app.ptRunning;
    // ¿Llega a los cuadros? Si en el nivel bajo no alcanza, sube un minuto
    // Un paisaje que lo necesita lo necesita siempre: antes bajaba al minuto y volvía a perder cuadros. Ahora queda arriba hasta
    // que cambies de lugar (y a los diez minutos prueba de nuevo).
    // Y si ahí arriba le sobra mucho, prueba una vez con el nivel bajo: gasta menos batería.
    static int frames = 0, slow = 0, place = -1, spare = 0; static double from = nowMs(), boost = 0;
    // (los más pesados perdían cuadros el primer minuto, mientras se encontraba el punto: ahora llegan ya acomodados, y de ahí se afloja)
    const bool heavy = g_env == CITY || g_env == CAVE || g_env == STUDIO || g_env == TRAIN;
    if (place != g_env) { place = g_env; boost = heavy ? nowMs() + 600000 : 0; slow = spare = 0; g_calmSlack = heavy ? 2.5f : 1.f; frames = 0; from = nowMs(); g_roomShort = false; }
    frames++;
    if (const double span = nowMs() - from; span > 5000) {
        const double fps = frames * 1000. / span;
        slow = lakeDesk && span < 6000 && g_pwrHz > 0 && fps < g_pwrHz * .93 ? slow + 1 : 0;
        if (slow >= 2 && place == TRAIN && !g_roomShort) { g_roomShort = true; sendLog("Tren: %.0f de %d cuadros, menos detalle en los bordes de la vista", fps, g_pwrHz.load()); }
        if (slow >= 2) { boost = nowMs() + 600000; slow = 0; sendLog("Procesador y gráficos: %.0f de %d cuadros, sube", fps, g_pwrHz.load()); }
        if (nowMs() < boost && spare >= 0) {
            spare = lakeDesk && span < 6000 && fps > g_pwrHz * .985 && g_pwrGpu > 1 && g_pwrGpu < 55 ? spare + 1 : 0;
            if (spare >= 6) { boost = 0; spare = -1; sendLog("Procesador y gráficos: placa al %.0f %%, baja", g_pwrGpu.load()); }
        }
        // y si ni así, el paisaje se repite con movimientos un poco más grandes de la cabeza (calm_room.h)
        if (lakeDesk && span < 6000 && g_pwrHz > 0) g_calmSlack = std::clamp(g_calmSlack.load() + (fps < g_pwrHz * .955 ? .4f : fps > g_pwrHz * .99 ? -.05f : 0.f), heavy ? 2.f : 1.f, 3.f);
        frames = 0; from = nowMs();
    }
    // procesador y gráficos: con el ahorro, fuera de los juegos, se les deja bajar más (si hace falta, el visor los sube)
    {
        const int lvl = ((lakeDesk && nowMs() > boost) || (g_saver.load() && !g_inGameNow)) ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
        if (app.xrPerfSettingsSetPerformanceLevelEXT && app.session && lvl != app.appliedPerf && nowMs()>=app.perfRetry) {
            auto cpu=app.xrPerfSettingsSetPerformanceLevelEXT(app.session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, (XrPerfSettingsLevelEXT)lvl);
            auto gpu=app.xrPerfSettingsSetPerformanceLevelEXT(app.session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, (XrPerfSettingsLevelEXT)lvl);
            if(XR_FAILED(cpu) || XR_FAILED(gpu)) { app.appliedPerf=-1; app.perfRetry=nowMs()+5000; }
            else {
            app.appliedPerf = lvl;
            sendLog("Procesador y gráficos: %s", lvl == XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT ? "ahorro" : "normal");
            }
        }
    }
    int want = g_inGameNow ? g_targetFps.load() : 90;
    if (g_frameGenMode == 1 && g_inGameNow) want = 120;   // completar cuadros: el visor a lo máximo que pueda
    if (g_saver.load() && !g_inGameNow) want = 72;   // (solo con el ahorro de batería, si lo prendiste: con la Mac o en Aurora ya no baja)
    if (!app.hasRefresh || !app.xrRequestDisplayRefreshRateFB || want == app.appliedFps) return;
    if (app.retryTarget==want && nowMs()<app.refreshRetry) return;
    app.retryTarget=want;
    app.refreshRetry=nowMs()+3000;
    uint32_t n=0;
    if (!app.xrEnumerateDisplayRefreshRatesFB ||
        XR_FAILED(app.xrEnumerateDisplayRefreshRatesFB(app.session,0,&n,nullptr)) || !n) return;
    std::vector<float> rates(n);
    if (XR_FAILED(app.xrEnumerateDisplayRefreshRatesFB(app.session,n,&n,rates.data()))) return;
    float best=0,lowest=0;
    for(float r:rates) {
        if(r>0 && (!lowest || r<lowest)) lowest=r;
        if(r<=want+.5f && r>best) best=r;
    }
    if(!best) best=lowest;
    if(best>0 && XR_SUCCEEDED(app.xrRequestDisplayRefreshRateFB(app.session,best))) {
        app.appliedFps=want;
        app.refreshRetry=0;
        sendLog("Frecuencia del visor: %.0f Hz (objetivo %d)",best,want);
    }

}

/// Toma la imagen decodificada más nueva (si hay) y la conecta a la textura.
static void latchFrame(App &app) {
    if (!g_reader || !app.getClientBuffer || !app.createImage || !app.imageTarget) return;
    AImage *img = nullptr;
    if (AImageReader_acquireLatestImage(g_reader, &img) != AMEDIA_OK || !img) return;
    AHardwareBuffer *hb = nullptr;
    int64_t ts = 0;
    AImage_getTimestamp(img, &ts);
    if (AImage_getHardwareBuffer(img, &hb) != AMEDIA_OK || !hb) { AImage_delete(img); return; }
    EGLClientBuffer cb = app.getClientBuffer(hb);
    const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    EGLImageKHR egl = app.createImage(app.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, cb, attr);
    if (egl == EGL_NO_IMAGE_KHR) { AImage_delete(img); return; }
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.tex);
    app.imageTarget(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)egl);
    // Keep the SGSR grid tied to the latched decoder image during resolution switches.
    int32_t width = 0, height = 0;
    AImageCropRect crop{};
    const bool fullStereoImage = g_sgsr.load() && AImage_getWidth(img, &width) == AMEDIA_OK &&
        AImage_getHeight(img, &height) == AMEDIA_OK && width >= 2 && width % 2 == 0 && height > 0 &&
        AImage_getCropRect(img, &crop) == AMEDIA_OK && crop.left == 0 && crop.top == 0 &&
        crop.right == width && crop.bottom == height;
    app.sgsrEyeWidth = fullStereoImage ? width / 2 : 0;
    app.sgsrHeight = fullStereoImage ? height : 0;
    app.held.push_back({img, egl});
    while (app.held.size() > 3) {   // la GPU ya terminó con las de hace varios cuadros
        app.destroyImage(app.display, app.held.front().egl);
        AImage_delete(app.held.front().img);
        app.held.pop_front();
    }
    uint32_t pid = gamePoseId(ts,gameCodecHz.load());
    {
        std::lock_guard<std::mutex> lk(g_histLock);
        const PoseSnap &h = g_hist[pid % HIST];
        app.vrtMatched=h.id==pid;
        if (h.id == pid) {
            app.shown = h; app.haveFrame = true;
            float l = (float)(nowMs() - h.at);
            if (l > 0 && l < 1000) g_latency = g_latency * 0.9f + l * 0.1f;
        }
    }
    app.lastFrameMs = nowMs();
    app.frameSeq++;
}

static void sendPose(App &app, const XrView views[2], XrTime t) {
    uint32_t id = ++app.poseId;
    {
        std::lock_guard<std::mutex> lk(g_histLock);
        PoseSnap &h = g_hist[id % HIST];
        h.id = id;
        h.at = nowMs();
        for (int e = 0; e < 2; e++) { h.eye[e].pose = views[e].pose; h.eye[e].fov = views[e].fov; }
    }
    if (g_sock < 0) return;
    // Sin nadie que la use (un juego, SteamVR, la carga o el Modo Centinela), 5 por segundo: son unos 2 KB cifrados, y en
    // cada cuadro no dejaban descansar a la radio Wi-Fi ni al que los arma (la Mac además los tenía que leer todos)
    if (!g_vigia && !g_gameActive && !g_inGameNow && !g_loading && !g_steamVR) {
        static double sentAt = 0;
        if (nowMs() - sentAt < 200) return;
        sentAt = nowMs();
    }

    std::string s;
    s.reserve(3000);
    char head[144];
    snprintf(head, sizeof head, "{\"type\":\"pose\",\"id\":%u,\"t\":%.1f,\"native\":1,\"lockHz\":%d,\"views\":[", id, nowMs(), g_lockDisplay ? g_pwrHz.load() : 0);
    s += head;
    // Modo Centinela: todo pasa al marco del juego (mirando hacia adelante, en el centro)
    const bool vg = g_vigia.load();
    XrView vv[2] = {views[0], views[1]};
    if (vg) { vigiaXf(vv[0].pose); vigiaXf(vv[1].pose); views = vv; }
    else if (g_rc.on) { rcXf(vv[0].pose); rcXf(vv[1].pose); views = vv; }   // (recentrado desde el menú del juego)
    for (int e = 0; e < 2; e++) {
        float P[16], V[16];
        projMatrix(views[e].fov, P);
        viewMatrix(views[e].pose, V);
        s += e ? ",{\"P\":[" : "{\"P\":[";
        for (int i = 0; i < 16; i++) { if (i) s += ','; appendNum(s, P[i]); }
        s += "],\"V\":[";
        for (int i = 0; i < 16; i++) { if (i) s += ','; appendNum(s, V[i]); }
        s += "]}";
    }
    s += "],\"xr\":[1";
    auto add = [&](float v) { s += ','; appendNum(s, v); };
    for (int e = 0; e < 2; e++) {
        const XrPosef &p = views[e].pose;
        add(p.position.x); add(p.position.y); add(p.position.z);
        add(p.orientation.x); add(p.orientation.y); add(p.orientation.z); add(p.orientation.w);
        add(tanf(views[e].fov.angleLeft)); add(tanf(views[e].fov.angleRight));
        add(tanf(views[e].fov.angleDown)); add(tanf(views[e].fov.angleUp));
    }
    // Con SteamVR real: las 26 articulaciones de cada mano seguida (sin control), para que el juego vea tus dedos
    std::string hj;
    for (int h = 0; h < 2; h++) {
        XrSpaceLocation g{XR_TYPE_SPACE_LOCATION}, a{XR_TYPE_SPACE_LOCATION};
        xrLocateSpace(app.gripSpace[h], app.space, t, &g);
        xrLocateSpace(app.aimSpace[h], app.space, t, &a);
        bool present = (g.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && (g.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
        if (handSource[h].parked && g_mixedHands && g_simulState==1) present=false;
        if (!present) {
            // Sin control: la mano hace de control con gestos (si está activado y la mano se ve)
            const RealHands::Hand &H = g_rh.h[h];
            if (g_handGestures && H.active && H.aimValid && freeHand(h)) {
                const bool blk = g_gameMenu.load(), triggerBlocked = blk || g_wristCapture.load()==h;
                add(1);
                for (int k = 0; k < 2; k++) {   // agarre (desde la palma) y rayo (el de la mano), con el ajuste del usuario
                    XrPosef p = (k == 0 && H.gGripOk) ? H.gGripPose : H.aim;
                    // Calibrada con los controles: como si tuvieras el control agarrado. Si no, lo «0» (
                    // 85° hacia adelante y el giro de cada mano; el agarre ya lo trae). Encima va el ajuste del usuario.
                    if (!handCalApply(h, k, H, p) && !(k == 0 && H.gGripOk)) p.orientation = adjustPose(p.orientation, -85.f, h == 0 ? -130.f : 80.f, h);
                    p.orientation = adjustPose(p.orientation, g_gripPitch[h].load(), g_gripRoll[h].load(), h);
                    if (vg) vigiaXf(p); else rcXf(p);
                    add(p.position.x); add(p.position.y); add(p.position.z);
                    add(p.orientation.x); add(p.orientation.y); add(p.orientation.z); add(p.orientation.w);
                }
                // (el control que arman los gestos configurados para los juegos)
                const RealHands::Hand::VCtl V = vctl(h);
                add(triggerBlocked ? 0.f : V.trig); add(blk ? 0.f : V.grip);
                add(blk ? 0.f : V.sx); add(blk ? 0.f : V.sy);
                add(!blk && V.click); add(!blk && V.a); add(!blk && V.b);
                add(!triggerBlocked && V.trig > 0.1f); add(!blk && V.joy);
                add(!blk && V.a); add(!blk && V.b);
                add(h == 0 ? (float)V.menu : 0.f);
                XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
                const XrSpaceLocationFlags jv = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                if (g_steamVR && H.tracker && locateJoints(g_rh.h[h], app.space, t, jl, nullptr) &&
                    std::all_of(jl, jl + XR_HAND_JOINT_COUNT_EXT, [&](const XrHandJointLocationEXT &j) { return (j.locationFlags & jv) == jv; })) {
                    hj += h ? ",\"hj1\":[" : ",\"hj0\":[";
                    for (int j = 0; j < XR_HAND_JOINT_COUNT_EXT; j++) {
                        XrPosef p = jl[j].pose;
                        if (vg) vigiaXf(p); else rcXf(p);
                        if (j) hj += ',';
                        const float v7[7] = {p.position.x, p.position.y, p.position.z, p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w};
                        for (int k = 0; k < 7; k++) { if (k) hj += ','; appendNum(hj, v7[k]); }
                    }
                    hj += ']';
                }
                continue;
            }
            for (int k = 0; k < 27; k++) add(0);
            continue;
        }
        if (!(a.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) a.pose = g.pose;
        if (g_gripPitch[h].load() != 0.f || g_gripRoll[h].load() != 0.f) {   // ajuste del usuario (manos y láser del juego, por mano)
            g.pose.orientation = adjustPose(g.pose.orientation, g_gripPitch[h].load(), g_gripRoll[h].load(), h);
            a.pose.orientation = adjustPose(a.pose.orientation, g_gripPitch[h].load(), g_gripRoll[h].load(), h);
        }
        if (vg) {
            // Modo Centinela: si el visor (apoyado) deja de ver el control, el Quest adivina su posición y se va a
            // cualquier lado; se mantiene la última posición vista (el giro sigue andando)
            static XrVector3f lastG[2], lastA[2];
            static bool have[2] = {false, false};
            // Visto por las cámaras: se usa tal cual. Adivinado (fuera de la vista del visor): se deja moverse un poco
            // desde donde se vio por última vez (hasta 30 cm), así no se va lejos. Imposible: queda donde estaba.
            const bool tracked = (g.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
            // La cámara de la Mac (si está prendida) también ve tus muñecas: mientras el visor ve el control se aprende
            // cómo se corresponden; cuando deja de verlo, la posición sale de la cámara
            CamHands ch;
            { std::lock_guard<std::mutex> lk(g_camHeadLock); ch = g_camHands; }
            const bool camOk = nowMs() - ch.at < 250 && ch.c[h] > 0.3f;
            static float camPos[2][3];
            static bool camUsed[2] = {false, false};
            float pred[3];
            if (g_vg.handOk[h] && tracked) {
                lastG[h] = g.pose.position; lastA[h] = a.pose.position; have[h] = true;
                if (camOk) g_camFit[h].add(ch.x[h], ch.y[h], g.pose.position);
                camUsed[h] = false;
            }
            else if (have[h] && camOk && g_camFit[h].predict(ch.x[h], ch.y[h], pred)) {
                // (no más de 1 m de donde se vio por última vez, y suave)
                float d[3] = {pred[0] - lastG[h].x, pred[1] - lastG[h].y, pred[2] - lastG[h].z};
                float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (l > 1.f) for (int k = 0; k < 3; k++) pred[k] = (&lastG[h].x)[k] + d[k] / l;
                if (!camUsed[h]) for (int k = 0; k < 3; k++) camPos[h][k] = (&g.pose.position.x)[k];
                for (int k = 0; k < 3; k++) camPos[h][k] += (pred[k] - camPos[h][k]) * 0.35f;
                camUsed[h] = true;
                float dl[3] = {camPos[h][0] - g.pose.position.x, camPos[h][1] - g.pose.position.y, camPos[h][2] - g.pose.position.z};
                g.pose.position = {camPos[h][0], camPos[h][1], camPos[h][2]};
                a.pose.position.x += dl[0]; a.pose.position.y += dl[1]; a.pose.position.z += dl[2];
            }
            else if (have[h]) {
                if (!g_vg.handOk[h]) { g.pose.position = lastG[h]; a.pose.position = lastA[h]; }
                else {
                    float d[3] = {g.pose.position.x - lastG[h].x, g.pose.position.y - lastG[h].y, g.pose.position.z - lastG[h].z};
                    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    if (l > 0.30f) {
                        float k = 0.30f / l, cx = d[0] * (k - 1), cy = d[1] * (k - 1), cz = d[2] * (k - 1);
                        g.pose.position.x += cx; g.pose.position.y += cy; g.pose.position.z += cz;
                        a.pose.position.x += cx; a.pose.position.y += cy; a.pose.position.z += cz;
                    }
                }
            }
            // Brazos arriba: por encima del pecho, la altura de las manos se agranda un 30 % (para alcanzar arriba
            // de la cabeza aunque el visor apoyado no vea tan alto)
            if (g_vg.haveRef) {
                const float chest = g_vg.ref[1];
                for (XrPosef *pp : {&g.pose, &a.pose}) if (pp->position.y > chest) pp->position.y = chest + (pp->position.y - chest) * 1.3f;
            }
            vigiaXf(g.pose); vigiaXf(a.pose);
        } else { rcXf(g.pose); rcXf(a.pose); }
        add(1);
        for (const XrPosef *p : {&g.pose, &a.pose}) {
            add(p->position.x); add(p->position.y); add(p->position.z);
            add(p->orientation.x); add(p->orientation.y); add(p->orientation.z); add(p->orientation.w);
        }
        // con el menú del juego abierto, el juego no recibe los botones (solo la posición de los controles)
        const bool blk = g_gameMenu.load(), triggerBlocked = blk || g_wristCapture.load()==h;
        XrVector2f st = blk ? XrVector2f{0, 0} : getVec2(app, app.aStick, h);
        add(triggerBlocked ? 0.f : getFloat(app, app.aTrigger, h)); add(blk ? 0.f : getFloat(app, app.aSqueeze, h));
        add(st.x); add(st.y);
        add(!blk && getBool(app, app.aStickClick, h)); add(!blk && getBool(app, app.aA, h)); add(!blk && getBool(app, app.aB, h));
        add(!triggerBlocked && getBool(app, app.aTrigTouch, h)); add(!blk && getBool(app, app.aStickTouch, h));
        add(!blk && getBool(app, app.aATouch, h)); add(!blk && getBool(app, app.aBTouch, h));
        add(h == 0 ? getBool(app, app.aMenu, h) : 0.f);
    }
    s += ']';
    s += hj;
    s += '}';
    sendPacket(s);
}

/// Modo Centinela: arma los dos «ojos» de la cabeza virtual (lo que el juego cree que es tu cabeza)
static void vigiaViews(App &app, XrTime t, const XrView &real, XrView out[2]) {
    XrSpaceLocation g[2];
    const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT;
    int nOk = 0; float sum[3] = {0, 0, 0};
    for (int h = 0; h < 2; h++) {
        g[h] = {XR_TYPE_SPACE_LOCATION};
        bool ok = XR_SUCCEEDED(xrLocateSpace(app.gripSpace[h], app.space, t, &g[h])) && (g[h].locationFlags & need) == need;
        // Con el visor apoyado, cuando pierde un control el Quest a veces lo manda lejísimos (10 m): se descarta lo
        // que no puede ser (a más de 2,5 m del visor, o muy abajo o muy arriba) y queda la última posición buena
        if (ok) {
            const XrVector3f &q = g[h].pose.position;
            float dx = q.x - real.pose.position.x, dy = q.y - real.pose.position.y, dz = q.z - real.pose.position.z;
            ok = dx * dx + dy * dy + dz * dz < 2.5f * 2.5f && dy > -1.6f && dy < 1.4f;
        }
        g_vg.handOk[h] = ok;
        if (ok) {
            sum[0] += g[h].pose.position.x; sum[1] += g[h].pose.position.y; sum[2] += g[h].pose.position.z; nOk++;
        }
    }
    static double lastT = 0;
    double now = nowMs();
    float dt = lastT > 0 ? std::min(0.1f, (float)(now - lastT) / 1000.f) : 0.016f;
    lastT = now;
    // ojos a la altura elegida (≈ 94 % de la estatura: 1,75 m → 1,64 m) medida desde el piso real
    // (app.space ya está corrido por el ajuste de altura: se suma ese corrimiento para que quede igual que las manos)
    // Ojos SIEMPRE a la altura de la cabeza elegida para el Modo Centinela (1,75 m → 1,64 m), medida desde el piso real.
    // (app.space está corrido por el ajuste de altura de la sala: se suma acá y vigiaXf lo resta a todo, así
    // cabeza y manos le llegan al juego en alturas reales)
    g_vg.yOff = app.heightOff + g_vg.corr;
    float eyeH = g_vigiaH.load() * 0.936f + g_vg.yOff;
    if (nOk > 0) {
        float m[3] = {sum[0] / nOk, sum[1] / nOk, sum[2] / nOk};
        if (!g_vg.haveMid) { for (int k = 0; k < 3; k++) g_vg.mid[k] = m[k]; g_vg.haveMid = true; }
        float a = 1.f - expf(-dt / 0.12f);   // suave, para que un golpe con la mano no sacuda la cabeza
        for (int k = 0; k < 3; k++) g_vg.mid[k] += (m[k] - g_vg.mid[k]) * a;
        // Mirás hacia el visor (que está apoyado delante tuyo)
        float fx = real.pose.position.x - g_vg.mid[0], fz = real.pose.position.z - g_vg.mid[2], fl = sqrtf(fx * fx + fz * fz);
        // (solo al empezar, calibrar o recentrar: después queda fijo, así la vista no gira sola al moverte)
        if (fl > 0.2f && (!g_vg.haveFrame || g_vg.needFrame.load())) { g_vg.fwd[0] = fx / fl; g_vg.fwd[1] = fz / fl; }
    }
    // Calibrar: pedido desde el menú (o el botón de menú izquierdo mantenido): 3 s para ponerte en posición
    if (g_vigiaCalReq.exchange(false)) { g_vg.calAt = now + 3000; vigiaSay("calibrar"); }
    if (g_vg.calAt > 0 && now >= g_vg.calAt) {
        g_vg.calAt = 0;
        if (nOk == 2) {
            for (int k = 0; k < 3; k++) g_vg.calMid[k] = g_vg.mid[k];
            {   // mirando al visor desde donde estás ahora
                float fx = real.pose.position.x - g_vg.mid[0], fz = real.pose.position.z - g_vg.mid[2], fl = sqrtf(fx * fx + fz * fz);
                if (fl > 0.2f) { g_vg.fwd[0] = fx / fl; g_vg.fwd[1] = fz / fl; }
            }
            // la cabeza: a tu altura, unos 30 cm detrás de las manos (con los controles delante del pecho)
            g_vg.calHead[0] = g_vg.mid[0] - g_vg.fwd[0] * 0.30f;
            g_vg.calHead[1] = eyeH;
            g_vg.calHead[2] = g_vg.mid[2] - g_vg.fwd[1] * 0.30f;
            g_vg.calibrated = true;
            g_vg.needFrame = true;   // y se recentra: mirando hacia adelante del juego
            g_vg.calNow = true;      // (y se corrige el piso: las manos están delante del pecho)
            vigiaSay("listo");
        } else vigiaSay("sincontroles");
    }
    // El cuerpo sigue a las manos «en promedio» (sin los golpes ni los movimientos rápidos de los brazos): si te
    // corrés para esquivar o te agachás, las manos van con vos y la cabeza también (un poco más, para que se note)
    {
        float k = 1.f - expf(-dt / 0.30f);
        if (!g_vg.haveSlow) { for (int i = 0; i < 3; i++) g_vg.slow[i] = g_vg.mid[i]; g_vg.haveSlow = true; }
        for (int i = 0; i < 3; i++) g_vg.slow[i] += (g_vg.mid[i] - g_vg.slow[i]) * k;
    }
    auto bodyTarget = [&](float out[3]) {
        // de costado (esquivar) se sigue más que hacia adelante: estirar los brazos para agarrar algo no tiene
        // que llevar la cabeza hacia las manos
        const float dx = g_vg.slow[0] - g_vg.ref[0], dz = g_vg.slow[2] - g_vg.ref[2];
        const float along = dx * g_vg.fwd[0] + dz * g_vg.fwd[1];          // hacia el visor (adelante)
        const float sx = dx - along * g_vg.fwd[0], sz = dz - along * g_vg.fwd[1];   // de costado
        out[0] = g_vg.refHead[0] + sx * 1.3f + along * g_vg.fwd[0] * 0.35f;
        out[2] = g_vg.refHead[1] + sz * 1.3f + along * g_vg.fwd[1] * 0.35f;
        // agacharte: las manos bajan con vos (más de 25 cm: bajar los brazos para descansar no cuenta)
        float drop = std::max(0.f, (g_vg.ref[1] - g_vg.slow[1]) - 0.25f) * 1.3f;
        out[1] = eyeH - std::min(0.9f, drop);
    };
    float tgt[3];
    if (g_vg.haveRef) bodyTarget(tgt);
    else { tgt[0] = g_vg.mid[0] - g_vg.fwd[0] * 0.30f; tgt[1] = eyeH; tgt[2] = g_vg.mid[2] - g_vg.fwd[1] * 0.30f; }
    // Con la cámara de la Mac viendo tu cara: la cabeza es la de verdad (no la adivinada por las manos)
    CamHead cam;
    { std::lock_guard<std::mutex> lk(g_camHeadLock); cam = g_camHead; }
    const bool camOn = cam.ok && now - cam.at < 400 && g_vg.haveRef;
    g_vg.camOn = camOn;
    if (camOn) {
        const float rx = -g_vg.fwd[1], rz = g_vg.fwd[0];   // derecha (mirando hacia el visor y la Mac)
        tgt[0] = g_vg.refHead[0] + rx * cam.dx + g_vg.fwd[0] * cam.dz;
        tgt[2] = g_vg.refHead[1] + rz * cam.dx + g_vg.fwd[1] * cam.dz;
        tgt[1] = eyeH + std::max(-1.0f, std::min(0.4f, cam.dy));
        g_vg.camYaw = cam.yaw; g_vg.camPitch = cam.pitch;
    } else { g_vg.camYaw = 0; g_vg.camPitch = 0; }
    float ah = 1.f - expf(-dt / 0.08f);
    for (int k = 0; k < 3; k++) g_vg.head[k] += (tgt[k] - g_vg.head[k]) * ah;
    // Marco del juego: la cabeza queda en el centro mirando hacia adelante (al empezar, al calibrar, al recentrar)
    if (nOk == 2 && g_vg.needFrame.exchange(false)) {
        for (int k = 0; k < 3; k++) g_vg.head[k] = tgt[k];   // (sin el suavizado: ya en su lugar)
        // Piso: las manos delante del pecho están a ≈ 72 % de tu altura (al empezar, a ≈ 64 %: más relajadas)
        {
            const float H = g_vigiaH.load();
            const float handsReal = g_vg.mid[1] - app.heightOff;   // altura de las manos según el Quest
            const float want = H * (g_vg.calNow ? 0.72f : 0.64f);
            const float c = std::max(-1.0f, std::min(1.0f, handsReal - want));
            if (fabsf(handsReal - want) > 1.0f) LOGI("Modo Centinela: piso no corregido (manos a %.2f m: no es creíble)", handsReal);
            else if (g_vg.calNow || (!g_vg.didStartFloor && fabsf(c) > 0.35f)) {   // (al recentrar no se toca el piso)
                g_vg.didStartFloor = true;
                g_vg.corr = c;
                g_vg.yOff = app.heightOff + g_vg.corr;
                eyeH = H * 0.936f + g_vg.yOff;
                tgt[1] = eyeH;
                LOGI("Modo Centinela: piso corregido %.2f m (manos a %.2f m según el Quest)", c, handsReal);
            }
            g_vg.calNow = false;
            g_vg.didStartFloor = true;
        }
        // referencia del cuerpo: dónde están ahora las manos (paradas) y la cabeza 30 cm detrás
        for (int k = 0; k < 3; k++) { g_vg.ref[k] = g_vg.mid[k]; g_vg.slow[k] = g_vg.mid[k]; }
        g_vg.haveSlow = true;
        g_vg.refHead[0] = g_vg.mid[0] - g_vg.fwd[0] * 0.30f; g_vg.refHead[1] = g_vg.mid[2] - g_vg.fwd[1] * 0.30f;
        g_vg.haveRef = true;
        bodyTarget(tgt);
        for (int k = 0; k < 3; k++) g_vg.head[k] = tgt[k];
        g_vg.c[0] = tgt[0]; g_vg.c[1] = tgt[2];
        g_vg.lookYaw = 0; g_vg.lookPitch = 0; g_vg.looking = false;
        g_vg.yaw0 = atan2f(-g_vg.fwd[0], -g_vg.fwd[1]);
        g_vg.haveFrame = true;
    }
    // Mirar alrededor: con el pulgar apoyado en el joystick derecho (sin moverlo ni apretarlo), girar el control
    // gira la cabeza (el doble, para poder mirar atrás); al levantar el pulgar vuelve sola hacia adelante
    {
        XrSpaceLocation a{XR_TYPE_SPACE_LOCATION};
        const bool aOk = XR_SUCCEEDED(xrLocateSpace(app.aimSpace[1], app.space, t, &a)) && (a.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
        XrVector2f st = getVec2(app, app.aStick, 1);
        const bool look = aOk && getBool(app, app.aStickTouch, 1) && !getBool(app, app.aStickClick, 1) && fabsf(st.x) < 0.25f && fabsf(st.y) < 0.25f;
        float cy = 0, cp = 0;
        if (aOk) {
            const XrQuaternionf &o = a.pose.orientation;
            const float fx = -2.f * (o.x * o.z + o.w * o.y), fy = -2.f * (o.y * o.z - o.w * o.x), fz = -(1.f - 2.f * (o.x * o.x + o.y * o.y));
            cy = atan2f(-fx, -fz); cp = asinf(std::max(-1.f, std::min(1.f, fy)));
        }
        if (look) {
            if (!g_vg.looking) { g_vg.looking = true; g_vg.lookY0 = cy - g_vg.lookYaw / 2.f; g_vg.lookP0 = cp - g_vg.lookPitch / 1.5f; }
            float dy = cy - g_vg.lookY0;
            while (dy > (float)M_PI) dy -= 2.f * (float)M_PI;
            while (dy < -(float)M_PI) dy += 2.f * (float)M_PI;
            g_vg.lookYaw = dy * 2.f;
            g_vg.lookPitch = std::max(-1.3f, std::min(1.3f, (cp - g_vg.lookP0) * 1.5f));
        } else g_vg.looking = false;   // la vista se queda donde la dejaste (centrar la vuelve adelante)
    }
    // (el giro con el pulgar gira todo el cuerpo: lo aplica vigiaXf a la cabeza y a los controles)
    // (+ el giro de la cabeza que ve la cámara de la Mac)
    float yaw = atan2f(-g_vg.fwd[0], -g_vg.fwd[1]) + g_vg.yawOff + g_vg.camYaw;   // (−Z mira hacia fwd)
    const float pt = g_vg.lookPitch - g_vg.camPitch;
    // giro (Y) y después cabeceo (X propio)
    XrQuaternionf q{cosf(yaw / 2) * sinf(pt / 2), sinf(yaw / 2) * cosf(pt / 2), -sinf(yaw / 2) * sinf(pt / 2), cosf(yaw / 2) * cosf(pt / 2)};
    float right[3] = {cosf(yaw), 0, -sinf(yaw)};
    for (int e = 0; e < 2; e++) {
        out[e] = {XR_TYPE_VIEW};
        float sgn = e == 0 ? -1.f : 1.f;
        out[e].pose.position = {g_vg.head[0] + right[0] * 0.032f * sgn, g_vg.head[1], g_vg.head[2] + right[2] * 0.032f * sgn};
        out[e].pose.orientation = q;
        // campo de visión pensado para la pantalla de la Mac (≈ 16:10): 90° de ancho
        out[e].fov.angleLeft = -atanf(1.0f); out[e].fov.angleRight = atanf(1.0f);
        out[e].fov.angleDown = -atanf(0.65f); out[e].fov.angleUp = atanf(0.65f);   // (≈ la pantalla de la MacBook Air, 1,54:1)
    }
    {   // registro (cada 5 s) para entender por qué los controles se van de lugar
        static double lastLog = 0;
        if (now - lastLog > 5000) {
            lastLog = now;
            sendLog("Modo Centinela: visor %.2f,%.2f,%.2f · mano izq. %.2f,%.2f,%.2f (%s) · mano der. %.2f,%.2f,%.2f (%s) · cabeza %.2f,%.2f,%.2f · piso %+.2f · altura sala %+.2f · mirar %.0f°/%.0f° · cámara Mac %s (giro %.0f°, cabeceo %.0f°)",
                    real.pose.position.x, real.pose.position.y, real.pose.position.z,
                    g[0].pose.position.x, g[0].pose.position.y, g[0].pose.position.z,
                    (g[0].locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) ? "vista" : "adivinada",
                    g[1].pose.position.x, g[1].pose.position.y, g[1].pose.position.z,
                    (g[1].locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) ? "vista" : "adivinada",
                    g_vg.head[0], g_vg.head[1], g_vg.head[2], g_vg.corr, app.heightOff,
                    g_vg.lookYaw * 57.3f, g_vg.lookPitch * 57.3f, g_vg.camOn ? "sí" : "no", g_vg.camYaw * 57.3f, g_vg.camPitch * 57.3f);
        }
    }
    // Avisos en la Mac: el visor perdió el seguimiento, o un control está dormido (no se movió nada en 8 s)
    if (!g_vg.headTracked) { if (g_vg.untrackedSince == 0) g_vg.untrackedSince = now; } else g_vg.untrackedSince = 0;
    int asleep = -1;
    for (int h = 0; h < 2; h++) {
        const XrVector3f &q = g[h].pose.position;
        float d = fabsf(q.x - g_vg.lastHand[h][0]) + fabsf(q.y - g_vg.lastHand[h][1]) + fabsf(q.z - g_vg.lastHand[h][2]);
        if (d > 0.0005f || g_vg.handStillSince[h] == 0) { g_vg.handStillSince[h] = now; g_vg.lastHand[h][0] = q.x; g_vg.lastHand[h][1] = q.y; g_vg.lastHand[h][2] = q.z; }
        else if (now - g_vg.handStillSince[h] > 8000) asleep = h;
    }
    if (now - g_vg.lastMsg > 4000 && g_vg.calAt == 0) {
        if (g_vg.untrackedSince > 0 && now - g_vg.untrackedSince > 2000) { g_vg.lastMsg = now; vigiaSay("sintracking"); }
        else if (asleep >= 0) { g_vg.lastMsg = now; vigiaSay(asleep == 0 ? "dormidoizq" : "dormidoder"); }
        else if (!g_vg.calibrated) { g_vg.lastMsg = now; vigiaSay(nOk == 2 ? "sincalibrar" : "sincontroles"); }
    }
}

// ---------------------------------------------------------------------------
// Sala: lista de juegos, escritorio y rayos
// ---------------------------------------------------------------------------
static void rotate(const XrQuaternionf &q, const float v[3], float out[3]) {
    float m[9]; quatToMat(q, m);
    for (int i = 0; i < 3; i++) out[i] = m[i] * v[0] + m[3 + i] * v[1] + m[6 + i] * v[2];
}
static float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/// Mismo cálculo que hace la Mac para los clics: dónde toca el rayo al panel.
static bool hitPanel(const PanelPose &p, const float o[3], const float d[3], float &t) {
    if (!p.on) return false;
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    float ax[3], ay[3], n[3];
    rotate(p.pose.orientation, ex, ax); rotate(p.pose.orientation, ey, ay); rotate(p.pose.orientation, ez, n);
    float den = dot3(d, n);
    if (fabsf(den) < 1e-4f) return false;
    float c[3] = {p.pose.position.x, p.pose.position.y, p.pose.position.z};
    float co[3] = {c[0] - o[0], c[1] - o[1], c[2] - o[2]};
    t = dot3(co, n) / den;
    if (t <= 0) return false;
    float q[3] = {o[0] + d[0] * t - c[0], o[1] + d[1] * t - c[1], o[2] + d[2] * t - c[2]};
    return fabsf(dot3(q, ax)) <= p.w / 2 && fabsf(dot3(q, ay)) <= p.h / 2;
}

static void mul4(const float a[16], const float b[16], float out[16]) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
            out[c * 4 + r] = s;
        }
}

/// Sube la imagen nueva de la lista (si llegó) a su capa.
static void updateList(App &app) {
    std::vector<uint8_t> px;
    int w, h;
    {
        std::lock_guard<std::mutex> lk(g_panelLock);
        if (!g_listNew) return;
        g_listNew = false;
        px = g_listPixels; w = g_listW; h = g_listH;
    }
    if (app.listSc.handle == XR_NULL_HANDLE || app.listSc.w != w || app.listSc.h != h) {
        if (!createSwapchain(app, app.listSc, w, h, mipLevels(w, h))) return;
    }
    Swapchain &s = app.listSc;
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(xrAcquireSwapchainImage(s.handle, &ai, &idx))) return;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    xrWaitSwapchainImage(s.handle, &wi);
    glBindTexture(GL_TEXTURE_2D, s.images[idx].image);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    // Los bytes ya están en sRGB (como los dibujó la Mac): la capa sRGB los muestra tal cual
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (s.mips > 1) glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(s.handle, &ri);
    app.listReady = true;
}

/// VRmin OS: el decodificador del monitor virtual (como el de la pantalla principal)
static void updateMon(App &app) {
    const int ww = g_monWantW, wh = g_monWantH;
    if (!g_nativeMon || (g_gameActive && !g_overlayMon)) {
        if (g_monCodec || g_monReader) {
            glFinish();
            for (auto &h : app.monHeld) { app.destroyImage(app.display, h.egl); AImage_delete(h.img); }
            app.monHeld.clear();
            std::lock_guard<std::mutex> lk(g_monLock);
            if (g_monCodec) { AMediaCodec_stop(g_monCodec); AMediaCodec_delete(g_monCodec); g_monCodec = nullptr; }
            if (g_monReader) { AImageReader_delete(g_monReader); g_monReader = nullptr; }
            g_monW = g_monH = 0;
        }
        app.monReady = false;
        return;
    }
    if (ww > 0 && (ww != g_monW || wh != g_monH)) {
        glFinish();
        for (auto &h : app.monHeld) { app.destroyImage(app.display, h.egl); AImage_delete(h.img); }
        app.monHeld.clear();
        {
            std::lock_guard<std::mutex> lk(g_monLock);
            if (g_monCodec) { AMediaCodec_stop(g_monCodec); AMediaCodec_delete(g_monCodec); g_monCodec = nullptr; }
            if (g_monReader) { AImageReader_delete(g_monReader); g_monReader = nullptr; }
            g_monW = ww; g_monH = wh;
            if (AImageReader_newWithUsage(ww, wh, AIMAGE_FORMAT_PRIVATE, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 6, &g_monReader) != AMEDIA_OK) {
                g_monReader = nullptr; LOGE("Monitor virtual: no se pudo crear AImageReader");
            } else {
                ANativeWindow *win = nullptr;
                AImageReader_getWindow(g_monReader, &win);
                g_monCodec = AMediaCodec_createDecoderByType("video/avc");
                AMediaFormat *f = AMediaFormat_new();
                AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "video/avc");
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, ww);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, wh);
                AMediaFormat_setInt32(f, "low-latency", 1);
                AMediaFormat_setInt32(f, "vendor.qti-ext-dec-low-latency.enable", 1);
                AMediaFormat_setInt32(f, "priority", 0);            // (VRmin OS: tiempo real, como el del juego: menos demora)
                const int hz = g_overlayMon ? 30 : 60;
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, hz);
                AMediaFormat_setInt32(f, "operating-rate", hz);
                if (!g_monCodec || AMediaCodec_configure(g_monCodec, f, win, nullptr, 0) != AMEDIA_OK ||
                    AMediaCodec_start(g_monCodec) != AMEDIA_OK) {
                    LOGE("Monitor virtual: no se pudo iniciar el decodificador");
                    if (g_monCodec) AMediaCodec_delete(g_monCodec);
                    g_monCodec = nullptr;
                }
                AMediaFormat_delete(f);
            }
        }
        app.monReady = false;
        sendLog("Monitor virtual en el visor: %dx%d (directo)", ww, wh);
        requestMonKey();
    }
    {
        std::lock_guard<std::mutex> lk(g_monLock);
        if (!g_monCodec) return;
        AMediaCodecBufferInfo info;
        ssize_t idx;
        while ((idx = AMediaCodec_dequeueOutputBuffer(g_monCodec, &info, 0)) >= 0) AMediaCodec_releaseOutputBuffer(g_monCodec, (size_t)idx, true);
    }
    if (!g_monReader) return;
    AImage *img = nullptr;
    if (AImageReader_acquireLatestImage(g_monReader, &img) != AMEDIA_OK || !img) return;
    AHardwareBuffer *hb = nullptr;
    if (AImage_getHardwareBuffer(img, &hb) != AMEDIA_OK || !hb) { AImage_delete(img); return; }
    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(hb, &desc);
    AImageCropRect crop{0, 0, g_monW, g_monH};
    AImage_getCropRect(img, &crop);
    const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    EGLImageKHR egl = app.createImage(app.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, app.getClientBuffer(hb), attr);
    if (egl == EGL_NO_IMAGE_KHR) { AImage_delete(img); return; }
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.monTex);
    app.imageTarget(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)egl);
    app.monHeld.push_back({img, egl});
    while (app.monHeld.size() > 3) {
        app.destroyImage(app.display, app.monHeld.front().egl);
        AImage_delete(app.monHeld.front().img);
        app.monHeld.pop_front();
    }
    app.monSx = desc.width ? std::min(1.f, (float)std::max(1, crop.right - crop.left) / (float)desc.width) : 1.f;
    app.monSy = desc.height ? std::min(1.f, (float)std::max(1, crop.bottom - crop.top) / (float)desc.height) : 1.f;
    app.monOx = desc.width ? (float)std::max(0, crop.left) / (float)desc.width : 0.f;
    app.monOy = desc.height ? (float)std::max(0, crop.top) / (float)desc.height : 0.f;
    {   // (como la pantalla de la Mac: 3 filas de cada lado afuera)
        const float trimY = desc.height ? 3.f / (float)desc.height : 0.f;
        app.monSy = std::max(0.1f, app.monSy - 2 * trimY); app.monOy += trimY;
    }
    app.monReady = true;
    app.monNew = true;
}

// VRmin OS: cuánto trabaja el procesador gráfico en cada parte (el lugar, las ventanas, las manos): lo que más calienta
// y gasta batería. Se mide con consultas de tiempo de OpenGL (sin esperar: se leen cuando están listas) y va al registro.
#define GL_TIME_ELAPSED_EXT_ 0x88BF
static bool timerSupported() {
    static const bool ok=[] {
        GLint n=0; glGetIntegerv(GL_NUM_EXTENSIONS,&n);
        for(int i=0;i<n;++i) {
            auto ext=glGetStringi(GL_EXTENSIONS,i);
            if(ext && !strcmp((const char*)ext,"GL_EXT_disjoint_timer_query")) return true;
        }
        return false;
    }();
    return ok;
}
struct GpuTimer {
    GLuint q[8] = {0};
    bool busy[8] = {false};
    int next = 0;
    double sumMs = 0;
    int open = -1;
    void begin() {
        if (!timerSupported()) return;
        if (!q[0]) glGenQueries(8, q);
        if (busy[next]) { open = -1; return; }   // (todas esperando: esta vez no se mide)
        open = next; next = (next + 1) % 8;
        glBeginQuery(GL_TIME_ELAPSED_EXT_, q[open]);
    }
    void end() { if (open < 0) return; glEndQuery(GL_TIME_ELAPSED_EXT_); busy[open] = true; open = -1; }
    void collect() {
        for (int i = 0; i < 8; i++) {
            if (!busy[i]) continue;
            GLuint ok = 0; glGetQueryObjectuiv(q[i], GL_QUERY_RESULT_AVAILABLE, &ok);
            if (!ok) continue;
            GLuint ns = 0; glGetQueryObjectuiv(q[i], GL_QUERY_RESULT, &ns);
            sumMs += ns / 1e6; busy[i] = false;
        }
    }
};
static GpuTimer g_gtPlace, g_gtPanels, g_gtHands, g_gtAuroraSky, g_gtSkyBake;
static int g_panelRedraws = 0;
static double g_panelMpx = 0;
static std::map<int, double> g_panelMpxById;   // (batería: cuál ventana se redibuja tanto)
#include "aurora_budget.h"
static AuroraBudget auroraBudget;
static void gpuReport(bool aurora) {
    static bool complete=true;
    // (se acuerda de cuánto necesitó cada lugar: al volver no pierde cuadros un minuto hasta encontrarlo)
    static std::map<int,int> known; static int place=-1;
    if(place!=g_env) { if(place>=0) known[place]=auroraBudget.steps; place=g_env; auroraBudget.steps=known.count(place)?known[place]:place==CAVE || place==TRAIN?9:place==CITY || place==STUDIO?7:place==SIROCO || place==ORBIT_ENV?3:0; auroraBudget.most=place==CAVE || place==TRAIN?9:7; complete=false; }
    if(!aurora) complete=false;
    static double last = nowMs();
    static bool invalid=false;
    if(timerSupported()) {
        GLint disjoint=0; glGetIntegerv(0x8FBB /* GL_GPU_DISJOINT_EXT */, &disjoint);
        if(disjoint) invalid=true;
    }
    g_gtPlace.collect(); g_gtPanels.collect(); g_gtHands.collect(); g_gtAuroraSky.collect(); g_gtSkyBake.collect();
    static int frames=0; frames++;
    const double dt = (nowMs() - last) / 1000.0;
    if (dt < 10) return;
    static unsigned was[2]; const unsigned drawn=g_roomDrawn-was[0],again=g_roomRepeated-was[1]; was[0]+=drawn; was[1]+=again;
    // (y las 3 ventanas que más se redibujan, para encontrar una que se redibuja sin que cambie nada)
    std::vector<std::pair<double, int>> top;
    for (auto &kv : g_panelMpxById) top.push_back({kv.second, kv.first});
    std::sort(top.rbegin(), top.rend());
    char tops[120] = "";
    for (size_t i = 0; i < top.size() && i < 3; i++) {
        char one[40]; snprintf(one, sizeof one, "%s%x %.0f", i ? ", " : "", top[i].second, top[i].first / dt);
        strncat(tops, one, sizeof tops - strlen(tops) - 1);
    }
    const double roomMs=(g_gtPlace.sumMs+g_gtAuroraSky.sumMs+g_gtSkyBake.sumMs)/dt;
    if (!timerSupported() || invalid) sendLog("GPU sin medición: %s", invalid?"reloj discontinuo":"extensión no disponible");
    else sendLog("Procesador gráfico (ms por segundo): lugar %.0f (%.1f por cuadro) · ventanas %.0f (%d redibujadas/s, %.0f Mpx/s: %s) · manos %.0f",
            roomMs, roomMs*dt/frames, g_gtPanels.sumMs / dt, (int)(g_panelRedraws / dt), g_panelMpx / dt, tops, g_gtHands.sumMs / dt);
    if(complete && !invalid && timerSupported() && dt<11) {
        if(g_gtAuroraSky.sumMs>0) sendLog("Aurora GPU ms/s · cielo, agua y costa %.1f · geometría %.1f · actualización del cielo %.1f",
            g_gtAuroraSky.sumMs/dt,g_gtPlace.sumMs/dt,g_gtSkyBake.sumMs/dt);
        // (lo que cuesta dibujarlo, sin contar los cuadros repetidos: si no, al quedarte quieto subiría la imagen y volvería a calentar)
        // (por cuadro y no por segundo: a 90 Hz no baja la imagen, y si faltan cuadros no parece que el lugar cuesta menos. Así era antes,
        //  y en un lugar que no llegaba la imagen subía: con 45 cuadros medía la mitad)
        { const double k=dt*72./frames; auroraBudget.sample(roomMs*k*(drawn?double(drawn+again)/drawn:1),g_gtPanels.sumMs/dt*k,frames/dt<g_pwrHz*.955); }
    }
    complete=true;
    invalid=false;
    g_gtSkyBake.sumMs = g_gtAuroraSky.sumMs = g_gtPlace.sumMs = g_gtPanels.sumMs = g_gtHands.sumMs = 0; g_panelRedraws = 0; g_panelMpx = 0; g_panelMpxById.clear();
    last = nowMs(); frames = 0;
}

static bool windowLike(const UiPanel *p);
/// VRmin OS: ¿hay una ventana del visor entre la pantalla de la Mac y el monitor virtual? Si no hay, el mouse pasa directo
/// de una a la otra (lo hace la Mac); si hay, sale al visor y pasa primero por esa ventana. Se mira cada 300 ms: tres
/// rayos desde tu cabeza al espacio entre las dos (arriba, al medio y abajo).
static int hitUi(const UiPanel *p, const float o[3], const float d[3], float &t, float &u, float &v);
static void axesOf(const UiPanel *p, float ax[3], float ay[3], float n[3]);
static void mouseDirectUpdate(App &app) {
    static double last = 0;
    static int sent = -1;
    static double sentAt = 0;
    if (nowMs() - last < 300) return;
    last = nowMs();
    bool direct = true;
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        UiPanel *tv = nullptr, *mon = nullptr;
        for (UiPanel *p : g_ui) {
            if (p->dead || !p->placed) continue;
            if (p->tv) tv = p; else if (p->id == MONITOR_PANEL) mon = p;
        }
        if (tv && mon) {
            float ax[3], ay[3], n[3]; axesOf(tv, ax, ay, n);
            const float d0[3] = {mon->pose.position.x - tv->pose.position.x, mon->pose.position.y - tv->pose.position.y, mon->pose.position.z - tv->pose.position.z};
            const float side = dot3(d0, ax) >= 0 ? 1.f : -1.f;
            float mx[3], my[3], mn[3]; axesOf(mon, mx, my, mn);
            for (int i = -1; i <= 1 && direct; i++) {
                float a[3], b[3], m[3], dir[3];
                for (int k = 0; k < 3; k++) {
                    a[k] = (&tv->pose.position.x)[k] + ax[k] * side * tv->wm / 2 + ay[k] * i * tv->hm * 0.35f;
                    b[k] = (&mon->pose.position.x)[k] - mx[k] * side * mon->wm / 2 + my[k] * i * mon->hm * 0.35f;
                    m[k] = (a[k] + b[k]) / 2;
                    dir[k] = m[k] - app.headPos[k];
                }
                const float L = sqrtf(dot3(dir, dir));
                if (L < 0.1f) continue;
                for (int k = 0; k < 3; k++) dir[k] /= L;
                for (UiPanel *q : g_ui) {
                    if (q == tv || q == mon || q->dead || !q->placed || q->parent || q->hud || !panelShown(q) || !windowLike(q)) continue;
                    float t, u, v;
                    if (hitUi(q, app.headPos, dir, t, u, v) == 1 && t < L + 0.3f) { direct = false; break; }
                }
            }
        }
    }
    if ((int)direct != sent || nowMs() - sentAt > 5000) {   // (y cada 5 s, por si la Mac se reinició)
        sent = direct; sentAt = nowMs();
        char b[64]; snprintf(b, sizeof b, "{\"type\":\"vmouse\",\"direct\":%s}", direct ? "true" : "false");
        sendPacket(b);
    }
}

/// VRmin OS: dónde está cada ventana sacada respecto de la pantalla de la Mac, en el visor: de qué lado, qué parte de ese
/// borde ocupa (de 0 a 1 a lo largo de él) y si no hay otra ventana en el medio. Con eso la Mac pasa el mouse directo de su
/// pantalla a la ventana (y de vuelta), como con el monitor virtual; si hay otra en el medio, pasa por el visor.
static void tornArrange(App &app) {
    static double last = 0, sentAt = 0;
    static std::string sent;
    if (nowMs() - last < 300) return;
    last = nowMs();
    std::set<int> ids;
    { std::lock_guard<std::mutex> tl(g_tornLock); ids = g_torn; }
    std::string list;
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        UiPanel *tv = nullptr;
        for (UiPanel *p : g_ui) if (p->tv && !p->dead && p->placed) tv = p;
        if (tv && !ids.empty()) {
            float rect[4]; { std::lock_guard<std::mutex> dl(g_depthLock); for (int k = 0; k < 4; k++) rect[k] = g_deskRect[k]; }
            float ax[3], ay[3], n[3]; axesOf(tv, ax, ay, n);
            const float dL = (rect[0] - 0.5f) * tv->wm, dW = (rect[2] - rect[0]) * tv->wm;   // (la imagen de la Mac, en metros)
            const float dT = (0.5f - rect[1]) * tv->hm, dH = (rect[3] - rect[1]) * tv->hm;
            for (UiPanel *w : g_ui) {
                if (w->dead || !w->placed || !ids.count(w->id) || !panelShown(w)) continue;
                const float d[3] = {w->pose.position.x - tv->pose.position.x, w->pose.position.y - tv->pose.position.y, w->pose.position.z - tv->pose.position.z};
                // (su imagen, en los ejes de la pantalla de la Mac)
                const float cx = dot3(d, ax) + ((w->vrect[0] + w->vrect[2]) / 2 - 0.5f) * w->wm;
                const float cy = dot3(d, ay) + (0.5f - (w->vrect[1] + w->vrect[3]) / 2) * w->hm;
                const float ww = (w->vrect[2] - w->vrect[0]) * w->wm, wh = (w->vrect[3] - w->vrect[1]) * w->hm;
                const float sx = fabsf(cx - (dL + dW / 2)) / std::max(0.1f, (dW + ww) / 2), sy = fabsf(cy - (dT - dH / 2)) / std::max(0.1f, (dH + wh) / 2);
                char side; float a0, a1;
                if (sx >= sy) { side = cx > dL + dW / 2 ? 'r' : 'l'; a0 = (dT - (cy + wh / 2)) / dH; a1 = (dT - (cy - wh / 2)) / dH; }
                else { side = cy > dT - dH / 2 ? 'u' : 'd'; a0 = (cx - ww / 2 - dL) / dW; a1 = (cx + ww / 2 - dL) / dW; }
                // ¿otra ventana en el medio? (del borde de la pantalla al borde de la ventana que la mira, en tres alturas)
                bool direct = true;
                float wx[3], wy[3], wn[3]; axesOf(w, wx, wy, wn);
                for (int i = -1; i <= 1 && direct; i++) {
                    float a[3], b[3], m[3], dir[3];
                    for (int k = 0; k < 3; k++) {
                        const float lr = side == 'r' ? 1.f : side == 'l' ? -1.f : 0.f, ud = side == 'u' ? 1.f : side == 'd' ? -1.f : 0.f;
                        a[k] = (&tv->pose.position.x)[k] + ax[k] * (lr * tv->wm / 2 + (lr == 0 ? i * tv->wm * 0.3f : 0)) + ay[k] * (ud * tv->hm / 2 + (ud == 0 ? i * tv->hm * 0.3f : 0));
                        b[k] = (&w->pose.position.x)[k] - wx[k] * lr * w->wm / 2 - wy[k] * ud * w->hm / 2 + (lr == 0 ? wx[k] * i * w->wm * 0.3f : wy[k] * i * w->hm * 0.3f);
                        m[k] = (a[k] + b[k]) / 2; dir[k] = m[k] - app.headPos[k];
                    }
                    const float L = sqrtf(dot3(dir, dir));
                    if (L < 0.1f) continue;
                    for (int k = 0; k < 3; k++) dir[k] /= L;
                    for (UiPanel *q : g_ui) {
                        if (q == tv || q == w || q->dead || !q->placed || q->parent || q->hud || !panelShown(q) || !windowLike(q)) continue;
                        float t, u, v;
                        if (hitUi(q, app.headPos, dir, t, u, v) == 1 && t < L + 0.3f) { direct = false; break; }
                    }
                }
                char e[160];
                snprintf(e, sizeof e, "%s{\"id\":%d,\"s\":\"%c\",\"a0\":%.2f,\"a1\":%.2f,\"d\":%s}", list.empty() ? "" : ",", w->id, side, a0, a1, direct ? "true" : "false");
                list += e;
            }
        }
    }
    const std::string msg = "{\"type\":\"tornpos\",\"torn\":[" + list + "]}";
    {   // (para el registro: si hay ventanas sacadas y no se manda ninguna, por qué)
        static std::string why0;
        std::string why = ids.empty() ? "" : list.empty() ? "sacadas " + std::to_string(ids.size()) + ", ninguna a la vista" : "ok";
        if (why != why0) { why0 = why; if (!why.empty()) sendLog("[ventanas] Lugar de las sacadas: %s · %s", why.c_str(), msg.c_str()); }
    }
    if (msg == sent && nowMs() - sentAt < 5000) return;
    if (list.empty() && sent.empty()) return;
    sent = list.empty() ? "" : msg; sentAt = nowMs();
    sendPacket(msg);
}

/// Renovar las pausas de captura hasta que las ventanas vuelvan a verse.
static bool inSight(const App &app, const UiPanel *p) {
    float d[3] = {p->pose.position.x - app.headPos[0], p->pose.position.y - app.headPos[1], p->pose.position.z - app.headPos[2]};
    const float l = sqrtf(dot3(d, d));
    if (l <= 0.05f) return true;
    const float c = dot3(d, app.headFwd) / l;
    // (la vista del Quest 3 es de unos 110°: se cuenta como vista con un margen y la mitad de su tamaño)
    const float half = atanf(0.5f * std::max(p->wm, p->hm) / l);
    return acosf(std::max(-1.f, std::min(1.f, c))) < 1.08f + half;
}
static void seenUpdate(App &app) {
    static double last = 0;
    static std::string sent;
    if (nowMs() - last < 250) return;
    last = nowMs();
    std::string ids;
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        for (UiPanel *p : g_ui) {
            if (p->dead || !p->placed) continue;
            const bool mac = p->tv || p->id == MONITOR_PANEL || p->macScreen || windowLike(p);
            if (!mac) continue;
            // Keep the producer alive until the first actual decoded frame.
            // DeskUi reports the screen visible only after this handshake.
            if(p->tv && g_nativeDesk && deskStatus.load()<=0) continue;
            bool seen = !hiddenByLoading(p) && !(p->tv && !g_deskVisible);
            if (seen) seen = inSight(app, p);
            if (!seen) { if (!ids.empty()) ids += ","; ids += std::to_string(p->tv ? 0u : (uint32_t)p->id); }
        }
    }
    static double heartbeat=0;
    if (ids == sent && (ids.empty() || last-heartbeat < 1000)) return;
    heartbeat=last;
    sent = ids;
    sendPacket("{\"type\":\"unseen\",\"unseen\":[" + ids + "]}");
}

/// Te sacaste el visor o la app quedó tapada: acá no se dibuja nada, y sin este aviso (que no vence solo, porque el visor
/// puede quedar dormido) la Mac seguía codificando y mandando su pantalla para nadie
static void awayUpdate(App &app) {
    static int sock = -1;
    static bool told = false;
    const int now = g_sock.load();
    if (now != sock) { sock = now; told = false; }   // (en una conexión nueva, la Mac arranca creyendo que la mirás)
    const bool away = app.state != XR_SESSION_STATE_VISIBLE && app.state != XR_SESSION_STATE_FOCUSED;
    if (now < 0 || away == told) return;
    if (sendPacket(away ? "{\"type\":\"unseen\",\"unseen\":[],\"on\":false}" : "{\"type\":\"unseen\",\"unseen\":[]}")) told = away;
}

/// VRmin OS: lo decodificado (escritorio y monitor) pasa a su imagen apenas está, no recién en la próxima vuelta del
/// dibujo: así ya está listo cuando se arma el cuadro (antes esperaba hasta un cuadro más: se notaba al escribir)
// Call only under g_deskLock. The compositor owns the queue, including
// acquire/release. Never call the OpenXR swapchain image APIs on it.
static void drainDesktop() {
    AMediaCodecBufferInfo info{};
    ssize_t idx;
    while(g_deskCodec && (idx=AMediaCodec_dequeueOutputBuffer(g_deskCodec,&info,0))>=0) {
        if(AMediaCodec_releaseOutputBuffer(g_deskCodec,idx,true)==AMEDIA_OK) {
            deskOutput=1+int(info.presentationTimeUs&1);
            ++g_deskDecoded;
        }
    }
}
static void startVideoDrain() {
    static bool started = false;
    if (started) return;
    started = true;
    std::thread([] {
        AMediaCodecBufferInfo info;
        ssize_t idx;
        double activeUntil=0;
        bool delivered=false;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(drainMutex);
                if (nowMs()>activeUntil)
                    drainSignal.wait(lock,[]{return drainPending;});
                else if(!drainPending)
                    drainSignal.wait_for(lock,std::chrono::milliseconds(delivered?6:2),[]{return drainPending;});
                if (drainPending) activeUntil=nowMs()+35;
                drainPending=false;
            }
            {
                std::lock_guard<std::mutex> lk(g_deskLock);
                const auto previous=g_deskDecoded.load();
                drainDesktop();
                delivered=previous!=g_deskDecoded.load();
            }
            {
                std::lock_guard<std::mutex> lk(g_monLock);
                if (g_monCodec) while ((idx = AMediaCodec_dequeueOutputBuffer(g_monCodec, &info, 0)) >= 0)
                    AMediaCodec_releaseOutputBuffer(g_monCodec, (size_t)idx, true);
            }
        }
    }).detach();
}

static void stopDirect(App &app) {
    {
        std::lock_guard<std::mutex> lk(g_deskLock);
        if(g_deskCodec) {
            AMediaCodec_stop(g_deskCodec);
            AMediaCodec_delete(g_deskCodec);
            g_deskCodec=nullptr;
        }
        g_deskW=g_deskH=0;
        deskOutput=0; deskStatus=0;
        g_deskNeedKey=true;
    }
    if(app.previousDesk) xrDestroySwapchain(app.previousDesk);
    app.previousDesk=XR_NULL_HANDLE;
    if(app.deskSurface) xrDestroySwapchain(app.deskSurface);
    app.deskSurface=XR_NULL_HANDLE;
    app.directLayout=0;
    app.ledReady=false; app.glowSample=-1000;
    { std::lock_guard<std::mutex> lk(previewLock); deskPreview.clear(); }
}

// A resize requires a new producer/consumer pair. Only publish the codec to
// the receiver after configure+start. Don't hold either lock during XR calls.
static void updateDesk(App &app) {
    const double now=nowMs();
    const auto size=deskSize.load();
    const int w=int(size>>16),h=int(size&65535);
    if(!w || !h) { if(app.deskSurface) stopDirect(app); return; }
    if(app.previousDesk && now>=app.previousUntil) {
        xrDestroySwapchain(app.previousDesk);
        app.previousDesk=XR_NULL_HANDLE;
    }
    if(now<app.deskRetry) return;
    if(w==g_deskW && h==g_deskH && app.deskSurface) {
        int output=deskOutput.load();
        if(output && !app.directLayout) {
            sendLog("OpenXR directo: primer cuadro %dx%d en %.0f ms",w,h,now-app.deskStart);
            macTapMs.exchange(0);
            deskStatus=1;
        }
        if(output && app.previousDesk) {
            xrDestroySwapchain(app.previousDesk);
            app.previousDesk=XR_NULL_HANDLE;
        }
        app.directLayout=output;
        if(!output && now-app.deskStart>500) {
            if(now-app.deskStart>4000) {
                sendLog("OpenXR directo: sin salida del decodificador, reiniciando la superficie");
                stopDirect(app); deskStatus=-2; app.deskRetry=now+500;
            } else requestDeskKey();
        }
        return;
    }
    // A width change may need a keyframe. Keep the last submitted mono
    // image briefly, with its own extent. Only one decoder runs at any time.
    const bool keep=app.deskSurface && app.directLayout==1 && now<stretchUntil.load();
    auto old=keep?app.deskSurface:XR_NULL_HANDLE;
    const int oldW=g_deskW,oldH=g_deskH;
    if(keep) app.deskSurface=XR_NULL_HANDLE;
    stopDirect(app);
    app.deskRetry=now+1500;
    if(old) {
        app.previousDesk=old; app.previousUntil=now+600.;
        app.previousW=oldW; app.previousH=oldH;
        stretchUntil=0;
    }
    JNIEnv *env=jenv();
    if(!env || !app.makeDesk) {
        stopDirect(app);
        sendLog("Pantalla Mac: falta XR_KHR_android_surface_swapchain");
        deskStatus=-1;
        app.deskRetry=now+30000;
        return;
    }
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.width=w; ci.height=h;
    // XR_KHR_android_surface_swapchain requires format, sampleCount,
    // faceCount, arraySize and mipCount to be zero, unlike a GL swapchain.
    ci.usageFlags=XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    jobject surface=nullptr;
    XrResult result=app.makeDesk(app.session,&ci,&app.deskSurface,&surface);
    ANativeWindow *window=XR_SUCCEEDED(result) && surface ? ANativeWindow_fromSurface(env,surface) : nullptr;
    // Quest owns the global Surface reference and releases it in xrDestroySwapchain.
    // We own the ANativeWindow acquired above and any JNI local in this frame.
    if(XR_SUCCEEDED(result) && surface && env->GetObjectRefType(surface)==JNILocalRefType)
        env->DeleteLocalRef(surface);
    if(!window) {
        sendLog("OpenXR directo: no se pudo crear superficie (%d)",int(result));
        stopDirect(app); deskStatus=-2; return;
    }
    auto *codec=AMediaCodec_createDecoderByType("video/avc");
    auto *fmt=AMediaFormat_new();
    if(fmt) {
        AMediaFormat_setString(fmt,AMEDIAFORMAT_KEY_MIME,"video/avc");
        AMediaFormat_setInt32(fmt,AMEDIAFORMAT_KEY_WIDTH,w);
        AMediaFormat_setInt32(fmt,AMEDIAFORMAT_KEY_HEIGHT,h);
        AMediaFormat_setInt32(fmt,"low-latency",1);
        AMediaFormat_setInt32(fmt,"vendor.qti-ext-dec-low-latency.enable",1);
        AMediaFormat_setInt32(fmt,"priority",0);
    }
    bool ok=codec && fmt && AMediaCodec_configure(codec,fmt,window,nullptr,0)==AMEDIA_OK &&
        AMediaCodec_start(codec)==AMEDIA_OK;
    ANativeWindow_release(window);
    if(fmt) AMediaFormat_delete(fmt);
    if(!ok) {
        if(codec) AMediaCodec_delete(codec);
        sendLog("OpenXR directo: no se pudo iniciar MediaCodec");
        stopDirect(app); deskStatus=-2; return;
    }
    startVideoDrain();
    {
        std::lock_guard<std::mutex> lk(g_deskLock);
        g_deskW=w; g_deskH=h; g_deskCodec=codec;
    }
    app.deskStart=now;
    app.deskRetry=0;
    requestDeskKey();
}

struct Ray { float o[3], d[3], len; bool hit; bool hidden = false, quiet = false, gaze = false; int hand = -1; XrPosef pose{}; float trig = 0, squeeze = 0; bool trigTouch = false, thumbTouch = false; bool mouse = false;
            float alpha = 1.f; };   // (VRmin OS: el puntero de la mano, apagándose mientras usás el mouse o el teclado)

/// Rayos de los dos controles hasta el panel que tocan (o 2,5 m si no tocan nada).
static int computeRays(App &app, XrTime t, const PanelPose &pl, const PanelPose &pd, Ray rays[2]) {
    int n = 0;
    for (int h = 0; h < 2; h++) {
        XrSpaceLocation a{XR_TYPE_SPACE_LOCATION};
        if (XR_FAILED(xrLocateSpace(app.aimSpace[h], app.space, t, &a))) continue;
        if (!(a.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) || !(a.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) continue;
        Ray &r = rays[n];
        r.o[0] = a.pose.position.x; r.o[1] = a.pose.position.y; r.o[2] = a.pose.position.z;
        const float fw[3] = {0, 0, -1};
        rotate(a.pose.orientation, fw, r.d);
        r.len = 2.5f; r.hit = false;
        float tt;
        if (hitPanel(pl, r.o, r.d, tt) && tt < r.len) { r.len = tt; r.hit = true; }
        if (hitPanel(pd, r.o, r.d, tt) && tt < r.len) { r.len = tt; r.hit = true; }
        n++;
    }
    return n;
}

static void drawQuad(App &app, const float v[20]) {
    glBindBuffer(GL_ARRAY_BUFFER, app.lineVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, 20 * sizeof(float), v);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

struct Bar { float c[3], ax[3], ay[3], hw, hh; bool hot; float a = 0.4f; float col = 1.f; float soft = 0.f; bool amber = false, pill = false;
             bool arc = false; float arcR = 0, arcT = 0; bool ring = false; };   // (ring: el indicador de la perilla; soft, cuánto)   // (arc: un cuarto de círculo de radio arcR y medio grosor arcT, en fracción de hw)

// ---------------------------------------------------------------------------
// Manos: cada control se ve como un objeto (control remoto, celular, banana o lápiz), armado con cajitas.
// Coordenadas del control (pose «aim»): X derecha, Y arriba, -Z hacia adelante (de ahí sale el láser).
// ---------------------------------------------------------------------------
/// Formas de las piezas (todas de tamaño 1, centradas): caja, cilindro, esfera, prisma de 6 lados y cono (eje Z)
enum HandShape { SH_BOX = 0, SH_CYL, SH_SPHERE, SH_HEX, SH_CONE, SH_BANANA, SH_BANANA_NECK, SH_BANANA_TIP, SH_REMOTE, SH_COUNT };
struct HandPart { float c[3], s[3]; float R[9]; float col[3]; float emit; bool skin; int shape; };

// Banana: una superficie lisa a lo largo de una curva, con 5 aristas suaves (como las de verdad).
// t = 0 punta de adelante … 1 donde empieza el cabo; a = ángulo alrededor
static void bananaFrame(float t, float c[3], float T[3], float N[3]) {
    float u = (t - 0.5f) * 2.2f;
    c[0] = 0; c[1] = 0.045f * (1 - cosf(u)) - 0.01f; c[2] = -0.01f + t * 0.19f;
    float dy = 0.045f * 2.2f * sinf(u), dz = 0.19f, l = sqrtf(dy * dy + dz * dz);
    T[0] = 0; T[1] = dy / l; T[2] = dz / l;
    N[0] = 0; N[1] = dz / l; N[2] = -dy / l;   // «arriba» de la banana en cada punto
}
static float bananaRadius(float t) {
    float r = 0.0182f * powf(std::max(0.f, sinf(3.14159265f * std::min(1.f, t * 1.04f))), 0.55f);
    if (t > 0.9f) r = std::max(r, 0.0062f - (t - 0.9f) * 0.012f);   // el cuello se angosta hacia el cabo
    return std::max(r, 0.0024f);
}
static void bananaPoint(float t, float a, float p[3]) {
    float c[3], T[3], N[3];
    bananaFrame(t, c, T, N);
    float rr = bananaRadius(t) * (1 + 0.06f * cosf(5 * a + 0.3f));   // 5 aristas redondeadas
    float x = rr * cosf(a), n = rr * sinf(a) * 0.92f;
    for (int k = 0; k < 3; k++) p[k] = c[k] + (k == 0 ? x : 0) + N[k] * n;
}

/// Mallas de las formas, una detrás de otra (posición + normal); first/count de cada forma
static void buildHandMeshes(std::vector<float> &v, int first[SH_COUNT], int count[SH_COUNT]) {
    auto vert = [&](float x, float y, float z, float nx, float ny, float nz) {
        v.push_back(x); v.push_back(y); v.push_back(z); v.push_back(nx); v.push_back(ny); v.push_back(nz);
    };
    auto start = [&](int sh) { first[sh] = (int)(v.size() / 6); };
    auto end = [&](int sh) { count[sh] = (int)(v.size() / 6) - first[sh]; };
    // caja
    start(SH_BOX);
    const float F[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (auto &f : F) {
        float a[3] = {0, 0, 0};
        if (f[0] != 0) a[1] = 1; else a[0] = 1;
        float b[3] = {f[1] * a[2] - f[2] * a[1], f[2] * a[0] - f[0] * a[2], f[0] * a[1] - f[1] * a[0]};
        const float cr[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        for (auto &k : cr)
            vert(0.5f * (f[0] + a[0] * k[0] + b[0] * k[1]), 0.5f * (f[1] + a[1] * k[0] + b[1] * k[1]), 0.5f * (f[2] + a[2] * k[0] + b[2] * k[1]), f[0], f[1], f[2]);
    }
    end(SH_BOX);
    // cilindros y cono: N lados, radio 0.5 (el cono termina en punta en z = -0.5)
    auto tube = [&](int sh, int N, bool smooth, bool cone) {
        start(sh);
        const float slope = cone ? 0.5f : 0;   // la normal del cono se inclina hacia adelante
        for (int i = 0; i < N; i++) {
            float a0 = 6.2831853f * i / N, a1 = 6.2831853f * (i + 1) / N, am = (a0 + a1) / 2;
            float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
            float n0x = smooth ? c0 : cosf(am), n0y = smooth ? s0 : sinf(am), n1x = smooth ? c1 : cosf(am), n1y = smooth ? s1 : sinf(am);
            float k = cone ? 1 / sqrtf(1 + slope * slope) : 1;
            float r0 = cone ? 0.f : 0.5f;   // radio en z = -0.5
            vert(0.5f * c0, 0.5f * s0, 0.5f, n0x * k, n0y * k, -slope * k);
            vert(0.5f * c1, 0.5f * s1, 0.5f, n1x * k, n1y * k, -slope * k);
            vert(r0 * c1, r0 * s1, -0.5f, n1x * k, n1y * k, -slope * k);
            vert(0.5f * c0, 0.5f * s0, 0.5f, n0x * k, n0y * k, -slope * k);
            vert(r0 * c1, r0 * s1, -0.5f, n1x * k, n1y * k, -slope * k);
            vert(r0 * c0, r0 * s0, -0.5f, n0x * k, n0y * k, -slope * k);
            // tapas
            vert(0, 0, 0.5f, 0, 0, 1); vert(0.5f * c1, 0.5f * s1, 0.5f, 0, 0, 1); vert(0.5f * c0, 0.5f * s0, 0.5f, 0, 0, 1);
            if (!cone) { vert(0, 0, -0.5f, 0, 0, -1); vert(0.5f * c0, 0.5f * s0, -0.5f, 0, 0, -1); vert(0.5f * c1, 0.5f * s1, -0.5f, 0, 0, -1); }
        }
        end(sh);
    };
    tube(SH_CYL, 20, true, false);
    // esfera
    start(SH_SPHERE);
    const int ST = 8, SL = 12;
    for (int i = 0; i < ST; i++)
        for (int j = 0; j < SL; j++) {
            float t0 = 3.14159265f * i / ST, t1 = 3.14159265f * (i + 1) / ST, p0 = 6.2831853f * j / SL, p1 = 6.2831853f * (j + 1) / SL;
            float P[4][3] = {{sinf(t0) * cosf(p0), sinf(t0) * sinf(p0), cosf(t0)}, {sinf(t0) * cosf(p1), sinf(t0) * sinf(p1), cosf(t0)},
                             {sinf(t1) * cosf(p1), sinf(t1) * sinf(p1), cosf(t1)}, {sinf(t1) * cosf(p0), sinf(t1) * sinf(p0), cosf(t1)}};
            const int idx[6] = {0, 2, 1, 0, 3, 2};
            for (int k : idx) vert(0.5f * P[k][0], 0.5f * P[k][1], 0.5f * P[k][2], P[k][0], P[k][1], P[k][2]);
        }
    end(SH_SPHERE);
    tube(SH_HEX, 6, false, false);
    tube(SH_CONE, 20, true, true);
    // banana (ya en su lugar y tamaño: se dibuja con escala 1), en tres tramos de color
    auto banana = [&](int sh, float t0, float t1, int NT) {
        start(sh);
        const int NA = 30;
        auto P = [&](float t, float a, float o[3]) { bananaPoint(t, a, o); };
        auto normal = [&](float t, float a, float n[3]) {
            float p0[3], pa[3], pt[3], c[3], T[3], N[3];
            const float e = 0.002f;
            // diferencias hacia adelante (o hacia atrás en el borde t = 1, para no dividir por cero)
            float sg = t + e <= 1 ? 1.f : -1.f;
            P(t, a, p0); P(t, a + e, pa); P(t + sg * e, a, pt);
            float da[3] = {pa[0] - p0[0], pa[1] - p0[1], pa[2] - p0[2]}, dt[3] = {(pt[0] - p0[0]) * sg, (pt[1] - p0[1]) * sg, (pt[2] - p0[2]) * sg};
            n[0] = da[1] * dt[2] - da[2] * dt[1]; n[1] = da[2] * dt[0] - da[0] * dt[2]; n[2] = da[0] * dt[1] - da[1] * dt[0];
            bananaFrame(t, c, T, N);
            float out = n[0] * (p0[0] - c[0]) + n[1] * (p0[1] - c[1]) + n[2] * (p0[2] - c[2]);
            float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * (out < 0 ? -1 : 1);
            for (int k = 0; k < 3; k++) n[k] /= l;
        };
        for (int i = 0; i < NT; i++)
            for (int j = 0; j < NA; j++) {
                float ta = t0 + (t1 - t0) * i / NT, tb = t0 + (t1 - t0) * (i + 1) / NT;
                float aa = 6.2831853f * j / NA, ab = 6.2831853f * (j + 1) / NA;
                const float q[4][2] = {{ta, aa}, {tb, aa}, {tb, ab}, {ta, ab}};
                const int idx[6] = {0, 1, 2, 0, 2, 3};
                for (int k : idx) {
                    float p[3], n[3];
                    P(q[k][0], q[k][1], p); normal(q[k][0], q[k][1], n);
                    vert(p[0], p[1], p[2], n[0], n[1], n[2]);
                }
            }
        end(sh);
    };
    banana(SH_BANANA, 0.04f, 0.9f, 40);
    banana(SH_BANANA_NECK, 0.9f, 1.0f, 6);
    banana(SH_BANANA_TIP, 0.0f, 0.04f, 3);
}

/// sRGB (como se eligen los colores) → lineal (lo que espera el visor)
static float lin(float c) { return powf(c, 2.2f); }

/// Rotación (columnas = ejes X, Y, Z de la pieza) a partir de giros en X, Y y Z: R = Ry · Rx · Rz
static void eulerBasis(float rx, float ry, float rz, float R[9]) {
    float cx = cosf(rx), sx = sinf(rx), cy = cosf(ry), sy = sinf(ry), cz = cosf(rz), sz = sinf(rz);
    float A[9] = {cz, cx * sz, sx * sz, -sz, cx * cz, sx * cz, 0, -sx, cx};   // Rx · Rz (columnas)
    for (int c = 0; c < 3; c++) {
        float x = A[c * 3], y = A[c * 3 + 1], z = A[c * 3 + 2];
        R[c * 3] = cy * x + sy * z; R[c * 3 + 1] = y; R[c * 3 + 2] = -sy * x + cy * z;
    }
}

/// Armado de los objetos y la mano. Coordenadas del control: X derecha, Y arriba, -Z adelante.
struct HandBuilder {
    std::vector<HandPart> &out;
    float r = 0, g = 0, b = 0;
    bool skin = false;
    /// Botón que se hunde y se ilumina al apretar el gatillo (pressAmt de 0 a 1)
    bool pressing = false;
    float pressAmt = 0, sink = 0, glow = 0;
    explicit HandBuilder(std::vector<HandPart> &o) : out(o) { }
    HandBuilder &color(float rr, float gg, float bb) { r = rr; g = gg; b = bb; return *this; }
    void push(HandPart p) {
        if (pressing) { p.c[1] -= pressAmt * sink; p.emit += pressAmt * glow; }
        out.push_back(p);
    }
    /// Pieza de tamaño (sx, sy, sz) centrada en (cx, cy, cz), girada rx/ry/rz
    void part(int shape, float cx, float cy, float cz, float sx, float sy, float sz, float rx = 0, float ry = 0, float rz = 0, float emit = 0) {
        HandPart p{{cx, cy, cz}, {sx, sy, sz}, {}, {lin(r), lin(g), lin(b)}, emit, skin, shape};
        eulerBasis(rx, ry, rz, p.R);
        push(p);
    }
    /// Pieza con sus ejes dados (X, Y, Z deben ser perpendiculares y de largo 1)
    void oriented(int shape, const float c[3], const float X[3], const float Y[3], const float Z[3], float sx, float sy, float sz, float emit = 0) {
        HandPart p{{c[0], c[1], c[2]}, {sx, sy, sz}, {X[0], X[1], X[2], Y[0], Y[1], Y[2], Z[0], Z[1], Z[2]}, {lin(r), lin(g), lin(b)}, emit, skin, shape};
        push(p);
    }
    void box(float cx, float cy, float cz, float sx, float sy, float sz, float rx = 0, float ry = 0, float rz = 0, float emit = 0) {
        part(SH_BOX, cx, cy, cz, sx, sy, sz, rx, ry, rz, emit);
    }
    /// Botón redondo sobre una cara de arriba (cilindro parado, eje Y)
    void dotY(float cx, float cy, float cz, float d, float h, float emit = 0) { part(SH_CYL, cx, cy, cz, d, d, h, 1.5708f, 0, 0, emit); }
    /// Rectángulo con esquinas redondeadas, acostado (en el plano XZ), de alto h
    void roundedRect(float cx, float cy, float cz, float w, float h, float l, float rad, float emit = 0) {
        box(cx, cy, cz, w, h, l - 2 * rad, 0, 0, 0, emit);
        box(cx, cy, cz, w - 2 * rad, h, l, 0, 0, 0, emit);
        for (int i = 0; i < 4; i++)
            dotY(cx + (i & 1 ? 1 : -1) * (w / 2 - rad), cy, cz + (i & 2 ? 1 : -1) * (l / 2 - rad), 2 * rad, h, emit);
    }
    /// Tramo redondeado entre dos puntos (cápsula: cilindro + esferas en las puntas). dy: grosor en el otro sentido
    void segment(const float a[3], const float bpt[3], float d, float dy = 0, bool caps = true, int shape = SH_CYL) {
        if (dy <= 0) dy = d;
        float v[3] = {bpt[0] - a[0], bpt[1] - a[1], bpt[2] - a[2]};
        float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (len < 1e-5f) return;
        float z[3] = {v[0] / len, v[1] / len, v[2] / len};
        float ref[3] = {0, 0, 1};
        if (fabsf(z[2]) > 0.9f) { ref[1] = 1; ref[2] = 0; }
        float x[3] = {ref[1] * z[2] - ref[2] * z[1], ref[2] * z[0] - ref[0] * z[2], ref[0] * z[1] - ref[1] * z[0]};
        float xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
        for (float &k : x) k /= xl;
        float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
        HandPart p{{(a[0] + bpt[0]) / 2, (a[1] + bpt[1]) / 2, (a[2] + bpt[2]) / 2}, {d, dy, len},
                   {x[0], x[1], x[2], y[0], y[1], y[2], z[0], z[1], z[2]}, {lin(r), lin(g), lin(b)}, 0, skin, shape};
        push(p);
        if (caps)
            for (const float *e : {a, bpt}) {
                HandPart s = p;
                s.shape = SH_SPHERE;
                s.c[0] = e[0]; s.c[1] = e[1]; s.c[2] = e[2];
                s.s[2] = std::min(d, dy);
                push(s);
            }
    }
};

// ---------------------------------------------------------------------------
// Mano: un esqueleto de mano real (palma, cinco dedos con sus falanges, muñeca y antebrazo con manga).
// Se arma la derecha en sus propias coordenadas H (origen en la muñeca; X hacia el pulgar, Y hacia los dedos,
// Z saliendo de la palma) y después se ubica en el control; la izquierda es el espejo.
// Para agarrar un objeto, cada dedo se va cerrando hasta tocarlo (como en la vida real) y el pulgar
// se dobla para llegar al botón.
// ---------------------------------------------------------------------------

/// Tonos de piel (sRGB), de más claro a más oscuro
static const float SKIN_TONES[6][3] = {
    {0.97f, 0.86f, 0.78f}, {0.92f, 0.75f, 0.63f}, {0.80f, 0.60f, 0.45f},
    {0.63f, 0.43f, 0.30f}, {0.44f, 0.29f, 0.19f}, {0.29f, 0.19f, 0.13f},
};

static inline void v3sub(const float a[3], const float b[3], float o[3]) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }
static inline float v3dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void v3cross(const float a[3], const float b[3], float o[3]) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x; o[1] = y; o[2] = z;
}
static inline float v3norm(float a[3]) { float l = sqrtf(v3dot(a, a)); if (l > 1e-9f) { a[0] /= l; a[1] /= l; a[2] /= l; } return l; }
/// Gira v alrededor del eje k (de largo 1) un ángulo a
static void v3rot(const float v[3], const float k[3], float a, float o[3]) {
    float c = cosf(a), s = sinf(a), kv[3], d = v3dot(k, v);
    v3cross(k, v, kv);
    for (int i = 0; i < 3; i++) o[i] = v[i] * c + kv[i] * s + k[i] * d * (1 - c);
}

/// Distancia (con signo) a la superficie de lo que tiene la mano, en coordenadas del control. 1 = lejos (sin objeto)
static float objectSDF(int model, const float p[3]) {
    auto rbox = [&](float cx, float cy, float cz, float hx, float hy, float hz, float r) {
        float q[3] = {fabsf(p[0] - cx) - (hx - r), fabsf(p[1] - cy) - (hy - r), fabsf(p[2] - cz) - (hz - r)};
        float m[3] = {std::max(q[0], 0.f), std::max(q[1], 0.f), std::max(q[2], 0.f)};
        return sqrtf(v3dot(m, m)) + std::min(std::max(q[0], std::max(q[1], q[2])), 0.f) - r;
    };
    switch (model) {
    case 0: return rbox(0, 0, 0.075f, 0.023f, 0.01f, 0.085f, 0.006f);
    case 1: return rbox(0, 0, 0.068f, 0.0355f, 0.0041f, 0.0735f, 0.003f);
    case 2: {
        // la banana avanza casi derecho en Z: buscar solo cerca del tramo que corresponde
        float best = 1;
        int i0 = (int)floorf((p[2] + 0.01f) / 0.19f * 40.f);
        if (i0 < -8 || i0 > 48) {   // lejos de las puntas: alcanza con las puntas
            float t = i0 < 0 ? 0.f : 1.f, c[3], T[3], N[3];
            bananaFrame(t, c, T, N);
            float d[3]; v3sub(p, c, d);
            return sqrtf(v3dot(d, d)) - bananaRadius(t);
        }
        for (int i = std::max(0, i0 - 7); i <= std::min(40, i0 + 7); i++) {
            float t = i / 40.f, c[3], T[3], N[3];
            bananaFrame(t, c, T, N);
            float d[3]; v3sub(p, c, d);
            best = std::min(best, sqrtf(v3dot(d, d)) - bananaRadius(t));
        }
        return best;
    }
    case 3: {
        float z = std::min(0.19f, std::max(-0.01f, p[2]));
        return sqrtf(p[0] * p[0] + p[1] * p[1] + (p[2] - z) * (p[2] - z)) - 0.0046f;
    }
    default: return 1;
    }
}

/// Dónde y cómo se agarra cada objeto (coordenadas del control, mano derecha)
struct ObjGrip {
    float fingers[3];   // hacia dónde apuntan los dedos (estirados)
    float palm[3];      // hacia dónde mira la palma
    float center[3];    // punto del objeto que queda en el medio de la palma
    float thumb[3];     // dónde apoya la yema del pulgar (el botón)
    bool thumbAnchor = false;   // center es dónde va la base del pulgar (no el medio de la palma): el celular
};

/// Mano vacía (con el reloj): relajada, con los dedos un poco doblados, como de costado
static const ObjGrip EMPTY_GRIP = {{0, -0.25f, -1}, {-1, 0, 0}, {0.004f, -0.034f, 0.035f}, {0, 0, 0}};

struct HandXf { float M[9]; float t[3]; };   // control = M · H + t (M en columnas)
static void xfPoint(const HandXf &x, const float h[3], float o[3]) {
    for (int r = 0; r < 3; r++) o[r] = x.M[r] * h[0] + x.M[3 + r] * h[1] + x.M[6 + r] * h[2] + x.t[r];
}
static void xfDir(const HandXf &x, const float h[3], float o[3]) {
    for (int r = 0; r < 3; r++) o[r] = x.M[r] * h[0] + x.M[3 + r] * h[1] + x.M[6 + r] * h[2];
}

// ---------------------------------------------------------------------------
// Mano lisa (estilo «VR hands»): UNA sola superficie suave para palma, dedos y pulgar, hecha una vez al empezar
// a partir de un esqueleto (formas redondeadas que se funden entre sí) y deformada por sus huesos en cada pose.
// Coordenadas H de la mano derecha: origen en la muñeca, X hacia el pulgar, Y hacia los dedos, Z sale de la palma.
// ---------------------------------------------------------------------------
namespace hmesh {

static const int NB = 16;   // huesos: 0 palma · 1…12 dedos (dedo f, falange j → 1 + f·3 + j) · 13…15 pulgar
static int parentOf(int b) { if (b <= 0) return -1; if (b <= 12) return (b - 1) % 3 == 0 ? 0 : b - 1; return b == 13 ? 0 : b - 1; }

// Esqueleto en reposo (mano abierta, como la referencia)
static const float MCP[4][3] = {{0.0255f, 0.0880f, 0}, {0.0060f, 0.0920f, 0}, {-0.0125f, 0.0875f, 0}, {-0.0300f, 0.0785f, 0.001f}};
static const float FAN[4] = {-0.13f, -0.03f, 0.07f, 0.17f};   // en abanico hacia afuera (el índice hacia el pulgar, el meñique hacia afuera)
static const float PH[4][3] = {{0.040f, 0.024f, 0.0205f}, {0.045f, 0.028f, 0.0215f}, {0.042f, 0.027f, 0.021f}, {0.033f, 0.0195f, 0.019f}};
static const float RAD[4][4] = {{0.0094f, 0.0086f, 0.0078f, 0.0068f}, {0.0097f, 0.0089f, 0.0080f, 0.0070f},
                                {0.0092f, 0.0084f, 0.0077f, 0.0067f}, {0.0081f, 0.0074f, 0.0068f, 0.0060f}};
static const float CMC[3] = {0.0190f, 0.0180f, 0.0040f};
static const float TL[3] = {0.042f, 0.031f, 0.027f};
static const float TRAD[4] = {0.0128f, 0.0112f, 0.0102f, 0.0084f};
static float tdir[3];          // dirección del pulgar en reposo

static float Jr[NB][3], Tr[NB][3];   // cabeza y punta de cada hueso, en reposo
struct Cone { float a[3], b[3], ra, rb; int bone; };
static std::vector<Cone> cones;      // formas del esqueleto (la palma además tiene una caja redondeada)

static float sdRoundCone(const float p[3], const float a[3], const float b[3], float r1, float r2) {
    float ba[3], pa[3]; v3sub(b, a, ba); v3sub(p, a, pa);
    float l2 = v3dot(ba, ba), rr = r1 - r2, a2 = l2 - rr * rr, il2 = 1.f / l2;
    float y = v3dot(pa, ba), z = y - l2;
    float xv[3] = {pa[0] * l2 - ba[0] * y, pa[1] * l2 - ba[1] * y, pa[2] * l2 - ba[2] * y};
    float x2 = v3dot(xv, xv), y2 = y * y * l2, z2 = z * z * l2;
    float k = (rr > 0 ? 1.f : rr < 0 ? -1.f : 0.f) * rr * rr * x2;
    if ((z > 0 ? 1.f : -1.f) * a2 * z2 > k) return sqrtf(x2 + z2) * il2 - r2;
    if ((y > 0 ? 1.f : -1.f) * a2 * y2 < k) return sqrtf(x2 + y2) * il2 - r1;
    return (sqrtf(x2 * a2 * il2) + y * rr) * il2 - r1;
}
static float smin(float a, float b, float k) { float h = std::max(k - fabsf(a - b), 0.f) / k; return std::min(a, b) - h * h * k * 0.25f; }
static float sdPalmBox(const float p[3]) {
    float q[3] = {fabsf(p[0] + 0.002f) - 0.028f, fabsf(p[1] - 0.050f) - 0.032f, fabsf(p[2] - 0.0005f) - 0.004f};
    float m[3] = {std::max(q[0], 0.f), std::max(q[1], 0.f), std::max(q[2], 0.f)};
    return sqrtf(v3dot(m, m)) + std::min(std::max(q[0], std::max(q[1], q[2])), 0.f) - 0.0095f;
}

static void buildSkeleton() {
    cones.clear();
    float t[3] = {0.70f, 0.62f, 0.35f};
    v3norm(t);
    for (int k = 0; k < 3; k++) tdir[k] = t[k];
    // palma: huesos del dorso hasta cada nudillo, la base carnosa del pulgar y la muñeca
    for (int f = 0; f < 4; f++) {
        Cone c{{MCP[f][0] * 0.5f, 0.008f, 0}, {MCP[f][0], MCP[f][1], MCP[f][2]}, 0.0125f, RAD[f][0] * 1.15f, 0};
        cones.push_back(c);
    }
    cones.push_back({{0.013f, 0.016f, 0.005f}, {0.027f, 0.046f, 0.0075f}, 0.0135f, 0.0112f, 0});
    for (int s = -1; s <= 1; s += 2) cones.push_back({{s * 0.0105f, -0.075f, 0}, {s * 0.0115f, 0.012f, 0}, 0.0172f, 0.0168f, 0});
    Jr[0][0] = 0; Jr[0][1] = 0; Jr[0][2] = 0; Tr[0][0] = 0; Tr[0][1] = 0.09f; Tr[0][2] = 0;
    // dedos (estirados, en abanico)
    for (int f = 0; f < 4; f++) {
        float d[3] = {-sinf(FAN[f]), cosf(FAN[f]), 0}, p[3] = {MCP[f][0], MCP[f][1], MCP[f][2]};
        for (int j = 0; j < 3; j++) {
            int b = 1 + f * 3 + j;
            float q[3] = {p[0] + d[0] * PH[f][j], p[1] + d[1] * PH[f][j], p[2] + d[2] * PH[f][j]};
            for (int k = 0; k < 3; k++) { Jr[b][k] = p[k]; Tr[b][k] = q[k]; }
            cones.push_back({{p[0], p[1], p[2]}, {q[0], q[1], q[2]}, RAD[f][j], RAD[f][j + 1], b});
            for (int k = 0; k < 3; k++) p[k] = q[k];
        }
    }
    // pulgar
    float p[3] = {CMC[0], CMC[1], CMC[2]};
    for (int j = 0; j < 3; j++) {
        int b = 13 + j;
        float q[3] = {p[0] + tdir[0] * TL[j], p[1] + tdir[1] * TL[j], p[2] + tdir[2] * TL[j]};
        for (int k = 0; k < 3; k++) { Jr[b][k] = p[k]; Tr[b][k] = q[k]; }
        cones.push_back({{p[0], p[1], p[2]}, {q[0], q[1], q[2]}, TRAD[j], TRAD[j + 1], b});
        for (int k = 0; k < 3; k++) p[k] = q[k];
    }
}

/// La forma de la mano en reposo (distancia con signo a su superficie)
static float handSDF(const float p[3]) {
    float palm = sdPalmBox(p);
    size_t i = 0;
    for (; i < cones.size() && cones[i].bone == 0; i++) {
        const Cone &c = cones[i];
        palm = smin(palm, sdRoundCone(p, c.a, c.b, c.ra, c.rb), i >= 5 ? 0.016f : 0.012f);
    }
    // cada dedo se funde suave con la palma, pero NO con los otros dedos (si no, quedan pegados entre sí)
    float d = palm;
    for (int f = 0; f < 4; f++) {
        float fd = 1;
        for (int j = 0; j < 3; j++, i++) fd = std::min(fd, sdRoundCone(p, cones[i].a, cones[i].b, cones[i].ra, cones[i].rb));
        d = std::min(d, smin(palm, fd, 0.007f));
    }
    float td = 1;
    for (int j = 0; j < 3; j++, i++) td = std::min(td, sdRoundCone(p, cones[i].a, cones[i].b, cones[i].ra, cones[i].rb));
    d = std::min(d, smin(palm, td, 0.012f));
    // corte limpio en la muñeca (redondeado apenas)
    float cut = -0.058f - p[1];
    float h = std::max(0.003f - fabsf(d - cut), 0.f) / 0.003f;
    return std::max(d, cut) + h * h * 0.003f * 0.25f;
}

/// «Surface nets»: convierte una distancia con signo en una malla lisa (vértices, normales, triángulos)
template <class F>
static void surfaceNets(F sdf, const float lo[3], const float hi[3], float vox, std::vector<float> &pos, std::vector<float> &nrm, std::vector<uint32_t> &idx) {
    int n[3];
    for (int k = 0; k < 3; k++) n[k] = (int)ceilf((hi[k] - lo[k]) / vox) + 1;
    std::vector<float> v((size_t)n[0] * n[1] * n[2]);
    auto G = [&](int i, int j, int k) -> float & { return v[((size_t)k * n[1] + j) * n[0] + i]; };
    for (int k = 0; k < n[2]; k++)
        for (int j = 0; j < n[1]; j++)
            for (int i = 0; i < n[0]; i++) {
                float p[3] = {lo[0] + i * vox, lo[1] + j * vox, lo[2] + k * vox};
                G(i, j, k) = sdf(p);
            }
    std::vector<int> cell((size_t)n[0] * n[1] * n[2], -1);
    auto C = [&](int i, int j, int k) -> int & { return cell[((size_t)k * n[1] + j) * n[0] + i]; };
    static const int E[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (int k = 0; k < n[2] - 1; k++)
        for (int j = 0; j < n[1] - 1; j++)
            for (int i = 0; i < n[0] - 1; i++) {
                float c[8];
                int neg = 0;
                for (int q = 0; q < 8; q++) { c[q] = G(i + (q & 1), j + ((q >> 1) & 1), k + ((q >> 2) & 1)); if (c[q] < 0) neg++; }
                if (neg == 0 || neg == 8) continue;
                float s[3] = {0, 0, 0};
                int cnt = 0;
                for (const auto &e : E) {
                    float a = c[e[0]], b = c[e[1]];
                    if ((a < 0) == (b < 0)) continue;
                    float t = a / (a - b);
                    for (int ax = 0; ax < 3; ax++) {
                        float pa = (e[0] >> ax) & 1, pb = (e[1] >> ax) & 1;
                        s[ax] += pa + (pb - pa) * t;
                    }
                    cnt++;
                }
                float p[3] = {lo[0] + (i + s[0] / cnt) * vox, lo[1] + (j + s[1] / cnt) * vox, lo[2] + (k + s[2] / cnt) * vox};
                // llevarlo justo a la superficie y calcular la normal
                for (int it = 0; it < 2; it++) {
                    const float e = vox * 0.25f;
                    float g[3];
                    for (int ax = 0; ax < 3; ax++) {
                        float p1[3] = {p[0], p[1], p[2]}, p0[3] = {p[0], p[1], p[2]};
                        p1[ax] += e; p0[ax] -= e;
                        g[ax] = sdf(p1) - sdf(p0);
                    }
                    v3norm(g);
                    float d = sdf(p);
                    if (fabsf(d) < vox) for (int ax = 0; ax < 3; ax++) p[ax] -= g[ax] * d;
                    if (it == 1) { nrm.push_back(g[0]); nrm.push_back(g[1]); nrm.push_back(g[2]); }
                }
                C(i, j, k) = (int)(pos.size() / 3);
                pos.push_back(p[0]); pos.push_back(p[1]); pos.push_back(p[2]);
            }
    // un cuadrilátero por cada arista de la grilla que cruza la superficie
    for (int k = 1; k < n[2] - 1; k++)
        for (int j = 1; j < n[1] - 1; j++)
            for (int i = 1; i < n[0] - 1; i++) {
                float a = G(i, j, k);
                for (int ax = 0; ax < 3; ax++) {
                    int di = ax == 0, dj = ax == 1, dk = ax == 2;
                    float b = G(i + di, j + dj, k + dk);
                    if ((a < 0) == (b < 0)) continue;
                    int q[4];
                    if (ax == 0) { q[0] = C(i, j - 1, k - 1); q[1] = C(i, j, k - 1); q[2] = C(i, j, k); q[3] = C(i, j - 1, k); }
                    else if (ax == 1) { q[0] = C(i - 1, j, k - 1); q[1] = C(i - 1, j, k); q[2] = C(i, j, k); q[3] = C(i, j, k - 1); }
                    else { q[0] = C(i - 1, j - 1, k); q[1] = C(i, j - 1, k); q[2] = C(i, j, k); q[3] = C(i - 1, j, k); }
                    if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[3] < 0) continue;
                    if (a < 0) std::swap(q[1], q[3]);
                    idx.push_back(q[0]); idx.push_back(q[1]); idx.push_back(q[2]);
                    idx.push_back(q[0]); idx.push_back(q[2]); idx.push_back(q[3]);
                }
            }
}

// La malla de la mano en reposo, y a qué huesos sigue cada vértice
static std::vector<float> rpos, rnrm;
static std::vector<uint32_t> ridx;
static std::vector<uint8_t> boneA;          // el hueso que más pesa en cada vértice
static std::vector<uint8_t> bi;             // hasta 3 huesos por vértice…
static std::vector<float> bw;               // …y cuánto sigue a cada uno (suman 1)

static float boneDist(int b, const float p[3]) {
    if (b == 0) {
        float d = sdPalmBox(p);
        for (const Cone &c : cones) if (c.bone == 0) d = std::min(d, sdRoundCone(p, c.a, c.b, c.ra, c.rb));
        return d;
    }
    for (const Cone &c : cones) if (c.bone == b) return sdRoundCone(p, c.a, c.b, c.ra, c.rb);
    return 1;
}

static void build() {
    buildSkeleton();
    const float lo[3] = {-0.058f, -0.062f, -0.03f}, hi[3] = {0.108f, 0.203f, 0.05f};
    rpos.clear(); rnrm.clear(); ridx.clear();
    surfaceNets(handSDF, lo, hi, 0.0021f, rpos, rnrm, ridx);
    size_t nv = rpos.size() / 3;
    boneA.resize(nv); bi.resize(nv * 3); bw.resize(nv * 3);
    for (size_t i = 0; i < nv; i++) {
        const float *p = &rpos[i * 3];
        // Pesos suaves: cada vértice sigue a los huesos más cercanos, más cuanto más cerca (así la piel se estira
        // en las uniones en vez de romperse)
        float w[NB];
        for (int b = 0; b < NB; b++) {
            float d = std::max(boneDist(b, p), 0.f) + 0.0018f;
            float d2 = d * d;
            w[b] = 1.f / (d2 * d2);
        }
        int top[3] = {-1, -1, -1};
        for (int b = 0; b < NB; b++)
            for (int k = 0; k < 3; k++)
                if (top[k] < 0 || w[b] > w[top[k]]) {
                    for (int m = 2; m > k; m--) top[m] = top[m - 1];
                    top[k] = b;
                    break;
                }
        float sum = 0;
        for (int k = 0; k < 3; k++) sum += w[top[k]];
        for (int k = 0; k < 3; k++) { bi[i * 3 + k] = (uint8_t)top[k]; bw[i * 3 + k] = w[top[k]] / sum; }
        boneA[i] = (uint8_t)top[0];
    }
}

/// Una pose: cuánto se dobla cada articulación de los dedos, cuánto se juntan, y dónde termina el pulgar (en H)
struct Pose { float flex[4][3]; float spread; float thumbT[3]; float thumbD0[3] = {0, 0, 0}; };

/// Transformación de cada hueso: v' = Q[b] + R[b] · (v − Jr[b])
struct BoneXf { float R[NB][9]; float Q[NB][3]; float tip[NB][3]; };

static void matRot(const float k[3], float a, float M[9]) {   // rotación alrededor de k (columnas)
    float c = cosf(a), s = sinf(a), t = 1 - c;
    M[0] = c + k[0] * k[0] * t;        M[3] = k[0] * k[1] * t - k[2] * s; M[6] = k[0] * k[2] * t + k[1] * s;
    M[1] = k[1] * k[0] * t + k[2] * s; M[4] = c + k[1] * k[1] * t;        M[7] = k[1] * k[2] * t - k[0] * s;
    M[2] = k[2] * k[0] * t - k[1] * s; M[5] = k[2] * k[1] * t + k[0] * s; M[8] = c + k[2] * k[2] * t;
}
static void matMul(const float A[9], const float B[9], float O[9]) {
    float T[9];
    for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) T[c * 3 + r] = A[r] * B[c * 3] + A[3 + r] * B[c * 3 + 1] + A[6 + r] * B[c * 3 + 2];
    for (int i = 0; i < 9; i++) O[i] = T[i];
}
static void matVec(const float M[9], const float v[3], float o[3]) {
    float x = M[0] * v[0] + M[3] * v[1] + M[6] * v[2], y = M[1] * v[0] + M[4] * v[1] + M[7] * v[2], z = M[2] * v[0] + M[5] * v[1] + M[8] * v[2];
    o[0] = x; o[1] = y; o[2] = z;
}
/// La rotación más corta que lleva la dirección a a la b
static void matFromTo(const float a[3], const float b[3], float M[9]) {
    float ax[3]; v3cross(a, b, ax);
    float s = v3norm(ax), c = v3dot(a, b);
    if (s < 1e-6f) { for (int i = 0; i < 9; i++) M[i] = (i % 4 == 0) ? 1.f : 0.f; return; }
    matRot(ax, atan2f(s, c), M);
}

/// Puntos de un dedo (nudillo, articulaciones y punta) para una pose, y sus huesos
static void fingerPose(int f, const float flex[3], float spread, float pts[4][3], float R[3][9]) {
    float dz = FAN[f] * (spread - 1);                         // juntar (o abrir) los dedos alrededor de Z
    const float Z[3] = {0, 0, 1};
    float Rz[9]; matRot(Z, dz, Rz);
    float side[3] = {cosf(FAN[f]), sinf(FAN[f]), 0};
    matVec(Rz, side, side);
    float acc = 0;
    for (int k = 0; k < 3; k++) pts[0][k] = MCP[f][k];
    for (int j = 0; j < 3; j++) {
        acc += flex[j];
        float Rf[9]; matRot(side, acc, Rf);
        matMul(Rf, Rz, R[j]);
        int b = 1 + f * 3 + j;
        float seg[3]; v3sub(Tr[b], Jr[b], seg);
        matVec(R[j], seg, seg);
        for (int k = 0; k < 3; k++) pts[j + 1][k] = pts[j][k] + seg[k];
    }
}

/// El pulgar: base fija, y las dos falanges llegan a la punta pedida (doblándose hacia «bend»)
static void thumbPose(const float T[3], const float bendHint[3], float P[4][3], const float *d0in = nullptr) {
    float toT[3]; v3sub(T, CMC, toT); v3norm(toT);
    float d0[3] = {tdir[0] * 0.6f + toT[0] * 0.4f, tdir[1] * 0.6f + toT[1] * 0.4f, tdir[2] * 0.6f + toT[2] * 0.4f};
    if (d0in && v3dot(d0in, d0in) > 0.5f) { d0[0] = d0in[0]; d0[1] = d0in[1]; d0[2] = d0in[2]; }
    v3norm(d0);
    for (int k = 0; k < 3; k++) { P[0][k] = CMC[k]; P[1][k] = CMC[k] + d0[k] * TL[0]; }
    float D[3]; v3sub(T, P[1], D);
    float dist = v3norm(D), l1 = TL[1], l2 = TL[2];
    dist = std::max(fabsf(l1 - l2) + 0.004f, std::min(dist, (l1 + l2) * 0.999f));
    float a = (l1 * l1 - l2 * l2 + dist * dist) / (2 * dist), h = sqrtf(std::max(0.f, l1 * l1 - a * a));
    float bend[3] = {bendHint[0], bendHint[1], bendHint[2]};
    float bd = v3dot(bend, D);
    for (int k = 0; k < 3; k++) bend[k] -= D[k] * bd;
    if (v3norm(bend) < 1e-5f) { bend[0] = 0; bend[1] = 0; bend[2] = -1; }
    for (int k = 0; k < 3; k++) { P[2][k] = P[1][k] + D[k] * a + bend[k] * h; P[3][k] = P[1][k] + D[k] * dist; }
}

static void poseBones(const Pose &ps, const float thumbBend[3], BoneXf &X) {
    for (int i = 0; i < 9; i++) X.R[0][i] = (i % 4 == 0) ? 1.f : 0.f;
    for (int k = 0; k < 3; k++) { X.Q[0][k] = 0; X.tip[0][k] = Tr[0][k]; }
    for (int f = 0; f < 4; f++) {
        float pts[4][3], R[3][9];
        fingerPose(f, ps.flex[f], ps.spread, pts, R);
        for (int j = 0; j < 3; j++) {
            int b = 1 + f * 3 + j;
            for (int i = 0; i < 9; i++) X.R[b][i] = R[j][i];
            for (int k = 0; k < 3; k++) { X.Q[b][k] = pts[j][k]; X.tip[b][k] = pts[j + 1][k]; }
        }
    }
    float P[4][3];
    thumbPose(ps.thumbT, thumbBend, P, ps.thumbD0);
    for (int j = 0; j < 3; j++) {
        int b = 13 + j;
        float rd[3], pd[3]; v3sub(Tr[b], Jr[b], rd); v3sub(P[j + 1], P[j], pd);
        v3norm(rd); v3norm(pd);
        matFromTo(rd, pd, X.R[b]);
        for (int k = 0; k < 3; k++) { X.Q[b][k] = P[j][k]; X.tip[b][k] = P[j + 1][k]; }
    }
}

/// Deforma la malla: posición y normal de cada vértice en H
static void skin(const BoneXf &X, std::vector<float> &opos, std::vector<float> &onrm) {
    size_t nv = rpos.size() / 3;
    opos.resize(nv * 3); onrm.resize(nv * 3);
    for (size_t i = 0; i < nv; i++) {
        const float *p = &rpos[i * 3], *n = &rnrm[i * 3];
        float op[3] = {0, 0, 0}, on[3] = {0, 0, 0};
        for (int m = 0; m < 3; m++) {
            int b = bi[i * 3 + m];
            float w = bw[i * 3 + m], t[3], pp[3], nn[3];
            if (w < 1e-4f) continue;
            v3sub(p, Jr[b], t); matVec(X.R[b], t, pp); matVec(X.R[b], n, nn);
            for (int k = 0; k < 3; k++) { op[k] += (pp[k] + X.Q[b][k]) * w; on[k] += nn[k] * w; }
        }
        v3norm(on);
        for (int k = 0; k < 3; k++) { opos[i * 3 + k] = op[k]; onrm[i * 3 + k] = on[k]; }
    }
}

}  // namespace hmesh

/// Formas lisas de los objetos (mismo estilo que la mano): el cuerpo del control remoto, con todos los cantos redondeados
static void addSmoothShapes(std::vector<float> &v, int first[SH_COUNT], int count[SH_COUNT]) {
    std::vector<float> P, N;
    std::vector<uint32_t> I;
    auto remote = [](const float p[3]) {
        const float r = 0.0088f;
        float q[3] = {fabsf(p[0]) - (0.023f - r), fabsf(p[1]) - (0.010f - r), fabsf(p[2] - 0.075f) - (0.085f - r)};
        float m[3] = {std::max(q[0], 0.f), std::max(q[1], 0.f), std::max(q[2], 0.f)};
        return sqrtf(v3dot(m, m)) + std::min(std::max(q[0], std::max(q[1], q[2])), 0.f) - r;
    };
    const float lo[3] = {-0.026f, -0.013f, -0.014f}, hi[3] = {0.026f, 0.013f, 0.164f};
    hmesh::surfaceNets(remote, lo, hi, 0.0009f, P, N, I);
    first[SH_REMOTE] = (int)(v.size() / 6);   // (posición y normal intercaladas, en triángulos sueltos)
    for (uint32_t i : I) { for (int k = 0; k < 3; k++) v.push_back(P[i * 3 + k]); for (int k = 0; k < 3; k++) v.push_back(N[i * 3 + k]); }
    count[SH_REMOTE] = (int)(v.size() / 6) - first[SH_REMOTE];
}

/// Reloj (en coordenadas del control, nunca espejado: siempre se lee bien). wristC: centro de la muñeca,
/// dors: hacia afuera del dorso, toHand: hacia los dedos, across: a lo ancho de la muñeca
struct WatchInfo { bool on; int minuteOfDay; int lit; };
static void addWatch(HandBuilder &B, const WatchInfo &wi, bool leftHand, const float wristC[3], const float dors[3],
                     const float toHand[3], const float across[3], float watchC[3], float watchN[3]) {
    B.skin = false;
    float sc[3] = {wristC[0], wristC[1], wristC[2]};
    B.color(0.13f, 0.13f, 0.14f);                                                   // malla
    B.oriented(SH_CYL, sc, across, dors, toHand, 0.0605f, 0.0395f, 0.019f);
    float c[3], f[3];
    for (int k = 0; k < 3; k++) { c[k] = wristC[k] + dors[k] * 0.0215f; f[k] = c[k] + dors[k] * 0.0041f; }
    // Las «3» apuntan a la mano en la izquierda y al codo en la derecha: así se lee derecho en las dos
    float RT[3] = {toHand[0], toHand[1], toHand[2]};
    if (!leftHand) for (float &k : RT) k = -k;
    float UP[3]; v3cross(dors, RT, UP);   // las «12»
    B.color(0.56f, 0.56f, 0.58f);                                                   // caja
    B.oriented(SH_CYL, c, RT, UP, dors, 0.038f, 0.038f, 0.008f);
    B.color(0.03f, 0.03f, 0.035f);                                                  // vidrio
    B.oriented(SH_CYL, f, RT, UP, dors, 0.033f, 0.033f, 0.0006f, 0.05f);
    auto onFace = [&](float ang, float r, float h, float o[3], float dir[3]) {
        for (int k = 0; k < 3; k++) { dir[k] = UP[k] * cosf(ang) + RT[k] * sinf(ang); o[k] = f[k] + dors[k] * h + dir[k] * r; }
    };
    for (int i = 0; i < 12; i++) {   // marcas: se encienden en ámbar mientras lo mirás
        float o[3], dir[3], side[3];
        onFace(i * 0.5235988f, 0.0135f, 0.0006f, o, dir);
        v3cross(dors, dir, side);
        bool lit = i < wi.lit;
        if (lit) B.color(0.95f, 0.68f, 0.28f); else B.color(0.70f, 0.70f, 0.72f);
        B.oriented(SH_BOX, o, side, dors, dir, i % 3 == 0 ? 0.0016f : 0.0011f, 0.0005f, i % 3 == 0 ? 0.0042f : 0.0028f, lit ? 1.2f : 0.25f);
    }
    float hAng = ((wi.minuteOfDay % 720) / 720.f) * 6.2831853f, mAng = ((wi.minuteOfDay % 60) / 60.f) * 6.2831853f;
    const float hand[2][3] = {{hAng, 0.0075f, 0.0016f}, {mAng, 0.0112f, 0.0011f}};
    B.color(0.95f, 0.95f, 0.96f);
    for (int k = 0; k < 2; k++) {   // agujas
        float o[3], dir[3], side[3];
        onFace(hand[k][0], hand[k][1] * 0.42f, 0.0010f + k * 0.0003f, o, dir);
        v3cross(dors, dir, side);
        B.oriented(SH_BOX, o, side, dors, dir, hand[k][2], 0.0004f, hand[k][1], 0.5f);
    }
    B.color(0.90f, 0.66f, 0.29f);                                                   // centro ámbar
    float cc[3] = {f[0] + dors[0] * 0.0016f, f[1] + dors[1] * 0.0016f, f[2] + dors[2] * 0.0016f};
    B.oriented(SH_CYL, cc, RT, UP, dors, 0.0028f, 0.0028f, 0.0006f, 0.6f);
    B.color(0.50f, 0.50f, 0.52f);                                                   // corona (en las «3»)
    float cr[3] = {c[0] + RT[0] * 0.0195f, c[1] + RT[1] * 0.0195f, c[2] + RT[2] * 0.0195f};
    B.oriented(SH_CYL, cr, dors, UP, RT, 0.004f, 0.004f, 0.003f);
    for (int k = 0; k < 3; k++) { watchC[k] = f[k]; watchN[k] = dors[k]; }
}

/// Dónde quedó el reloj de cada mano (coordenadas de su control), para saber cuándo lo mirás
static float g_watchPos[2][3] = {{0, 0, 0.1f}, {0, 0, 0.1f}}, g_watchNrm[2][3] = {{-1, 0, 0}, {1, 0, 0}};

/// Orientación de la mano para un agarre (columnas X, Y, Z de H en el control), con la palma sobre g.center
static HandXf gripFrame(const ObjGrip &g) {
    float Y[3] = {g.fingers[0], g.fingers[1], g.fingers[2]}, Z[3] = {g.palm[0], g.palm[1], g.palm[2]};
    v3norm(Y);
    float yz = v3dot(Y, Z);
    for (int k = 0; k < 3; k++) Z[k] -= Y[k] * yz;
    v3norm(Z);
    float Xa[3]; v3cross(Y, Z, Xa);
    HandXf X{};
    for (int k = 0; k < 3; k++) { X.M[k] = Xa[k]; X.M[3 + k] = Y[k]; X.M[6 + k] = Z[k]; }
    const float palmC[3] = {0, 0.050f, 0.0145f};
    float pc[3]; xfDir(X, g.thumbAnchor ? hmesh::CMC : palmC, pc);
    for (int k = 0; k < 3; k++) X.t[k] = g.center[k] - pc[k];
    return X;
}
static void xfInv(const HandXf &X, const float c[3], float h[3]) {   // del control a H (M es una rotación)
    float d[3]; v3sub(c, X.t, d);
    for (int r = 0; r < 3; r++) h[r] = X.M[r * 3] * d[0] + X.M[r * 3 + 1] * d[1] + X.M[r * 3 + 2] * d[2];
}

/// Cierre de un dedo t (0 estirado … 1 puño) → ángulo de cada articulación
static void flexFor(float t, float out[3]) { out[0] = 1.45f * t; out[1] = 1.72f * std::min(1.f, t * 1.15f); out[2] = 1.15f * t; }

/// Agarre de un objeto (una pose por objeto): la palma apoyada, cada dedo cerrado hasta tocarlo y el pulgar en su
/// botón. Después se revisa la malla entera: si algún punto atraviesa el objeto, se abre ese dedo o se aleja la mano.
static void solveHolding(int model, float press, const ObjGrip &g, HandXf &X, hmesh::Pose &ps, float thumbBend[3]) {
    using namespace hmesh;
    X = gripFrame(g);
    float Zc[3] = {X.M[6], X.M[7], X.M[8]};
    auto sdfCtlH = [&](const float h[3]) { float p[3]; xfPoint(X, h, p); return objectSDF(model, p); };
    // 1) alejar la palma (y la base del pulgar) hasta que no toque el objeto
    size_t nv = rpos.size() / 3;
    for (int it = 0; it < 90; it++) {
        float worst = 1;
        for (size_t i = 0; i < nv; i += 3) if (boneA[i] == 0) worst = std::min(worst, sdfCtlH(&rpos[i * 3]));
        if (worst > 0.0006f) break;
        for (int k = 0; k < 3; k++) X.t[k] -= Zc[k] * 0.001f;
    }
    // 2) dedos: se cierran hasta tocar
    ps.spread = 0.45f;   // al agarrar algo, los dedos se juntan
    float tf[4];
    for (int f = 0; f < 4; f++) {
        tf[f] = 1;
        for (float t = 0; t <= 1.0001f; t += 0.02f) {
            float fl[3], pts[4][3], R[3][9];
            flexFor(t, fl);
            fingerPose(f, fl, ps.spread, pts, R);
            bool touch = false;
            for (int j = 0; j < 3 && !touch; j++)
                for (int s = 0; s <= 4 && !touch; s++) {
                    float u = s / 4.f, q[3];
                    for (int k = 0; k < 3; k++) q[k] = pts[j][k] + (pts[j + 1][k] - pts[j][k]) * u;
                    float r = RAD[f][j] + (RAD[f][j + 1] - RAD[f][j]) * u;
                    if (sdfCtlH(q) < r * 1.02f) touch = true;
                }
            if (touch) { tf[f] = std::max(0.f, t - 0.02f); break; }
        }
    }
    // 3) pulgar: su yema sobre el botón (al apretar, baja). Se prueban varios caminos (más por afuera del objeto,
    //    más o menos inclinado) y se queda con el que no lo atraviesa
    float tc[3] = {g.thumb[0], g.thumb[1] - press * 0.0045f, g.thumb[2]};
    auto gradH = [&](const float m[3], float gr[3]) {
        const float e = 0.002f;
        for (int k = 0; k < 3; k++) {
            float p1[3] = {m[0], m[1], m[2]}, p0[3] = {m[0], m[1], m[2]};
            p1[k] += e; p0[k] -= e;
            gr[k] = sdfCtlH(p1) - sdfCtlH(p0);
        }
        v3norm(gr);
    };
    auto thumbDepth = [&](const float P[4][3]) {   // cuánto se mete el pulgar en el objeto (0 = nada)
        float worst = 0;
        for (int j = 0; j < 3; j++)
            for (int s = 0; s <= 6; s++) {
                float u = s / 6.f, q[3];
                for (int k = 0; k < 3; k++) q[k] = P[j][k] + (P[j + 1][k] - P[j][k]) * u;
                float r = TRAD[j] + (TRAD[j + 1] - TRAD[j]) * u;
                worst = std::max(worst, r - sdfCtlH(q));
            }
        return worst;
    };
    float lift = 0;
    for (int it = 0; it < 10; it++) {
        for (int f = 0; f < 4; f++) flexFor(tf[f], ps.flex[f]);
        float tcl[3] = {tc[0], tc[1] + lift, tc[2]};
        xfInv(X, tcl, ps.thumbT);
        {
            float out0[3]; gradH(CMC, out0);   // hacia afuera del objeto desde la base del pulgar
            float toT[3]; v3sub(ps.thumbT, CMC, toT); v3norm(toT);
            float bestScore = 1e9f;
            for (float w : {0.4f, 0.2f, 0.6f, 0.0f, 0.8f})
                for (float o : {0.0f, 0.35f, 0.7f, 1.1f}) {
                    float d0[3];
                    for (int k = 0; k < 3; k++) d0[k] = tdir[k] * (1 - w) + toT[k] * w + out0[k] * o;
                    v3norm(d0);
                    float mid[3];
                    for (int k = 0; k < 3; k++) mid[k] = CMC[k] + d0[k] * TL[0] * 1.4f;
                    float gr[3]; gradH(mid, gr);
                    float bh[3] = {gr[0], gr[1], gr[2] - 0.3f};
                    float P[4][3];
                    thumbPose(ps.thumbT, bh, P, d0);
                    float reach[3]; v3sub(P[3], ps.thumbT, reach);
                    float score = thumbDepth(P) * 10 + sqrtf(v3dot(reach, reach)) * 4 + o * 0.002f + fabsf(w - 0.4f) * 0.001f;
                    if (score < bestScore) {
                        bestScore = score;
                        for (int k = 0; k < 3; k++) { ps.thumbD0[k] = d0[k]; thumbBend[k] = bh[k]; }
                    }
                }
        }
        // 4) revisar la malla: ¿algo atraviesa el objeto?
        BoneXf B;
        poseBones(ps, thumbBend, B);
        std::vector<float> P, N;
        skin(B, P, N);
        bool fingerHit[4] = {false, false, false, false}, thumbHit = false, any = false;
        for (size_t i = 0; i < nv; i++) {
            if (sdfCtlH(&P[i * 3]) > -0.0007f) continue;
            int b = boneA[i];
            if (b >= 1 && b <= 12) fingerHit[(b - 1) / 3] = true;
            else if (b >= 13) thumbHit = true;
            else continue;   // la palma ya se separó antes
            any = true;
        }
#ifdef HAND_DEBUG
        { float P[4][3]; thumbPose(ps.thumbT, thumbBend, P, ps.thumbD0); fprintf(stderr, "  vuelta %d: lift %.1f mm, pulgar adentro %.1f mm, dedos %d%d%d%d\n", it, lift * 1000, thumbDepth(P) * 1000, fingerHit[0], fingerHit[1], fingerHit[2], fingerHit[3]); }
#endif
        if (!any) break;
        for (int f = 0; f < 4; f++) if (fingerHit[f]) tf[f] = std::max(0.f, tf[f] - 0.04f);
        if (thumbHit) lift += 0.0012f;
    }
    for (int f = 0; f < 4; f++) flexFor(tf[f], ps.flex[f]);
}

/// Estado de cada mano: la pose (la mano del reloj se mueve suave con lo que tocás del control) y su malla deformada
struct HandState {
    bool ready = false, holding = false;
    long key = -1;                  // agarre armado (objeto, mano, cuánto apretás)
    HandXf X{};                     // dónde está la mano en el control (antes del espejo)
    float t[4] = {0.2f, 0.25f, 0.28f, 0.32f}, spread = 1, thumb[3] = {0.052f, 0.09f, 0.026f};   // mano libre (suavizada)
    float drawn[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    std::vector<float> vbuf;        // posición + normal intercaladas, ya en el control
    GLuint vao = 0, vbo = 0;
    bool upload = false;
};
static HandState g_hs[2];
static GLuint g_handEbo = 0;
static GLsizei g_handIdx = 0;

/// Deforma la malla con una pose y la pasa al control (espejada si es la izquierda)
static void handSkinTo(HandState &hs, const hmesh::Pose &ps, const float thumbBend[3], bool left) {
    hmesh::BoneXf B;
    hmesh::poseBones(ps, thumbBend, B);
    std::vector<float> P, N;
    hmesh::skin(B, P, N);
    size_t nv = P.size() / 3;
    hs.vbuf.resize(nv * 6);
    for (size_t i = 0; i < nv; i++) {
        float p[3], n[3];
        xfPoint(hs.X, &P[i * 3], p); xfDir(hs.X, &N[i * 3], n);
        if (left) { p[0] = -p[0]; n[0] = -n[0]; }
        for (int k = 0; k < 3; k++) { hs.vbuf[i * 6 + k] = p[k]; hs.vbuf[i * 6 + 3 + k] = n[k]; }
    }
    hs.upload = true;
}

/// Una vez por cuadro: la pose de cada mano. La del láser agarra su objeto; la otra se mueve un poco cuando apoyás
/// el índice en el gatillo, apretás el grip o apoyás el pulgar
struct HandTouch { bool present; float trig, squeeze; bool trigTouch, thumbTouch; };
static void handsUpdate(int activeHand, int model, const HandTouch in[2], float dt, float press[2]);

/// Una mano: con el objeto (la del láser) o vacía con el reloj. press: cuánto está apretado el gatillo (0 a 1):
/// el pulgar aprieta un botón del objeto
/// Cómo se agarra cada objeto (mano derecha; la izquierda es el espejo). El pulgar apoya su yema en el botón
static ObjGrip gripFor(int model) {
    switch (model) {
    default:
    case 0: return {{-0.75f, -0.3f, -0.6f}, {-0.45f, 0.85f, 0.1f}, {0.0f, -0.002f, 0.090f}, {0.0f, 0.0225f, 0.0375f}};
    case 1: return {{-0.8f, -0.12f, -0.6f}, {-0.8f, 0.55f, 0.1f}, {0.044f, -0.004f, 0.11f}, {0.0083f, 0.0135f, 0.0685f}, true};   // la base del pulgar en el borde derecho
    case 2: {
        float c[3], T[3], N[3], t3[3], T3[3], N3[3];
        bananaFrame(0.5f, c, T, N);
        bananaFrame(0.36f, t3, T3, N3);
        float r3 = bananaRadius(0.36f) * 0.92f + 0.0086f;
        return {{-0.75f, -0.3f, -0.6f}, {-0.45f, 0.85f, 0.1f}, {c[0], c[1], c[2]}, {t3[0] + N3[0] * r3, t3[1] + N3[1] * r3, t3[2] + N3[2] * r3}};
    }
    case 3: return {{-0.75f, -0.3f, -0.6f}, {-0.45f, 0.85f, 0.1f}, {0.0f, 0.0f, 0.11f}, {0.0f, 0.0132f, 0.07f}};
    }
}

/// Lo que va en una mano además de la mano misma: el objeto (la del láser) o el reloj (la otra)
static void handParts(int model, bool left, bool holding, int skin, float press, std::vector<HandPart> &out, const WatchInfo *watch = nullptr) {
    (void)skin;
    out.clear();
    HandBuilder B(out);
    B.pressAmt = press;
    if (holding) switch (model) {
    default:
    case 0: {   // control remoto de TV: grafito con bordes redondeados, botones de goma y el OK ámbar de VRmin
        const float H = 0.02f, L = 0.17f, cz = 0.075f;
        B.color(0.15f, 0.15f, 0.16f);
        B.part(SH_REMOTE, 0, 0, 0, 1, 1, 1);                                                  // cuerpo liso, todo redondeado
        B.color(0.19f, 0.19f, 0.20f);
        B.roundedRect(0, H / 2 + 0.0002f, cz, 0.029f, 0.0006f, L - 0.02f, 0.006f);          // cara de arriba, más clara
        B.color(0.22f, 0.04f, 0.04f);
        B.part(SH_SPHERE, 0, 0.0004f, cz - L / 2 + 0.0004f, 0.018f, 0.0055f, 0.003f, 0, 0, 0, 0.15f);   // ventanita del infrarrojo
        B.color(0.80f, 0.17f, 0.15f);
        B.dotY(-0.012f, 0.0108f, 0.004f, 0.0085f, 0.0035f);                                  // encendido (rojo)
        B.color(0.30f, 0.30f, 0.32f);
        B.dotY(0.012f, 0.0108f, 0.004f, 0.0085f, 0.003f);                                    // entrada
        // Aro de las flechas, con marcas en las cuatro direcciones
        B.color(0.28f, 0.28f, 0.30f);
        B.dotY(0, 0.0108f, 0.032f, 0.031f, 0.003f);
        B.color(0.17f, 0.17f, 0.18f);
        B.dotY(0, 0.0109f, 0.032f, 0.0165f, 0.0032f);                                         // canaleta alrededor del OK
        B.color(0.55f, 0.55f, 0.57f);
        for (int i = 0; i < 4; i++) {
            float a = i * 1.5708f;
            B.box(sinf(a) * 0.0118f, 0.0125f, 0.032f + cosf(a) * 0.0118f, 0.0034f, 0.0006f, 0.0016f, 0, a, 0);
        }
        B.color(0.90f, 0.66f, 0.29f);
        B.pressing = true; B.sink = 0.0009f; B.glow = 0.9f;                                   // el pulgar lo aprieta
        B.dotY(0, 0.0118f, 0.032f, 0.0125f, 0.004f, 0.35f);                                  // OK ámbar
        B.pressing = false;
        // Volver, inicio y menú
        B.color(0.30f, 0.30f, 0.32f);
        for (int c = -1; c <= 1; c++) B.dotY(c * 0.0125f, 0.0108f, 0.056f, 0.0078f, 0.003f);
        B.color(0.62f, 0.62f, 0.64f);
        B.box(0, 0.0124f, 0.056f, 0.0028f, 0.0005f, 0.0028f);                                // marca del botón de inicio
        B.box(-0.0125f, 0.0124f, 0.056f, 0.0032f, 0.0005f, 0.0008f);                          // volver
        for (int k = -1; k <= 1; k++) B.box(0.0125f, 0.0124f, 0.056f + k * 0.0012f, 0.003f, 0.0005f, 0.0005f);   // menú
        // Volumen y canales: dos teclas largas redondeadas a los costados, y silencio al medio
        B.color(0.27f, 0.27f, 0.29f);
        for (int s = -1; s <= 1; s += 2) {
            float a[3] = {s * 0.0125f, 0.0108f, 0.071f}, b[3] = {s * 0.0125f, 0.0108f, 0.088f};
            B.segment(a, b, 0.0078f, 0.003f);
        }
        B.dotY(0, 0.0108f, 0.0795f, 0.0068f, 0.003f);
        B.color(0.62f, 0.62f, 0.64f);
        for (int s = -1; s <= 1; s += 2) {
            B.box(s * 0.0125f, 0.0126f, 0.0725f, 0.003f, 0.0005f, 0.0007f);                  // +
            B.box(s * 0.0125f, 0.0126f, 0.0865f, 0.003f, 0.0005f, 0.0007f);                  // −
        }
        B.box(-0.0125f, 0.0126f, 0.0725f, 0.0007f, 0.0005f, 0.003f);
        B.box(0.0125f, 0.0126f, 0.0725f, 0.0007f, 0.0005f, 0.003f);
        // Números: 3 × 4 botones redondos chicos
        B.color(0.25f, 0.25f, 0.27f);
        for (int row = 0; row < 4; row++)
            for (int col = -1; col <= 1; col++) B.dotY(col * 0.0118f, 0.0107f, 0.104f + row * 0.0118f, 0.0078f, 0.0028f);
        B.color(0.5f, 0.5f, 0.52f);
        for (int row = 0; row < 4; row++)
            for (int col = -1; col <= 1; col++) B.box(col * 0.0118f, 0.0122f, 0.104f + row * 0.0118f, 0.0012f, 0.0004f, 0.0022f);
        // Tapa de las pilas (línea atrás)
        B.color(0.11f, 0.11f, 0.12f);
        B.box(0, -H / 2 - 0.0002f, 0.115f, 0.034f, 0.0005f, 0.0007f);
        break;
    }
    case 1: {   // celular tipo iPhone: marco de titanio, vidrio negro, isla dinámica, íconos y cámara triple atrás
        const float w = 0.071f, l = 0.147f, t = 0.0082f, rad = 0.0105f, cz = 0.068f;
        B.color(0.56f, 0.55f, 0.53f);                                             // marco (titanio natural)
        B.roundedRect(0, 0, cz, w, t, l, rad);
        B.color(0.36f, 0.35f, 0.34f);                                             // vidrio de atrás, mate
        B.roundedRect(0, -t / 2 - 0.0002f, cz, w - 0.0016f, 0.0006f, l - 0.0016f, rad - 0.0008f);
        B.color(0.02f, 0.02f, 0.025f);                                            // vidrio de adelante (bordes negros)
        B.roundedRect(0, t / 2 + 0.0002f, cz, w - 0.0014f, 0.0006f, l - 0.0014f, rad - 0.0007f);
        // Pantalla encendida: fondo con un degradé grafito → ámbar suave (en franjas), esquinas redondeadas
        const float sw = w - 0.0062f, sl = l - 0.0062f, sy = t / 2 + 0.0007f;
        const int NB = 8;
        for (int i = 0; i < NB; i++) {
            float k = i / (NB - 1.f), zz = cz - sl / 2 + sl * (i + 0.5f) / NB;
            B.color(0.10f + 0.22f * k, 0.09f + 0.13f * k, 0.11f + 0.03f * k);
            if (i == 0 || i == NB - 1) {
                float e = i == 0 ? -1 : 1, rr = 0.0078f;
                B.box(0, sy, zz, sw - 2 * rr, 0.0004f, sl / NB, 0, 0, 0, 0.35f);
                B.box(0, sy, zz - e * rr / 2, sw, 0.0004f, sl / NB - rr, 0, 0, 0, 0.35f);
                for (int s = -1; s <= 1; s += 2) B.dotY(s * (sw / 2 - rr), sy, zz + e * (sl / NB / 2 - rr), 2 * rr, 0.0004f, 0.35f);
            } else {
                B.box(0, sy, zz, sw, 0.0004f, sl / NB + 0.0001f, 0, 0, 0, 0.35f);
            }
        }
        const float top = cz - sl / 2, iy = sy + 0.0003f;
        // Isla dinámica (arriba = adelante, -Z)
        B.color(0, 0, 0);
        {
            float a[3] = {-0.0085f, iy, top + 0.0078f}, b[3] = {0.0085f, iy, top + 0.0078f};
            B.segment(a, b, 0.0056f, 0.0004f);
        }
        // Hora y batería
        B.color(0.95f, 0.95f, 0.96f);
        B.box(-0.021f, iy, top + 0.0078f, 0.009f, 0.0003f, 0.0028f, 0, 0, 0, 0.6f);
        B.box(0.022f, iy, top + 0.0078f, 0.006f, 0.0003f, 0.0026f, 0, 0, 0, 0.6f);
        // Íconos de apps: 4 × 5 cuadraditos redondeados, y la barra de abajo con 4 más
        const float ic[6][3] = {{0.95f, 0.62f, 0.25f}, {0.30f, 0.75f, 0.45f}, {0.92f, 0.92f, 0.93f},
                                {0.95f, 0.40f, 0.35f}, {0.55f, 0.55f, 0.60f}, {0.98f, 0.80f, 0.30f}};
        const float isz = 0.0118f, gap = (sw - 4 * isz) / 5;
        auto icon = [&](float x, float z, const float *c) {
            B.color(c[0], c[1], c[2]);
            B.roundedRect(x, iy, z, isz, 0.0004f, isz, 0.0028f, 0.45f);
        };
        for (int row = 0; row < 5; row++)
            for (int col = 0; col < 4; col++) {
                // el ícono que queda debajo del pulgar se hunde un poco y se ilumina al apretar
                B.pressing = row == 2 && col == (left ? 1 : 2); B.sink = 0.0003f; B.glow = 1.2f;
                icon(-sw / 2 + gap + isz / 2 + col * (isz + gap), top + 0.02f + isz / 2 + row * (isz + 0.0085f), ic[(row * 4 + col * 3 + row) % 6]);
                B.pressing = false;
            }
        B.color(0.34f, 0.32f, 0.31f);
        B.roundedRect(0, iy - 0.0001f, cz + sl / 2 - 0.0135f, sw - 0.007f, 0.0004f, 0.0185f, 0.0065f, 0.3f);   // barra de abajo
        for (int col = 0; col < 4; col++) icon(-sw / 2 + gap + isz / 2 + col * (isz + gap), cz + sl / 2 - 0.0135f, ic[(col * 2 + 1) % 6]);
        B.color(0.9f, 0.9f, 0.9f);
        {
            float a[3] = {-0.011f, iy, cz + sl / 2 - 0.0022f}, b[3] = {0.011f, iy, cz + sl / 2 - 0.0022f};
            B.segment(a, b, 0.0011f, 0.0003f);                                                          // rayita de inicio
        }
        // Botones del costado: acción y volumen a la izquierda, encendido a la derecha (redondeados)
        B.color(0.50f, 0.49f, 0.47f);
        auto side = [&](float x, float z0, float z1) {
            float a[3] = {x, 0, cz + z0}, b[3] = {x, 0, cz + z1};
            B.segment(a, b, 0.0018f, 0.0034f);
        };
        side(-w / 2 - 0.0004f, -0.05f, -0.044f);
        side(-w / 2 - 0.0004f, -0.036f, -0.026f);
        side(-w / 2 - 0.0004f, -0.022f, -0.012f);
        side(w / 2 + 0.0004f, -0.034f, -0.018f);
        // Cámara atrás (arriba a la izquierda vista de atrás = derecha vista de adelante)
        const float mx = w / 2 - 0.0215f, mz = cz - l / 2 + 0.0215f, by = -t / 2;
        B.color(0.40f, 0.39f, 0.38f);
        B.roundedRect(mx, by - 0.0008f, mz, 0.035f, 0.0016f, 0.035f, 0.0075f);
        const float lens[3][2] = {{-0.008f, -0.008f}, {-0.008f, 0.008f}, {0.0085f, 0}};
        for (const auto &p : lens) {
            B.color(0.55f, 0.54f, 0.52f); B.dotY(mx + p[0], by - 0.0022f, mz + p[1], 0.0138f, 0.0024f);   // aro
            B.color(0.05f, 0.05f, 0.07f); B.dotY(mx + p[0], by - 0.0034f, mz + p[1], 0.0108f, 0.0004f);   // vidrio
            B.color(0.12f, 0.14f, 0.24f); B.dotY(mx + p[0], by - 0.0036f, mz + p[1], 0.005f, 0.0004f, 0.15f);
        }
        B.color(0.95f, 0.92f, 0.80f); B.dotY(mx + 0.0085f, by - 0.0017f, mz - 0.0105f, 0.0042f, 0.0004f);   // flash
        B.color(0.08f, 0.08f, 0.09f); B.dotY(mx + 0.0085f, by - 0.0017f, mz + 0.0105f, 0.0038f, 0.0004f);   // sensor
        break;
    }
    case 2: {   // banana: superficie lisa con 5 aristas suaves, cuello verdoso, punta y cabo marrones, pequitas
        B.color(0.98f, 0.84f, 0.24f);
        B.part(SH_BANANA, 0, 0, 0, 1, 1, 1);
        B.color(0.80f, 0.80f, 0.30f);                                                    // cuello: amarillo verdoso
        B.part(SH_BANANA_NECK, 0, 0, 0, 1, 1, 1);
        B.color(0.30f, 0.22f, 0.11f);                                                    // punta de adelante (la flor seca)
        B.part(SH_BANANA_TIP, 0, 0, 0, 1, 1, 1);
        {
            float c[3], T[3], N[3];
            bananaFrame(0, c, T, N);
            B.color(0.20f, 0.15f, 0.08f);
            const float X[3] = {1, 0, 0};
            float tip[3] = {c[0] - T[0] * 0.0012f, c[1] - T[1] * 0.0012f, c[2] - T[2] * 0.0012f};
            B.oriented(SH_SPHERE, tip, X, N, T, 0.0052f, 0.0048f, 0.004f);
            // Cabo: sigue la curva, con 5 lados, y la punta cortada más oscura
            bananaFrame(1, c, T, N);
            float a0[3] = {c[0] - T[0] * 0.002f, c[1] - T[1] * 0.002f, c[2] - T[2] * 0.002f};
            float dir[3] = {T[0], T[1] * 0.75f + 0.25f, T[2]}, dl = sqrtf(dir[1] * dir[1] + dir[2] * dir[2]);
            dir[1] /= dl; dir[2] /= dl;
            float a1[3] = {c[0], c[1] + dir[1] * 0.026f, c[2] + dir[2] * 0.026f};
            float a2[3] = {c[0], c[1] + dir[1] * 0.0285f, c[2] + dir[2] * 0.0285f};
            B.color(0.80f, 0.80f, 0.30f);   // tapa del cuello (para que no se vea el hueco)
            float n0[3] = {c[0] - T[0] * 0.0015f, c[1] - T[1] * 0.0015f, c[2] - T[2] * 0.0015f}, n1[3] = {c[0] + T[0] * 0.0005f, c[1] + T[1] * 0.0005f, c[2] + T[2] * 0.0005f};
            B.segment(n0, n1, 2 * bananaRadius(1) * 1.04f, 2 * bananaRadius(1) * 0.96f, false);
            B.color(0.52f, 0.47f, 0.20f);
            B.segment(a0, a1, 0.0082f, 0.0076f, false, SH_HEX);
            B.color(0.26f, 0.19f, 0.09f);
            B.segment(a1, a2, 0.0088f, 0.0082f, false, SH_HEX);
        }
        // Pequitas marrones sobre la cáscara (puntos fijos, siempre iguales)
        B.color(0.66f, 0.48f, 0.20f);
        const float spots[11][2] = {{0.18f, 0.6f}, {0.27f, 1.9f}, {0.33f, 0.2f}, {0.41f, 1.2f}, {0.47f, 2.6f}, {0.55f, 0.9f},
                                    {0.6f, 1.7f}, {0.66f, 0.4f}, {0.72f, 2.2f}, {0.79f, 1.1f}, {0.5f, -0.4f}};
        for (const auto &sp : spots) {
            float p[3], c[3], T[3], N[3];
            bananaPoint(sp[0], sp[1], p);
            bananaFrame(sp[0], c, T, N);
            float o[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]}, ol = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
            for (float &k : o) k /= ol;
            float w[3] = {T[1] * o[2] - T[2] * o[1], T[2] * o[0] - T[0] * o[2], T[0] * o[1] - T[1] * o[0]};
            float sz = 0.0026f + 0.0018f * fabsf(sinf(sp[0] * 37.f));
            B.oriented(SH_SPHERE, p, w, o, T, sz, 0.0007f, sz * 1.3f);
        }
        // Líneas finas a lo largo de las aristas (un poco más oscuras), solo en el medio
        B.color(0.92f, 0.76f, 0.21f);
        for (int k = 0; k < 5; k++) {
            float ang = (6.2831853f * k - 0.3f) / 5;
            for (int i = 0; i < 6; i++) {
                float ta = 0.2f + i * 0.1f, tb = ta + 0.1f, pa[3], pb[3];
                bananaPoint(ta, ang, pa); bananaPoint(tb, ang, pb);
                B.segment(pa, pb, 0.0016f, 0.0016f, false);
            }
        }
        break;
    }
    case 3: {   // lápiz: hexagonal amarillo, punta de madera con mina, virola con anillos y goma
        B.color(0.95f, 0.74f, 0.12f);
        B.part(SH_HEX, 0, 0, 0.09f, 0.0092f, 0.0092f, 0.15f);
        B.color(0.20f, 0.20f, 0.22f);
        B.box(0, 0.0041f, 0.12f, 0.0014f, 0.0004f, 0.028f, 0, 0, 0);                    // letras (una raya oscura)
        B.color(0.87f, 0.72f, 0.52f);
        B.part(SH_CONE, 0, 0, 0.004f, 0.0092f, 0.0092f, 0.022f);                         // madera
        B.color(0.18f, 0.18f, 0.20f);
        B.part(SH_CONE, 0, 0, -0.0097f, 0.0028f, 0.0028f, 0.0067f);                       // mina
        B.color(0.74f, 0.74f, 0.76f);
        B.part(SH_CYL, 0, 0, 0.172f, 0.0096f, 0.0096f, 0.014f);                          // virola
        B.color(0.58f, 0.58f, 0.60f);
        B.part(SH_CYL, 0, 0, 0.167f, 0.0101f, 0.0101f, 0.0014f);
        B.part(SH_CYL, 0, 0, 0.177f, 0.0101f, 0.0101f, 0.0014f);
        B.color(0.93f, 0.55f, 0.58f);
        B.part(SH_CYL, 0, 0, 0.1855f, 0.0088f, 0.0088f, 0.013f);                         // goma
        B.part(SH_SPHERE, 0, 0, 0.192f, 0.0088f, 0.0088f, 0.004f);
        break;
    }
    }
    if (!holding && watch && watch->on) {   // el reloj, en la muñeca de la mano libre
        const HandXf &X = g_hs[left ? 0 : 1].X;
        auto toCtl = [&](const float h[3], float o[3], bool dir) { if (dir) xfDir(X, h, o); else xfPoint(X, h, o); if (left) o[0] = -o[0]; };
        const float hc[3] = {0, -0.03f, 0}, hd[3] = {0, 0, -1}, hy[3] = {0, 1, 0}, hx[3] = {1, 0, 0};
        float wc[3], dors[3], toHand[3], across[3];
        toCtl(hc, wc, false); toCtl(hd, dors, true); toCtl(hy, toHand, true); toCtl(hx, across, true);
        addWatch(B, *watch, left, wc, dors, toHand, across, g_watchPos[left ? 0 : 1], g_watchNrm[left ? 0 : 1]);
    }
}

static void handsUpdate(int activeHand, int model, const HandTouch in[2], float dt, float press[2]) {
    if (hmesh::rpos.empty()) return;
    for (int side = 0; side < 2; side++) {
        if (!in[side].present) continue;
        HandState &hs = g_hs[side];
        bool left = side == 0, holding = side == activeHand;
        hmesh::Pose ps{};
        float bend[3];
        if (holding) {
            int level = (int)lroundf(std::min(1.f, std::max(0.f, press[side])) * 8);
            long key = model * 100 + level;
            if (hs.holding && hs.key == key && hs.ready) continue;
            solveHolding(model, level / 8.f, gripFor(model), hs.X, ps, bend);
            hs.key = key; hs.holding = true; hs.ready = true;
            handSkinTo(hs, ps, bend, left);
            continue;
        }
        // Mano libre: relajada; el índice se acerca al gatillo al apoyarlo, el resto se cierra con el grip,
        // y el pulgar baja cuando lo apoyás en el joystick o los botones
        const HandTouch &h = in[side];
        float tgt[8] = {0.14f + (h.trigTouch ? 0.14f : 0.f) + h.trig * 0.45f,
                        0.20f + h.squeeze * 0.5f, 0.24f + h.squeeze * 0.52f, 0.29f + h.squeeze * 0.55f,
                        0.72f - h.squeeze * 0.3f,
                        h.thumbTouch ? 0.040f : 0.054f, h.thumbTouch ? 0.084f : 0.092f, h.thumbTouch ? 0.034f : 0.024f};
        float a = hs.holding || !hs.ready ? 1.f : 1.f - expf(-dt * 14.f);
        for (int f = 0; f < 4; f++) hs.t[f] += (tgt[f] - hs.t[f]) * a;
        hs.spread += (tgt[4] - hs.spread) * a;
        for (int k = 0; k < 3; k++) hs.thumb[k] += (tgt[5 + k] - hs.thumb[k]) * a;
        float now[8] = {hs.t[0], hs.t[1], hs.t[2], hs.t[3], hs.spread, hs.thumb[0], hs.thumb[1], hs.thumb[2]};
        float change = 0;
        for (int k = 0; k < 8; k++) change = std::max(change, fabsf(now[k] - hs.drawn[k]) * (k >= 5 ? 50.f : 1.f));
        if (!hs.holding && hs.ready && change < 0.004f) continue;
        hs.X = gripFrame(EMPTY_GRIP);
        for (int f = 0; f < 4; f++) flexFor(hs.t[f], ps.flex[f]);
        ps.spread = hs.spread;
        for (int k = 0; k < 3; k++) ps.thumbT[k] = hs.thumb[k];
        const float bh[3] = {0.25f, 0.05f, -1.f};
        handSkinTo(hs, ps, bh, left);
        for (int k = 0; k < 8; k++) hs.drawn[k] = now[k];
        hs.holding = false; hs.ready = true; hs.key = -1;
    }
}

static void initHands(App &app) {
    const char *vs = R"(#version 300 es
layout(location = 0) in vec3 pos;
layout(location = 1) in vec3 nrm;
uniform mat4 VP;
uniform mat4 M;
uniform vec3 scl;
out vec3 wn;
out vec3 wp;
void main() {
    vec4 w = M * vec4(pos, 1.0);
    wp = w.xyz;
    wn = normalize(mat3(M) * (nrm / (scl * scl)));   // normales correctas aunque la pieza esté estirada
    gl_Position = VP * w;
})";
    const char *fs = R"(#version 300 es
precision mediump float;
uniform vec3 col;
uniform vec3 eye;
uniform float emit;
uniform float skin;
in vec3 wn;
in vec3 wp;
out vec4 o;
void main() {
    vec3 n = normalize(wn);
    vec3 v = normalize(eye - wp);
    vec3 key = normalize(vec3(0.3, 0.9, 0.35));
    float d = max(dot(n, key), 0.0) * 0.75 + max(dot(n, -key), 0.0) * 0.12 + 0.22;
    // la mano: luz que «envuelve» (más suave, como tela) y casi sin brillo
    float dw = (dot(n, key) * 0.5 + 0.5) * 0.72 + 0.26;
    d = mix(d, dw, 0.45 + 0.55 * skin);   // todo con luz suave (estilo «arcilla»), la piel más
    // piel: en la sombra la luz «atraviesa» un poco y se ve más cálida (como la piel de verdad)
    vec3 sss = col * vec3(1.0, 0.55, 0.45) * (1.0 - dw) * 0.35 * skin;
    float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0) * mix(0.25, 0.16, skin);
    float sp = pow(max(dot(n, normalize(key + v)), 0.0), 30.0) * mix(0.14, 0.04, skin);
    vec3 c = col * d + sss + vec3(rim + sp) * 0.6 + col * emit * 2.0;
    o = vec4(c, 1.0);
})";
    app.handProg = glCreateProgram();
    glAttachShader(app.handProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.handProg, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(app.handProg);
    app.hVP = glGetUniformLocation(app.handProg, "VP");
    app.hM = glGetUniformLocation(app.handProg, "M");
    app.hCol = glGetUniformLocation(app.handProg, "col");
    app.hEye = glGetUniformLocation(app.handProg, "eye");
    app.hEmit = glGetUniformLocation(app.handProg, "emit");
    app.hSkin = glGetUniformLocation(app.handProg, "skin");
    app.hScl = glGetUniformLocation(app.handProg, "scl");
    // Mallas: caja, cilindro, esfera, prisma de 6 lados y cono
    std::vector<float> mv;
    buildHandMeshes(mv, app.shFirst, app.shCount);
    addSmoothShapes(mv, app.shFirst, app.shCount);
    // (la mano lisa ya no se usa: ahora se ven las manos reales)
    glGenBuffers(1, &g_handEbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_handEbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, hmesh::ridx.size() * sizeof(uint32_t), hmesh::ridx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    g_handIdx = (GLsizei)hmesh::ridx.size();
    LOGI("Mano: %d vértices, %d triángulos", (int)(hmesh::rpos.size() / 3), (int)(hmesh::ridx.size() / 3));
    glGenVertexArrays(1, &app.handVao);
    glGenBuffers(1, &app.handVbo);
    glBindVertexArray(app.handVao);
    glBindBuffer(GL_ARRAY_BUFFER, app.handVbo);
    glBufferData(GL_ARRAY_BUFFER, mv.size() * sizeof(float), mv.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
    glBindVertexArray(0);
    // Profundidad para la capa de los controles (las partes de cada objeto se tapan entre sí)
    for (int e = 0; e < 2; e++) {
        Swapchain &s = app.overlay[e];
        if (!s.handle) continue;
        glGenRenderbuffers(1, &app.ovDepth[e]);
        glBindRenderbuffer(GL_RENDERBUFFER, app.ovDepth[e]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, s.w, s.h);
        for (GLuint fb : s.fbos) {
            glBindFramebuffer(GL_FRAMEBUFFER, fb);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, app.ovDepth[e]);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/// Dibuja el objeto y la mano en la pose del control (con profundidad, antes del láser). hand: 0 izquierda, 1 derecha
static void drawHand(App &app, const float VP[16], const XrView &view, const XrPosef &pose, int hand, float trig) {
    if (!app.handProg || !app.ovDepth[0] || !app.handVao) return;
    static std::vector<HandPart> parts[2];
    static long built[2] = {-1, -1};
    int side = hand == 0 ? 0 : 1;
    int model = g_handModel.load(), color = g_handColor.load();
    // La mano del láser tiene el objeto; la otra, solo el reloj (y se intercambian al pasar el láser)
    bool holding = side == app.activeHand;
    int level = holding ? (int)lroundf(std::min(1.f, std::max(0.f, (trig - 0.05f) / 0.6f)) * 8) : 0;   // 9 posiciones del pulgar
    WatchInfo wi{false, 0, 0};
    if (!holding && g_watchOn) {   // el reloj: la hora del Quest y las marcas encendidas mientras lo mirás
        time_t now = time(nullptr);
        int mod;
        int tz = g_tzMin.load();
        if (tz != INT32_MIN) mod = (int)(((now / 60 + tz) % 1440 + 1440) % 1440);
        else { struct tm lt{}; localtime_r(&now, &lt); mod = lt.tm_hour * 60 + lt.tm_min; }
        wi = {true, mod, (int)lroundf(std::min(1.f, std::max(0.f, g_watchProg.load())) * 12)};
    }
    long key = (((long)model * 10 + color) * 10 + level) * 100000L + (holding ? 50000L : 0) + (wi.on ? 1 + wi.minuteOfDay * 13 + wi.lit : 0)
               + (g_hs[side].ready ? 0 : 1000000000000L);
    if (key != built[side]) { handParts(model, side == 0, holding, color, level / 8.f, parts[side], &wi); built[side] = key; }
    float R[9]; quatToMat(pose.orientation, R);   // columnas: ejes X, Y, Z del control
    glUseProgram(app.handProg);
    glUniformMatrix4fv(app.hVP, 1, GL_FALSE, VP);
    glUniform3f(app.hEye, view.pose.position.x, view.pose.position.y, view.pose.position.z);
    glBindVertexArray(app.handVao);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);
    for (const HandPart &p : parts[side]) {
        // local = R de la pieza · escala, desplazado a c; después la pose del control
        float M[16];
        for (int col = 0; col < 3; col++) {
            float lc[3] = {p.R[col * 3] * p.s[col], p.R[col * 3 + 1] * p.s[col], p.R[col * 3 + 2] * p.s[col]};
            for (int r = 0; r < 3; r++) M[col * 4 + r] = R[r] * lc[0] + R[3 + r] * lc[1] + R[6 + r] * lc[2];
            M[col * 4 + 3] = 0;
        }
        for (int r = 0; r < 3; r++) M[12 + r] = (&pose.position.x)[r] + R[r] * p.c[0] + R[3 + r] * p.c[1] + R[6 + r] * p.c[2];
        M[15] = 1;
        glUniformMatrix4fv(app.hM, 1, GL_FALSE, M);
        glUniform3f(app.hCol, p.col[0], p.col[1], p.col[2]);
        glUniform1f(app.hEmit, p.emit);
        glUniform1f(app.hSkin, p.skin ? 1.f : 0.f);
        glUniform3f(app.hScl, p.s[0], p.s[1], p.s[2]);
        glDrawArrays(GL_TRIANGLES, app.shFirst[p.shape], app.shCount[p.shape]);
    }
    // La mano (una sola malla lisa, ya deformada y ubicada en el control)
    HandState &hs = g_hs[side];
    if (hs.ready && g_handIdx > 0) {
        if (!hs.vao) {
            glGenVertexArrays(1, &hs.vao);
            glGenBuffers(1, &hs.vbo);
            glBindVertexArray(hs.vao);
            glBindBuffer(GL_ARRAY_BUFFER, hs.vbo);
            glBufferData(GL_ARRAY_BUFFER, hs.vbuf.size() * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_handEbo);
            hs.upload = true;
        }
        glBindVertexArray(hs.vao);
        if (hs.upload) {
            glBindBuffer(GL_ARRAY_BUFFER, hs.vbo);
            glBufferData(GL_ARRAY_BUFFER, hs.vbuf.size() * sizeof(float), hs.vbuf.data(), GL_DYNAMIC_DRAW);
            hs.upload = false;
        }
        float M[16] = {R[0], R[1], R[2], 0, R[3], R[4], R[5], 0, R[6], R[7], R[8], 0, pose.position.x, pose.position.y, pose.position.z, 1};
        const float *sk = SKIN_TONES[std::min(5, std::max(0, color))];
        glUniformMatrix4fv(app.hM, 1, GL_FALSE, M);
        glUniform3f(app.hCol, lin(sk[0]), lin(sk[1]), lin(sk[2]));
        glUniform1f(app.hEmit, 0);
        glUniform1f(app.hSkin, 1);
        glUniform3f(app.hScl, 1, 1, 1);
        glDrawElements(GL_TRIANGLES, g_handIdx, GL_UNSIGNED_INT, (void *)0);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(app.lineProg);
}

/// VRmin OS: el borde de vidrio de las pantallas de la Mac —la principal, las ventanas sacadas, las demás ventanas de la Mac
/// y el monitor virtual—, en su propia capa, encima de cada una: una imagen fija con el borde, dibujada una sola vez (y de
/// nuevo solo si la pantalla cambia de tamaño). El Quest la compone igual que a la ventana: con la misma calidad, sin
/// escalones ni temblor, y acompañando sus animaciones. En la capa de la pantalla, el Quest mostraba una línea verde; en
/// la capa de encima (la de las píldoras, con menos resolución) se veía irregular.
/// Como en visionOS: un filo de luz finito afuera, más claro arriba, que se apaga rápido hacia adentro; su ancho va con
/// el tamaño de la pantalla (en una chica no queda grueso).
static float cornerM(const UiPanel *p);
/// Qué se dibuja: solo el filo, el filo con las esquinas tapadas (si el visor no sabe recortar), el vidrio entero (para el
/// cambio de ancho) o la forma para recortar el video (blanco adentro, nada en las esquinas)
enum { RIM_EDGE, RIM_PATCH, RIM_GLASS, RIM_MASK };
struct RimTex { Swapchain sc; int mode=-1; int tint = -1; float key[3] = {0, 0, 0}; float pad = 0; };
static std::map<int, RimTex> g_rimTex;
/// La imagen del borde de esa pantalla (W×H metros: la imagen de la Mac dentro de la ventana); false si no se pudo
static RimTex g_deskMask, g_deskGlass;
static bool rimDraw(App &app, RimTex &t, float W, float H, float rad, int mode);
static bool rimTexture(App &app, int id, float W, float H, float rad, int mode, RimTex *&out) {
    out = &g_rimTex[id];
    if (rimDraw(app, *out, W, H, rad, mode)) return true;
    if (!out->sc.handle) { g_rimTex.erase(id); out = nullptr; }
    return false;
}
static bool rimDraw(App &app, RimTex &t, float W, float H, float rad, int mode) {
    const int tint = g_glassTint.load();
    // Misma proporción: la capa escala con la ventana sin crear otra textura al alejarla.
    if (t.sc.handle && t.mode==mode && t.tint == tint && H>0 && t.key[1]>0 &&
        fabsf(t.key[0]*H - W*t.key[1]) < .015f*W*t.key[1]) return true;
    const float S = std::min(W, H);
    const float w = std::min(0.0022f, S * 0.004f), wo = mode==RIM_MASK ? 0.f : std::min(0.0008f, S * 0.0015f), r = std::min(rad, S * 0.5f);
    const float TW = W + 2 * wo, TH = H + 2 * wo;   // (la imagen sale un poquito por fuera: ahí aparece de a poco)
    // (píxeles por metro. En una ultra ancha, 1280 a lo largo dejaban la esquina en unos 10 píxeles: se veían los escalones)
    const float ppm = std::min(2000.f, 3072.f / std::max(TW, TH));
    const int tw = std::max(8, (int)lroundf(TW * ppm)), th = std::max(8, (int)lroundf(TH * ppm));
    if (!createSwapchain(app, t.sc, tw, th, mipLevels(tw, th), true)) return false;
    uint32_t idx;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = 100000000;
    if (XR_FAILED(xrAcquireSwapchainImage(t.sc.handle, &ai, &idx)) || XR_FAILED(xrWaitSwapchainImage(t.sc.handle, &wi))) return false;
    GLint fb = 0, vp[4]; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb); glGetIntegerv(GL_VIEWPORT, vp);
    const GLboolean bl = glIsEnabled(GL_BLEND), dt = glIsEnabled(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, t.sc.fbos[idx]);
    glViewport(0, 0, tw, th);
    glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(app.lineProg);
    const float VP[16] = {2 / TW, 0, 0, 0, 0, 2 / TH, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};   // (metros, desde el centro → la imagen)
    glUniformMatrix4fv(app.uVP, 1, GL_FALSE, VP);
    glBindVertexArray(app.lineVao);
    glUniform1f(app.uRound, 6);
    glUniform1f(app.uSoft, wo / (w + wo));
    const float x0 = -W / 2, x1 = W / 2, y0 = -H / 2, y1 = H / 2;
    if(mode==RIM_GLASS || mode==RIM_MASK) {
        auto channel=[&](int n){float v=.16f+.30f*((tint>>n)&255)/255.f;return app.srgb?powf(v,2.2f):v;};
        glUniform1f(app.uRound,9);
        glUniform1f(app.uAspect,W/H); glUniform1f(app.uSoft,r/(H*.5f));
        if(mode==RIM_MASK) glUniform4f(app.uCol,0,0,0,1);
        else glUniform4f(app.uCol,channel(16),channel(8),channel(0),.80f);
        const float q[20]={x0,y0,0,0,0, x1,y0,0,1,0, x0,y1,0,0,1, x1,y1,0,1,1};
        drawQuad(app,q);
        glUniform1f(app.uRound,6); glUniform1f(app.uSoft,wo/(w+wo));
    }
    // Sin recorte disponible: tapar las esquinas del video, que es opaco.
    if(mode==RIM_PATCH) {
        glUniform1f(app.uRound,8);
        auto channel=[&](int n){float v=.18f+.44f*((tint>>n)&255)/255.f;return app.srgb?powf(v,2.2f):v;};
        glUniform4f(app.uCol,channel(16),channel(8),channel(0),1.f);
        for(int i:{-1,1}) for(int j:{-1,1}) {
            float cx=i*(x1-r),cy=j*(y1-r),ex=i*x1,ey=j*y1;
            float q[20]={cx,cy,0,0,0, ex,cy,0,1,0, cx,ey,0,0,1, ex,ey,0,1,1};
            drawQuad(app,q);
        }
        glUniform1f(app.uRound,6);
    }
    std::vector<float> P;   // (x, y, nx, ny): el contorno, con su normal hacia adentro
    auto arc = [&](float cx, float cy, float a0) {
        for (int i = 0; i <= 24; i++) { const float a = a0 - i * 1.5707963f / 24; P.insert(P.end(), {cx + cosf(a) * r, cy + sinf(a) * r, -cosf(a), -sinf(a)}); }
    };
    auto line = [&](float ax0, float ay0, float ax1, float ay1, float nx, float ny) {
        for (int i = 1; i < 8; i++) { const float k = i / 8.f; P.insert(P.end(), {ax0 + (ax1 - ax0) * k, ay0 + (ay1 - ay0) * k, nx, ny}); }
    };
    arc(x0 + r, y1 - r, 3.1415927f);  line(x0 + r, y1, x1 - r, y1, 0, -1);
    arc(x1 - r, y1 - r, 1.5707963f);  line(x1, y1 - r, x1, y0 + r, -1, 0);
    arc(x1 - r, y0 + r, 0.f);         line(x1 - r, y0, x0 + r, y0, 0, 1);
    arc(x0 + r, y0 + r, -1.5707963f); line(x0, y0 + r, x0, y1 - r, 1, 0);
    const size_t N = mode==RIM_MASK ? 0 : P.size() / 4;
    for (size_t i = 0; i < N; i++) {
        const float *a = &P[i * 4], *b = &P[((i + 1) % N) * 4];
        // (la luz viene de arriba: el filo de arriba claro, los costados apenas, abajo un reflejo)
        const float ty = std::min(1.f, std::max(0.f, (y1 - (a[1] + b[1]) * 0.5f) / std::max(1e-3f, H)));
        const float shine = ty < 0.25f ? 0.55f + (0.16f - 0.55f) * ty / 0.25f : ty < 0.8f ? 0.16f + (0.10f - 0.16f) * (ty - 0.25f) / 0.55f : 0.10f + (0.24f - 0.10f) * (ty - 0.8f) / 0.2f;
        float q[20] = {a[0] - a[2] * wo, a[1] - a[3] * wo, 0, 0, 0,   b[0] - b[2] * wo, b[1] - b[3] * wo, 0, 1, 0,
                       a[0] + a[2] * w, a[1] + a[3] * w, 0, 0, 1,     b[0] + b[2] * w, b[1] + b[3] * w, 0, 1, 1};
        glUniform4f(app.uCol, ((tint>>16)&255)/255.f, ((tint>>8)&255)/255.f, (tint&255)/255.f, shine*.58f);
        drawQuad(app, q);
    }
    glBindVertexArray(0); glUseProgram(0);
    if (t.sc.mips > 1) { glBindTexture(GL_TEXTURE_2D, t.sc.images[idx].image); glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, 0); }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fb); glViewport(vp[0], vp[1], vp[2], vp[3]);
    if (!bl) glDisable(GL_BLEND);
    if (dt) glEnable(GL_DEPTH_TEST);
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(t.sc.handle, &ri);
    t.mode=mode; t.tint = tint; t.key[0] = W; t.key[1] = H; t.key[2] = rad; t.pad = wo;
    return true;
}
/// Las imágenes de borde de ventanas que ya no están
static void rimPurge() {
    for (auto it = g_rimTex.begin(); it != g_rimTex.end();) {
        bool live = false;
        for (UiPanel *p : g_ui) if (p->id == it->first && !p->dead) { live = true; break; }
        if (live) { ++it; continue; }
        if (!it->second.sc.fbos.empty()) glDeleteFramebuffers((GLsizei)it->second.sc.fbos.size(), it->second.sc.fbos.data());
        if (it->second.sc.handle) xrDestroySwapchain(it->second.sc.handle);
        it = g_rimTex.erase(it);
    }
}

/// VRmin OS: el puntero de la Mac, en su propia capa chiquita, pegada a su pantalla: el Quest lo compone igual que a la
/// pantalla (con la misma calidad y sin temblar al mover la cabeza). Dibujado en la capa de encima —la de las píldoras,
/// con menos resolución y que el Quest reacomoda distinto— se veía borroso y temblando. Su imagen es la de la Mac (al
/// doble, como en Retina), del mismo tamaño que en la Mac. Solo se sube cuando cambia su forma: moverlo no cuesta nada.
static Swapchain g_curSc;
static bool cursorLayer(App &app, XrCompositionLayerQuad &q, const void *chain) {
    static int tw = 0, th = 0;
    float u, v, hx, hy, pw, dw; int win;
    {
        std::lock_guard<std::mutex> lk(g_curLock);
        if (g_cur.dirty && g_cur.w > 0) {
            if (!g_curSc.handle || g_curSc.w != g_cur.w || g_curSc.h != g_cur.h) createSwapchain(app, g_curSc, g_cur.w, g_cur.h, mipLevels(g_cur.w, g_cur.h));
            uint32_t idx;
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = 100000000;
            if (g_curSc.handle && XR_SUCCEEDED(xrAcquireSwapchainImage(g_curSc.handle, &ai, &idx)) && XR_SUCCEEDED(xrWaitSwapchainImage(g_curSc.handle, &wi))) {
                // (filas de abajo hacia arriba, como en OpenGL)
                std::vector<uint8_t> flip(g_cur.px.size());
                const int row = g_cur.w * 4;
                for (int y = 0; y < g_cur.h; y++) memcpy(&flip[y * row], &g_cur.px[(g_cur.h - 1 - y) * row], row);
                glBindTexture(GL_TEXTURE_2D, g_curSc.images[idx].image);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_cur.w, g_cur.h, GL_RGBA, GL_UNSIGNED_BYTE, flip.data());
                if (g_curSc.mips > 1) glGenerateMipmap(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, 0);
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(g_curSc.handle, &ri);
                tw = g_cur.w; th = g_cur.h; g_cur.dirty = false;
            }
        }
        if (!g_cur.on || !g_curSc.handle || tw <= 0) return false;
        u = g_cur.u; v = g_cur.v; hx = g_cur.hx; hy = g_cur.hy; pw = g_cur.pw; dw = g_cur.dw; win = g_cur.win;
        if (win > 0) dw = std::max(50.f, g_cur.ww);
    }
    if (g_mouseOn || g_inGameNow || pw <= 0 || (win == 0 && !g_deskVisible)) return false;
    XrPosef pose{}; float wm = 0, hm = 0, R = 0, rect[4] = {0, 0, 1, 1}; bool have = false;
    for (UiPanel *p : g_ui) if ((win > 0 ? p->id == win : p->tv) && !p->dead && p->placed && p->ready && panelShown(p) && !hiddenByLoading(p)) {
        pose = p->pose; wm = p->wm; hm = p->hm; R = p->curved && p->radius > 0.3f ? p->radius : 0.f; have = true;
        if (win > 0) for (int k = 0; k < 4; k++) rect[k] = p->vrect[k];
    }
    if (!have) return false;
    if (win == 0) { std::lock_guard<std::mutex> dl(g_depthLock); for (int k = 0; k < 4; k++) rect[k] = g_deskRect[k]; }
    const float deskW = (rect[2] - rect[0]) * wm;
    const float sw = pw / dw * deskW, sh = sw * th / (float)tw;   // (del mismo tamaño que en la Mac)
    const float lx = (rect[0] + u * (rect[2] - rect[0]) - 0.5f) * wm - hx / tw * sw + sw / 2;   // (su centro, en metros)
    const float ly = (0.5f - (rect[1] + v * (rect[3] - rect[1]))) * hm + hy / th * sh - sh / 2;
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    float ax[3], ay[3], n[3];
    rotate(pose.orientation, ex, ax); rotate(pose.orientation, ey, ay); rotate(pose.orientation, ez, n);
    float c[3];
    XrQuaternionf o = pose.orientation;
    if (R > 0) {   // (en la curva: girado como la pantalla en ese punto)
        const float t = lx / R;
        for (int k = 0; k < 3; k++) c[k] = (&pose.position.x)[k] + ax[k] * R * sinf(t) + n[k] * (R - R * cosf(t)) + ay[k] * ly;
        const XrQuaternionf turn{0, sinf(-t / 2), 0, cosf(-t / 2)};
        o = qmulq(pose.orientation, turn);
        float n2[3]; rotate(o, ez, n2);
        for (int k = 0; k < 3; k++) c[k] += n2[k] * 0.002f;
    } else for (int k = 0; k < 3; k++) c[k] = (&pose.position.x)[k] + ax[k] * lx + ay[k] * ly + n[k] * 0.002f;
    q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.next = chain;
    q.space = app.space;
    q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    q.subImage.swapchain = g_curSc.handle;
    q.subImage.imageRect = {{0, 0}, {tw, th}};
    q.pose.orientation = o;
    q.pose.position = {c[0], c[1], c[2]};
    q.size = {sw, sh};
    return true;
}

#include "overlay_area.h"
/// El rectángulo de este ojo donde hay algo para dibujar
static void overlayBounds(App &app, int e, const XrView &view, const Ray *rays, int nr, const std::vector<Bar> &bars, bool whole, int *px) {
    float P[16], V[16], VP[16];
    projMatrix(view.fov, P); viewMatrix(view.pose, V); mul4(P, V, VP);
    OverlayArea a; a.full = whole;
    for (const Bar &b : bars) a.add(VP, b.c, hypotf(b.hw * sqrtf(dot3(b.ax, b.ax)), b.hh * sqrtf(dot3(b.ay, b.ay))));
    // (el puntito se desliza entre dos distancias al pasar de una ventana a otra: entran las dos, por un rato)
    static struct { float lo, hi, wasLo, wasHi; double at; } reach[2]{};   // (el más corto y el más largo de los últimos 0,3 a 0,6 s)
    for (int i = 0; i < nr; i++) {
        const Ray &r = rays[i];
        auto &m = reach[r.hand == 1 ? 1 : 0];
        if (nowMs() - m.at > 600) m = {r.len, r.len, r.len, r.len, nowMs()};
        else if (nowMs() - m.at > 300) m = {r.len, r.len, m.lo, m.hi, nowMs()};
        m.lo = std::min(m.lo, r.len); m.hi = std::max(m.hi, r.len);
        const float lo = std::min(m.lo, m.wasLo), hi = std::max(m.hi, m.wasHi);
        for (int k = 0; k < 5; k++) {
            const float l = lo + (hi - lo) * k / 4, p[3] = {r.o[0] + r.d[0] * l, r.o[1] + r.d[1] * l, r.o[2] + r.d[2] * l};
            a.add(VP, p, .009f * std::max(.6f, l));
        }
    }
    a.pixels(app.overlay[e].w, app.overlay[e].h, px);
}
#include "limites.h"
/// Dónde está el lugar en tu cuarto: su origen y su frente. En el Tren, según el asiento
static void placeFrame(const App &app,int env,float &x,float &z,float &fx,float &fz) {
    x=app.anc[0]; z=app.anc[2]; fx=app.fwd[0]; fz=app.fwd[2];
    if(env==TRAIN) seatPlace(TRAIN_SEATS[app.seat],x,z,fx,fz);
}
/// Las paredes frenan: lo que tu cabeza se pasó de una pared o de un vidrio, el lugar se corre con ella (limites.h)
static void holdInside(App &app,const XrVector3f &head) {
    float x,z,fx,fz; placeFrame(app,g_env,x,z,fx,fz);
    const float dx=head.x-x,dz=head.z-z,at[2]={-fz*dx+fx*dz,fx*dx+fz*dz}; float to[2]={at[0],at[1]};
    if(keepInside(g_env,head.y+(app.stageSpace?0.f:1.6f),to[0],to[1])) {
        const float ex=at[0]-to[0],ez=at[1]-to[1];
        app.push[0]=-fz*ex+fx*ez; app.push[1]=fx*ex+fz*ez;
        app.anc[0]+=app.push[0]; app.anc[2]+=app.push[1];
    }
    // (y las ventanas lo mismo: si siguieran de largo, parecería que la pared se aleja en vez de que te quedaste pegado)
    const float mx=app.push[0]-app.pushed[0],mz=app.push[1]-app.pushed[1];
    if(mx==0 && mz==0) return;
    std::lock_guard<std::mutex> lk(g_uiLock);
    for(UiPanel *p:g_ui) if(windowLike(p) && p->placed && !p->pinned && !p->follow) { p->pose.position.x+=mx; p->pose.position.z+=mz; }
    app.pushed[0]=app.push[0]; app.pushed[1]=app.push[1];
}
/// Girar el lugar a tu alrededor, de a 45°: el joystick derecho a los costados, o el botón del centro de control. Las ventanas quedan
static std::atomic<int> g_placeTurn{0};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeTurnPlace(JNIEnv *, jclass) { g_placeTurn++; }
static void turnPlace(App &app,const XrVector3f &head,bool on) {
    static bool held=false; int turn=g_placeTurn.exchange(0);
    if(g_env<5) return;
    const float x=getVec2(app,app.aStick,1).x;
    if(fabsf(x)<.3f) held=false;
    else if(on && !held && fabsf(x)>.7f && app.hp[1].hover<0 && app.hp[1].down<0 && app.hp[1].grab<0) { held=true; turn+=x>0?1:-1; }
    if(!turn) return;
    const float a=turn*float(M_PI/4),c=cosf(a),n=sinf(a); auto rot=[&](float &u,float &v) { const float p=u,q=v; u=p*c+q*n; v=q*c-p*n; };
    float dx=app.anc[0]-head.x,dz=app.anc[2]-head.z; rot(dx,dz); app.anc[0]=head.x+dx; app.anc[2]=head.z+dz;
    rot(app.fwd[0],app.fwd[2]); rot(app.push[0],app.push[1]);
    if(g_vignette) g_vigAmt=std::max(g_vigAmt,.85f);
}
/// Los asientos del Tren: al apuntar cerca de uno aparecen sus círculos, y con un clic pasás a ese. Las ventanas quedan como las tenías
static float g_seatShow=0; static int g_seatNear=-1;
static bool seatInput(App &app,Ray *rays,int nr,bool on) {
    static int armed=-1; static bool down=false; static double was=0;
    int near_=-1; float best=.6f; bool some=false; const Ray *by=nullptr;
    float x,z,fx,fz; placeFrame(app,TRAIN,x,z,fx,fz);
    on=on && g_env==TRAIN && app.exitStart==0 && !app.envSwitchStart && g_homeK<.01f;
    for(int i=0;on && i<nr;i++) {
        Ray &r=rays[i]; if(r.hand!=app.activeHand || r.mouse || r.quiet) continue;
        by=&r; if(r.hit) break;
        for(int k=0;k<TRAIN_SEAT_COUNT;k++) {
            const TrainSeat &s=TRAIN_SEATS[k]; if(k==app.seat) continue;
            const float d[3]={x-fz*s.x+fx*s.z-r.o[0],s.y-(app.stageSpace?0.f:1.6f)-r.o[1],z+fx*s.x+fz*s.z-r.o[2]},t=dot3(d,r.d);
            if(t<.3f) continue;
            const float off=sqrtf(std::max(0.f,dot3(d,d)-t*t)); if(off>best) continue;
            best=off; some=true; near_=off<.26f?k:-1; if(near_>=0) r.len=t;
        }
        break;
    }
    const bool press=by && by->trig>.7f,held=by && by->trig>.3f;
    if(!down && press) { down=true; armed=near_; }
    if(down && !held) {
        down=false;
        if(armed>=0 && armed==near_) {
            app.seat=armed; near_=-1; app.anc[0]=app.home[0]; app.anc[2]=app.home[1]; app.push[0]=app.push[1]=0; for(int k=0;k<3;k++) app.fwd[k]=app.face[k];   // (mirando a donde mira ese asiento)
            if(g_vignette) g_vigAmt=1.f; uiPulse(app.activeHand,.3f,20); sendLog("Tren: asiento %d",armed); }
        armed=-1;
    }
    const double now=nowMs(); const float dt=float(std::min(50.,now-was))/200.f; was=now;
    g_seatShow=std::clamp(g_seatShow+(some?dt:-dt),0.f,1.f); g_seatNear=near_;
    return g_seatShow>0;
}

static bool renderOverlay(App &app, int e, const XrView &view, const Ray *rays, int nr, const std::vector<Bar> &bars, bool teleport, const int *px) {
    Swapchain &s = app.overlay[e];
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if(XR_FAILED(xrAcquireSwapchainImage(s.handle, &ai, &idx))) return false;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    if(xrWaitSwapchainImage(s.handle, &wi)!=XR_SUCCESS) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, s.fbos[idx]);
    glViewport(0, 0, s.w, s.h);
    // (la placa trabaja por mosaicos: con esto solo toca los del rectángulo)
    static const bool tiles = [] { const char *x = (const char *)glGetString(GL_EXTENSIONS); return x && strstr(x, "GL_QCOM_tiled_rendering"); }();
    static const auto startTiling = tiles ? (void (*)(GLuint, GLuint, GLuint, GLuint, GLbitfield))eglGetProcAddress("glStartTilingQCOM") : nullptr;
    static const auto endTiling = tiles ? (void (*)(GLbitfield))eglGetProcAddress("glEndTilingQCOM") : nullptr;
    const bool tiled = startTiling && endTiling && (px[2] < s.w || px[3] < s.h);
    if (tiled) startTiling(px[0], px[1], px[2], px[3], 0);
    glEnable(GL_SCISSOR_TEST); glScissor(px[0], px[1], px[2], px[3]);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    float P[16], V[16], VP[16];
    projMatrix(view.fov, P);
    viewMatrix(view.pose, V);
    mul4(P, V, VP);
    const float eye[3] = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
    // Manos reales con la imagen de la cámara (borde difuminado)
    g_gtHands.begin();
    drawCamHands(app, e, VP, eye);
    g_gtHands.end();

    glUseProgram(app.lineProg);
    glUniformMatrix4fv(app.uVP, 1, GL_FALSE, VP);
    glBindVertexArray(app.lineVao);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    // Teletransporte: una curva de puntos y un círculo donde vas a aparecer
    if (teleport && !app.tpArc.empty()) {
        const float right[3] = {V[0], V[4], V[8]}, upv[3] = {V[1], V[5], V[9]};
        glUniform1f(app.uRound, 1);
        size_t np = app.tpArc.size() / 3;
        for (size_t i = 0; i < np; i++) {
            bool last = i + 1 == np;
            float k = last ? 0.14f : 0.018f;
            const float *c = &app.tpArc[i * 3];
            float q[20];
            const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
            for (int j = 0; j < 4; j++) {
                for (int a = 0; a < 3; a++)
                    q[j * 5 + a] = last ? c[a] + (a == 0 ? cr[j][0] * k : a == 2 ? cr[j][1] * k : 0.01f)   // círculo apoyado en el piso
                                        : c[a] + (right[a] * cr[j][0] + upv[a] * cr[j][1]) * k;
                q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
            }
            if (app.tpOk) glUniform4f(app.uCol, accentRGB()[0], accentRGB()[1], accentRGB()[2], last ? 0.85f : 0.7f);   // el color de la app
            else glUniform4f(app.uCol, 1.0f, 0.35f, 0.3f, last ? 0.6f : 0.5f);
            drawQuad(app, q);
        }
    }
    if(g_seatShow>0) {
        float x,z,fx,fz; placeFrame(app,TRAIN,x,z,fx,fz); glUniform1f(app.uRound,1);
        for(int k=0;k<TRAIN_SEAT_COUNT;k++) if(k!=app.seat) for(int ring=0;ring<2;ring++) {   // (un círculo claro con uno lleno adentro)
            const TrainSeat &s=TRAIN_SEATS[k]; const bool here=k==g_seatNear; const float at[3]={x-fz*s.x+fx*s.z,s.y+.01f-(app.stageSpace?0.f:1.6f),z+fx*s.x+fz*s.z},w=(here?.20f:.16f)*(ring?.55f:1.f); float q[20];
            for(int j=0;j<4;j++) { const float u=j&1?1:-1,v=j&2?1:-1; q[j*5]=at[0]+u*w; q[j*5+1]=at[1]; q[j*5+2]=at[2]+v*w; q[j*5+3]=(u+1)/2; q[j*5+4]=(v+1)/2; }
            glUniform4f(app.uCol,accentRGB()[0],accentRGB()[1],accentRGB()[2],g_seatShow*(ring?(here?.95f:.55f):(here?.40f:.22f))); drawQuad(app,q);
        }
    }
    // Portal: el trazo mientras lo dibujás (puntitos ámbar)
    if (g_portal.state == 1 && !g_portal.trail.empty()) {
        const float rr[3] = {V[0], V[4], V[8]}, uu[3] = {V[1], V[5], V[9]};
        const float k = 0.004f;
        const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        glUniform1f(app.uRound, 1);
        glUniform4f(app.uCol, accentRGB()[0], accentRGB()[1], accentRGB()[2], 0.85f);
        for (size_t i = 0; i + 2 < g_portal.trail.size(); i += 6) {
            const float *c = &g_portal.trail[i];
            float q[20];
            for (int j = 0; j < 4; j++) {
                for (int a = 0; a < 3; a++) q[j * 5 + a] = c[a] + (rr[a] * cr[j][0] + uu[a] * cr[j][1]) * k;
                q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
            }
            drawQuad(app, q);
        }
    }
    // Mirando el borde de la mano: un puntito ámbar que se llena hasta abrir el menú
    if (g_watchProg.load() > 0.05f) {
        const float rr[3] = {V[0], V[4], V[8]}, uu[3] = {V[1], V[5], V[9]};
        float k = 0.004f + 0.008f * std::min(1.f, g_watchProg.load());
        float q[20];
        const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int j = 0; j < 4; j++) {
            for (int a = 0; a < 3; a++) q[j * 5 + a] = g_palmDot[a] + (rr[a] * cr[j][0] + uu[a] * cr[j][1]) * k;
            q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
        }
        glUniform1f(app.uRound, 1);
        glUniform4f(app.uCol, accentRGB()[0], accentRGB()[1], accentRGB()[2], 0.5f + 0.4f * g_watchProg.load());
        drawQuad(app, q);
    }
    // Barritas debajo de cada ventana (para moverlas, como en visionOS)
    for (const Bar &b : bars) {
        float q[20];
        const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int j = 0; j < 4; j++) {
            for (int a = 0; a < 3; a++) q[j * 5 + a] = b.c[a] + b.ax[a] * cr[j][0] * b.hw + b.ay[a] * cr[j][1] * b.hh;
            q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
        }
        if (b.ring) {
            glUniform1f(app.uRound, 7);
            glUniform1f(app.uSoft, b.soft);
        } else if (b.arc) {
            glUniform1f(app.uRound, 4);
            glUniform1f(app.uAspect, b.arcR);
            glUniform1f(app.uSoft, b.arcT);
        } else if (b.pill) {   // VRmin OS: píldora nítida (el largo y el alto, para que las puntas sean redondas de verdad)
            glUniform1f(app.uRound, 3);
            glUniform1f(app.uAspect, std::max(1.f, b.hw / std::max(1e-5f, b.hh)));
            glUniform1f(app.uSoft, b.soft);
        } else glUniform1f(app.uRound, 2);
        if(b.amber) glUniform4f(app.uCol,1.f,.66f,.16f,b.a);
        else glUniform4f(app.uCol, b.col, b.col, b.col, b.a);
        drawQuad(app, q);
    }
    for (int i = 0; i < nr; i++) {
        const Ray &r = rays[i];
        if (r.hand >= 0 && r.hand != app.activeHand) continue;   // el láser solo sale de una mano
        // VRmin OS: los controles y las manos, con el mismo puntero que el mouse de la Mac: un puntito blanco donde apuntan,
        // sin rayo (como en visionOS). Escribiendo, o sobre una pantalla que no tocan, no se ve.
        // (VRmin OS: sobre la pantalla de la Mac —que se maneja con el mouse—, el de la mano se ve igual, muy leve: para que se
        //  entienda que ahí también apunta)
        if (!r.mouse && !r.gaze && (r.quiet || (g_laserNoTouch && !r.hit && !r.hidden))) continue;
        {
            const float rr2[3] = {V[0], V[4], V[8]}, uu2[3] = {V[1], V[5], V[9]};
            // (de una ventana a otra a distinta distancia, el puntito se desliza en ~0,1 s en vez de saltar; el segundo ojo
            //  usa el mismo valor: el tiempo entre los dos es casi cero)
            static float showL[2] = {-1.f, -1.f};
            static double showAt[2] = {0, 0};
            const int hi = r.hand == 1 ? 1 : 0;
            { const double sn = nowMs(); const float sdt = showAt[hi] > 0 ? (float)std::min(0.1, (sn - showAt[hi]) / 1000.0) : 0.f; showAt[hi] = sn;
              if (r.mouse || showL[hi] < 0 || fabsf(r.len - showL[hi]) < 0.002f || sdt > 0.09f) showL[hi] = r.len;
              else showL[hi] += (r.len - showL[hi]) * std::min(1.f, sdt / 0.04f); }
            const float len = showL[hi];
            float tip[3] = {r.o[0] + r.d[0] * len, r.o[1] + r.d[1] * len, r.o[2] + r.d[2] * len};
            // (como en visionOS: sobre algo que se puede tocar —un botón, una lista; lo dice la parte Java— crece un poco)
            static float grow = 0;
            static double growAt = 0;
            { const double gn = nowMs(); const float gdt = growAt > 0 ? std::min(0.1f, (float)(gn - growAt) / 1000.f) : 0.f; growAt = gn;
              grow += ((r.hit && g_pointClickable.load() ? 1.f : 0.f) - grow) * std::min(1.f, gdt * 14.f); }
            float k = 0.0045f * std::max(0.6f, len) * (1.f + 0.4f * grow);
            const float A = r.alpha * (r.hidden && !r.mouse && !r.gaze ? 0.2f : 1.f);   // (sobre la pantalla de la Mac, apenas: ahí la mano no toca)
            float q[20];
            const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
            // Lower-right lip, independent of accent luminance.
            for (int j = 0; j < 4; j++) {
                for (int a = 0; a < 3; a++) q[j * 5 + a] = tip[a] + (rr2[a] * (cr[j][0]+.17f) + uu2[a] * (cr[j][1]-.21f)) * k * 1.04f;
                q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
            }
            glUniform1f(app.uRound, 1);
            const auto *tone=accentRGB();
            glUniform4f(app.uCol,0,0,0,(r.hit?.62f:.42f)*A);
            drawQuad(app, q);
            for (int j = 0; j < 4; j++) {
                for (int a = 0; a < 3; a++) q[j * 5 + a] = tip[a] + (rr2[a] * cr[j][0] + uu2[a] * cr[j][1]) * k;
                q[j * 5 + 3] = (cr[j][0] + 1) * 0.5f; q[j * 5 + 4] = (cr[j][1] + 1) * 0.5f;
            }
            glUniform1f(app.uRound, 1);
            const float opacity=std::min(1.f,(r.hit?.98f:.70f)*g_laserGain.load());
            glUniform4f(app.uCol,tone[0],tone[1],tone[2],opacity*A);
            drawQuad(app, q);
        }
    }
    // Viñeta al moverte: bordes oscuros (centrados en el centro óptico de cada ojo)
    if (g_vigAmt > 0.01f) {
        static GLuint vp = 0; static GLint uA = -1, uC = -1;
        if (!vp) {
            const char *vsrc = R"(#version 300 es
out vec2 p;
void main() {
    vec2 q = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    p = q;
    gl_Position = vec4(q, 0.0, 1.0);
})";
            const char *fsrc = R"(#version 300 es
precision mediump float;
in vec2 p;
uniform float amt;
uniform vec2 ctr;
out vec4 o;
void main() {
    float r = length(p - ctr);
    float a = smoothstep(0.45, 1.05, r) * amt * 0.92;
    o = vec4(0.0, 0.0, 0.0, a);
})";
            vp = glCreateProgram();
            glAttachShader(vp, compileShader(GL_VERTEX_SHADER, vsrc));
            glAttachShader(vp, compileShader(GL_FRAGMENT_SHADER, fsrc));
            glLinkProgram(vp);
            uA = glGetUniformLocation(vp, "amt"); uC = glGetUniformLocation(vp, "ctr");
        }
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(vp);
        glUniform1f(uA, g_vigAmt);
        // centro óptico: donde cae «adelante» dentro del campo de visión de este ojo
        float tl = tanf(view.fov.angleLeft), tr = tanf(view.fov.angleRight), td = tanf(view.fov.angleDown), tu = tanf(view.fov.angleUp);
        glUniform2f(uC, -(tr + tl) / (tr - tl), -(tu + td) / (tu - td));
        glBindVertexArray(app.vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glDisable(GL_SCISSOR_TEST);
    if (tiled) endTiling(1 /* GL_COLOR_BUFFER_BIT0_QCOM: solo el color */); else dropDepth();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    return XR_SUCCEEDED(xrReleaseSwapchainImage(s.handle, &ri));
}

// ---------------------------------------------------------------------------
// Living: piso, paredes, mueble, alfombra, sillón y la TV con luces detrás que siguen la imagen
// ---------------------------------------------------------------------------
static void initRoom(App &app) {
    const char *vs = R"(#version 300 es
layout(location = 0) in vec3 pos;
layout(location = 1) in vec3 nrm;
// (cajas en una sola llamada: centro, tamaño, color y material de cada una, en coordenadas de la sala)
layout(location = 2) in vec3 iC;
layout(location = 3) in vec3 iS;
layout(location = 4) in vec3 iCol;
layout(location = 5) in float iMat;
uniform mat4 VP;
uniform mat4 M;
uniform mat4 L;          // de la sala al mundo (ejes y ancla)
uniform mat3 N;
uniform int inst;
uniform vec3 col;
uniform int mat;
out vec3 wp;
out vec3 wn;
out vec3 vCol;
flat out int vMat;
void main() {
    vec4 w = inst == 1 ? L * vec4(iC + pos * iS, 1.0) : M * vec4(pos, 1.0);
    vCol = inst == 1 ? iCol : col;
    vMat = inst == 1 ? int(iMat + 0.5) : mat;
    wp = w.xyz;
    wn = N * nrm;
    gl_Position = VP * w;
})";
    // Materiales: 0 liso, 1 piso de madera, 2 alfombra, 3 ventana de noche, 4 brilla solo, 5 pared, 6 tela, 7 cuadro
    const char *fs = R"(#version 300 es
precision highp float;
in vec3 wp;
in vec3 wn;
in vec3 vCol;
flat in int vMat;
vec3 col;
int mat;
uniform vec3 eye, lightP, lampP;
uniform vec3 anc, rx, fz;            // ejes de la habitación
uniform vec3 ledP[4], ledD[4];     // un foco por lado de la TV (izq, der, arriba, abajo)
uniform vec3 ledC[12];               // colores de los 12 tramos (para el resplandor en la pared)
uniform float ledOn;
uniform vec3 amb;                    // tinte general de las luces de la TV
uniform vec3 scrP, scrN, scrC;       // la pantalla de la TV también ilumina hacia adelante
uniform vec3 scrR, scrU;             // ejes de la pantalla
uniform vec2 scrH;                   // medio ancho y medio alto de la pantalla
uniform vec3 scrG[9];                // colores de la imagen en 3x3 zonas
uniform float gain;                  // brillo elegido para la pantalla y las luces
uniform float scrK;                  // qué tan rápido se apaga la luz de la pantalla con la distancia
out vec4 o;
// <<cielo-base (esta parte también arma la imagen quieta del cielo del espacio)
float h1(float n) { return fract(sin(n * 127.1) * 43758.5453); }
float h2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
uniform float time;
// (hash solo con fract y sumas: da lo mismo en cualquier GPU, sin cortes entre celdas)
float h3(vec3 p) {
    vec3 q = fract(p * 0.1031);
    q += dot(q, q.zyx + 31.32);
    return fract((q.x + q.y) * q.z);
}
float vnoise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);   // (suave también en la curvatura: sin aristas de la grilla del ruido)
    return mix(mix(mix(h3(i), h3(i + vec3(1, 0, 0)), f.x), mix(h3(i + vec3(0, 1, 0)), h3(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(h3(i + vec3(0, 0, 1)), h3(i + vec3(1, 0, 1)), f.x), mix(h3(i + vec3(0, 1, 1)), h3(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
// (cada octava girada: así las grillas de las octavas no se alinean y no se ven líneas rectas en las nebulosas)
const mat3 FBM_ROT = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);
float fbm(vec3 p) { float a = 0.5, s = 0.0; for (int i = 0; i < 4; i++) { s += a * vnoise(p); p = FBM_ROT * p * 2.03; a *= 0.5; } return s; }

// La parte quieta del cielo del espacio (fondo, nebulosas, galaxia y el resplandor del sol), en coordenadas de la sala:
// se dibuja una sola vez en un cubemap y después solo se lee
vec3 spaceBase(vec3 d) {
    vec3 c = vec3(0.003, 0.004, 0.010);
    float n1 = fbm(d * 2.2 + vec3(3.1, 0.0, 1.7)), n2 = fbm(d * 3.7 + vec3(-2.0, 5.0, 0.3));
    c += vec3(0.32, 0.08, 0.40) * pow(smoothstep(0.45, 0.85, n1), 2.0) * 0.55;
    c += vec3(0.05, 0.22, 0.42) * pow(smoothstep(0.5, 0.9, n2), 2.0) * 0.5;
    c += vec3(0.6, 0.25, 0.12) * pow(smoothstep(0.62, 0.95, n1 * n2 * 1.6), 3.0) * 0.4;
    vec3 sun = normalize(vec3(-0.8, 0.35, 0.3));
    c += vec3(1.0, 0.7, 0.4) * pow(max(dot(d, sun), 0.0), 18.0) * 0.12;
    // Galaxia espiral lejana (una mancha suave con brazos)
    vec3 gc = normalize(vec3(-0.7, 0.45, -0.5));
    vec3 gu = normalize(cross(gc, vec3(0.3, 1.0, 0.1))), gv = cross(gc, gu);
    vec2 q = vec2(dot(d, gu), dot(d, gv) * 2.2) / 0.09;
    float rq = length(q), aq = atan(q.y, q.x);
    if (rq < 3.0 && dot(d, gc) > 0.0) {
        float arms = 0.5 + 0.5 * cos(aq * 2.0 - log(rq + 0.05) * 4.0);
        c += vec3(0.75, 0.70, 0.95) * (exp(-rq * 5.0) * 1.2 + arms * exp(-rq * 2.2) * 0.25) * 0.35 * smoothstep(3.0, 1.8, rq);
    }
    return c;
}
// cielo-base>>
uniform samplerCube skyBase;
uniform int skyBaked;

// Espacio: nebulosas de colores, estrellas de varios tamaños, un planeta con atmósfera y anillo, y un sol lejano
vec3 spaceSky(vec3 d, vec3 rx, vec3 fz) {
    // (el cielo va con la sala: al girar, gira la sala y el cielo con ella, no con tu cabeza)
    d = vec3(dot(d, rx), d.y, dot(d, fz)); rx = vec3(1.0, 0.0, 0.0); fz = vec3(0.0, 0.0, 1.0);
    vec3 c;
    if (skyBaked == 1) { c = texture(skyBase, d).rgb; c *= c; }   // (guardado como raíz cuadrada: menos escalones en lo oscuro)
    else c = spaceBase(d);
    for (int l = 0; l < 3; l++) {
        float sc = 140.0 + float(l) * 160.0;
        vec3 g = floor(d * sc);
        float st = h3(g + float(l) * 31.0);
        vec3 cen = (g + 0.5 + (vec3(h3(g + 7.0), h3(g + 13.0), h3(g + 19.0)) - 0.5) * 0.3) / sc;
        float dist = length(d - normalize(cen)) * sc;
        float thr = 0.985 - float(l) * 0.01;
        if (st > thr) {   // (cada estrella entra entera en su celda)
            vec3 tint = mix(vec3(0.75, 0.82, 1.0), vec3(1.0, 0.85, 0.65), h3(g + 3.0));
            c += tint * smoothstep(0.3, 0.0, dist) * (1.5 - float(l) * 0.4) * (0.6 + 0.4 * sin(time * (1.0 + st * 3.0) + st * 50.0));
        }
    }
    // sol lejano (el disco; su resplandor está en la parte quieta)
    vec3 sun = normalize(-rx * 0.8 + fz * 0.3 + vec3(0.0, 0.35, 0.0));
    float sd = max(dot(d, sun), 0.0);
    c += vec3(1.0, 0.9, 0.75) * pow(sd, 900.0) * 6.0;
    // Planeta (una esfera de verdad: se ve redonda desde cualquier ángulo) con nubes que se mueven y un anillo
    vec3 P = normalize(rx * 0.6 + fz * 0.75 + vec3(0.0, 0.18, 0.0)) * 3.0;
    float R = 0.75;
    float bq = dot(d, P), cq = dot(P, P) - R * R, disc = bq * bq - cq;
    float tp = disc > 0.0 ? bq - sqrt(disc) : 1e9;           // distancia hasta la superficie (o nada)
    // el aro se inclina despacio (una vuelta cada 4 minutos): a veces lo ves de arriba, a veces de abajo, a veces de canto
    float ra0 = time * 6.2831853 / 250.0;
    vec3 ringN = normalize(vec3(0.45 * sin(ra0), 1.0, 0.45 * cos(ra0)));
    float dn = dot(d, ringN), tr = abs(dn) > 1e-4 ? dot(P, ringN) / dn : -1.0;
    vec3 rp = d * tr - P;
    float rr = length(rp) / R;
    float ringA = 0.0; vec3 ringC = vec3(0.0);
    if (tr > 0.0 && rr > 1.35 && rr < 2.25) {
        // un aro de verdad: anillos finitos y unas manchas que giran alrededor del planeta (barato: sin ruido)
        vec3 ru = normalize(cross(ringN, vec3(0.0, 0.0, 1.0))), rv = cross(ringN, ru);
        float ang = atan(dot(rp, rv), dot(rp, ru));
        float fine = 0.5 + 0.5 * sin(rr * 41.0) * sin(rr * 13.0);
        float clump = 0.8 + 0.2 * sin(ang * 3.0 - time * 0.12566 + rr * 9.0);
        float band = (0.45 + 0.55 * fine) * clump;
        float gap = smoothstep(0.015, 0.04, abs(rr - 1.78)) * smoothstep(0.004, 0.012, abs(rr - 2.06));   // las divisiones del anillo
        // la sombra del planeta sobre el anillo
        vec3 rw = d * tr;
        vec3 toP = P - rw; float bs = dot(toP, sun), cs = dot(toP, toP) - R * R;
        float shadow = (bs > 0.0 && bs * bs - cs > 0.0) ? 0.15 : 1.0;
        ringA = (0.45 + 0.4 * fine) * clump * gap * smoothstep(1.35, 1.45, rr) * smoothstep(2.25, 2.1, rr);   // (se ve el fondo entre los anillos)
        ringC = vec3(0.78, 0.70, 0.56) * band * 0.6 * shadow;
    }
    // el anillo de atrás (más lejos que el planeta) queda tapado por él
    if (ringA > 0.0 && tr > tp) ringA = 0.0;
    if (tp < 1e8) {
        vec3 hp = d * tp, n = normalize(hp - P);
        float lit = max(dot(n, sun), 0.0);
        // bandas y nubes en coordenadas del planeta (giran despacio)
        float lat = n.y, lon = atan(n.z, n.x) + time * 0.01;
        float bands = fbm(vec3(lat * 9.0, lon * 1.5, 0.5));
        float clouds = smoothstep(0.55, 0.8, fbm(vec3(lat * 6.0, lon * 3.0 + time * 0.02, 2.0)));
        vec3 surf = mix(vec3(0.10, 0.18, 0.36), vec3(0.45, 0.62, 0.85), bands);
        surf = mix(surf, vec3(0.9), clouds * 0.5);
        // la sombra del anillo sobre el planeta
        float dr = dot(sun, ringN), ts = abs(dr) > 1e-4 ? dot(P - hp, ringN) / dr : -1.0;
        float rs = length(hp + sun * ts - P) / R;
        float rsh = (ts > 0.0 && rs > 1.35 && rs < 2.25) ? 0.45 : 1.0;
        float rim = pow(1.0 - max(dot(n, -d), 0.0), 3.0);
        c = surf * (0.03 + 0.97 * lit * rsh) + vec3(0.25, 0.5, 1.0) * rim * (0.15 + 0.85 * lit) * 0.8;
    } else if (disc > -0.06 && bq > 0.0) {
        c += vec3(0.2, 0.45, 1.0) * smoothstep(-0.06, 0.0, disc) * 0.3;   // atmósfera alrededor
    }
    c = mix(c, ringC, ringA);
    // Una luna chica con cráteres
    {
        vec3 M = normalize(rx * 0.95 + fz * 0.15 + vec3(0.0, 0.42, 0.0)) * 3.0;
        float Rm = 0.12, bm = dot(d, M), dm = bm * bm - (dot(M, M) - Rm * Rm);
        if (dm > 0.0 && (bm - sqrt(dm)) < tp) {
            vec3 hm = d * (bm - sqrt(dm)), nm = normalize(hm - M);
            float cr = smoothstep(0.45, 0.75, fbm(nm * 9.0));
            c = vec3(0.62, 0.60, 0.57) * (0.85 - cr * 0.35) * (0.02 + max(dot(nm, sun), 0.0));
        }
    }
    // Estrellas fugaces (de vez en cuando)
    {
        float slot = floor(time / 7.0), ph = fract(time / 7.0);
        vec3 a0 = normalize(vec3(h1(slot) - 0.5, 0.25 + h1(slot + 3.0) * 0.5, h1(slot + 7.0) - 0.5));
        vec3 dir = normalize(cross(a0, vec3(h1(slot + 11.0) - 0.5, 1.0, 0.2)));
        if (ph < 0.12) {
            vec3 head = normalize(a0 + dir * ph * 2.5);
            vec3 tail = normalize(a0 + dir * max(0.0, ph * 2.5 - 0.15));
            vec3 ab = head - tail; float tt = clamp(dot(d - tail, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            float dl = length(d - (tail + ab * tt));
            c += vec3(0.9, 0.95, 1.0) * smoothstep(0.004, 0.0, dl) * tt * (1.0 - ph / 0.12) * 1.5;
        }
    }
    return c;
}

// Atardecer: cielo naranja y violeta, sol bajo y nubes suaves

// Cielo de la sala de carga: casi negro, un brillo ámbar finito en el horizonte y polvo que titila
vec3 voidSky(vec3 d, float t, vec3 rx, vec3 fz) {
    d = vec3(dot(d, rx), d.y, dot(d, fz));
    vec3 c = vec3(0.0015, 0.0013, 0.0012);   // negro
    c += vec3(0.90, 0.58, 0.22) * (0.035 * exp(-abs(d.y) * 40.0) + 0.004 * exp(-abs(d.y) * 6.0));   // apenas un hilo ámbar
    vec3 q = d * 70.0;
    vec3 cell = floor(q);
    float h = fract(sin(dot(cell, vec3(127.1, 311.7, 74.7))) * 43758.5453);
    if (h > 0.9965) {   // polvo flotando: puntitos ámbar que titilan
        vec3 fr = fract(q) - 0.5;
        float tw = 0.45 + 0.55 * sin(t * (0.6 + h * 1.7) + h * 40.0);
        c += vec3(0.95, 0.65, 0.32) * smoothstep(0.34, 0.0, length(fr)) * 0.30 * tw;
    }
    return c;
}
vec3 sunsetSky(vec3 d, vec3 rx, vec3 fz) {
    vec3 sun = normalize(fz + vec3(0.0, 0.06, 0.0));
    float y = d.y;
    vec3 c = mix(vec3(0.95, 0.45, 0.18), vec3(0.16, 0.12, 0.32), smoothstep(-0.02, 0.45, y));
    c = mix(c, vec3(0.04, 0.05, 0.14), smoothstep(0.35, 0.95, y));
    float sd = max(dot(d, sun), 0.0);
    c += vec3(1.0, 0.75, 0.4) * pow(sd, 12.0) * 0.6 + vec3(1.0, 0.9, 0.7) * smoothstep(0.9993, 0.9996, sd) * 3.0;
    if (y > 0.02) {
        float cl = fbm(vec3(d.xz / (y + 0.15) * 1.6, time * 0.01));
        c = mix(c, mix(vec3(0.95, 0.55, 0.35), vec3(0.35, 0.25, 0.45), smoothstep(0.0, 0.5, y)), smoothstep(0.55, 0.8, cl) * 0.6);
    }
    return c;
}
void main() {
    col = vCol; mat = vMat;
    vec3 n = normalize(wn);
    if (dot(n, eye - wp) < 0.0) n = -n;   // las paredes se ven desde adentro
    vec3 q = wp - anc;
    float lx = dot(q, rx), lz = dot(q, fz), y = wp.y;
    vec3 c = col;
    if (mat == 1) {
        // tablas de madera: franjas a lo largo, cada una con su tono, juntas oscuras y veta
        float w = 0.19, row = floor(lz / w), off = h1(row) * 1.7;
        float plank = floor((lx + off) / 1.4);
        float t = h2(vec2(row, plank));
        c *= 0.78 + 0.4 * t;
        c *= 0.93 + 0.07 * sin((lx + off) * 38.0 + t * 20.0 + sin(lz * 9.0) * 2.0);
        float fx = fract(lz / w), fe = fract((lx + off) / 1.4);
        if (fx < 0.025 || fe < 0.004) c *= 0.45;
    } else if (mat == 2) {
        // alfombra con borde
        float bx = abs(lx) , bz = abs(lz - 1.5);
        float edge = max(bx / 1.6, bz / 1.05);
        if (edge > 0.9) c = vec3(0.32, 0.22, 0.14);
        else if (edge > 0.84) c = vec3(0.55, 0.45, 0.30);
        c *= 0.9 + 0.1 * h2(floor(vec2(lx, lz) * 60.0));
    } else if (mat == 3) {
        // ventana de noche: cielo, edificios con luces encendidas
        float u = lz, v = y;
        vec3 sky = mix(vec3(0.02, 0.03, 0.08), vec3(0.10, 0.06, 0.16), clamp((v - 1.0) / 1.3, 0.0, 1.0));
        float b = floor(u * 6.0 + 20.0);
        float hgt = 1.15 + h1(b) * 0.9;
        if (v < hgt) {
            sky = vec3(0.015, 0.015, 0.025);
            vec2 cell = floor(vec2(u * 30.0, v * 22.0));
            if (h2(cell + b) > 0.72 && fract(u * 30.0) > 0.3 && fract(v * 22.0) > 0.35) sky = vec3(0.9, 0.7, 0.35) * (0.5 + h2(cell) * 0.6);
        }
        o = vec4(sky, 1.0);
        return;
    } else if (mat == 4) {
        o = vec4(col, 1.0);
        return;
    } else if (mat == 5) {
        c *= 0.96 + 0.04 * h2(floor(vec2(lx + lz, y) * 40.0));
    } else if (mat == 6) {
        c *= 0.92 + 0.08 * h2(floor(vec2(lx * 90.0, y * 90.0 + lz * 90.0)));
    } else if (mat == 7) {
        // cuadro abstracto
        vec2 a = vec2(lz, y) * 2.2;
        c = 0.5 + 0.5 * cos(vec3(0.0, 2.0, 4.0) + a.x * 2.0 + sin(a.y * 3.0 + a.x));
        c *= 0.6;
    }
    // Sombra suave en los rincones (para que se entiendan los bordes del cuarto)
    float ao = 1.0;
    if (mat == 1 || mat == 5 || mat == 0) {
        float dx = 3.5 - abs(lx), dzz = min(3.4 - lz, 2.8 + lz), dy = min(y, 2.9 - y);
        if (abs(n.y) > 0.7) ao = 0.55 + 0.45 * smoothstep(0.0, 0.8, min(dx, dzz));
        else if (mat == 5) ao = (0.6 + 0.4 * smoothstep(0.0, 0.5, dy)) * (0.7 + 0.3 * smoothstep(0.0, 0.6, abs(dot(n, rx)) > 0.7 ? dzz : dx));
    }
    // Cuarto a oscuras: solo la pantalla de la TV y las tiras LED de atrás iluminan (como un cine en casa)
    if (mat == 8) { o = vec4(spaceSky(normalize(wp - eye), rx, fz), 1.0); return; }
    if (mat == 10) { o = vec4(sunsetSky(normalize(wp - eye), rx, fz), 1.0); return; }
    if (mat == 12) { o = vec4(voidSky(normalize(wp - eye), time, rx, fz), 1.0); return; }
    if (mat == 13) {
        // piso de la sala de carga: grilla de 1 m que brilla apenas, se apaga con la distancia y se funde con el horizonte
        vec2 q = vec2(lx, lz);
        vec2 gd = abs(fract(q - 0.5) - 0.5) / max(fwidth(q), vec2(1e-4));
        float line = 1.0 - min(min(gd.x, gd.y), 1.0);
        float d = length(wp.xz - eye.xz);   // (la luz y la niebla van con vos: siempre estás en el medio)
        vec3 v = normalize(wp - eye);
        vec3 pcol = vec3(0.0012, 0.0011, 0.0010) + vec3(0.90, 0.58, 0.22) * line * 0.045 * exp(-d * 0.10);   // grilla ámbar tenue
        pcol += vec3(0.9, 0.58, 0.22) * 0.006 * exp(-d * 0.6);   // apenas luz bajo tus pies
        pcol = mix(pcol, voidSky(normalize(vec3(v.x, 0.0, v.z)), time, rx, fz), smoothstep(6.0, 27.0, d));
        o = vec4(pcol, 1.0);
        return;
    }
    if (mat == 9) {
        // plataforma del espacio: vidrio oscuro en hexágonos con bordes que brillan suave
        vec2 p = vec2(lx, lz) * 1.6;
        vec2 r = vec2(1.0, 1.732), h = r * 0.5;
        vec2 a = mod(p, r) - h, b = mod(p - h, r) - h;
        vec2 g = dot(a, a) < dot(b, b) ? a : b;
        float edge = 0.5 - max(abs(g.x) * 0.866 + abs(g.y) * 0.5, abs(g.y));
        float rr = length(vec2(lx, lz));
        vec3 pcol = vec3(0.02, 0.025, 0.035);
        pcol += vec3(0.15, 0.4, 0.9) * smoothstep(0.035, 0.0, edge) * 0.35 * smoothstep(5.8, 1.0, rr);
        pcol += vec3(0.2, 0.5, 1.0) * smoothstep(0.04, 0.0, abs(rr - 5.6)) * 0.8;   // borde de la plataforma
        // reflejo tenue del cielo
        vec3 v = normalize(wp - eye);
        pcol += spaceSky(reflect(v, vec3(0.0, 1.0, 0.0)), rx, fz) * 0.18;
        o = vec4(pcol, 1.0);
        return;
    }
    if (mat == 11) {
        // agua con olas y el reflejo del atardecer
        vec3 v = normalize(wp - eye);
        vec2 q2 = wp.xz;
        vec3 nn = normalize(vec3((vnoise(vec3(q2 * 1.3, time * 0.6)) - 0.5) * 0.25, 1.0, (vnoise(vec3(q2 * 1.3 + 7.0, time * 0.6)) - 0.5) * 0.25));
        vec3 rd = reflect(v, nn);
        rd.y = abs(rd.y);
        float fres = 0.15 + 0.85 * pow(1.0 - max(-v.y, 0.0), 4.0);
        vec3 wc = mix(vec3(0.02, 0.04, 0.08), sunsetSky(rd, rx, fz), fres);
        o = vec4(wc, 1.0);
        return;
    }
    // --- Iluminación tipo cine en casa ---
    vec3 V = normalize(eye - wp);
    float ks = mat == 1 ? 0.35 : (mat == 6 || mat == 2) ? 0.015 : mat == 5 ? 0.04 : 0.2;   // brillo (piso de madera, telas, paredes…)
    float sh = mat == 1 ? 80.0 : (mat == 6 || mat == 2) ? 6.0 : 30.0;
    vec3 dif = vec3(0.005, 0.005, 0.007) + amb;
    vec3 spe = vec3(0.0);
    // 1) La pantalla es una luz de área: 9 puntos sobre ella, cada uno del color de su zona de la imagen.
    //    Solo ilumina hacia adelante, y se refleja en lo brillante (el piso, el mueble).
    for (int i = 0; i < 9; i++) {
        float gx = float(i - (i / 3) * 3) - 1.0, gy = 1.0 - float(i / 3);
        vec3 lp = scrP + scrR * gx * scrH.x * 0.72 + scrU * gy * scrH.y * 0.72;
        vec3 L = lp - wp;
        float d2 = max(dot(L, L), 0.04);
        L *= inversesqrt(d2);
        float emit = max(dot(-L, scrN), 0.0);
        vec3 lc = scrG[i] * gain * emit * 0.5 / (1.0 + scrK * d2);
        dif += lc * max(dot(n, L), 0.0);
        if (ks > 0.1) spe += lc * pow(max(dot(n, normalize(L + V)), 0.0), sh) * (sh + 8.0) / 25.0;   // brillo solo en lo brillante (piso, mueble)
    }
    vec3 tq = wp - scrP;
    if (ledOn > 0.5 && dot(tq, tq) < 16.0) {   // a más de 4 m de la TV las tiras ya no se notan: no se calculan
        // 2) Tiras LED detrás de la TV: un foco por lado (color promedio de sus tramos) que baña la pared y rebota suave
        for (int i = 0; i < 4; i++) {
            vec3 v = ledP[i] - wp;
            float dd = max(dot(v, v), 0.01);
            vec3 ld = v * inversesqrt(dd);
            float cone = smoothstep(0.0, 0.9, dot(-ld, ledD[i]));
            vec3 sc = (ledC[i * 3] + ledC[i * 3 + 1] + ledC[i * 3 + 2]) * (1.0 / 3.0);
            dif += sc * gain * cone * 4.0 / (1.0 + 3.0 * dd) * max(dot(n, ld), 0.0);
        }
        // 3) El resplandor en la pared de atrás (lo que se ve con tiras reales): más intenso pegado a los bordes
        vec3 q2 = wp - scrP;
        float lx2 = dot(q2, scrR), ly2 = dot(q2, scrU), dz2 = dot(q2, scrN);
        if (dz2 < -0.03 && dot(n, scrN) > 0.5) {
            float ex = max(abs(lx2) - scrH.x * 0.9, 0.0), ey = max(abs(ly2) - scrH.y * 0.9, 0.0);
            float tx = clamp(lx2 / (2.0 * scrH.x) + 0.5, 0.0, 1.0) * 2.0, ty = clamp(0.5 - ly2 / (2.0 * scrH.y), 0.0, 1.0) * 2.0;
            int ix = tx < 1.0 ? 0 : 1, iy = ty < 1.0 ? 0 : 1;
            vec3 hc = ly2 > 0.0 ? mix(ledC[6 + ix], ledC[7 + ix], tx - float(ix)) : mix(ledC[9 + ix], ledC[10 + ix], tx - float(ix));
            vec3 vc = lx2 < 0.0 ? mix(ledC[0 + iy], ledC[1 + iy], ty - float(iy)) : mix(ledC[3 + iy], ledC[4 + iy], ty - float(iy));
            vec3 ec = mix(hc, vc, ex / (ex + ey + 1e-4));
            float dist = length(vec2(ex, ey));
            dif += ec * gain * 2.2 * exp(-2.4 * dist) * smoothstep(-1.2, -0.05, dz2);
        }
    }
    vec3 col3 = (c * dif + spe) * ao * 1.5;
    col3 = clamp((col3 * (2.51 * col3 + 0.03)) / (col3 * (2.43 * col3 + 0.59) + 0.14), 0.0, 1.0);   // tono de cine (ACES)
    o = vec4(col3, 1.0);
})";
    app.roomProg = glCreateProgram();
    glAttachShader(app.roomProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.roomProg, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(app.roomProg);
    GLint ok = 0; glGetProgramiv(app.roomProg, GL_LINK_STATUS, &ok);
    if (!ok) { char log[1024]; glGetProgramInfoLog(app.roomProg, sizeof log, nullptr, log); LOGE("Sala: %s", log); }
    GLuint P = app.roomProg;
    app.rVP = glGetUniformLocation(P, "VP"); app.rM = glGetUniformLocation(P, "M"); app.rN = glGetUniformLocation(P, "N");
    app.rCol = glGetUniformLocation(P, "col"); app.rMat = glGetUniformLocation(P, "mat");
    app.rL = glGetUniformLocation(P, "L"); app.rInst = glGetUniformLocation(P, "inst");
    app.rSkyCube = glGetUniformLocation(P, "skyBase"); app.rSkyBaked = glGetUniformLocation(P, "skyBaked");
    // Programa para dibujar una vez la parte quieta del cielo del espacio (usa las mismas funciones que la sala)
    {
        std::string all = fs;
        size_t a = all.find("// <<cielo-base"), b = all.find("// cielo-base>>");
        if (a != std::string::npos && b != std::string::npos) {
            std::string bfs = "#version 300 es\nprecision highp float;\nuniform int face;\nuniform float size;\nout vec4 o;\n" + all.substr(a, b - a) +
                "void main() {\n"
                "    vec2 st = gl_FragCoord.xy / size * 2.0 - 1.0;\n"
                "    vec3 d;\n"
                "    if (face == 0) d = vec3(1.0, -st.y, -st.x);\n"
                "    else if (face == 1) d = vec3(-1.0, -st.y, st.x);\n"
                "    else if (face == 2) d = vec3(st.x, 1.0, st.y);\n"
                "    else if (face == 3) d = vec3(st.x, -1.0, -st.y);\n"
                "    else if (face == 4) d = vec3(st.x, -st.y, 1.0);\n"
                "    else d = vec3(-st.x, -st.y, -1.0);\n"
                "    o = vec4(sqrt(max(spaceBase(normalize(d)), 0.0)), 1.0);\n"
                "}\n";
            const char *bvs = "#version 300 es\nvoid main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
            GLuint bp = glCreateProgram();
            glAttachShader(bp, compileShader(GL_VERTEX_SHADER, bvs));
            glAttachShader(bp, compileShader(GL_FRAGMENT_SHADER, bfs.c_str()));
            glLinkProgram(bp);
            GLint lok = 0; glGetProgramiv(bp, GL_LINK_STATUS, &lok);
            if (lok) app.skyBakeProg = bp; else { char log[1024]; glGetProgramInfoLog(bp, sizeof log, nullptr, log); LOGE("Cielo (cubemap): %s", log); glDeleteProgram(bp); }
        }
    }
    app.rEye = glGetUniformLocation(P, "eye"); app.rLight = glGetUniformLocation(P, "lightP"); app.rLamp = glGetUniformLocation(P, "lampP");
    app.rAnc = glGetUniformLocation(P, "anc"); app.rRx = glGetUniformLocation(P, "rx"); app.rFz = glGetUniformLocation(P, "fz");
    app.rLedP = glGetUniformLocation(P, "ledP"); app.rLedD = glGetUniformLocation(P, "ledD"); app.rLedC = glGetUniformLocation(P, "ledC");
    app.rLedOn = glGetUniformLocation(P, "ledOn");
    app.rGain = glGetUniformLocation(P, "gain");
    app.rTime = glGetUniformLocation(P, "time");
    app.rScrK = glGetUniformLocation(P, "scrK");
    app.rScrR = glGetUniformLocation(P, "scrR"); app.rScrU = glGetUniformLocation(P, "scrU");
    app.rScrH = glGetUniformLocation(P, "scrH"); app.rScrG = glGetUniformLocation(P, "scrG");
    app.rScrP = glGetUniformLocation(P, "scrP"); app.rScrN = glGetUniformLocation(P, "scrN"); app.rScrC = glGetUniformLocation(P, "scrC"); app.rAmb = glGetUniformLocation(P, "amb");

    // Cubo unitario (posición + normal por cara)
    std::vector<float> v;
    const float F[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (auto &f : F) {
        float a[3] = {0, 0, 0};
        if (f[0] != 0) a[1] = 1; else a[0] = 1;
        float b[3] = {f[1] * a[2] - f[2] * a[1], f[2] * a[0] - f[0] * a[2], f[0] * a[1] - f[1] * a[0]};
        const float cr[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        for (auto &k : cr)
            for (int i = 0; i < 6; i++) v.push_back(i < 3 ? 0.5f * (f[i] + a[i] * k[0] + b[i] * k[1]) : f[i - 3]);
    }
    glGenVertexArrays(1, &app.cubeVao);
    glGenBuffers(1, &app.cubeVbo);
    glBindVertexArray(app.cubeVao);
    glBindBuffer(GL_ARRAY_BUFFER, app.cubeVbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
    // (las cajas del cine: un buffer con los datos de cada caja; esos atributos se encienden solo al dibujarlas)
    glGenBuffers(1, &app.instVbo);
    glBindBuffer(GL_ARRAY_BUFFER, app.instVbo);
    for (int a = 0; a < 4; a++) {
        glVertexAttribPointer(2 + a, a == 3 ? 1 : 3, GL_FLOAT, GL_FALSE, 10 * sizeof(float), (void *)(a * 3 * sizeof(float)));
        glVertexAttribDivisor(2 + a, 1);
    }
    glBindVertexArray(0);

    // Profundidad para cada ojo (la habitación tiene cosas delante de otras)
    for (int e = 0; e < 2; e++) {
        Swapchain &s = app.sc[e];
        glGenRenderbuffers(1, &app.depth[e]);
        glBindRenderbuffer(GL_RENDERBUFFER, app.depth[e]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, s.w, s.h);
        for (GLuint fb : s.fbos) {
            glBindFramebuffer(GL_FRAMEBUFFER, fb);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, app.depth[e]);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/// Promedios de los bordes (luces LED) y de la imagen en 3x3 zonas (luz de la pantalla)
static void processLed(App &app, const uint8_t *data, int lw, int lh) {
    const uint8_t *px = data;
    static float lin[256];   // sRGB → lineal, precalculado
    static bool linOk = false;
    if (!linOk) { for (int i = 0; i < 256; i++) lin[i] = powf(i / 255.f, 2.2f); linOk = true; }
    // fila 0 = abajo de la imagen
    auto avg = [&](float x0, float x1, float y0, float y1, float out[3]) {
        int ax = (int)(x0 * lw), bx = std::max(ax + 1, (int)(x1 * lw)), ay = (int)(y0 * lh), by = std::max(ay + 1, (int)(y1 * lh));
        double r = 0, g = 0, b = 0; int n = 0;
        for (int y = ay; y < by && y < lh; y++) for (int x = ax; x < bx && x < lw; x++) {
            const uint8_t *q = px + ((size_t)y * lw + x) * 4;
            r += lin[q[0]]; g += lin[q[1]]; b += lin[q[2]]; n++;
        }
        if (!n) return;
        float t[3] = {(float)(r / n), (float)(g / n), (float)(b / n)};
        // un poco más de saturación para que se note el color, y suavizado en el tiempo
        float m = (t[0] + t[1] + t[2]) / 3;
        for (int k = 0; k < 3; k++) {
            float v = std::max(0.f, m + (t[k] - m) * 1.5f);
            out[k] = app.ledReady ? out[k] + (v - out[k]) * 0.3f : v;
        }
    };
    const float B = 0.18f;   // ancho de la franja del borde
    for (int i = 0; i < 3; i++) {
        float a0 = i / 3.f, a1 = (i + 1) / 3.f;
        avg(0, B, 1 - a1, 1 - a0, app.led[0 + i]);      // izquierda (de arriba hacia abajo)
        avg(1 - B, 1, 1 - a1, 1 - a0, app.led[3 + i]);  // derecha
        avg(a0, a1, 1 - B, 1, app.led[6 + i]);          // arriba (de izquierda a derecha)
        avg(a0, a1, 0, B, app.led[9 + i]);              // abajo
    }
    // la pantalla entera en 3x3 zonas (fila 0 = arriba)
    for (int gy = 0; gy < 3; gy++)
        for (int gx = 0; gx < 3; gx++)
            avg(gx / 3.f, (gx + 1) / 3.f, 1 - (gy + 1) / 3.f, 1 - gy / 3.f, app.scrGrid[gy * 3 + gx]);
    app.ledReady = true;
}

struct TvInfo { XrPosef pose; float wm, hm; };

// Native environments express rays in the anchor frame. Only skip pixels
// outside the entire soft mask. Keep the edge, hands and overlays untouched.
static void landscapeAperture(const App &app, GLint location) {
    const float angle=dialShown()*(float(M_PI)+.8f)+.025f;
    if(!app.hasPassthrough || angle>=float(M_PI) || app.envSwitchStart>0) {
        glUniform4f(location,0,0,0,-1);
        return;
    }
    float ax,az,fx,fz; placeFrame(app,g_env,ax,az,fx,fz);
    const float x=app.dialFwd[0], z=app.dialFwd[2];
    glUniform4f(location,-fz*x+fx*z,app.dialFwd[1],fx*x+fz*z,cosf(angle));
}

#include "aurora.h"
#include "nieve_visor.h"
#include "lake_echo.h"
/// Las imágenes de la Mac que tapan el lugar (planas, quietas y enteras; tv: también su pantalla): el centro y medio ancho y
/// medio alto de cada una, en metros, hasta 4. Un poco más chicas: el borde de vidrio y las esquinas redondas
static int opaqueWindows(bool tv, float *oc, float *oa, float *ob, App &app) {
    std::unique_lock<std::mutex> lk(g_uiLock, std::try_to_lock);
    if (!lk.owns_lock() || revealAmount(app) < 1.f) return 0;
    int n = 0;
    const double tn = nowMs();
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
    for (UiPanel *q : g_ui) {
        if (n >= 4) break;
        if ((q->tv && !tv) || q->follow) continue;   // (la que te sigue se corre después de dibujar el lugar)
        if (q->dead || !q->ready || !q->placed || q->hud || q->curved || !panelShown(q) || hiddenByLoading(q)) continue;   // (con el Inicio abierto se ocultan: ahí sí se ve el lugar)
        if (q->closeAt > 0 || tn - q->openAt < 700 || q->grabK > 0.01f || q->liftX > 0.002f) continue;
        float r[4];
        if (q->tv) { if (!g_deskVisible) continue; std::lock_guard<std::mutex> dl(g_depthLock); for (int k = 0; k < 4; k++) r[k] = g_deskRect[k]; }
        else if (q->vset || q->id == MONITOR_PANEL) { for (int k = 0; k < 4; k++) r[k] = q->vrect[k]; }
        else continue;
        const float m = 0.03f;   // (3 cm adentro de cada lado)
        const float hw = (r[2] - r[0]) * q->wm / 2 - m, hh = (r[3] - r[1]) * q->hm / 2 - m;
        if (hw < 0.05f || hh < 0.05f) continue;
        const float cx = ((r[0] + r[2]) / 2 - 0.5f) * q->wm, cy = (0.5f - (r[1] + r[3]) / 2) * q->hm;
        float ax[3], ay[3];
        rotate(q->pose.orientation, ex, ax); rotate(q->pose.orientation, ey, ay);
        for (int k = 0; k < 3; k++) {
            oc[n * 3 + k] = (&q->pose.position.x)[k] + ax[k] * cx + ay[k] * cy;
            oa[n * 3 + k] = ax[k] * hw; ob[n * 3 + k] = ay[k] * hh;
        }
        n++;
    }
    return n;
}
#include "desk_hole.h"
#include "unseen.h"
#include "places.h"
#include "space_files.h"
#include "siroco.h"
#include "cueva.h"
#include "ciudad.h"
#include "sala.h"
#include "orbita.h"
#include "estudio.h"
#include "tren.h"
#include "ambiente_visor.h"
#include "vrtice.h"
#include "calm_room.h"
static void renderLake(App &app, const XrView &view);
static void renderRoom(App &app, const XrView &view, const TvInfo *tv,int eye) {
    if(g_env>=25 && g_env<=27){
        if(!vrtice::draw(app,view,eye,g_env.load()))renderLake(app,view);
        return;
    }
    if (baked(g_env)) {
        if (loadLugar(app,g_env)) renderSala(app,lugar(g_env),view,eye); else renderLake(app,view);
        return;
    }
    if (g_env == AURORA_ENV) {
        // Dibujar primero lo opaco. La transición entre espacios también llama
        // renderRoom, pero fuera de la medición del cuadro principal.
        glDisable(GL_BLEND);
        const bool boat=renderPlace(app,view,eye);
        const bool timed=g_gtPlace.open>=0;
        if(timed) { g_gtPlace.end(); g_gtAuroraSky.begin(); }
        if (renderAurora(app,view,boat)) renderSnow(app,view); else renderLake(app,view);
        if(timed) g_gtAuroraSky.end();
        return;
    }
    if (g_env >= 5) {
        if(g_env==SIROCO) {
            if(!renderSiroco(app,view,eye)) renderLake(app,view);
        } else if(g_env==CAVE) {
            if(!renderCueva(app,view,eye)) renderLake(app,view);
        } else if(g_env==CITY) {
            if(!renderCiudad(app,view,eye)) renderLake(app,view);
        } else renderLake(app, view);
        return;
    }
    float P[16], V[16], VP[16];
    projMatrix(view.fov, P);
    viewMatrix(view.pose, V);
    mul4(P, V, VP);
    glClearColor(0.01f, 0.01f, 0.012f, 1);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glUseProgram(app.roomProg);
    glUniformMatrix4fv(app.rVP, 1, GL_FALSE, VP);
    glUniform3f(app.rEye, view.pose.position.x, view.pose.position.y, view.pose.position.z);
    glBindVertexArray(app.cubeVao);

    // Ejes de la habitación: "adelante" es hacia la TV desde el sillón (donde estás sentado)
    const float f[3] = {app.fwd[0], 0, app.fwd[2]}, up[3] = {0, 1, 0}, r[3] = {-app.fwd[2], 0, app.fwd[0]};
    float N[9] = {r[0], r[1], r[2], up[0], up[1], up[2], f[0], f[1], f[2]};
    glUniformMatrix3fv(app.rN, 1, GL_FALSE, N);
    float anc[3] = {app.anc[0], app.worldY, app.anc[2]};   // worldY: el mundo sube o baja cuando cambiás de fila en el cine
    glUniform3fv(app.rAnc, 1, anc); glUniform3fv(app.rRx, 1, r); glUniform3fv(app.rFz, 1, f);
    auto local = [&](float x, float y, float z, float out[3]) {
        for (int k = 0; k < 3; k++) out[k] = anc[k] + r[k] * x + up[k] * y + f[k] * z;
    };
    float lp[3]; local(0, 2.8f, 0.9f, lp);
    glUniform3fv(app.rLight, 1, lp);
    float lampP[3]; local(1.55f, 1.35f, -0.15f, lampP);
    glUniform3fv(app.rLamp, 1, lampP);

    // Tiras LED en la parte de atrás de la TV: 3 por lado, apuntando hacia afuera y hacia la pared
    bool ledOn = tv && app.ledReady && g_leds;
    glUniform1f(app.rLedOn, ledOn ? 1.f : 0.f);
    float ambC[3] = {0, 0, 0};
    if (ledOn) {
        const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
        float tr[3], tu[3], tn[3];
        rotate(tv->pose.orientation, ex, tr); rotate(tv->pose.orientation, ey, tu); rotate(tv->pose.orientation, ez, tn);
        float tc[3] = {tv->pose.position.x, tv->pose.position.y, tv->pose.position.z};
        float hw = tv->wm / 2 - 0.1f, hh = tv->hm / 2 - 0.1f;
        // Un foco por lado, en el medio del borde, apuntando hacia afuera y hacia la pared
        float LP[4][3], LD[4][3];
        for (int side = 0; side < 4; side++) {
            float x = side == 0 ? -hw : side == 1 ? hw : 0.f;
            float y = side == 2 ? hh : side == 3 ? -hh : 0.f;
            float ox = side == 0 ? -1.f : side == 1 ? 1.f : 0.f, oy = side == 2 ? 1.f : side == 3 ? -1.f : 0.f;
            float len = 0;
            for (int a = 0; a < 3; a++) {
                LP[side][a] = tc[a] + tr[a] * x + tu[a] * y - tn[a] * 0.07f;
                LD[side][a] = tr[a] * ox + tu[a] * oy - tn[a] * 0.8f;
                len += LD[side][a] * LD[side][a];
            }
            len = sqrtf(len);
            for (int a = 0; a < 3; a++) LD[side][a] /= len;
        }
        for (int k = 0; k < 12; k++) for (int a = 0; a < 3; a++) ambC[a] += app.led[k][a] / 12.f;
        glUniform3fv(app.rLedP, 4, &LP[0][0]);
        glUniform3fv(app.rLedD, 4, &LD[0][0]);
        glUniform3fv(app.rLedC, 12, &app.led[0][0]);
        for (float &a : ambC) a *= 0.06f * g_lightGain.load();   // y un poco de ese color en todo el cuarto
    }
    glUniform3fv(app.rAmb, 1, ambC);
    // Luz de la pantalla: el color promedio de la imagen, hacia el living
    float scrC[3] = {0.12f, 0.13f, 0.16f}, scrP[3] = {0, 0, 0}, scrN[3] = {0, 0, 1};
    if (tv) {
        const float ez[3] = {0, 0, 1};
        rotate(tv->pose.orientation, ez, scrN);
        for (int a = 0; a < 3; a++) scrP[a] = (&tv->pose.position.x)[a] + scrN[a] * 0.02f;
        if (app.ledReady) {
            for (int a = 0; a < 3; a++) { scrC[a] = 0; for (int k = 0; k < 12; k++) scrC[a] += app.led[k][a] / 12.f; scrC[a] = 0.05f + scrC[a] * 1.6f; }
        }
    }
    glUniform3fv(app.rScrP, 1, scrP); glUniform3fv(app.rScrN, 1, scrN); glUniform3fv(app.rScrC, 1, scrC);
    {
        float sr[3] = {1, 0, 0}, su[3] = {0, 1, 0};
        float hw = 1.1f, hh = 0.7f;
        if (tv) {
            const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
            rotate(tv->pose.orientation, ex, sr); rotate(tv->pose.orientation, ey, su);
            hw = tv->wm / 2; hh = tv->hm / 2;
        }
        glUniform3fv(app.rScrR, 1, sr); glUniform3fv(app.rScrU, 1, su); glUniform2f(app.rScrH, hw, hh);
        float g[9][3];
        for (int i = 0; i < 9; i++) for (int k = 0; k < 3; k++) g[i][k] = app.ledReady ? app.scrGrid[i][k] : scrC[k];
        glUniform3fv(app.rScrG, 9, &g[0][0]);
    }
    glUniform1f(app.rGain, g_lightGain.load());
    glUniform1f(app.rScrK, g_env == 2 ? 0.035f : 0.45f);   // en el cine la pantalla grande ilumina toda la sala

    glUniform1f(app.rTime, (float)fmod(nowMs() / 1000.0, 1000.0));
    // Cine: sala oscura con butacas en gradas; solo la pantalla ilumina (sin luces detrás)
    if (g_env == 2) {
        glUniform1f(app.rLedOn, 0.f);
        float a0[3] = {0, 0, 0}; glUniform3fv(app.rAmb, 1, a0);
        // (las ~1500 cajas del cine se juntan y se dibujan en una sola llamada)
        std::vector<float> &I = app.inst;
        I.clear();
        auto cb = [&](float x, float y, float z, float sx, float sy, float sz, float cr, float cg, float cbl, int mat) {
            const float v[10] = {x, y, z, sx, sy, sz, cr, cg, cbl, (float)mat};
            I.insert(I.end(), v, v + 10);
        };
        // sala grande: 22 m de ancho, de z=-15,5 a z=10,5 (la pantalla, en z=8,6, del mismo tamaño), 11 m de alto;
        // el piso baja hacia la pantalla en gradas (tu fila, la 0, está a la altura del piso real)
        cb(0, 3.5f, -2.5f, 22.0f, 11.0f, 26.0f, 0.10f, 0.07f, 0.07f, 5);         // paredes y techo (tela oscura)
        for (int row = -12; row <= 6; row++) {
            float z = row * 1.1f, y = -0.28f * row;
            cb(0, y - 0.15f, z, 21.9f, 0.3f, 1.1f, 0.12f, 0.06f, 0.05f, 2);    // grada alfombrada
            if (row > 4) continue;
            for (int k = -15; k <= 15; k++) {
                if (k == 0 || k == 9 || k == -9) continue;                     // pasillos: el del medio y dos a los costados
                float x = k * 0.62f + (k > 0 ? 0.2f : -0.2f);
                cb(x, y + 0.24f, z - 0.05f, 0.52f, 0.12f, 0.5f, 0.42f, 0.05f, 0.06f, 6);   // asiento
                cb(x, y + 0.55f, z - 0.32f, 0.52f, 0.65f, 0.1f, 0.40f, 0.05f, 0.06f, 6);   // respaldo
                cb(x + 0.29f, y + 0.36f, z - 0.05f, 0.06f, 0.36f, 0.5f, 0.05f, 0.04f, 0.04f, 0);   // apoyabrazos
            }
            for (int a = -1; a <= 1; a++) {                                     // lucecitas de los pasillos, en cada escalón
                float ax = a * (9 * 0.62f + 0.2f);
                cb(ax - 0.22f, y + 0.02f, z + 0.5f, 0.08f, 0.01f, 0.05f, 0.9f, 0.55f, 0.22f, 4);
                cb(ax + 0.22f, y + 0.02f, z + 0.5f, 0.08f, 0.01f, 0.05f, 0.9f, 0.55f, 0.22f, 4);
            }
        }
        cb(0, -2.1f, 7.6f, 21.9f, 0.4f, 3.0f, 0.06f, 0.04f, 0.04f, 2);          // frente, debajo de la pantalla
        cb(0, -1.75f, 8.25f, 15.0f, 0.3f, 1.3f, 0.08f, 0.05f, 0.05f, 6);        // escenario delante de la pantalla
        cb(0, -1.59f, 7.62f, 15.0f, 0.02f, 0.03f, 0.9f, 0.5f, 0.2f, 4);         // su borde con luz
        // marco de la pantalla: telones a los costados, cenefa arriba y paneles oscuros hasta las paredes
        // (pantalla: 11,7 m de ancho, centrada a 3,3 m: de -0,36 a 6,96 de alto)
        cb(-6.65f, 2.9f, 8.6f, 1.6f, 9.0f, 0.3f, 0.45f, 0.04f, 0.05f, 6);
        cb(6.65f, 2.9f, 8.6f, 1.6f, 9.0f, 0.3f, 0.45f, 0.04f, 0.05f, 6);
        cb(0, 7.5f, 8.6f, 14.9f, 1.0f, 0.3f, 0.45f, 0.04f, 0.05f, 6);
        cb(-9.4f, 3.5f, 9.0f, 3.2f, 11.0f, 0.4f, 0.07f, 0.05f, 0.05f, 6);
        cb(9.4f, 3.5f, 9.0f, 3.2f, 11.0f, 0.4f, 0.07f, 0.05f, 0.05f, 6);
        cb(0, 8.5f, 9.0f, 15.6f, 1.0f, 0.4f, 0.07f, 0.05f, 0.05f, 6);
        // paredes de los costados: paneles acolchados con apliques de luz tenue entre ellos
        for (int k = 0; k < 11; k++) {
            float z = -14.0f + k * 2.1f;
            cb(-10.95f, 2.6f, z, 0.06f, 3.6f, 1.7f, 0.16f, 0.09f, 0.08f, 6);
            cb(10.95f, 2.6f, z, 0.06f, 3.6f, 1.7f, 0.16f, 0.09f, 0.08f, 6);
            if (k < 10) {
                cb(-10.9f, 4.9f, z + 1.05f, 0.08f, 0.35f, 0.16f, 0.55f, 0.32f, 0.14f, 4);
                cb(10.9f, 4.9f, z + 1.05f, 0.08f, 0.35f, 0.16f, 0.55f, 0.32f, 0.14f, 4);
            }
        }
        cb(-10.9f, 0.4f, -2.5f, 0.1f, 0.2f, 25.5f, 0.05f, 0.03f, 0.03f, 0);    // zócalos
        cb(10.9f, 0.4f, -2.5f, 0.1f, 0.2f, 25.5f, 0.05f, 0.03f, 0.03f, 0);
        // techo: vigas oscuras con una fila de lucecitas apagadas (como estrellas) entre ellas
        for (int k = 0; k < 7; k++) {
            float z = -13.5f + k * 3.6f;
            cb(0, 8.75f, z, 21.8f, 0.5f, 0.35f, 0.06f, 0.04f, 0.04f, 0);
            for (int j = -4; j <= 4; j++) cb(j * 2.3f, 8.97f, z + 1.8f, 0.06f, 0.02f, 0.06f, 0.35f, 0.3f, 0.25f, 4);
        }
        // atrás: la cabina de proyección, con su ventanita encendida
        cb(0, 6.6f, -15.3f, 4.0f, 1.8f, 0.4f, 0.05f, 0.04f, 0.04f, 0);
        cb(0, 6.6f, -15.08f, 1.0f, 0.5f, 0.02f, 0.85f, 0.8f, 0.65f, 4);
        // carteles de salida: adelante y atrás, de los dos lados
        cb(-10.9f, 3.3f, 7.4f, 0.04f, 0.25f, 0.6f, 0.1f, 0.9f, 0.3f, 4);
        cb(10.9f, 3.3f, 7.4f, 0.04f, 0.25f, 0.6f, 0.1f, 0.9f, 0.3f, 4);
        cb(-7.5f, 5.6f, -15.25f, 0.6f, 0.25f, 0.04f, 0.1f, 0.9f, 0.3f, 4);
        cb(7.5f, 5.6f, -15.25f, 0.6f, 0.25f, 0.04f, 0.1f, 0.9f, 0.3f, 4);
        // las paredes (la primera caja) van al final: lo que las tapa ya está dibujado y esos puntos no se pintan
        std::rotate(I.begin(), I.begin() + 10, I.end());
        const float Lm[16] = {r[0], r[1], r[2], 0, up[0], up[1], up[2], 0, f[0], f[1], f[2], 0, anc[0], anc[1], anc[2], 1};
        glUniformMatrix4fv(app.rL, 1, GL_FALSE, Lm);
        glUniform1i(app.rInst, 1);
        glBindBuffer(GL_ARRAY_BUFFER, app.instVbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(I.size() * sizeof(float)), I.data(), GL_STREAM_DRAW);
        for (int a = 2; a <= 5; a++) glEnableVertexAttribArray(a);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, (GLsizei)(I.size() / 10));
        for (int a = 2; a <= 5; a++) glDisableVertexAttribArray(a);
        glUniform1i(app.rInst, 0);
        glBindVertexArray(0);
        glDisable(GL_DEPTH_TEST);
        return;
    }
    // Carga: un vacío oscuro con un piso de grilla que se pierde en un horizonte ámbar y polvo flotando
    if (g_env == 4) {
        auto boxW = [&](const float c[3], float sx, float sy, float sz, int mat) {
            float M[16] = {r[0] * sx, r[1] * sx, r[2] * sx, 0, up[0] * sy, up[1] * sy, up[2] * sy, 0, f[0] * sz, f[1] * sz, f[2] * sz, 0, c[0], c[1], c[2], 1};
            glUniformMatrix4fv(app.rM, 1, GL_FALSE, M);
            glUniform3f(app.rCol, 1, 1, 1);
            glUniform1i(app.rMat, mat);
            glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        glDepthMask(GL_FALSE);
        float ec[3] = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
        boxW(ec, 60, 60, 60, 12);
        glDepthMask(GL_TRUE);
        float pc[3]; local(0, -0.05f, 0, pc);
        boxW(pc, 56, 0.1f, 56, 13);
        glBindVertexArray(0);
        glDisable(GL_DEPTH_TEST);
        return;
    }
    // Espacio: cielo alrededor y una plataforma; sin habitación (la TV flota como una ventana más)
    if (g_env == 1 && !app.skyBaked && app.skyBakeProg) {
        // La parte quieta del cielo se dibuja una sola vez (6 caras de 512) y después cada punto solo la lee
        app.skyBaked = true;
        const int SZ = 512;
        GLint prevFbo = 0, vp[4];
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo); glGetIntegerv(GL_VIEWPORT, vp);
        glGenTextures(1, &app.skyCube);
        glBindTexture(GL_TEXTURE_CUBE_MAP, app.skyCube);
        for (int k = 0; k < 6; k++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + k, 0, GL_RGBA8, SZ, SZ, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        GLuint fb = 0;
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(app.skyBakeProg);
        glUniform1f(glGetUniformLocation(app.skyBakeProg, "size"), (float)SZ);
        glViewport(0, 0, SZ, SZ);
        glBindVertexArray(app.vao);
        bool ok = true;
        for (int k = 0; k < 6; k++) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + k, app.skyCube, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { ok = false; break; }
            glUniform1i(glGetUniformLocation(app.skyBakeProg, "face"), k);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glDeleteFramebuffers(1, &fb);
        glViewport(vp[0], vp[1], vp[2], vp[3]);
        if (!ok) { glDeleteTextures(1, &app.skyCube); app.skyCube = 0; LOGE("Cielo (cubemap): no se pudo dibujar"); }
        else LOGI("Cielo del espacio: parte quieta lista (cubemap %d)", SZ);
        glUseProgram(app.roomProg);
        glBindVertexArray(app.cubeVao);
        glEnable(GL_DEPTH_TEST);
    }
    glUniform1i(app.rSkyBaked, app.skyCube ? 1 : 0);
    glUniform1i(app.rSkyCube, 5);   // (siempre en su propia unidad, aunque todavía no exista)
    if (app.skyCube) {
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_CUBE_MAP, app.skyCube);
        glActiveTexture(GL_TEXTURE0);
    }
    if (g_env == 1) {
        auto boxW = [&](const float c[3], float sx, float sy, float sz, int mat) {
            float M[16] = {r[0] * sx, r[1] * sx, r[2] * sx, 0, up[0] * sy, up[1] * sy, up[2] * sy, 0, f[0] * sz, f[1] * sz, f[2] * sz, 0, c[0], c[1], c[2], 1};
            glUniformMatrix4fv(app.rM, 1, GL_FALSE, M);
            glUniform3f(app.rCol, 1, 1, 1);
            glUniform1i(app.rMat, mat);
            glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        glDepthMask(GL_FALSE);
        float ec[3] = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
        boxW(ec, 60, 60, 60, 8);
        glDepthMask(GL_TRUE);
        // (sin piso: flotás en el espacio)
        glBindVertexArray(0);
        glDisable(GL_DEPTH_TEST);
        return;
    }

    auto box = [&](float x, float y, float z, float sx, float sy, float sz, float cr, float cg, float cb, int mat = 0) {
        float c[3]; local(x, y, z, c);
        float M[16] = {r[0] * sx, r[1] * sx, r[2] * sx, 0, up[0] * sy, up[1] * sy, up[2] * sy, 0, f[0] * sz, f[1] * sz, f[2] * sz, 0, c[0], c[1], c[2], 1};
        glUniformMatrix4fv(app.rM, 1, GL_FALSE, M);
        glUniform3f(app.rCol, cr, cg, cb);
        glUniform1i(app.rMat, mat);
        glDrawArrays(GL_TRIANGLES, 0, 36);
    };
    // Habitación: 7 m de ancho, de z=-2.8 (atrás del sillón) a z=2.8 (pared de la TV), 2.9 m de alto
    // (piso, techo y paredes se dibujan al final: lo que está delante ya está y esos puntos no se calculan dos veces)
    auto shell = [&] {
        glUniformMatrix3fv(app.rN, 1, GL_FALSE, N);
        box(0, -0.05f, 0.3f, 7.0f, 0.1f, 6.2f, 0.30f, 0.19f, 0.11f, 1);         // piso de madera
        box(0, 2.95f, 0.3f, 7.0f, 0.1f, 6.2f, 0.55f, 0.54f, 0.52f, 5);          // techo
        box(0, 1.45f, 3.45f, 7.0f, 2.9f, 0.1f, 0.30f, 0.30f, 0.33f, 5);      // pared de la TV
        box(0, 1.45f, -2.85f, 7.0f, 2.9f, 0.1f, 0.52f, 0.48f, 0.43f, 5);     // pared de atrás
        box(-3.55f, 1.45f, 0.3f, 0.1f, 2.9f, 6.2f, 0.50f, 0.46f, 0.41f, 5);     // pared izquierda
        box(3.55f, 1.45f, 0.3f, 0.1f, 2.9f, 6.2f, 0.50f, 0.46f, 0.41f, 5);      // pared derecha
    };
    // zócalos
    box(0, 0.05f, 3.39f, 7.0f, 0.1f, 0.02f, 0.85f, 0.83f, 0.8f);
    box(0, 0.05f, -2.79f, 7.0f, 0.1f, 0.02f, 0.85f, 0.83f, 0.8f);
    box(-3.49f, 0.05f, 0.3f, 0.02f, 0.1f, 6.2f, 0.85f, 0.83f, 0.8f);
    box(3.49f, 0.05f, 0.3f, 0.02f, 0.1f, 6.2f, 0.85f, 0.83f, 0.8f);
    // alfombra
    box(0, 0.006f, 1.5f, 3.2f, 0.012f, 2.1f, 0.18f, 0.22f, 0.32f, 2);
    // mueble de la TV con cajones, separado de la pared (así las luces de atrás tienen lugar para pintarla)
    box(0, 0.24f, 2.85f, 2.9f, 0.48f, 0.45f, 0.13f, 0.09f, 0.06f);
    for (int i = -1; i <= 1; i++) box(i * 0.95f, 0.24f, 2.62f, 0.88f, 0.38f, 0.01f, 0.18f, 0.13f, 0.09f);
    // parlantes
    for (int sgn = -1; sgn <= 1; sgn += 2) {
        box(sgn * 1.85f, 0.6f, 2.85f, 0.32f, 1.2f, 0.32f, 0.05f, 0.05f, 0.055f);
        box(sgn * 1.85f, 0.95f, 2.685f, 0.18f, 0.18f, 0.01f, 0.02f, 0.02f, 0.02f);
        box(sgn * 1.85f, 0.55f, 2.685f, 0.24f, 0.24f, 0.01f, 0.02f, 0.02f, 0.02f);
    }
    // sillón: estás sentado en el medio
    box(0, 0.21f, -0.05f, 2.3f, 0.42f, 0.9f, 0.20f, 0.24f, 0.30f, 6);     // asiento
    box(0, 0.45f, 0.0f, 2.0f, 0.08f, 0.75f, 0.23f, 0.27f, 0.34f, 6);      // almohadón
    box(0, 0.68f, -0.44f, 2.3f, 0.95f, 0.22f, 0.20f, 0.24f, 0.30f, 6);    // respaldo
    box(-1.08f, 0.38f, -0.05f, 0.18f, 0.76f, 0.9f, 0.19f, 0.22f, 0.28f, 6);  // apoyabrazos
    box(1.08f, 0.38f, -0.05f, 0.18f, 0.76f, 0.9f, 0.19f, 0.22f, 0.28f, 6);
    // mesa ratona
    box(0, 0.38f, 1.25f, 1.2f, 0.05f, 0.6f, 0.30f, 0.20f, 0.12f);
    for (int sx = -1; sx <= 1; sx += 2) for (int sz = -1; sz <= 1; sz += 2) box(sx * 0.55f, 0.18f, 1.25f + sz * 0.25f, 0.04f, 0.36f, 0.04f, 0.1f, 0.08f, 0.06f);
    // mesita con lámpara de pie al lado del sillón
    box(1.55f, 0.25f, -0.15f, 0.45f, 0.5f, 0.45f, 0.30f, 0.20f, 0.12f);
    box(1.55f, 0.85f, -0.15f, 0.03f, 0.7f, 0.03f, 0.1f, 0.1f, 0.1f);
    box(1.55f, 1.33f, -0.15f, 0.36f, 0.28f, 0.36f, 0.55f, 0.48f, 0.38f, 6);   // pantalla de la lámpara (apagada)
    // biblioteca en la pared izquierda, con libros
    box(-3.3f, 1.0f, 1.3f, 0.35f, 2.0f, 1.6f, 0.22f, 0.15f, 0.09f);
    for (int sh = 0; sh < 4; sh++) {
        float y0 = 0.25f + sh * 0.48f;
        box(-3.12f, y0, 1.3f, 0.02f, 0.03f, 1.5f, 0.28f, 0.19f, 0.11f);
        float z = 0.6f;
        int k = sh * 31;
        while (z < 1.98f) {
            float w = 0.03f + 0.03f * (float)((k * 37) % 7) / 6.f, hgt = 0.26f + 0.12f * (float)((k * 53) % 5) / 4.f;
            float cr = 0.2f + 0.5f * (float)((k * 17) % 9) / 8.f, cg = 0.15f + 0.4f * (float)((k * 29) % 7) / 6.f, cb = 0.15f + 0.45f * (float)((k * 13) % 5) / 4.f;
            if ((k % 11) != 3) box(-3.25f, y0 + 0.02f + hgt / 2, z + w / 2, 0.22f, hgt, w * 0.95f, cr, cg, cb);
            z += w; k++;
        }
    }
    // planta en una maceta (rincón derecho, al lado de la TV)
    box(2.9f, 0.22f, 2.9f, 0.36f, 0.44f, 0.36f, 0.55f, 0.35f, 0.22f);
    for (int i = 0; i < 7; i++) {
        float a = i * 0.9f, rr = 0.12f + 0.05f * (i % 3);
        box(2.9f + cosf(a) * rr, 0.6f + 0.13f * i, 2.9f + sinf(a) * rr, 0.22f, 0.07f, 0.22f, 0.12f, 0.32f + 0.05f * (i % 2), 0.12f);
    }
    // ventana de noche en la pared derecha
    box(3.495f, 1.55f, 0.6f, 0.01f, 1.3f, 2.0f, 1, 1, 1, 3);
    box(3.47f, 2.22f, 0.6f, 0.06f, 0.06f, 2.1f, 0.85f, 0.83f, 0.8f);
    box(3.47f, 0.88f, 0.6f, 0.08f, 0.06f, 2.1f, 0.85f, 0.83f, 0.8f);
    box(3.47f, 1.55f, -0.45f, 0.06f, 1.4f, 0.06f, 0.85f, 0.83f, 0.8f);
    box(3.47f, 1.55f, 1.65f, 0.06f, 1.4f, 0.06f, 0.85f, 0.83f, 0.8f);
    box(3.47f, 1.55f, 0.6f, 0.05f, 1.3f, 0.04f, 0.85f, 0.83f, 0.8f);
    // cuadro en la pared de atrás… y otro a la izquierda
    box(-3.48f, 1.7f, -1.3f, 0.03f, 0.9f, 1.3f, 0.05f, 0.05f, 0.05f);
    box(-3.465f, 1.7f, -1.3f, 0.01f, 0.8f, 1.2f, 1, 1, 1, 7);
    // luz empotrada en el techo
    box(0, 2.895f, 0.9f, 1.0f, 0.01f, 1.0f, 0.5f, 0.5f, 0.5f, 0);   // (apagada)

    if (tv) {
        // Marco de la TV (la imagen va encima, como capa del Quest) y soporte a la pared
        float tc[3] = {tv->pose.position.x, tv->pose.position.y, tv->pose.position.z};
        float rr[3], uu[3], nn[3];
        const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
        rotate(tv->pose.orientation, ex, rr); rotate(tv->pose.orientation, ey, uu); rotate(tv->pose.orientation, ez, nn);
        float N2[9] = {rr[0], rr[1], rr[2], uu[0], uu[1], uu[2], nn[0], nn[1], nn[2]};
        glUniformMatrix3fv(app.rN, 1, GL_FALSE, N2);
        auto tvBox = [&](float dz, float sx, float sy, float sz, float g) {
            float c[3] = {tc[0] - nn[0] * dz, tc[1] - nn[1] * dz, tc[2] - nn[2] * dz};
            float M[16] = {rr[0] * sx, rr[1] * sx, rr[2] * sx, 0, uu[0] * sy, uu[1] * sy, uu[2] * sy, 0, nn[0] * sz, nn[1] * sz, nn[2] * sz, 0, c[0], c[1], c[2], 1};
            glUniformMatrix4fv(app.rM, 1, GL_FALSE, M);
            glUniform3f(app.rCol, g, g, g * 1.1f);
            glUniform1i(app.rMat, 4);
            glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        tvBox(0.03f, tv->wm + 0.04f, tv->hm + 0.04f, 0.05f, 0.012f);   // marco fino
        tvBox(0.09f, tv->wm * 0.9f, tv->hm * 0.9f, 0.08f, 0.02f);     // cuerpo de atrás
        // Pie de la TV sobre el mueble
        float bottom = tc[1] - tv->hm / 2, top = 0.49f;
        if (bottom > top + 0.01f) {
            float neck = bottom - top;
            float c[3] = {tc[0] - nn[0] * 0.08f, top + neck / 2, tc[2] - nn[2] * 0.08f};
            float M[16] = {rr[0] * 0.1f, rr[1] * 0.1f, rr[2] * 0.1f, 0, 0, neck, 0, 0, nn[0] * 0.05f, nn[1] * 0.05f, nn[2] * 0.05f, 0, c[0], c[1], c[2], 1};
            glUniformMatrix4fv(app.rM, 1, GL_FALSE, M);
            glUniform3f(app.rCol, 0.05f, 0.05f, 0.055f);
            glUniform1i(app.rMat, 0);
            glDrawArrays(GL_TRIANGLES, 0, 36);
            float c2[3] = {tc[0] - nn[0] * 0.08f, top + 0.01f, tc[2] - nn[2] * 0.08f};
            float M2[16] = {rr[0] * 0.6f, rr[1] * 0.6f, rr[2] * 0.6f, 0, 0, 0.02f, 0, 0, nn[0] * 0.3f, nn[1] * 0.3f, nn[2] * 0.3f, 0, c2[0], c2[1], c2[2], 1};
            glUniformMatrix4fv(app.rM, 1, GL_FALSE, M2);
            glDrawArrays(GL_TRIANGLES, 0, 36);
        }
    }
    shell();
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

// ---------------------------------------------------------------------------
// Sala VR: la TV (menú y escritorio principal) y las ventanas flotantes
// ---------------------------------------------------------------------------
static XrQuaternionf facing(const float pos[3], const float target[3]) {
    float th = atan2f(target[0] - pos[0], target[2] - pos[2]);   // girar +Z hacia el usuario
    return {0, sinf(th / 2), 0, cosf(th / 2)};
}


/// Como facing(), pero además inclinada hacia vos (arriba de tu cabeza mira hacia abajo, abajo mira hacia arriba), como en Meta
static XrQuaternionf facingTilt(const float pos[3], const float target[3]) {
    float dx = target[0] - pos[0], dy = target[1] - pos[1], dz = target[2] - pos[2];
    float th = atan2f(dx, dz);
    float ph = atan2f(dy, sqrtf(dx * dx + dz * dz));
    ph = std::max(-1.2f, std::min(1.2f, ph));
    float a = -ph;   // giro sobre el X propio: +Z (el frente) sube o baja hacia la cabeza
    float cy = cosf(th / 2), sy = sinf(th / 2), cx = cosf(a / 2), sx = sinf(a / 2);
    return {cy * sx, sy * cx, -sy * sx, cy * cx};
}

// VRmin OS: el monitor virtual que se cerró recién (al cambiarlo a ancho o ultra ancho se vuelve a abrir): dónde estaba
static XrPosef g_monLastPose{};
static float g_monLastWm = 0;
static double g_monLastAt = 0;
static void axesOf(const UiPanel *p, float ax[3], float ay[3], float n[3]);

/// VRmin OS: el monitor virtual nunca aparece delante de la pantalla de la Mac: al lado (a la derecha la primera vez).
/// Si se vuelve a abrir más ancho o más angosto, el borde que da a la pantalla de la Mac queda donde estaba y crece
/// hacia afuera (así no tapa la principal). Devuelve si lo acomodó.
static bool placeMonitor(App &app, UiPanel *p) {
    UiPanel *tv = nullptr;
    for (UiPanel *q : g_ui) if (q->tv && q->placed && !q->dead) tv = q;
    if (g_monLastWm > 0 && nowMs() - g_monLastAt < 8000) {
        float ax[3]; const float ex[3] = {1, 0, 0};
        rotate(g_monLastPose.orientation, ex, ax);
        float side = 1.f;   // (de qué lado de la principal estaba: el borde de ese lado queda quieto)
        if (tv) {
            const float d[3] = {g_monLastPose.position.x - tv->pose.position.x, 0, g_monLastPose.position.z - tv->pose.position.z};
            side = dot3(d, ax) >= 0 ? 1.f : -1.f;
        }
        const float grow = (p->wm - g_monLastWm) / 2 * side;
        p->pose = g_monLastPose;
        p->pose.position.x += ax[0] * grow; p->pose.position.y += ax[1] * grow; p->pose.position.z += ax[2] * grow;
        p->placed = true;
        return true;
    }
    if (!tv) return false;
    // la primera vez: a la derecha de la principal, a la misma distancia de vos y con su centro a la misma altura
    float ax[3], ay[3], n[3]; axesOf(tv, ax, ay, n);
    const float gap = 0.06f, off = tv->wm / 2 + gap + p->wm / 2;
    float pos[3] = {tv->pose.position.x + ax[0] * off, tv->pose.position.y, tv->pose.position.z + ax[2] * off};
    // (girado hacia vos, como las demás ventanas)
    p->pose.position = {pos[0], pos[1], pos[2]};
    float head[3] = {app.headPos[0], pos[1], app.headPos[2]};
    p->pose.orientation = facing(pos, head);
    p->placed = true;
    return true;
}

static float chromeK(const UiPanel *p);
/// ¿Una ventana en esa posición se ve de frente sin darse vuelta? (Los lugares guardados son del espacio del visor, que
/// cambia si te sentás en otro lado: la pantalla de la Mac aparecía atrás, mirando para otra parte)
static bool inView(App &app, const XrPosef &q) {
    const float d[3] = {q.position.x - app.headPos[0], q.position.y - app.headPos[1], q.position.z - app.headPos[2]};
    const float l = sqrtf(dot3(d, d)), flat = hypotf(d[0], d[2]), hf = hypotf(app.headFwd[0], app.headFwd[2]);
    if (l < 0.4f || l > 12.f || flat < 0.2f || hf < 1e-3f) return false;
    const float ez[3] = {0, 0, 1};
    float n[3]; rotate(q.orientation, ez, n);
    return (d[0] * app.headFwd[0] + d[2] * app.headFwd[2]) / (flat * hf) > 0.64f &&   // (a menos de 50° de donde mirás)
           -dot3(d, n) / l > 0.64f;                                                    // (y mirándote)
}
static void placePanel(App &app, UiPanel *p) {
    if(p->tv && roomPins::active.id>=0 && roomPins::layout.height>0 && !fixedScreenEnv()){
        p->pose=roomPins::transform(roomPins::active.origin,roomPins::layout.relative);
        restoreStationSize(p);
        p->placed=true; p->fromLayout=true;
        return;
    }
    if (!p->inGame && p->id == MONITOR_PANEL && placeMonitor(app, p)) { p->fromLayout = false; return; }
    {   // VRmin OS: si ya lo habías acomodado en esta habitación, vuelve ahí
        XrPosef saved;
        // (las apps de VRmin OS no: como en visionOS, una app que abrís aparece delante tuyo, donde estaba el Inicio)
        const bool osApp = p->id >= WIDGET_BASE_ID + 0x90 && p->id <= WIDGET_BASE_ID + 0x9F;
        p->fromLayout = false;
        // (salvo al volver a abrir la app del visor: ahí las que estaban abiertas vuelven donde las dejaste)
        // Los identificadores de ventanas extraídas se reciclan al reiniciar el host.
        const bool torn = (p->id & 0x78000000) == 0x48000000;
        if (!(p->tv && roomPins::active.id>=0) && p->id != MAC_BTN_ID && !torn && (!osApp || p->restore) && !(p->inGame && g_inGameNow) && savedLayout(p, saved) &&
            !(p->tv && !fixedScreenEnv() && !inView(app, saved))) {   // (la de la Mac, si quedaba atrás o de costado: delante tuyo)
            p->pose = saved; p->placed = true; p->fromLayout = true;
            // (si la habías dejado pegada a otras, vuelve a su grupo: las del grupo vuelven cada una a su lugar guardado)
            std::lock_guard<std::mutex> lk(g_layoutLock);
            auto g = g_layoutGlue.find(p->id);
            if (g != g_layoutGlue.end() && !p->glue) {
                p->glue = g->second.glue; p->gx = g->second.gx; p->gy = g->second.gy;
                if (!g_groupR.count(p->glue)) g_groupR[p->glue] = g->second.R;
            }
            return;
        }
    }
    if (p->id == 0x2FFFFFB0) {
        // Cartel de cómo dibujar el portal: delante tuyo, un poco arriba de la vista
        float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
        f[0] /= l; f[2] /= l;
        float pos[3] = {app.headPos[0] + f[0] * 1.1f, app.headPos[1] + 0.22f, app.headPos[2] + f[2] * 1.1f};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    if (p->id >= WIDGET_BASE_ID && p->id < WIDGET_BASE_ID + 0x100) {
        // VRmin OS: el grupo de widgets, un poco más abajo que la vista y más cerca que la pantalla principal; el dock,
        // más abajo y más cerca todavía (inclinado hacia vos); otros paneles, a los costados
        int n = p->id - WIDGET_BASE_ID;
        if (n >= 0x90 && n <= 0x9F) {
            // Las pantallas de VRmin OS (Juegos, Mac, Ajustes): delante tuyo, a la altura de la vista
            float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
            float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
            if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
            float d = n == 0x90 || n == 0x93 || n == 0x96 ? 1.5f : n == 0x91 || n == 0x94 ? 1.4f : n == 0x95 ? 1.1f : 1.25f;   // (las ventanas grandes, un poco más lejos; el reproductor, cerca)
            // recién cerrado el Inicio (se abrió desde ahí): en la misma dirección en que estaba el Inicio
            if (nowMs() - g_homeClosedAt < 1500) { f[0] = g_homeDir[0]; f[2] = g_homeDir[2]; l = 1; }
            float pos[3] = {app.headPos[0] + f[0] / l * d, app.headPos[1] - 0.05f, app.headPos[2] + f[2] / l * d};
            p->pose.position = {pos[0], pos[1], pos[2]};
            p->pose.orientation = facingTilt(pos, app.headPos);
            p->placed = true;
            return;
        }
        if (n == 0x85) {
            // Alinear la pregunta con la ventana visible que la originó. Si quedó
            // detrás del usuario o demasiado cerca, usar la posición frontal común.
            const int owner = g_dialogUnder.load();
            for (UiPanel *q : g_ui) if (owner && q->id == owner && q->placed &&
                    !q->dead && !q->closeAt && q != p && panelShown(q)) {
                const float delta[3] = {q->pose.position.x-app.headPos[0],
                        q->pose.position.y-app.headPos[1], q->pose.position.z-app.headPos[2]};
                const float distance = sqrtf(dot3(delta,delta));
                if (distance < .4f || dot3(delta,app.headFwd) <= 0) break;
                const float depth = std::min(1.65f, distance-.12f);
                if (p->baseW==0) { p->baseW=p->wm; p->baseH=p->hm; }
                p->wm=p->baseW*depth;
                p->hm=p->baseH*depth;
                float pos[3];
                float right[3],up[3],normal[3];
                axesOf(q,right,up,normal);
                // El borde superior queda debajo de la píldora, incluso en ultraancha.
                const float drop=(q->hm*.5f+.075f*chromeK(q))*depth/distance+p->hm*.55f;
                for (int k=0;k<3;k++) pos[k]=app.headPos[k]+delta[k]*(depth/distance)-up[k]*drop;
                p->pose.position={pos[0],pos[1],pos[2]};
                p->pose.orientation=facingTilt(pos,app.headPos);
                p->placed=true;
                return;
            }
        }
        if ((n >= 0x82 && n <= 0x88) || p->id==ARC_ID) {   // (0x88: los consejos de bienvenida)
            // El inicio (delante tuyo, a la altura de la vista), la flechita y el centro de control (adonde mirás, arriba)
            float f[3] = {app.headFwd[0], n == 0x82 ? 0.f : app.headFwd[1], app.headFwd[2]};
            float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            if (l < 1e-3f) { f[0] = 0; f[1] = 0; f[2] = -1; l = 1; }
            float d = n == 0x82 ? 1.3f : n == 0x85 ? 0.8f : n == 0x87 ? 0.85f : 1.0f;   // (el inicio; la flechita y el centro de control, a 1 m; los avisos, más cerca que todo)
            // (las notificaciones, arriba de la vista, como en visionOS)
            float pos[3] = {app.headPos[0] + f[0] / l * d, app.headPos[1] + f[1] / l * d - (n == 0x82 ? 0.05f : 0.f) + (n == 0x86 ? 0.24f : 0.f), app.headPos[2] + f[2] / l * d};
            p->pose.position = {pos[0], pos[1], pos[2]};
            p->pose.orientation = facingTilt(pos, app.headPos);
            p->placed = true;
            return;
        }
        float off = 0, dist = 1.45f, y = app.eyeH - 0.40f;
        if (n > 0) off = (n % 2 ? 1.f : -1.f) * ((n + 1) / 2) * 0.9f;
        float rx = -app.face[2], rz = app.face[0];                      // (a la derecha de adelante)
        float pos[3] = {app.home[0] + app.face[0] * dist + rx * off, y, app.home[1] + app.face[2] * dist + rz * off};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    if (p->id == LOADING_ID) {
        // Pantalla de carga: delante de donde mirás, un poco lejos y a la altura de los ojos
        float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
        f[0] /= l; f[2] /= l;
        float pos[3] = {app.headPos[0] + f[0] * 2.0f, app.headPos[1] - 0.05f, app.headPos[2] + f[2] * 2.0f};
        float tgt[3] = {app.headPos[0], pos[1], app.headPos[2]};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facing(pos, tgt);
        p->placed = true;
        return;
    }
    if (p->id == KEYBOARD_ID || p->id == LOCK_NOTE_ID) {
        // Debajo de la pantalla o ventana desde la que se abrió (el aviso de la pausa, donde aparece el teclado) (un poco hacia vos, inclinado como sobre una mesa)
        for (UiPanel *q : g_ui) if (q->id == g_kbAnchor.load() && q->placed && !q->dead && q != p && !q->hud) {
            const float ey[3] = {0, 1, 0};
            float ay[3]; rotate(q->pose.orientation, ey, ay);
            float pos[3] = {q->pose.position.x - ay[0] * (q->hm / 2 + 0.09f + p->hm / 2), q->pose.position.y - ay[1] * (q->hm / 2 + 0.09f + p->hm / 2),
                            q->pose.position.z - ay[2] * (q->hm / 2 + 0.09f + p->hm / 2)};
            float th[3] = {app.headPos[0] - pos[0], 0, app.headPos[2] - pos[2]};
            float tl = sqrtf(th[0] * th[0] + th[2] * th[2]);
            // cerca tuyo, al alcance de la mano (a unos 60 cm como mucho), en la dirección de la pantalla
            const float reach = 0.6f;
            if (tl > reach) { pos[0] = app.headPos[0] - th[0] / tl * reach; pos[2] = app.headPos[2] - th[2] / tl * reach; }
            pos[1] = std::min(app.headPos[1] - 0.35f, std::max(pos[1], app.headPos[1] - 0.65f));   // a la altura de las manos
            p->pose.position = {pos[0], pos[1], pos[2]};
            p->pose.orientation = facingTilt(pos, app.headPos);
            p->placed = true;
            return;
        }
        // Sin pantalla de referencia: abajo y adelante tuyo, inclinado hacia vos
        float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
        f[0] /= l; f[2] /= l;
        float pos[3] = {app.headPos[0] + f[0] * 0.55f, app.headPos[1] - 0.40f, app.headPos[2] + f[2] * 0.55f};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    if (p->inGame && g_inGameNow && p->id!=WRIST_MENU_ID) {
        // Durante un juego: delante de donde mirás (el menú más cerca, las ventanas un poco más lejos)
        float d = p->id == GAME_MENU_ID ? 0.95f : 1.6f;
        float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
        f[0] /= l; f[2] /= l;
        float pos[3] = {app.headPos[0] + f[0] * d, app.headPos[1] - (p->id == GAME_MENU_ID ? 0.12f : 0.05f), app.headPos[2] + f[2] * d};
        float tgt[3] = {app.headPos[0], pos[1], app.headPos[2]};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facing(pos, tgt);
        p->placed = true;
        return;
    }
    if (p->id == MAC_BTN_ID) {   // VRmin OS: arriba de la pantalla de tu notebook, mirándote (como en visionOS)
        const float pos[3] = {g_macBtnPos[0], g_macBtnPos[1] + 0.02f + p->hm / 2, g_macBtnPos[2]};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    if (p->id == WRIST_MENU_ID && !p->inGame && g_menuAtDock) {
        // Menú abierto desde el dock: delante tuyo, a la altura de la vista, arriba del grupo de widgets
        float pos[3] = {app.home[0] + app.face[0] * 1.25f, app.eyeH - 0.04f, app.home[1] + app.face[2] * 1.25f};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    if (p->id == WRIST_MENU_ID) {
        // Menú del reloj: flotando encima de donde estaba el reloj, un poco hacia vos, mirándote
        float pos[3] = {g_watchWorld[0], g_watchWorld[1] + 0.06f + p->hm / 2, g_watchWorld[2]};
        float toHead[3] = {app.headPos[0] - pos[0], 0, app.headPos[2] - pos[2]};
        float l = sqrtf(toHead[0] * toHead[0] + toHead[2] * toHead[2]);
        if (l > 1e-3f) { pos[0] += toHead[0] / l * 0.04f; pos[2] += toHead[2] / l * 0.04f; }
        float tgt[3] = {app.headPos[0], pos[1], app.headPos[2]};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facing(pos, tgt);
        p->placed = true;
        return;
    }
    // TV al frente; las ventanas en arco a los costados (derecha, izquierda, más a la derecha…)
    static const float angles[] = {40, -40, 75, -75, 20, -20, 55, -55};
    // La TV va sobre el mueble (que mide 48 cm), a la altura de los ojos si se puede
    // Living: sobre su pie, encima del mueble. Espacio: flotando delante tuyo, a la altura de los ojos
    bool floating = g_env == 1 || g_env == 3 || g_env >= 4;
    if (p->tv) {
        // Tamaño de la TV según el lugar: pantalla de cine enorme, o TV de living
        float W = g_env == 2 ? 11.7f : 2.2f;
        p->hm = p->hm / p->wm * W; p->wm = W;
    }
    if (floating && !(p->inGame && g_inGameNow)) {
        // VRmin OS: la pantalla de la Mac y las ventanas de la Mac aparecen delante de donde mirás, como las apps
        if (p->tv && p->openAt == 0 && !p->freeform) { p->hm = p->hm / p->wm * 1.25f; p->wm = 1.25f; }   // (si ya la agrandaste o tiene su forma, se queda así)
        float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
        float d = p->tv ? 1.8f : 1.6f;
        float pos[3] = {app.headPos[0] + f[0] / l * d, app.headPos[1] - 0.05f, app.headPos[2] + f[2] / l * d};
        p->pose.position = {pos[0], pos[1], pos[2]};
        p->pose.orientation = facingTilt(pos, app.headPos);
        p->placed = true;
        return;
    }
    float ang = 0, dist = floating ? 2.6f : 2.85f, y = floating ? app.eyeH : 0.59f + p->hm / 2;
    if (p->tv && g_env == 2) { dist = 8.6f; y = 3.3f; }
    if (!floating) y += app.worldY;
    if (!p->tv) { ang = angles[app.placedWindows % 8] * (float)M_PI / 180.f; dist = 2.0f; y = app.eyeH - 0.05f; app.placedWindows++; }
    float c = cosf(ang), sn = sinf(ang);
    // rotar el "adelante" alrededor del eje vertical (ángulo positivo = hacia la derecha)
    float dx = app.face[0] * c - app.face[2] * sn, dz = app.face[0] * sn + app.face[2] * c;
    float pos[3] = {app.home[0] + dx * dist, y, app.home[1] + dz * dist};
    float tgt[3] = {app.home[0], y, app.home[1]};
    p->pose.position = {pos[0], pos[1], pos[2]};
    p->pose.orientation = facing(pos, tgt);
    p->placed = true;
}

// ---------------------------------------------------------------- VRmin OS: las ventanas no se tapan
static float dotXOf(const UiPanel *p);   // (el puntito de cerrar, a la izquierda de la barrita; el de los efectos, a la derecha)
static float barYOf(const UiPanel *p);
static float chromeK(const UiPanel *p);
/// Lo que cuenta como ventana para acomodar: apps, la pantalla de la Mac, las ventanas de la Mac y el grupo de widgets
static bool windowLike(const UiPanel *p) {
    if (p->parent || p->hud || p->dead || p->closeAt > 0) return false;
    if (p->tv) return true;
    if (p->id >= WIDGET_BASE_ID && p->id < WIDGET_BASE_ID + 0x100) { int n = p->id - WIDGET_BASE_ID; return n == 0 || (n >= 0x90 && n <= 0x9F); }
    return p->closable && p->id != KEYBOARD_ID && p->id != LOADING_ID && p->id != WRIST_MENU_ID && p->id != GAME_MENU_ID;
}
/// Una ventana nueva que caería encima de otra se corre (girando a tu alrededor, a la misma distancia) al lugar libre
/// más cercano a donde mirás: primero a la derecha, después a la izquierda, y así.
static void bringToFront(App &app, UiPanel *p);
static void avoidOverlap(App &app, UiPanel *p) {
    float hx = app.headPos[0], hz = app.headPos[2];
    float dx = p->pose.position.x - hx, dz = p->pose.position.z - hz, dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.3f) return;
    const float yaw0 = atan2f(dx, dz), half = atan2f(p->wm / 2, dist), gap = 0.035f;
    struct Occ { float yaw, half; };
    std::vector<Occ> occ;
    for (UiPanel *q : g_ui) {
        if (q == p || !q->placed || !windowLike(q) || !panelShown(q)) continue;
        if (fabsf(q->pose.position.y - p->pose.position.y) >= (q->hm + p->hm) / 2) continue;   // (una arriba de la otra: no se tapan)
        float qx = q->pose.position.x - hx, qz = q->pose.position.z - hz, qd = sqrtf(qx * qx + qz * qz);
        if (qd < 0.3f) continue;
        occ.push_back({atan2f(qx, qz), atan2f(q->wm / 2, qd)});
    }
    auto freeAt = [&](float yaw) {
        for (const Occ &o : occ) {
            float d = fabsf(remainderf(yaw - o.yaw, 2 * (float)M_PI));
            if (d < half + o.half + gap) return false;
        }
        return true;
    };
    float yaw = yaw0;
    bool found = freeAt(yaw0);
    for (int i = 1; i <= 28 && !found; i++) {
        for (int sd = 1; sd >= -1 && !found; sd -= 2) {
            float y = yaw0 - sd * i * 0.05f;   // (primero a la derecha)
            if (freeAt(y)) { yaw = y; found = true; }
        }
    }
    if (!found || yaw == yaw0) return;
    float pos[3] = {hx + sinf(yaw) * dist, p->pose.position.y, hz + cosf(yaw) * dist};
    p->pose.position = {pos[0], pos[1], pos[2]};
    p->pose.orientation = facingTilt(pos, app.headPos);
    sendLog("VRmin OS: ventana %08x corrida %.0f° para no tapar otra", p->id, (yaw - yaw0) * 180.f / (float)M_PI);
}

static void destroyPanelGL(App &app, UiPanel *p) {
    if (p->mirrorTex) glDeleteTextures(1,&p->mirrorTex);
    if (p->mirrorFbo) glDeleteFramebuffers(1,&p->mirrorFbo);
    for (auto &h : p->held) { app.destroyImage(app.display, h.egl); AImage_delete(h.img); }
    p->held.clear();
    if (!p->fbos.empty()) glDeleteFramebuffers((GLsizei)p->fbos.size(), p->fbos.data());
    if (p->sc != XR_NULL_HANDLE) xrDestroySwapchain(p->sc);
    for (int e = 0; e < 2; e++) {
        if (!p->fbos3[e].empty()) glDeleteFramebuffers((GLsizei)p->fbos3[e].size(), p->fbos3[e].data());
        if (p->sc3[e] != XR_NULL_HANDLE) xrDestroySwapchain(p->sc3[e]);
    }
    if (p->depthTex) { glDeleteTextures(1, &p->depthTex); p->depthTex = 0; }
    if (p->late) { AImage_delete(p->late); p->late = nullptr; }
    if (p->reader) AImageReader_delete(p->reader);
}

/// Copia lo último que dibujó la interfaz Java de cada panel a su swapchain
/// Ajustes de imagen para el próximo dibujo con el programa de video (on=false: sin filtro)
static void setFilter(App &app, bool on, const float rect[4], float tw, float th) {
    float v[5];
    { std::lock_guard<std::mutex> lk(g_imgLock); for (int k = 0; k < 5; k++) v[k] = g_img[k]; }
    bool neutral = fabsf(v[0] - 1) < 1e-3f && fabsf(v[1] - 1) < 1e-3f && fabsf(v[2] - 1) < 1e-3f && v[3] < 1e-3f && fabsf(v[4]) < 1e-3f;
    glUniform1f(app.uFilt, on && !neutral ? 1.f : 0.f);
    glUniform4f(app.uRect, rect[0], rect[1], rect[2], rect[3]);
    glUniform4f(app.uAdj, v[0], v[1], v[2], v[3]);
    glUniform1f(app.uWarm, v[4]);
    glUniform2f(app.uTexel, tw, th);
}

static float cornerM(const UiPanel *p);
static bool panelInGame(const UiPanel *p);
// Quest 3 has no gaze sensor. Remember the last window under the head ray
// as the user looks above it. No pointer survives a frame.
static bool controlAnchor(App &app) {
    static int focus=-1;
    static double focusedAt=0;
    const double now=nowMs();
    UiPanel *button=nullptr, *target=nullptr, *hit=nullptr;
    float nearest=1e5f;
    auto eligible=[](UiPanel *w) {
        return w->placed && w->ready && !w->dead && !w->parent && !w->hud && !w->closeAt &&
               (windowLike(w) || w->id==WIDGET_BASE_ID+0x82) &&
               (!w->tv || g_deskVisible) && !hiddenByLoading(w);
    };
    for(auto *w:g_ui) {
        if(w->id==WIDGET_BASE_ID+0x83 && w->placed && !w->dead && !w->closeAt) button=w;
        if(!eligible(w)) continue;
        if(w->id==focus) target=w;
        float t,u,v;
        if(hitUi(w,app.headPos,app.headFwd,t,u,v)==1 && t>0 && t<nearest) {
            nearest=t; hit=w;
        }
    }
    if(hit) { target=hit; focus=hit->id; focusedAt=now; }
    if(!button) {
        if(now-focusedAt>1600 || !target) focus=-1;
        return false;
    }
    if(!target) return false;
    float x[3],y[3],n[3]; axesOf(target,x,y,n);
    const auto &c=target->pose.position;
    float dx=c.x-app.headPos[0]+y[0]*target->hm*.5f;
    float dy=c.y-app.headPos[1]+y[1]*target->hm*.5f;
    float dz=c.z-app.headPos[2]+y[2]*target->hm*.5f;
    float range=hypotf(dx,dz);
    if(range<.05f) return false;
    dx/=range; dz/=range;
    // Place at one metre for constant apparent size, with 12 degrees of clear space.
    const float margin=.20944f+atanf(button->hm*.5f);
    float elevation=atan2f(dy,range)+margin;
    // Project nearby panels into this azimuth. Move above any stacked window
    // intersecting the button, regardless of the order in which it opened.
    for(size_t pass=0;pass<g_ui.size();++pass) {
        float previous=elevation;
        for(auto *w:g_ui) {
            if(w==target || !eligible(w)) continue;
            axesOf(w,x,y,n);
            float lo=10,hi=-10,left=10,right=-10;
            const bool curve=w->curved && w->radius>.3f;
            const int steps=curve?12:2;
            for(int k=0;k<=steps;k++) {
                float arc=w->wm*(float(k)/steps-.5f);
                float ax=curve?w->radius*sinf(arc/w->radius):arc;
                float az=curve?w->radius*(1-cosf(arc/w->radius)):0;
                for(int sign:{-1,1}) {
                    float ay=sign*w->hm*.5f;
                    const auto &b=w->pose.position;
                    float X=b.x-app.headPos[0]+ax*x[0]+ay*y[0]+az*n[0];
                    float Y=b.y-app.headPos[1]+ax*x[1]+ay*y[1]+az*n[1];
                    float Z=b.z-app.headPos[2]+ax*x[2]+ay*y[2]+az*n[2];
                    float depth=X*dx+Z*dz;
                    if(depth<=.01f) continue;
                    float h=atan2f(Y,depth), side=atan2f(X*dz-Z*dx,depth);
                    lo=std::min(lo,h); hi=std::max(hi,h);
                    left=std::min(left,side); right=std::max(right,side);
                }
            }
            float half=atanf(button->wm*.5f/std::max(.1f,cosf(elevation)));
            if(left<=half && right>=-half && elevation>=lo-margin && elevation<hi+margin)
                elevation=hi+margin;
        }
        if(previous==elevation) break;
    }
    elevation=std::min(elevation,1.54f);
    float dir[3]={dx*cosf(elevation),sinf(elevation),dz*cosf(elevation)};
    float pos[3]={app.headPos[0]+dir[0],app.headPos[1]+dir[1],app.headPos[2]+dir[2]};
    button->pose.position={pos[0],pos[1],pos[2]};
    button->pose.orientation=facingTilt(pos,app.headPos);
    return dot3(dir,app.headFwd)>.9848f;
}

// Sólo en la copia del panel que todavía pertenece a la aplicación. Nunca leer
// imágenes de OpenXR liberadas ni volver a renderizar la escena para el agua.
static void mirrorCopy(UiPanel *p, GLuint source) {
    if (!p->mirrorTex) {
        glGenTextures(1,&p->mirrorTex);
        glBindTexture(GL_TEXTURE_2D,p->mirrorTex);
        glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,64,40);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D,0);
        glGenFramebuffers(1,&p->mirrorFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,p->mirrorFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,p->mirrorTex,0);
    } else glBindFramebuffer(GL_DRAW_FRAMEBUFFER,p->mirrorFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,source);
    const int w=p->freeform?p->cw:p->w, h=p->freeform?p->ch:p->h;
    const int x=(p->w-w)/2,y=(p->h-h)/2;
    glBlitFramebuffer(x,y,x+w,y+h,0,0,64,40,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    p->mirrorDirty=false;
    p->mirrorTime=nowMs();
}

static bool update3D(App &app, UiPanel *p);
static int stereoMode(const UiPanel *p) {
    if(p->parent || p->hud) return 0;
    return p->tv ? (g_deskVisible ? g_3dMode.load() : 0) : p->mode3d;
}
static void previewBars(UiPanel *p,const uint8_t *px,int w,int h,const float rect[4],int mode);
static void deskEffects(App &app,UiPanel *p) {
    int mode=g_3dMode.load();
    const bool packed=app.directLayout==2;
    // The actual frame layout wins while the Host is applying a setting.
    p->directMode=packed?1:(mode>=2?mode:0);
    p->fillOn=p->directMode>=2;
    if(p->directMode!=p->lastMode) {
        p->crop[0]=p->crop[1]=0; p->crop[2]=p->crop[3]=1;
        p->cropAt=0; p->lastMode=p->directMode;
    }
    const float lakeX=p->pose.position.x-app.anc[0], lakeZ=p->pose.position.z-app.anc[2];
    const bool lakePreview=mirrors(g_env) && g_lakeEcho && g_homeK<.01f && p->placed &&
        !p->closeAt && lakeX*lakeX+lakeZ*lakeZ>.49f;
    const bool effects=!g_saver && dialShown()>.01f &&
        (lakePreview || (g_env<3 && g_leds) ||
         (sunny(g_env) && g_screenGlow && !g_restActive));
    const double now=nowMs();
    static double at=-5000;
    static std::string last;
    if(now-at>=45.) {
        float v[5]; {std::lock_guard<std::mutex> l(g_imgLock); std::copy_n(g_img,5,v);}
        char msg[256];
        snprintf(msg,sizeof msg,"{\"type\":\"deskfx\",\"xr\":[%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%d,%d]}",
                 v[0],v[1],v[2],v[3],v[4],mode==1?g_3dStrength.load():0.f,
                 effects?(lakePreview?2:1):0,mode);
        if(last!=msg || now-at>=2500 || at<app.deskStart) {
            if(sendPacket(msg)) { at=now; last=msg; }
        }
    }
    std::vector<uint8_t> pixels;
    { std::lock_guard<std::mutex> lock(previewLock); pixels.swap(deskPreview); }
    if(!pixels.empty()) {
        if(p->fillOn && now-p->cropAt>=750) {
            const float full[]={0,0,1,1};
            previewBars(p,pixels.data(),previewW,previewH,full,mode);
            p->cropAt=now;
        }
        if(effects) {
            if(!p->mirrorTex) {
                glGenTextures(1,&p->mirrorTex);
                glBindTexture(GL_TEXTURE_2D,p->mirrorTex);
                glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,previewW,previewH);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            } else glBindTexture(GL_TEXTURE_2D,p->mirrorTex);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,previewW,previewH,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            glBindTexture(GL_TEXTURE_2D,0);
            // The lake can move faster than the ambient lighting.
            if((g_screenGlow || g_env<3) && (app.glowSample<0 || now-app.glowSample>=180.)) {
                processLed(app,pixels.data(),previewW,previewH);
                app.glowSample=now;
            }
            p->mirrorTime=now;
        }
    }
    if(p->fillOn) {
        const float *c=p->crop;
        p->fillSize[0]=p->wm*(c[2]-c[0])*p->zoom;
        p->fillSize[1]=p->hm*(c[3]-c[1])*p->zoom;
        p->fillOff[0]=.5f*(c[0]+c[2]-1)*p->wm;
        p->fillOff[1]=.5f*(1-c[1]-c[3])*p->hm;
    }
}
static XrQuaternionf qnlerp(const XrQuaternionf &,XrQuaternionf,float);
#include "cinema_layout.h"
static void updateUiPanels(App &app) {
    int echoes=0;
    for(auto &e:app.aurora.echo) e={};
    std::lock_guard<std::mutex> lk(g_uiLock);
    updateTheater(app);
    if(g_inGameNow || g_quietMotion || fixedScreenEnv()) displayStretch={};
    if(displayStretch.active()) for(auto *p:g_ui) if(p->tv && !p->closeAt && !p->dead && p->hm>.01f) {
        displayStretch.tick(nowMs(),p->wm/p->hm,p->curveAmt,app.deskSurface && app.directLayout && !app.previousDesk);
        break;
    }
    // El último panel puede desaparecer a los 260 ms, antes del fin del fundido (300 ms).
    // El reloj de Inicio tiene que seguir avanzando aunque la lista quede vacía.
    {
        static double hkAt = 0;
        const double tn = nowMs();
        const float dt = hkAt > 0 ? (float)std::min(0.1, (tn - hkAt) / 1000.0) : 0.f;
        hkAt = tn;
        bool home = false;
        for (UiPanel *q : g_ui) if (q->id == WIDGET_BASE_ID + 0x82 && !q->dead && q->closeAt == 0) home = true;
        g_homeK = home ? std::min(1.f, g_homeK + dt / 0.25f) : std::max(0.f, g_homeK - dt / 0.3f);
    }
    for (size_t i = 0; i < g_ui.size();) {
        UiPanel *p = g_ui[i];
        if (p->closeAt > 0 && nowMs() - p->closeAt > 260) p->dead = true;   // (el fundido de cerrar dura 250 ms)
        if (p->dead) {
            if (p->id == MONITOR_PANEL && p->placed) { g_monLastPose = p->pose; g_monLastWm = p->wm; g_monLastAt = nowMs(); }
            glFinish(); destroyPanelGL(app, p); delete p; g_ui.erase(g_ui.begin() + i); continue;
        }
        i++;
        if (g_inGameNow && !panelInGame(p)) {
            // Static hidden surfaces do not need to poll the Android queue at headset rate.
            if(app.environmentMs-p->sleepDrainMs<250.) continue;
            p->sleepDrainMs=app.environmentMs;
            // Drain virtual displays without importing buffers or arranging hidden panels.
            AImage *unused=nullptr;
            if(AImageReader_acquireLatestImage(p->reader,&unused)==AMEDIA_OK && unused) AImage_delete(unused);
            continue;
        }
        if (p->openAt == 0 && p->ready && p->placed) p->openAt = nowMs();
        if (p->placed && !g_undoRestore.empty()) {   // VRmin OS: una ventana que volvió con «deshacer»: a donde estaba
            auto it = g_undoRestore.find(p->id);
            if (it != g_undoRestore.end()) {
                p->pose = it->second.pose; p->wm = it->second.wm; p->hm = it->second.hm; p->curveAmt = it->second.curve;
                p->glue=it->second.glue; p->gx=it->second.gx; p->gy=it->second.gy;
                p->follow=it->second.follow;
                if((p->freeform || p->freeResize) && p->cw>0) p->mpp=p->wm/p->cw;
                saveLayout(p); g_undoRestore.erase(it);
            }
        }
        if (p->id == WIDGET_BASE_ID + 0x86 && !p->noticeExpanded && p->placed && p->closeAt == 0) {
            // VRmin OS, como en visionOS: el aviso entra por arriba de tu vista y baja a su lugar (0,45 s); mientras está, te
            // sigue suave —queda arriba de lo que mirás—, así no se pierde si girás la cabeza
            float f[3] = {app.headFwd[0], app.headFwd[1], app.headFwd[2]};
            float l = sqrtf(dot3(f, f));
            if (l > 1e-3f) {
                const float x = p->openAt > 0 ? (float)std::min(1.0, (nowMs() - p->openAt) / 450.0) : 0.f;
                const float e = 1.f - (1.f - x) * (1.f - x) * (1.f - x);
                const float tgt[3] = {app.headPos[0] + f[0] / l, app.headPos[1] + f[1] / l + 0.24f + 0.12f * (1.f - e), app.headPos[2] + f[2] / l};
                float *pp = &p->pose.position.x;
                const float k = x < 1.f ? 1.f : 0.06f;   // (al entrar, pegado a la animación; después, despacito detrás de tu cabeza)
                for (int q = 0; q < 3; q++) pp[q] += (tgt[q] - pp[q]) * k;
                p->pose.orientation = facingTilt(pp, app.headPos);
            }
        }
        if (p->id == WIDGET_BASE_ID) {
            const auto &wall=roomPins::slots[roomPins::WALL];
            p->pinned=roomPins::wallOn.load() && wall.valid;
            if(p->pinned){ p->pose=wall.pose; p->placed=true; }
        }
        if (p->id == MAC_BTN_ID && p->placed) {   // VRmin OS: el botón de conectar sigue a tu Mac (suave), de frente a vos
            const float tgt[3] = {g_macBtnPos[0], g_macBtnPos[1] + 0.02f + p->hm / 2, g_macBtnPos[2]};
            float *pp = &p->pose.position.x;
            for (int k = 0; k < 3; k++) pp[k] += (tgt[k] - pp[k]) * 0.2f;
            p->pose.orientation = facingTilt(pp, app.headPos);
        }
        if(g_inGameNow && g_wristSide>=0 && p->inGame && (p->id==WRIST_MENU_ID || p->id==g_wristWindow)) {
            const bool window=p->id!=WRIST_MENU_ID;
            if(window && p->wm>0 && p->hm>0) {
                float scale=std::min(.29f/p->wm,.17f/p->hm);
                p->wm*=scale; p->hm*=scale;
            }
            float at[3]={g_gameWristPos[0],g_gameWristPos[1]+(window?.105f:.012f)+p->hm*.5f,g_gameWristPos[2]};
            p->pose.position={at[0],at[1],at[2]};
            p->pose.orientation=facingTilt(at,app.headPos);
            p->placed=true;
        }
        if (p->id == WRIST_MENU_ID && !p->inGame && p->placed && g_wristFollow && g_watchNowOk) {
            // Menú del reloj: encima del reloj, un poco hacia vos, mirándote; sigue al reloj (suave, sin temblar)
            float tgt[3] = {g_watchNow[0], g_watchNow[1] + 0.06f + p->hm / 2, g_watchNow[2]};
            float toHead[3] = {app.headPos[0] - tgt[0], 0, app.headPos[2] - tgt[2]};
            float l = sqrtf(toHead[0] * toHead[0] + toHead[2] * toHead[2]);
            if (l > 1e-3f) { tgt[0] += toHead[0] / l * 0.04f; tgt[2] += toHead[2] / l * 0.04f; }
            float *pp = &p->pose.position.x;
            for (int k = 0; k < 3; k++) pp[k] += (tgt[k] - pp[k]) * 0.25f;
            float hp[3] = {app.headPos[0], pp[1], app.headPos[2]};
            p->pose.orientation = facing(pp, hp);
        }
        // Curva: a más cantidad, menor radio (el ángulo que abarca la ventana crece hasta ~120°)
        if (p->curveAmt > 0.01f && !p->parent && !p->hud) { p->curved = true; p->radius = std::max(0.4f, p->wm / (p->curveAmt * 2.1f)); }
        else { p->curved = false; p->radius = 0; }
        if (p->parent) {
            // Barra de botones: arriba a la izquierda de su ventana, por fuera (siguiendo la curva si está curvada)
            // (mientras la estás tocando, por ejemplo deslizando el tamaño de su pantalla, la barra queda quieta:
            //  si siguiera al borde de la pantalla que crece, se correría debajo del dedo y el tamaño saltaría)
            const bool held = p->placed && (app.hp[0].down == p->id || app.hp[1].down == p->id);
            for (UiPanel *q : g_ui) if (q->id == p->parent && !q->dead && !q->closeAt && q->placed && !held) {
                if (p->baseW == 0) { p->baseW = p->wm; p->baseH = p->hm; }
                // Crece con la distancia (para que se pueda usar de lejos), pero solo se recalcula cuando se mueve su ventana:
                // así no se mueve ni cambia de tamaño cuando movés la cabeza
                {
                    float mx = q->pose.position.x - p->growAt[0], my = q->pose.position.y - p->growAt[1], mz = q->pose.position.z - p->growAt[2];
                    if (p->growK <= 0 || mx * mx + my * my + mz * mz > 0.05f * 0.05f) {
                        float qdx = q->pose.position.x - app.headPos[0], qdz = q->pose.position.z - app.headPos[2];
                        p->growK = std::max(1.0f, sqrtf(qdx*qdx+qdz*qdz) / (p->dock==3 ? 1.38f : 1.85f));
                        p->growAt[0] = q->pose.position.x; p->growAt[1] = q->pose.position.y; p->growAt[2] = q->pose.position.z;
                    }
                }
                const float grow = p->growK;
                p->wm = p->baseW * grow; p->hm = p->baseH * grow;
                const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
                float ax[3], ay[3], an[3];
                rotate(q->pose.orientation, ex, ax); rotate(q->pose.orientation, ey, ay); rotate(q->pose.orientation, ez, an);
                float ox = -q->wm / 2 + p->wm / 2, oy = q->hm / 2 + p->hm / 2 + 0.03f;
                if (p->dock == 3) {   // VRmin OS: un consejo que señala una parte de la ventana (con su flechita arriba)
                    const float below = barYOf(q) - 0.035f * chromeK(q) - p->hm / 2;
                    if (p->dockAt == 3) { ox = q->wm / 2 - p->wm / 2 + 0.02f; oy = -q->hm / 2 - 0.035f - p->hm / 2; }
                    else { ox = p->dockAt == 1 ? -dotXOf(q) : p->dockAt == 2 ? dotXOf(q) : 0.f; oy = below; }
                } else if (p->dock == 2) {   // VRmin OS: el menú de los efectos: debajo de su puntito (a la derecha de la barrita)
                    // Centrado en el disparador, sin desbordar las ventanas estrechas.
                    ox = std::min(dotXOf(q),std::max(0.f,(q->wm-p->wm)*.5f));
                    oy = barYOf(q) - 0.025f - p->hm / 2;
                } else if (p->dock == 1) {   // abajo a la derecha (si no entra al lado de la barrita para mover, va más abajo)
                    ox = q->wm / 2 - p->wm / 2;
                    const bool clash = q->wm / 2 - p->wm < 0.2f;
                    oy = -(q->hm / 2 + p->hm / 2 + (clash ? 0.09f : 0.02f));
                }
                if (q->curved && q->radius > 0.3f) {
                    float R = q->radius, th = ox / R;
                    float cx = q->pose.position.x + an[0] * R, cz = q->pose.position.z + an[2] * R, cy = q->pose.position.y + an[1] * R;
                    p->pose.position = {cx + ax[0] * R * sinf(th) - an[0] * R * cosf(th) + ay[0] * oy,
                                        cy + ax[1] * R * sinf(th) - an[1] * R * cosf(th) + ay[1] * oy,
                                        cz + ax[2] * R * sinf(th) - an[2] * R * cosf(th) + ay[2] * oy};
                    XrQuaternionf yq{0, sinf(-th / 2), 0, cosf(-th / 2)};
                    const XrQuaternionf &a = q->pose.orientation;
                    p->pose.orientation = {a.w * yq.x + a.x * yq.w + a.y * yq.z - a.z * yq.y, a.w * yq.y - a.x * yq.z + a.y * yq.w + a.z * yq.x,
                                           a.w * yq.z + a.x * yq.y - a.y * yq.x + a.z * yq.w, a.w * yq.w - a.x * yq.x - a.y * yq.y - a.z * yq.z};
                } else {
                    p->pose.orientation = q->pose.orientation;
                    p->pose.position = {q->pose.position.x + ax[0] * ox + ay[0] * oy, q->pose.position.y + ax[1] * ox + ay[1] * oy,
                                        q->pose.position.z + ax[2] * ox + ay[2] * oy};
                }
                // Bring child controls forward along their own normal. Rendering and hit testing use this pose.
                float normal[3]; rotate(p->pose.orientation,ez,normal);
                const float lift=p->dock==3?.15f:p->dock==2?.105f:.012f;
                p->pose.position.x+=normal[0]*lift;
                p->pose.position.y+=normal[1]*lift;
                p->pose.position.z+=normal[2]*lift;
                p->placed = true;
            }
        } else if (!p->placed && app.anchor && (nowMs() - app.anchorAt > 1500 || !(p->id >= WIDGET_BASE_ID && p->id < WIDGET_BASE_ID + 0x100))) {
            // (las de VRmin OS esperan 1,5 s al entrar: antes la altura de tu cabeza todavía no es la real y quedaban bajas)
            placePanel(app, p);
            if (p->placed && !p->fromLayout && windowLike(p) && !(p->id == WIDGET_BASE_ID)) avoidOverlap(app, p);
            if (p->placed) bringToFront(app, p);
            if (p->placed && p->id >= WIDGET_BASE_ID + 0x90 && p->id <= WIDGET_BASE_ID + 0x9F) saveLayout(p);   // (las apps: para la próxima vez)
        }
        if(p->tv && p->closeAt && p->direct) { p->ready=false; continue; }
        // (al cambiar de ancho la ventana se arma de nuevo: hasta que llega la imagen nueva queda el vidrio solo)
        if(p->tv && !p->closeAt && p->placed && g_nativeDesk && displayStretch.active() && !app.previousDesk && !app.directLayout) {
            p->direct=p->ready=true;
            p->stereoReady=p->fillOn=false;
            p->directMode=0;
            continue;
        }
        if(p->tv && !p->closeAt && g_nativeDesk && (g_deskVisible || displayStretch.active()) && app.previousDesk) {
            p->direct=p->ready=true;
            p->stereoReady=p->fillOn=false;
            p->directMode=0;
            continue;
        }
        if(p->direct && (!g_deskVisible || !app.directLayout || !g_nativeDesk)) {
            p->fillOn=false; p->directMode=0; p->lastMode=-1;
            // (su otra imagen todavía no se dibujó: mostrarla así hacía que el visor rechazara el cuadro entero, error -23)
            p->ready=false;
            if(p->mirrorTex) { glDeleteTextures(1,&p->mirrorTex); p->mirrorTex=0; }
        }
        p->direct=p->tv && g_nativeDesk && g_deskVisible && app.deskSurface && app.directLayout;
        if(p->tv && g_nativeDesk && g_deskVisible && !p->direct) {
            p->ready=false;
            AImage *unused=nullptr;
            if(AImageReader_acquireLatestImage(p->reader,&unused)==AMEDIA_OK && unused) AImage_delete(unused);
            continue;
        }
        if(p->direct) {
            if(!p->ready && p->placed && p->openAt>0) p->openAt=nowMs();
            p->ready=true; p->stereoReady=false;
            deskEffects(app,p);
            AImage *unused=nullptr;
            if(AImageReader_acquireLatestImage(p->reader,&unused)==AMEDIA_OK && unused) AImage_delete(unused);
        } else if (p->sc == XR_NULL_HANDLE) {
            Swapchain tmp;
            if (!createSwapchain(app, tmp, p->w, p->h, mipLevels(p->w, p->h))) continue;
            p->sc = tmp.handle; p->images = tmp.images; p->fbos = tmp.fbos; p->mips = tmp.mips;
        }
        // Si cambiaron los ajustes de imagen, se vuelve a copiar la última imagen aunque no haya una nueva
        const auto &center=p->pose.position;
        const float dxLake=center.x-app.anc[0], dzLake=center.z-app.anc[2];
        const float range2=dxLake*dxLake+dzLake*dzLake;
        const bool distant=!g_inGameNow && mirrors(g_env) &&
            !g_saver.load() && g_lakeEcho.load() && dialShown()>.01f &&
            echoes<2 && p->placed && !p->softImage &&
            !p->hud && range2>.49f && p->closeAt==0 && (!p->tv || g_deskVisible) &&
            panelShown(p) && !hiddenByLoading(p) && (p->tv || windowLike(p) || p->dock>=2 || p->id==WIDGET_BASE_ID+0x84 || p->id==WIDGET_BASE_ID+0x85);
        bool seen=false;
        if (distant) {
            auto &e=app.aurora.echo[echoes];
            e.tex=p->mirrorTex;
            e.pos[0]=-app.fwd[2]*dxLake+app.fwd[0]*dzLake;
            e.pos[1]=center.y+(app.stageSpace?0.f:1.6f);
            e.pos[2]=app.fwd[0]*dxLake+app.fwd[2]*dzLake;
            e.pos[3]=std::clamp((sqrtf(range2)-.7f)*1.6f,0.f,1.f)*
                (1.f-.9f*p->focusShade)*(1.f-g_homeK);
            e.size[0]=p->wm; e.size[1]=p->hm;
            float ax[3],ay[3],az[3]; axesOf(p,ax,ay,az);
            auto lakeAxis=[&](float *out,const float *axis){
                out[0]=-app.fwd[2]*axis[0]+app.fwd[0]*axis[2];
                out[1]=axis[1];
                out[2]=app.fwd[0]*axis[0]+app.fwd[2]*axis[2];
            };
            lakeAxis(e.right,ax); lakeAxis(e.up,ay);
            // Un espejo de verdad: si el bote tapa esa parte del agua, no se ve (y no se gasta en copiar la ventana)
            const float hx=app.headPos[0]-app.anc[0], hz=app.headPos[2]-app.anc[2];
            seen=g_env!=AURORA_ENV || lakeEchoSeen(-app.fwd[2]*hx+app.fwd[0]*hz,app.headPos[1]+(app.stageSpace?0.f:1.6f),app.fwd[0]*hx+app.fwd[2]*hz,
                e.pos,e.right,e.up,p->wm,p->hm);
            if(seen) echoes++; else e.tex=0;
        }
        const bool capture=seen && nowMs()-p->mirrorTime >= 55;
        if(p->direct) continue;
        bool filtered = !p->parent && !p->hud && !p->tv;
        bool redo = filtered && p->imgVer != g_imgVer.load() && !p->held.empty();
        // No XR texture can be sampled after release. Rebuild a static panel only
        // when mode, strength or depth changes, using the retained Android buffer.
        const int stereo=p->tv?0:stereoMode(p);
        const bool soften=p->theater.active && !p->tv && !stereo && p->theater.blend>.45f;
        if(soften!=p->softImage && !p->held.empty()) redo=true;
        bool visible3D=stereo>0 && p->placed && !hiddenByLoading(p) && panelShown(p);
        if(!visible3D) p->stereoReady=false;
        if(visible3D && stereo==1) {
            std::lock_guard<std::mutex> dl(g_depthLock);
            auto it=g_depth.find(p->tv?0u:uint32_t(p->id));
            if(it==g_depth.end() || nowMs()-it->second.at>2000) {
                p->stereoReady=false; visible3D=false;
            } else if(it->second.at!=p->depthSeenAt) p->fresh=true;
        }
        if(visible3D && !p->held.empty() && (!p->stereoReady || p->fresh ||
            stereo!=p->lastMode || p->lastStr!=(p->tv?g_3dStrength.load():p->str3d))) redo=true;
        // Wait for the next real redraw when a stream is moving. Only request
        // a final still reflection if no new image has arrived for 350 ms.
        if (!p->tv && capture && p->mirrorDirty && !p->held.empty() &&
            (!p->mirrorTex || app.environmentMs-p->lastPaintMs>350)) redo=true;
        const bool nMon = p->id == MONITOR_PANEL && g_nativeMon && app.monReady;
        if (nMon && app.monNew && !p->held.empty()) redo = true;
        AImage *img = nullptr;
        if (AImageReader_acquireLatestImage(p->reader, &img) != AMEDIA_OK) img = nullptr;
        // Fuera de tu vista (un video en el navegador, a tu espalda) no se copia nada: se guarda la última imagen y listo.
        // (hay que seguir sacándolas: si no, Android se queda esperando y se traban las otras ventanas)
        if (!p->ready || !p->placed || p->hud || p->tv || p->closeAt > 0 || p->id == MONITOR_PANEL || capture || p->sightAt == 0 || inSight(app, p)) p->sightAt = nowMs();
        if (nowMs() - p->sightAt > 300) {
            if (img) { if (p->late) AImage_delete(p->late); p->late = img; }
            while (p->held.size() > 1) {   // (deja lugar en la cola)
                app.destroyImage(app.display, p->held.front().egl);
                AImage_delete(p->held.front().img);
                p->held.pop_front();
            }
            continue;
        }
        if (p->late) { if (img) AImage_delete(p->late); else img = p->late; p->late = nullptr; }
        if (!img) {
            if (!redo) continue;
            g_panelRedraws++; g_panelMpx += p->w * (double)p->h / 1e6; g_panelMpxById[p->id] += p->w * (double)p->h / 1e6;
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.uiTex);
            app.imageTarget(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)p->held.back().egl);
        } else {
            AHardwareBuffer *hb = nullptr;
            if (AImage_getHardwareBuffer(img, &hb) != AMEDIA_OK || !hb) { AImage_delete(img); continue; }
            const EGLint attr[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
            EGLImageKHR egl = app.createImage(app.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, app.getClientBuffer(hb), attr);
            if (egl == EGL_NO_IMAGE_KHR) { AImage_delete(img); continue; }
            g_panelRedraws++; g_panelMpx += p->w * (double)p->h / 1e6; g_panelMpxById[p->id] += p->w * (double)p->h / 1e6;
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.uiTex);
            app.imageTarget(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)egl);
            p->held.push_back({img, egl});
            while (p->held.size() > 2) {
                app.destroyImage(app.display, p->held.front().egl);
                AImage_delete(p->held.front().img);
                p->held.pop_front();
            }
        }
        p->imgVer = g_imgVer.load();
        uint32_t si = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(xrAcquireSwapchainImage(p->sc, &ai, &si))) continue;
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        if(XR_FAILED(xrWaitSwapchainImage(p->sc, &wi))) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, p->fbos[si]);
        // Only draw the lower-left ninth of the surface for peripheral windows.
        // Keep the input and UI coordinate system at the original resolution.
        p->softImage=soften;
        const int div=soften?3:1;
        glViewport(0, 0, p->w/div, p->h/div);
        glUseProgram(app.prog);
        glUniform1f(app.uKeyOn, 0.0f);   // (el recorte de realidad mixta es solo para el juego)
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.uiTex);
        glUniform1i(app.uTex, 0);
        glUniform1f(app.uOff, 0.0f);
        glUniform1f(app.uSx, 1.0f);
        glUniform1f(app.uSy, 1.0f);
        glUniform1f(app.uSrgb, app.srgb ? 1.0f : 0.0f);
        glUniform1f(app.uKeepA, 1.0f);   // las barras de botones tienen partes transparentes
        {
            // The primary screen bypasses this pass, including all filters.
            setFilter(app,filtered,p->vrect,1.f/p->w,1.f/p->h);
            if(p->vset && !nMon && p->cornerPx>0 && p->vrect[2]>p->vrect[0] && p->vrect[3]>p->vrect[1]) {
                glUniform4fv(app.uCRect,1,p->vrect);
                glUniform2f(app.uCorner,p->cornerPx+1.f,0);
            } else glUniform2f(app.uCorner,0,0);
        }
        glBindVertexArray(app.vao);
        if (nMon) {
            const float *hr=p->vrect;
            const float ex = 1.5f / p->w, ey = 1.5f / p->h;
            glUniform4f(app.uHole, hr[0] - ex, hr[1] - ey, hr[2] + ex, hr[3] + ey);
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glUniform4f(app.uHole, -1.f, 0.f, 0.f, 0.f);
        if (nMon) {
            // el monitor virtual, directo del decodificador, en el lugar de su imagen dentro de la ventana
            const int x0 = (int)lroundf(p->vrect[0] * p->w), x1 = (int)lroundf(p->vrect[2] * p->w);
            const int y0 = (int)lroundf((1.f - p->vrect[3]) * p->h), y1 = (int)lroundf((1.f - p->vrect[1]) * p->h);
            if (x1 - x0 > 16 && y1 - y0 > 16) {
                const int rw = x1 - x0, rh = y1 - y0;
                glViewport(x0/div, y0/div, rw/div, rh/div);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.monTex);
                glUniform1f(app.uSx, app.monSx);
                glUniform1f(app.uSy, app.monSy);
                glUniform1f(app.uOff, app.monOx); glUniform1f(app.uOffY, app.monOy);
                glUniform1f(app.uKeepA, 0.0f);
                const float full[4] = {0, 0, 1, 1};
                setFilter(app, filtered, full, 1.f / rw, 1.f / rh);
                const float pxM = p->freeform && p->mpp > 0 ? p->mpp : p->wm / (float)std::max(1, p->w);
                glUniform2f(app.uCorner, std::max(4.f, cornerM(p) / pxM), std::max(2.f, 0.0026f / pxM));   // (el borde de vidrio, tan ancho como el de las otras ventanas: unos 2,6 mm)
                glUniform4f(app.uCRect, 0, 0, 1, 1);
                glUniform2f(app.uTexel, 1.f / rw, 1.f / rh);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glUniform1f(app.uOff, 0.f); glUniform1f(app.uOffY, 0.f);
                glViewport(0, 0, p->w, p->h);
            }
        }
        glUniform2f(app.uCorner, 0, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (p->mips > 1) {
            glBindTexture(GL_TEXTURE_2D, p->images[si].image);
            glGenerateMipmap(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        p->lastPaintMs=app.environmentMs;
        if (capture && !p->tv && !p->softImage) mirrorCopy(p,p->fbos[si]);
        else p->mirrorDirty=true;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        p->lastImg = (int)si;
        p->fresh = true;
        p->stereoReady=visible3D && update3D(app,p);
        p->ready=XR_SUCCEEDED(xrReleaseSwapchainImage(p->sc, &ri));
        if(!p->ready) { p->stereoReady=false; p->fresh=false; p->lastImg=-1; }
    }

    app.monNew = false;
}

/// Las barras de botones aparecen solo mientras apuntás a su ventana (o a ellas), como en visionOS
/// Se ve durante un juego: el menú del juego, las ventanas abiertas desde él y sus barras de botones
static bool panelInGame(const UiPanel *p) {
    if (p->inGame || p->hud) return true;
    if (p->parent) for (UiPanel *q : g_ui) if (q->id == p->parent) return q->inGame;
    return false;
}

static bool windowLike(const UiPanel *p);
static std::atomic<bool> g_winsAway{false};   // VRmin OS: abriendo o jugando un juego: las ventanas se van (vuelven al terminar)
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeWindowsAway(JNIEnv *, jclass, jboolean on) { g_winsAway = on; }
static bool hiddenByLoading(const UiPanel *p) {
    const UiPanel *top = p;
    if (p->parent) for (UiPanel *q : g_ui) if (q->id == p->parent) top = q;
    if (top->id == LOADING_ID) return !g_loadingNow;
    if (g_winsAway && !top->inGame && windowLike(top)) return true;
    // VRmin OS, como en visionOS: con el Inicio abierto, las ventanas se ocultan (vuelven al cerrarlo o al abrir una app)
    // (se desvanecen —ver g_homeK—; recién del todo ocultas dejan de dibujarse y de tocarse)
    if (!g_inGameNow && windowLike(top) && g_homeK > 0.98f) return true;
    return g_loadingNow && !top->hud;   // (la pantalla de carga es solo eso: ni menús ni ventanas)
}

static bool panelShown(const UiPanel *p) {
    if(g_inGameNow && p->inGame && (p->id==WRIST_MENU_ID || p->id==g_wristWindow)) return g_wristSide>=0;
    if(g_inGameNow && p->parent && p->parent==g_wristWindow) return false;
    if(p->id==WIDGET_BASE_ID && roomPins::wallOn.load() &&
       (g_inGameNow || (g_env!=3 && g_envBlend.load()>.5f))) return false;
    if (!p->parent || p->dock == 2 || p->dock == 3 ) return true;   // (el menú de los efectos queda abierto hasta que lo cerrás)
    for (UiPanel *q : g_ui) if (q->id == p->parent) return nowMs() < q->hotUntil;
    return false;
}
static void markHot(int id) {
    for (UiPanel *p : g_ui) if (p->id == id) {
        int target = p->parent ? p->parent : p->id;
        for (UiPanel *q : g_ui) if (q->id == target) q->hotUntil = nowMs() + 1800;
    }
}

/// VRmin OS: el inicio, la flechita y el centro de control no tienen barrita (aparecen adonde mirás)
static bool noBarOs(const UiPanel *p) { return p->id==ARC_ID || (p->id >= WIDGET_BASE_ID + 0x82 && p->id <= WIDGET_BASE_ID + 0x87); }
/// VRmin OS: la barrita, el puntito y las esquinas son chicos (como en visionOS) y se ven del mismo tamaño a cualquier
/// distancia: todo se mide en «k» (1 = a 1,3 m de vos)
static float chromeK(const UiPanel *p) {
    float dx = p->pose.position.x - g_headPosNow[0], dy = p->pose.position.y - g_headPosNow[1], dz = p->pose.position.z - g_headPosNow[2];
    return std::min(2.6f, std::max(0.6f, sqrtf(dx * dx + dy * dy + dz * dz) / 1.3f));
}
static float barYOf(const UiPanel *p) { return -(p->hm / 2 + 0.02f * chromeK(p)); }
static float dotXOf(const UiPanel *p) { return 0.068f * chromeK(p); }
/// El redondeo de las esquinas de una ventana, en metros (la pantalla de la Mac se redondea acá; las demás, en su vidrio)
static float cornerM(const UiPanel *p) {
    if (p->tv) return std::min(0.035f, 0.04f * std::min(p->wm, p->hm));   // (fijo: no depende de a qué distancia estás)
    if (p->cornerPx <= 0) return 0.026f * chromeK(p);
    float mpp = p->freeform && p->mpp > 0 ? p->mpp : p->wm / (float)std::max(1, p->w);
    return p->cornerPx * mpp;
}
/// Dónde toca un rayo a un panel: 0 nada, 1 el panel (u,v), 2 la barrita de abajo, 3 el puntito para cerrar
/// VRmin OS: en una ventana curva, a qué distancia del centro (medida sobre la curva) cae el rayo
static float curvedArc(const UiPanel *p, const float o[3], const float d[3]) {
    const float ex[3] = {1, 0, 0}, ez[3] = {0, 0, 1};
    float ax[3], n[3]; rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ez, n);
    float R = p->radius;
    float cc[3] = {p->pose.position.x + n[0] * R, p->pose.position.y + n[1] * R, p->pose.position.z + n[2] * R};
    float oc[3] = {o[0] - cc[0], o[1] - cc[1], o[2] - cc[2]};
    float ox = dot3(oc, ax), oz = dot3(oc, n), dx = dot3(d, ax), dz = dot3(d, n);
    float A = dx * dx + dz * dz, B = 2 * (ox * dx + oz * dz), C = ox * ox + oz * oz - R * R, disc = B * B - 4 * A * C;
    if (A < 1e-6f || disc < 0) return atan2f(dx, -dz) * R;   // (afuera del cilindro: por la dirección)
    float t = (-B + sqrtf(disc)) / (2 * A);
    return atan2f(ox + dx * t, -(oz + dz * t)) * R;
}

static int hitUi(const UiPanel *p, const float o[3], const float d[3], float &t, float &u, float &v) {
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    float ax[3], ay[3], n[3];
    rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ey, ay); rotate(p->pose.orientation, ez, n);
    float c[3] = {p->pose.position.x, p->pose.position.y, p->pose.position.z};
    // (el menú del reloj, mientras sigue al reloj, no tiene barrita: se mueve con el reloj)
    const float K = chromeK(p);
    float barY = (p->id == WRIST_MENU_ID && g_wristFollow) || noBarOs(p) ? -1000.f : barYOf(p);
    if (p->curved && p->radius > 0.3f) {
        // Ventana curva: parte de un cilindro vertical; vos estás cerca del centro
        float R = p->radius;
        float cc[3] = {c[0] + n[0] * R, c[1] + n[1] * R, c[2] + n[2] * R};
        float oc[3] = {o[0] - cc[0], o[1] - cc[1], o[2] - cc[2]};
        float ox = dot3(oc, ax), oy = dot3(oc, ay), oz = dot3(oc, n);
        float dx = dot3(d, ax), dy = dot3(d, ay), dz = dot3(d, n);
        float A = dx * dx + dz * dz, B = 2 * (ox * dx + oz * dz), C = ox * ox + oz * oz - R * R;
        float disc = B * B - 4 * A * C;
        if (A < 1e-6f || disc < 0) return 0;
        t = (-B + sqrtf(disc)) / (2 * A);
        if (t <= 0) return 0;
        float hx = ox + dx * t, hy = oy + dy * t, hz = oz + dz * t;
        float th = atan2f(hx, -hz);
        float arc = th * R;
        u = arc / p->wm + 0.5f; v = 0.5f - hy / p->hm;
        if (fabsf(arc) <= p->wm / 2 && fabsf(hy) <= p->hm / 2) return 1;
        if (p->closable && fabsf(arc + dotXOf(p)) <= 0.014f * K && fabsf(hy - barY) <= 0.016f * K) return 3;   // VRmin OS: el puntito
        if (p->fxable && fabsf(arc - dotXOf(p)) <= 0.014f * K && fabsf(hy - barY) <= 0.016f * K) return 5;    // (y el de los efectos)
        if (p->closable && fabsf(fabsf(arc) - p->wm / 2) <= 0.04f * K && fabsf(hy + p->hm / 2) <= 0.04f * K) return 4;   // y las esquinas
        if (fabsf(arc) <= 0.06f * K && fabsf(hy - barY) <= 0.016f * K) return 2;
        return 0;
    }
    float den = dot3(d, n);
    if (fabsf(den) < 1e-4f) return 0;
    float co[3] = {c[0] - o[0], c[1] - o[1], c[2] - o[2]};
    t = dot3(co, n) / den;
    if (t <= 0) return 0;
    float q[3] = {o[0] + d[0] * t - c[0], o[1] + d[1] * t - c[1], o[2] + d[2] * t - c[2]};
    float lx = dot3(q, ax), ly = dot3(q, ay);
    u = lx / p->wm + 0.5f; v = 0.5f - ly / p->hm;
    // El margen transparente del aviso compacto deja pasar el rayo a las ventanas.
    if(p->id==WIDGET_BASE_ID+0x86 && !p->noticeExpanded &&
        (fabsf(u-.5f)>106.f/410.f || fabsf(v-.5f)>26.f/160.f)) return 0;
    if (fabsf(lx) <= p->wm / 2 && fabsf(ly) <= p->hm / 2) return 1;
    if (p->closable && fabsf(lx + dotXOf(p)) <= 0.014f * K && fabsf(ly - barY) <= 0.016f * K) return 3;   // (antes que la barrita: están al lado)
    if (p->fxable && fabsf(lx - dotXOf(p)) <= 0.014f * K && fabsf(ly - barY) <= 0.016f * K) return 5;
    if (p->closable && fabsf(fabsf(lx) - p->wm / 2) <= 0.04f * K && fabsf(ly + p->hm / 2) <= 0.04f * K) return 4;   // (las esquinas de abajo: tamaño)
    if (fabsf(lx) <= 0.06f * K && fabsf(ly - barY) <= 0.016f * K) return 2;
    return 0;
}

/// VRmin OS, como visionOS: una ventana que se abre nunca queda detrás de otra. Si desde tu cabeza algo la tapa (por
/// el centro o por sus esquinas), se acerca hasta quedar delante de eso (en la misma dirección, del mismo tamaño).
static void bringToFront(App &app, UiPanel *p) {
    if (p->hud || p->parent || p->tv || p->dead) return;
    const float h[3] = {app.headPos[0], app.headPos[1], app.headPos[2]};
    const float c[3] = {p->pose.position.x, p->pose.position.y, p->pose.position.z};
    float dc[3] = {c[0] - h[0], c[1] - h[1], c[2] - h[2]};
    const float d0 = sqrtf(dot3(dc, dc));
    if (d0 < 0.4f) return;
    float ax[3], ay[3], nn[3];
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ey, ay); rotate(p->pose.orientation, ez, nn);
    float best = d0;
    const float pts[5][2] = {{0, 0}, {-0.45f, -0.45f}, {0.45f, -0.45f}, {-0.45f, 0.45f}, {0.45f, 0.45f}};
    for (auto &pt : pts) {
        float P[3], d[3];
        for (int k = 0; k < 3; k++) P[k] = c[k] + ax[k] * pt[0] * p->wm + ay[k] * pt[1] * p->hm;
        for (int k = 0; k < 3; k++) d[k] = P[k] - h[k];
        float l = sqrtf(dot3(d, d));
        if (l < 1e-3f) continue;
        for (int k = 0; k < 3; k++) d[k] /= l;
        for (UiPanel *q : g_ui) {
            if (q == p || q->dead || q->closeAt > 0 || !q->placed || q->hud || q->parent || !panelShown(q) || hiddenByLoading(q)) continue;
            float t, u, v;
            if (hitUi(q, h, d, t, u, v) == 1 && t < l - 0.03f) best = std::min(best, t * d0 / l - 0.12f);   // (un poco delante)
        }
    }
    if (best >= d0) return;
    best = std::max(0.55f, best);
    for (int k = 0; k < 3; k++) (&p->pose.position.x)[k] = h[k] + dc[k] / d0 * best;
}

/// Rayos de los controles: puntero sobre la interfaz (hover, clic, arrastre, rueda) y mover ventanas por la barrita
/// Reloj: si mirás la muñeca izquierda (el reloj de frente y cerca del centro de la vista) durante 0,7 s,
/// se abre o se cierra el menú. Hay que dejar de mirarlo para que vuelva a funcionar.
static void watchUpdate(int activeHand, XrTime time, const XrView &head, const Ray *rays, int nr) {
    static XrTime last = 0;
    static float looked = 0, away = 1;
    static bool armed = true;
    float dt = last ? std::min(0.1f, (time - last) * 1e-9f) : 0;
    last = time;
    const Ray *L = nullptr;
    for (int i = 0; i < nr; i++) if (rays[i].hand >= 0 && rays[i].hand != activeHand) L = &rays[i];   // la mano sin láser
    float wc[3] = {0, 0, 0};
    bool look = false;
    if (g_watchOn && L) {
        float R[9]; quatToMat(L->pose.orientation, R);
        float c[3], n[3];
        for (int r = 0; r < 3; r++) {
            const float *C = g_watchPos[L->hand], *Nn = g_watchNrm[L->hand];
            c[r] = (&L->pose.position.x)[r] + R[r] * C[0] + R[3 + r] * C[1] + R[6 + r] * C[2];
            n[r] = R[r] * Nn[0] + R[3 + r] * Nn[1] + R[6 + r] * Nn[2];
        }
        for (int r = 0; r < 3; r++) { wc[r] = c[r]; g_watchNow[r] = c[r]; }
        g_watchNowOk = true;
        float e[3] = {head.pose.position.x, head.pose.position.y, head.pose.position.z};
        float toEye[3] = {e[0] - c[0], e[1] - c[1], e[2] - c[2]};
        float dist = sqrtf(dot3(toEye, toEye));
        if (dist > 0.05f && dist < 0.65f) {
            for (float &k : toEye) k /= dist;
            const float fw0[3] = {0, 0, -1};
            float fw[3];
            rotate(head.pose.orientation, fw0, fw);
            float facing = dot3(n, toEye), centered = -dot3(fw, toEye);
            look = facing > 0.65f && centered > 0.9f;
        }
    }
    if (look) { away = 0; if (armed) looked += dt; }
    else { looked = std::max(0.f, looked - dt * 2); away += dt; if (away > 0.35f) armed = true; }
    const float need = 0.7f;
    if (armed && looked >= need) {
        armed = false; looked = 0;
        for (int r = 0; r < 3; r++) g_watchWorld[r] = wc[r];   // el menú aparece encima de donde estaba el reloj
        javaWatch();
    }
    g_watchProg = armed ? looked / need : 0;
}

/// La perilla oculta (VRmin OS): con el ambiente a medias, tu cuarto está detrás tuyo (afuera del círculo). Si ningún
/// rincón de lo que ves llega ahí, el ambiente pasa al 100 % —no cambia nada a la vista— y el passthrough de Meta se
/// pausa. Al girar hacia tu cuarto se prende antes de que llegue a verse (con margen, y más si girás rápido) y recién
/// cuando ya anda vuelve el porcentaje de la perilla. Se vuelve a ocultar después de 2 s sin mirar hacia allá.
static void dialHideUpdate(App &app, const XrView *views, bool active) {
    static double lastT = 0, lastNeed = 0, ptSince = 0, sumAt = 0, hidAcc = 0, pend = 0;
    static float prevA = -1, vel = 0;
    static bool ptPrev = false;
    static int nBack = 0, nLate = 0;
    const double t = nowMs();
    const float dt = lastT > 0 ? (float)std::min(0.1, (t - lastT) / 1000.0) : 0.f;
    lastT = t;
    if (app.ptRunning && !ptPrev) ptSince = t;
    ptPrev = app.ptRunning;
    const float bl = g_envBlend.load();
    // el ángulo (desde donde se abre el ambiente) del rincón de la vista que más se acerca a tu cuarto
    float maxA = 0;
    for (int e = 0; e < 2; e++) {
        float m[9]; quatToMat(views[e].pose.orientation, m);
        const float tx[2] = {tanf(views[e].fov.angleLeft), tanf(views[e].fov.angleRight)};
        const float ty[2] = {tanf(views[e].fov.angleDown), tanf(views[e].fov.angleUp)};
        for (int i = 0; i < 4; i++) {
            float d[3] = {tx[i & 1], ty[i >> 1], -1.f}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + 1.f);
            float w[3];
            for (int k = 0; k < 3; k++) w[k] = (m[k] * d[0] + m[3 + k] * d[1] + m[6 + k] * d[2]) / l;
            float c = w[0] * app.dialFwd[0] + w[1] * app.dialFwd[1] + w[2] * app.dialFwd[2];
            maxA = std::max(maxA, acosf(std::min(1.f, std::max(-1.f, c))));
        }
    }
    if (prevA >= 0 && dt > 0) vel += ((maxA - prevA) / dt - vel) * std::min(1.f, dt * 15.f);
    prevA = maxA;
    // desde acá tu cuarto se empieza a ver (el borde del círculo es suave: 0,75 de ancho, igual que applyDial)
    const float edge = bl * ((float)M_PI + 0.8f) - 0.65f;
    const bool seen = maxA > edge;
    const bool soon = maxA + std::max(0.f, vel) * 0.35f + 0.2f > edge;   // (lo que vas a ver en un tercio de segundo, más un margen)
    if (!active || bl >= 0.999f || g_dialHolding || soon) lastNeed = t;
    const bool want = t - lastNeed < 2000;
    if (want && !g_dialPt && active) { nBack++; pend = t; }
    if (!want && g_dialPt) sendLog("[perilla] Tu cuarto fuera de la vista: ambiente al 100%% y passthrough pausado (perilla en %.0f%%)", bl * 100);
    g_dialPt = want;
    // el porcentaje vuelve cuando el passthrough ya está andando (un poquito después, que llegue su primera imagen)
    const bool hid = !want || !app.ptRunning || t - ptSince < 50;   // (con 120 el registro daba ~140 ms: casi todo era esta espera, y a veces llegaba tarde)
    if (g_dialHidden.load() && !hid && pend > 0) {
        sendLog("[perilla] Vuelve tu cuarto: el passthrough tardó %.0f ms%s", t - pend, seen ? " (llegó tarde: ya se veía)" : "");
        pend = 0;
    }
    if (hid && seen && active && bl < 0.999f && want) { nLate++; }
    g_dialHidden = hid && active && bl < 0.999f;
    if (g_dialHidden.load()) hidAcc += dt;
    if (sumAt == 0) sumAt = t;
    if (t - sumAt > 60000) {
        if (hidAcc > 0 || nBack > 0)
            sendLog("[perilla] Último minuto: oculta el %.0f%% del tiempo · volvió tu cuarto %d veces · cuadros tarde %d", hidAcc / ((t - sumAt) / 1000.0) * 100, nBack, nLate);
        sumAt = t; hidAcc = 0; nBack = 0; nLate = 0;
    }
}

/// El indicador de la perilla (VRmin OS): un anillo difuminado que se llena con el porcentaje, debajo de donde se abre
/// el ambiente (hacia donde mirabas al apretar el grip). Aparece al girarla y se va 1 s después de soltarla.
static void dialGauge(App &app, std::vector<Bar> &bars, float dt) {
    static float k = 0;
    static float c[3], ax[3];
    const bool on = g_dialGaugeAt > 0 && (g_dialHolding || nowMs() - g_dialGaugeAt < 1000);
    if (on && k < 0.01f) {   // (se ubica una vez al aparecer: quieta en el mundo, no sigue tu cabeza)
        const float *f = app.dialFwd;
        for (int a = 0; a < 3; a++) c[a] = app.headPos[a] + f[a] * 1.1f;
        c[1] = app.headPos[1] - 0.30f;
        ax[0] = -f[2]; ax[1] = 0; ax[2] = f[0];
    }
    k += ((on ? 1.f : 0.f) - k) * std::min(1.f, dt * (on ? 14.f : 6.f));
    if (k < 0.01f) return;
    // de frente a vos: un poco inclinada hacia arriba, hacia tus ojos
    float up[3] = {0, 1, 0}, toEye[3] = {app.headPos[0] - c[0], app.headPos[1] - c[1], app.headPos[2] - c[2]};
    float l = sqrtf(dot3(toEye, toEye));
    for (int a = 0; a < 3; a++) toEye[a] /= std::max(1e-3f, l);
    float ay[3] = {ax[1] * toEye[2] - ax[2] * toEye[1], ax[2] * toEye[0] - ax[0] * toEye[2], ax[0] * toEye[1] - ax[1] * toEye[0]};
    if (dot3(ay, up) < 0) for (float &v : ay) v = -v;
    Bar g;
    for (int a = 0; a < 3; a++) { g.c[a] = c[a]; g.ax[a] = ax[a]; g.ay[a] = ay[a]; }
    g.hot = false; g.ring = true; g.hw = g.hh = 0.032f; g.col = 1.f; g.a = 0.95f * k; g.soft = g_envBlend.load();
    bars.push_back(g);
}

/// La perilla con los controles: mantené el grip izquierdo y mové el joystick izquierdo arriba (más ambiente) o abajo
/// (más tu cuarto). Cada 10 % el control da un toquecito. El círculo se abre hacia donde mirabas al apretar el grip.
static void dialInput(App &app, XrTime time, const XrView &head) {
    static XrTime last = 0;
    static bool holding = false, moved = false;
    float dt = last ? std::min(0.1f, (time - last) * 1e-9f) : 0;
    last = time;
    const bool can = g_env != 3 && !g_loadingNow && !g_inputLock && g_ctlInUse;
    const bool grip = can && getFloat(app, app.aSqueeze, 0) > 0.6f;
    if (grip && !holding) {
        holding = true; moved = false;
        float m[9]; quatToMat(head.pose.orientation, m);
        float fx = -m[6], fz = -m[8], l = sqrtf(fx * fx + fz * fz);
        if (l > 1e-3f) { app.dialFwd[0] = fx / l; app.dialFwd[1] = 0; app.dialFwd[2] = fz / l; }
    }
    if (!grip && holding) { holding = false; if (moved) javaEnvBlend(g_envBlend.load()); }
    g_dialHolding = holding;
    if (holding && moved) g_dialGaugeAt = nowMs();   // (el indicador: mientras la girás, y un ratito después)
    if (!holding) return;
    float y = getVec2(app, app.aStick, 0).y;
    if (fabsf(y) < 0.2f) return;
    float b0 = g_envBlend.load(), b = std::min(1.f, std::max(0.f, b0 + (y > 0 ? 1.f : -1.f) * (fabsf(y) - 0.2f) / 0.8f * 0.6f * dt));
    if ((int)(b * 10) != (int)(b0 * 10) || (b != b0 && (b == 0.f || b == 1.f))) uiPulse(0, 0.15f, 8);
    if (b != b0) { g_envBlend = b; moved = true; g_dialGaugeAt = nowMs(); }
}

/// VRmin OS, como visionOS: mirá la palma de tu mano (hacia vos) y aparece un puntito arriba de ella; juntá el pulgar
/// y el índice de esa mano y se abre o cierra el Inicio. Solo con las manos (con los controles está el botón ≡).
static float g_palmBestFacing = -2, g_palmBestCentered = -2;   // (para el registro: lo mejor que se logró)
static int g_palmOpens = 0;
// In-game watch. Both the hand and Touch sources produce a wrist point
// and a dorsal normal in tracking space. No dependence on the OS watch mesh.
static void updateGameWatch(App &app, const XrView &head, bool valid) {
    static WristGate gate;
    const bool enabled = valid && g_inGameNow && g_companion && !g_gameMenu;
    if (!enabled && gate.side<0 && gate.candidate<0) return;
    const auto &eye=head.pose.position;
    const float forward[3]={0,0,-1};
    float look[3]; rotate(head.pose.orientation,forward,look);
    int best=-1;
    float score=-10, center[3]={};
    for(int h=0;enabled && h<2;h++) {
        if(gate.side>=0 && gate.side!=h) continue;
        const auto &hand=g_rh.h[h];
        float n[3], w[3];
        if(g_ctlHere[h]) {
            const auto &q=g_wristGrip[h];
            const float axis[3]={h==0?-1.f:1.f,0,0}, offset[3]={0,-.035f,.085f};
            rotate(q.orientation,axis,n); rotate(q.orientation,offset,w);
            for(int k=0;k<3;k++) w[k]+=(&q.position.x)[k];
        } else if(freeHand(h) && hand.active && hand.edgeOk && hand.wristOk) {
            for(int k=0;k<3;k++) {
                n[k]=(h==0?-1.f:1.f)*hand.palmN[k];
                w[k]=(&hand.wrist.x)[k];
            }
        } else continue;
        float v[3]={eye.x-w[0],eye.y-w[1],eye.z-w[2]};
        float dist=sqrtf(dot3(v,v));
        if(dist<.01f || v[1]<-.05f) continue;
        for(float &x:v) x/=dist;
        float facingEye=dot3(v,n), centered=-dot3(v,look);
        if(!WristGate::matches(gate.side==h,dist,centered,facingEye,n[1]) || centered+facingEye<=score) continue;
        best=h; score=centered+facingEye;
        for(int k=0;k<3;k++) center[k]=w[k]+n[k]*.035f;
    }
    int old=gate.side, side=gate.step(nowMs(),best,enabled);
    if(side>=0 && best==side) {
        for(int k=0;k<3;k++) {
            float &pos=g_gameWristPos[k];
            pos=old<0?center[k]:pos+.28f*(center[k]-pos);
        }
    }
    if(old!=side) {
        g_wristSide=side;
        g_wristCapture=-1;
        static int previousHand=0;
        if(side>=0) {
            previousHand=app.activeHand;
            app.activeHand=1-side;
        } else {
            auto &pointer=app.hp[1-old];
            if(pointer.hover==WRIST_MENU_ID) pointer.hover=-1;
            if(pointer.down==WRIST_MENU_ID) {
                javaPointer(WRIST_MENU_ID,3,0,0,0);
                pointer.down=-1;
            }
            app.activeHand=previousHand;
        }
        javaBool(g_jGameWrist,side>=0);
    }
}

static void palmMenuUpdate(App &app, XrTime time, const XrView &head) {
    static int showHand = -1;          // la mano que muestra el puntito
    static float prevPinch[2] = {0, 0};
    static bool armed = true;
    float e[3] = {head.pose.position.x, head.pose.position.y, head.pose.position.z};
    const float fw0[3] = {0, 0, -1};
    float fw[3];
    rotate(head.pose.orientation, fw0, fw);
    g_watchNowOk = false;
    int lookHand = -1;
    float bestScore = -10;
    for (int s = 0; s < 2 && (g_inGameNow ? g_companion.load() : g_watchOn.load()); s++) {
        if (!freeHand(s) || g_rh.h[s].phone.on) continue;   // (con el celular en la mano, no va el puntito encima)
        const RealHands::Hand &H = g_rh.h[s];
        if (!H.active || !H.palmOk) continue;
        const XrVector3f &pp = H.palmPose.position;
        float toEye[3] = {e[0] - pp.x, e[1] - pp.y, e[2] - pp.z};
        float dist = sqrtf(dot3(toEye, toEye));
        if (dist < 0.12f || dist > 0.75f || pp.y > e[1] - 0.05f) continue;   // (la mano abajo de los ojos, a menos de 75 cm)
        for (float &k : toEye) k /= dist;
        float facingEye = fabsf(dot3(H.palmN, toEye)), centered = -dot3(fw, toEye);
        if (centered > 0.6f) g_palmBestFacing = std::max(g_palmBestFacing, facingEye);
        if (facingEye > 0.5f) g_palmBestCentered = std::max(g_palmBestCentered, centered);
        // la palma hacia vos (abierta, mirando para arriba) y la estás mirando
        bool shown = s == showHand;   // (una vez que aparece, se tolera un poco más: al pellizcar la mano se mueve)
        if (facingEye > (shown ? 0.6f : 0.75f) && centered > (shown ? 0.75f : 0.85f) && H.palmN[1] * H.palmN[1] > 0.25f
                && facingEye + centered > bestScore) { bestScore = facingEye + centered; lookHand = s; }
    }
    if (lookHand != showHand) { showHand = lookHand; if (lookHand >= 0) armed = prevPinch[lookHand] < 0.5f; }
    if (showHand >= 0) {
        const RealHands::Hand &H = g_rh.h[showHand];
        const XrVector3f &pp = H.palmPose.position;
        float n[3] = {H.palmN[0], H.palmN[1], H.palmN[2]};
        float toEye[3] = {e[0] - pp.x, e[1] - pp.y, e[2] - pp.z};
        if (dot3(n, toEye) < 0) for (float &k : n) k = -k;   // (la normal hacia vos)
        g_palmDot[0] = pp.x + n[0] * 0.07f; g_palmDot[1] = pp.y + n[1] * 0.07f; g_palmDot[2] = pp.z + n[2] * 0.07f;
        // juntar el pulgar y el índice de esa mano: Inicio
        if (armed && H.pinch > 0.8f && prevPinch[showHand] <= 0.8f) {
            armed = false;
            g_palmOpens++;
            for (int k = 0; k < 3; k++) { g_watchWorld[k] = g_palmDot[k]; g_watchNow[k] = g_watchWorld[k]; }
            // el láser pasa a la otra mano (para elegir en el Inicio con ella)
            int other = 1 - showHand;
            if (app.activeHand != other) {
                App::HandPtr &old = app.hp[app.activeHand];
                if (old.down >= 0) { javaPointer(old.down, 3, 0, 0, 0); old.down = -1; }
                old.grab = -1;
                app.activeHand = other;
            }
            javaWatch();
        }
        if (H.pinch < 0.4f) armed = true;
    }
    for (int s = 0; s < 2; s++) prevPinch[s] = g_rh.h[s].active ? g_rh.h[s].pinch : 0;
    g_watchProg = showHand >= 0 ? 1.f : 0.f;   // (el puntito se dibuja entero mientras mirás la palma)
}

// ---------------------------------------------------------------- VRmin OS: ejes de una ventana
static void axesOf(const UiPanel *p, float ax[3], float ay[3], float n[3]) {
    const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
    rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ey, ay); rotate(p->pose.orientation, ez, n);
}

/// VRmin OS: la Mac acomoda sus pantallas como están en el visor (el monitor virtual a la izquierda, derecha, arriba o
/// abajo de la principal, a la misma altura): así el mouse pasa de una a la otra por el mismo lado que ves. Se manda
/// cuando cambió y la ventana ya quedó quieta (no mientras la movés).
static void monArrange(App &app) {
    static double last = 0, stillSince = 0;
    static float prev[4] = {0, 0, 0, 0};
    static std::string sent;
    if (nowMs() - last < 250) return;
    last = nowMs();
    std::lock_guard<std::mutex> lk(g_uiLock);
    UiPanel *tv = nullptr, *mon = nullptr;
    for (UiPanel *p : g_ui) {
        if (p->dead || !p->placed) continue;
        if (p->tv) tv = p;
        if (p->id == MONITOR_PANEL) mon = p;
    }
    if (!tv || !mon) { sent.clear(); return; }
    float ax[3], ay[3], n[3]; axesOf(tv, ax, ay, n);
    const float d[3] = {mon->pose.position.x - tv->pose.position.x, mon->pose.position.y - tv->pose.position.y, mon->pose.position.z - tv->pose.position.z};
    // (de lado: cuánto del ancho de las dos; arriba o abajo: cuánto de la altura)
    const float dx = dot3(d, ax), dy = dot3(d, ay);
    const float cur[4] = {dx, dy, mon->pose.position.z, tv->pose.position.z};
    bool moving = false;
    for (int k = 0; k < 4; k++) if (fabsf(cur[k] - prev[k]) > 0.01f) moving = true;
    for (int k = 0; k < 4; k++) prev[k] = cur[k];
    if (moving) { stillSince = nowMs(); return; }
    if (nowMs() - stillSince < 600) return;
    const float sx = fabsf(dx) / std::max(0.1f, (tv->wm + mon->wm) / 2), sy = fabsf(dy) / std::max(0.1f, (tv->hm + mon->hm) / 2);
    char side; float off;
    if (sx >= sy) { side = dx > 0 ? 'r' : 'l'; off = -dy / std::max(0.1f, tv->hm); }   // (en la Mac, y crece hacia abajo)
    else { side = dy > 0 ? 'u' : 'd'; off = dx / std::max(0.1f, tv->wm); }
    off = roundf(off * 20.f) / 20.f;
    char msg[96];
    snprintf(msg, sizeof msg, "{\"type\":\"monpos\",\"side\":\"%c\",\"off\":%.2f}", side, off);
    if (sent == msg) return;
    sent = msg;
    sendPacket(msg);
    sendLog("VRmin OS: la Mac acomoda el monitor virtual como en el visor (%c, %.2f)", side, off);
}


// ---------------------------------------------------------------- VRmin OS: ventanas pegadas (como en visionOS)
// Al acercar el borde de una ventana al de otra (al costado, arriba o abajo) aparecen puntitos de luz que van de una a
// la otra; en el lugar justo se acomodan en la unión y laten (con un toquecito), y al soltarla quedan pegadas. Una
// píldora más larga, debajo del grupo, las mueve juntas; su puntito curva el grupo entero como una sola pantalla (las
// de los costados se giran hacia vos). La barrita de cada una la saca del grupo.
// Cada ventana del grupo guarda dónde está en el grupo «estirado» (gx, gy, en metros); el grupo tiene un punto de
// referencia (la ventana con gx = 0) y, si está curvado, el radio de la curva: con eso se acomodan todas.
static int g_snapSaid = -1;   // (diagnóstico de pegar: la ventana de la que ya se anotó por qué; -1 al soltar)
static const float SNAP_NEAR = 0.12f;   // desde esta distancia (metros, entre los bordes) aparecen los puntitos
static const float SNAP_LOCK = 0.025f;  // desde acá se pega (multiplicado por el tamaño de la barrita)
struct SnapFx { float c[3] = {0, 0, 0}, along[3] = {1, 0, 0}, across[3] = {0, 1, 0}; float len = 0, gap = 0, a = 0, tgt = 0, pop = 0, K = 1; bool locked = false; };
static SnapFx g_snapFx;
struct GroupPill { int glue = 0; UiPanel *lead = nullptr; float c[3], ax[3], ay[3], n[3], hw = 0, hh = 0, K = 1, up = 0; float dot[3]; XrPosef pose; };
static std::vector<GroupPill> g_groupPills;
static std::map<int, float> g_groupPillK;   // (0 quieta · 0,5 apuntada · 1 agarrada)

/// A curved Mac display may anchor the group. Other curved panels stay independent.
static bool gluable(const UiPanel *p) {
    if (p->theater.active || !windowLike(p) || !p->placed || !p->ready || p->pinned || !panelShown(p)) return false;
    // (las apps de VRmin OS —0x90 a 0x9F— sí; los widgets, el Inicio, los consejos y demás, no)
    if (p->id >= WIDGET_BASE_ID && p->id < WIDGET_BASE_ID + 0x100 && !(p->id >= WIDGET_BASE_ID + 0x90 && p->id <= WIDGET_BASE_ID + 0x9F)) return false;
    if (p->tv ? fixedScreenEnv() : (p->curved || p->curveAmt > 0.01f)) return false;
    return true;
}
/// Un miembro de un grupo que se ve ahora
static bool glueShown(const UiPanel *p) {
    if (!p->glue || p->dead || !p->ready || !p->placed || p->closeAt > 0 || !panelShown(p)) return false;
    if (g_inGameNow && !panelInGame(p)) return false;
    return !hiddenByLoading(p);
}
/// Dónde queda algo del grupo (gx, gy) respecto de su punto de referencia: plano, o sobre la curva de radio R (girado
/// hacia el centro de la curva, que está delante, donde estás vos)
static XrPosef glueLocal(float gx, float gy, float R, float eye = 0) {
    XrPosef L; L.orientation = {0, 0, 0, 1}; L.position = {gx, gy, 0};
    if (R > 0.1f) {
        const float th = gx / R;
        // Curva cilíndrica. Todas las filas comparten el eje vertical del cuarto.
        L.position = {R*sinf(th),gy,R*(1.f-cosf(th))};
        L.orientation = {0,sinf(-th/2),0,cosf(-th/2)};
    }
    return L;
}
static XrPosef poseMul(const XrPosef &A, const XrPosef &B) {
    XrPosef o; float r[3]; const float b[3] = {B.position.x, B.position.y, B.position.z};
    rotate(A.orientation, b, r);
    o.position = {A.position.x + r[0], A.position.y + r[1], A.position.z + r[2]};
    o.orientation = qmulq(A.orientation, B.orientation);
    return o;
}
/// El punto de referencia del grupo, a partir de una de sus ventanas
static XrPosef gluePivot(const UiPanel *m) {
    const XrPosef L = glueLocal(m->gx, m->gy, g_groupR[m->glue], g_groupEye[m->glue]);
    XrPosef P; P.orientation = qmulq(m->pose.orientation, qconj(L.orientation));
    float r[3]; const float lp[3] = {L.position.x, L.position.y, L.position.z};
    rotate(P.orientation, lp, r);
    P.position = {m->pose.position.x - r[0], m->pose.position.y - r[1], m->pose.position.z - r[2]};
    return P;
}
/// Acomoda todas las ventanas del grupo según el punto de referencia (y la curva)
/// VRmin OS: la ventana principal de un grupo («la del medio»): la pantalla de la Mac si está, si no la más grande. Ella
/// es el centro —la curva y la inclinación salen de ella (queda derecha) y el grupo te mira desde ella—, tenga el grupo
/// dos ventanas o más.
static UiPanel *groupMain(int glue) {
    UiPanel *best = nullptr; int n = 0;
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) {
        n++;
        if (!best || (m->tv && !best->tv) || (m->tv == best->tv && m->wm * m->hm > best->wm * best->hm)) best = m;
    }
    return n >= 2 ? best : nullptr;
}

static void glueLayout(int glue, const XrPosef &P) {
    const float R = g_groupR[glue];
    g_groupEye[glue]=0;
    const float eye = g_groupEye[glue];
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) m->pose = poseMul(P, glueLocal(m->gx, m->gy, R, eye));
}
#include "group_resize.h"
struct ResizeGesture {
    XrPosef pose, pivot;
    float height;
    int group;
    std::vector<ResizeNode> nodes;
    void begin(UiPanel *p,bool record=true) {
        pose=p->pose; height=p->hm; group=p->glue;
        nodes.clear();
        UiPanel *root=group ? groupMain(group) : nullptr;
        if(!root) { if(record) undoPush(0,{undoSnap(p)}); return; }
        pivot=gluePivot(root);
        std::vector<UndoPanel> before;
        for(auto *m:g_ui) if(!m->dead && m->glue==group) {
            before.push_back(undoSnap(m));
            nodes.push_back({m->id,m->gx,m->gy,m->wm,m->hm});
            if(m==root) std::swap(nodes.front(),nodes.back());
        }
        if(record) undoPush(0,std::move(before));
        resizeLinks(nodes,p->id);
    }
    void apply(float dw,float dh) {
        for(auto *m:g_ui) if(!m->dead && m->glue==group)
            for(auto &v:nodes) if(m->id==v.id) {
                m->gx=v.x+dw*v.dx; m->gy=v.y+dh*v.dy;
                m->pose=poseMul(pivot,glueLocal(m->gx,m->gy,g_groupR[group],g_groupEye[group]));
                break;
            }
    }
};
// The capture surface changes size outside the corner gesture. Resolve the
// same adjacency tree from the old edges, before publishing the new extent.
static void reflowDisplay(UiPanel *p,float oldW,float oldH) {
    if(!groupMain(p->glue)) return;
    ResizeGesture resize;
    std::swap(oldW,p->wm); std::swap(oldH,p->hm);
    resize.begin(p,false);
    std::swap(oldW,p->wm); std::swap(oldH,p->hm);
    if(p->tv && p->curveAmt>.01f && g_groupR[p->glue]>.1f) {
        g_groupR[p->glue]=std::max(.4f,p->wm/(p->curveAmt*2.1f));
        resize.pivot=gluePivot(p);
    }
    resize.apply(p->wm-oldW,p->hm-oldH);
    for(auto *m:g_ui) if(!m->dead && m->glue==p->glue) saveLayout(m);
}
static ResizeGesture resizeGesture[2];
/// Saca una ventana de su grupo (si queda una sola, ese grupo deja de existir)
static void unglue(UiPanel *p) {
    const int gl = p->glue;
    if (!gl) return;
    p->glue = 0;
    UiPanel *last = nullptr; int n = 0;
    for (UiPanel *q : g_ui) if (q->glue == gl && !q->dead) { last = q; n++; }
    if (n == 1) { last->glue = 0; g_groupR.erase(gl); g_groupEye.erase(gl); }
}
/// Dónde pegar la ventana g si estuviera en gp (lo que señalás, sin el imán): la otra ventana, el lado (0 a su derecha,
/// 1 a su izquierda, 2 debajo, 3 encima), cuánto falta (metros), dónde quedaría pegada y su lugar respecto de la otra
static UiPanel *snapFind(const UiPanel *g, const float gp[3], const XrQuaternionf &go, int &side, float &dist, XrPosef &out, float off[2]) {
    UiPanel *best = nullptr; dist = 1e9f;
    const float ez[3] = {0, 0, 1};
    float gn[3]; rotate(go, ez, gn);
    for (UiPanel *q : g_ui) {
        if (q == g || !gluable(q)) continue;
        float ax[3], ay[3], n[3]; axesOf(q, ax, ay, n);
        const float radius=q->tv && q->curved?q->radius:g->tv && g->curved?g->radius:0.f;
        const bool arc=radius>.3f;
        if (!arc && dot3(gn,n)<.7f) continue;   // (las dos te miran más o menos igual)
        const float d[3] = {gp[0] - q->pose.position.x, gp[1] - q->pose.position.y, gp[2] - q->pose.position.z};
        const float lx = dot3(d, ax), ly = dot3(d, ay), lz = dot3(d, n);
        // (una mucho más adelante que la otra; con la otra girada —un grupo curvado— el costado queda más adelante)
        const bool nearPlane=fabsf(lz)<=.25f+.6f*std::max(fabsf(lx),fabsf(ly));
        if(!arc && !nearPlane) continue;
        const float K = chromeK(q);
        const float gapX = 0.02f * K, gapY = 0.05f * K;   // (arriba y abajo, lugar para la barrita de la de arriba)
        for (int s = 0; s < 4; s++) {
            float gap, along, lim;
            float lateral=lx;
            if(arc && s<2) {
                // Unwrap the cylinder before comparing edges, in either drag direction.
                const float angle=atan2f(lx,radius-lz);
                if(fabsf(hypotf(lx,radius-lz)-radius)>.34f || fabsf(angle)>2.5f) continue;
                if(dot3(gn,n)*cosf(angle)-dot3(gn,ax)*sinf(angle)<.65f) continue;
                lateral=radius*angle;
            } else if(!nearPlane || dot3(gn,n)<.7f) continue;
            if (s < 2) { gap = (s == 0 ? lateral : -lateral) - (q->wm + g->wm) / 2; along = ly; lim = (q->hm + g->hm) / 2 * 0.8f; }
            else { gap = (s == 3 ? ly : -ly) - (q->hm + g->hm) / 2; along = lx; lim = (q->wm + g->wm) / 2 * 0.8f; }
            // (más cerca de lo justo —hasta encimarse un poco— también vale: si no, al acercarla de más se soltaba)
            const float want = s < 2 ? gapX : gapY;
            const float e = gap >= want ? gap - want : std::max(0.f, (want - gap) - 0.12f);
            if (fabsf(along) > lim || gap < -0.2f || e > SNAP_NEAR || e >= dist) continue;
            // (pegada al lado y centrada con la otra)
            const float px = s == 0 ? (q->wm + g->wm) / 2 + want : s == 1 ? -((q->wm + g->wm) / 2 + want) : 0.f;
            const float py = s == 3 ? (q->hm + g->hm) / 2 + want : s == 2 ? -((q->hm + g->hm) / 2 + want) : 0.f;
            XrPosef P;
            P.orientation = q->pose.orientation;
            P.position = {q->pose.position.x + ax[0] * px + ay[0] * py, q->pose.position.y + ax[1] * px + ay[1] * py,
                          q->pose.position.z + ax[2] * px + ay[2] * py};
            // (ese lugar no puede estar ocupado por otra del mismo grupo: se mira en el grupo «estirado»)
            bool busy = false;
            if (q->glue) for (UiPanel *m : g_ui) {
                if (m == q || m == g || m->glue != q->glue || m->dead) continue;
                if (fabsf(m->gx - (q->gx + px)) < (m->wm + g->wm) / 2 - 0.005f && fabsf(m->gy - (q->gy + py)) < (m->hm + g->hm) / 2 - 0.005f) busy = true;
            }
            if (busy) continue;
            dist = e; best = q; side = s; out = P; off[0] = px; off[1] = py;
        }
    }
    return best;
}
/// Los puntitos entre q y la ventana que se le pega (del lado side): dónde está la unión y cuánto falta
static void snapFxAt(const UiPanel *q, const UiPanel *g, int side, float a, bool locked) {
    float ax[3], ay[3], n[3]; axesOf(q, ax, ay, n);
    const float K = chromeK(q);
    float across[3], along[3];
    for (int k = 0; k < 3; k++) {
        across[k] = side == 0 ? ax[k] : side == 1 ? -ax[k] : side == 3 ? ay[k] : -ay[k];   // (de q hacia la otra)
        along[k] = side < 2 ? ay[k] : ax[k];
    }
    const float qh = side < 2 ? q->wm / 2 : q->hm / 2, gh = side < 2 ? g->wm / 2 : g->hm / 2;
    const float d[3] = {g->pose.position.x - q->pose.position.x, g->pose.position.y - q->pose.position.y, g->pose.position.z - q->pose.position.z};
    // The marker follows the rendered edge instead of the tangent plane.
    const bool edge=side<2 && q->tv && q->curved && q->radius>.3f;
    const float angle=edge?qh/q->radius:0.f;
    const float reach=edge?q->radius*sinf(angle):qh;
    const float depth=edge?q->radius*(1.f-cosf(angle)):0.f;
    const float gap = edge?0.f:std::max(0.f,dot3(d,across)-qh-gh);
    const float ga = dot3(d, along);   // (la unión va donde las dos se tocan, centrada)
    for (int k = 0; k < 3; k++) {
        g_snapFx.c[k] = (&q->pose.position.x)[k] + across[k] * (reach + gap / 2) + along[k] * ga * 0.5f + n[k] * (depth+.004f);
        g_snapFx.across[k] = across[k]; g_snapFx.along[k] = along[k];
    }
    g_snapFx.len = 0.42f * (side < 2 ? std::min(q->hm, g->hm) : std::min(q->wm, g->wm));
    g_snapFx.gap = gap; g_snapFx.tgt = a; g_snapFx.K = K; g_snapFx.locked = locked;
}
/// Las píldoras de los grupos: debajo de todo el grupo, centradas, un poco más abajo que las barritas de cada ventana
/// (siguen la curva si el grupo está curvado); a su derecha, el puntito que lo curva o lo pone plano
static void groupPillsUpdate() {
    g_groupPills.clear();
    std::map<int, std::vector<UiPanel *>> gs;
    for (UiPanel *p : g_ui) if (glueShown(p)) gs[p->glue].push_back(p);
    for (auto &kv : gs) {
        if (kv.second.size() < 2) continue;
        GroupPill gp; gp.glue = kv.first; gp.lead = kv.second[0];
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (UiPanel *m : kv.second) { x0 = std::min(x0, m->gx - m->wm / 2); x1 = std::max(x1, m->gx + m->wm / 2); y0 = std::min(y0, m->gy - m->hm / 2); y1 = std::max(y1, m->gy + m->hm / 2); }
        gp.K = chromeK(gp.lead);
        const XrPosef P = gluePivot(gp.lead);
        // (VRmin OS: de a dos, debajo de la principal; si la otra está debajo de ella, debajo de esa otra —siempre abajo de la última—)
        float px = (x0 + x1) / 2, py = y0, pm = (y0 + y1) / 2;
        if (UiPanel *mm = groupMain(gp.glue)) {
            // (centrada debajo de la principal; si hay ventanas debajo de ella, debajo de la de más abajo)
            UiPanel *u = mm;
            for (UiPanel *o : kv.second) {
                if (o == mm) continue;
                const bool below = o->gy + o->hm / 2 <= mm->gy - mm->hm / 2 + 0.02f;
                const bool under = fabsf(o->gx - mm->gx) < (o->wm + mm->wm) / 2;   // (se superponen de costado)
                if (below && under && o->gy - o->hm / 2 < u->gy - u->hm / 2) u = o;
            }
            px = mm->gx; py = u->gy - u->hm / 2; pm = mm->gy;
        }
        gp.pose = poseMul(P, glueLocal(px, py - 0.052f * gp.K, g_groupR[gp.glue], g_groupEye[gp.glue]));
        const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
        rotate(gp.pose.orientation, ex, gp.ax); rotate(gp.pose.orientation, ey, gp.ay); rotate(gp.pose.orientation, ez, gp.n);
        gp.c[0] = gp.pose.position.x; gp.c[1] = gp.pose.position.y; gp.c[2] = gp.pose.position.z;
        gp.hw = 0.075f * gp.K; gp.hh = 0.0036f * gp.K;
        gp.up = pm - py + 0.052f * gp.K;   // (de la píldora al medio de las ventanas)
        for (int k = 0; k < 3; k++) gp.dot[k] = gp.c[k] + gp.ax[k] * (gp.hw + 0.024f * gp.K);
        g_groupPills.push_back(gp);
    }
}
/// El puntito de la píldora del grupo: lo curva (como una sola pantalla que te rodea) o lo vuelve a poner plano. Con una
/// animación corta, y acomodándose a tu vista: el medio del grupo te mira y la curva queda centrada en vos.
struct GlueAnim { double t0 = 0; float k0 = 0, k1 = 0; XrPosef P0, P1; struct Bend { int id; float from, to; }; std::vector<Bend> bends; };   // (bends: la curva propia de cada ventana)
static std::map<int, GlueAnim> g_glueAnim;
static XrQuaternionf facing(const float pos[3], const float target[3]);
static void glueToggleCurve(int glue, const float head[3]) {
    UiPanel *lead = nullptr;
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) { lead = m; break; }
    if (!lead) return;
    const float R0 = g_groupR[glue];
    const XrPosef P = gluePivot(lead);
    // la referencia pasa a ser el medio del grupo (así la curva queda pareja de los dos lados)
    float x0 = 1e9f, x1 = -1e9f;
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) { x0 = std::min(x0, m->gx - m->wm / 2); x1 = std::max(x1, m->gx + m->wm / 2); }
    // (el nuevo centro, a la altura de tus ojos: ahí la curva no inclina nada, así no salta al empezar)
    UiPanel *mm = groupMain(glue);
    const float cx = mm ? mm->gx : (x0 + x1) / 2, ey = g_groupEye[glue];   // (de a dos: el centro es la principal)
    const XrPosef Pc = poseMul(P, glueLocal(cx, ey, R0, ey));
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) { m->gx -= cx; m->gy -= ey; }
    g_groupEye[glue] = 0;
    const float dx = Pc.position.x - head[0], dz = Pc.position.z - head[2];
    // Poner plano el grupo pone planas todas sus ventanas, también las que tienen su propia curva (la pantalla ancha o
    // ultra ancha, o una de arriba); al curvarlo, cada una vuelve a la que tenía.
    const bool flatten = R0 > 0.1f || (mm && mm->tv && mm->curveAmt > 0.01f);
    float R1 = flatten ? 0.f : std::min(4.f, std::max(0.6f, sqrtf(dx * dx + dz * dz)));
    GlueAnim an;
    for (UiPanel *m : g_ui) if (m->glue == glue && !m->dead) {
        if (flatten) { if (m->curveAmt > 0.01f) { m->flatFrom = m->curveAmt; an.bends.push_back({m->id, m->curveAmt, 0.f}); } }
        else if (m->flatFrom > 0.01f) {
            an.bends.push_back({m->id, m->curveAmt, m->flatFrom});
            if (m == mm && m->tv) R1 = std::max(0.4f, m->wm / (m->flatFrom * 2.1f));   // (el grupo sigue la curva de la pantalla)
            m->flatFrom = 0;
        }
    }
    an.t0 = nowMs(); an.k0 = R0 > 0.1f ? 1.f / R0 : 0.f; an.k1 = R1 > 0.1f ? 1.f / R1 : 0.f;
    an.P0 = Pc; an.P1 = Pc;
    const float c[3] = {Pc.position.x, Pc.position.y, Pc.position.z};
    an.P1.orientation = facingTilt(c, head);   // (de frente a vos)
    g_glueAnim[glue] = an;
}
static XrQuaternionf qnlerp(const XrQuaternionf &a, XrQuaternionf b, float t);
/// (cada cuadro) las animaciones de curvar o enderezar un grupo
static void glueAnimate() {
    for (auto it = g_glueAnim.begin(); it != g_glueAnim.end();) {
        const GlueAnim &an = it->second;
        float t = (float)std::min(1.0, (nowMs() - an.t0) / 380.0);
        t = t * t * (3 - 2 * t);
        const float k = an.k0 + (an.k1 - an.k0) * t;
        XrPosef P;
        P.position = {an.P0.position.x + (an.P1.position.x - an.P0.position.x) * t, an.P0.position.y + (an.P1.position.y - an.P0.position.y) * t,
                      an.P0.position.z + (an.P1.position.z - an.P0.position.z) * t};
        P.orientation = qnlerp(an.P0.orientation, an.P1.orientation, t);
        g_groupR[it->first] = k > 1e-3f ? 1.f / k : 0.f;
        for (const auto &b : an.bends) for (UiPanel *m : g_ui) if (m->id == b.id && !m->dead) m->curveAmt = b.from + (b.to - b.from) * t;
        glueLayout(it->first, P);
        if (t >= 1.f) {
            for (UiPanel *m : g_ui) if (m->glue == it->first && !m->dead) saveLayout(m);
            it = g_glueAnim.erase(it);
        } else ++it;
    }
}
static XrQuaternionf qnlerp(const XrQuaternionf &a, XrQuaternionf b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    XrQuaternionf q = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    const float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-6f ? XrQuaternionf{q.x / l, q.y / l, q.z / l, q.w / l} : a;
}

#include "window_arc.h"
#include "workspaces.h"
static int uiInput(App &app, XrTime time, const XrView &head, Ray rays[2], std::vector<Bar> &bars) {
    std::lock_guard<std::mutex> lk(g_uiLock);
    int nr = 0;
    int active = -1;          // mano que maneja el puntero de la interfaz
    int hitPanel[2] = {-1, -1}, hitKind[2] = {0, 0};
    float hu[2] = {0, 0}, hv[2] = {0, 0};
    const float *hpos=app.headPos;
    glueAnimate();
    groupPillsUpdate();
    if (app.hp[0].grab < 0 && app.hp[1].grab < 0) g_snapFx.tgt = 0;   // (ya no se mueve ninguna: la línea se apaga)
    int hitGroup[2] = {-1, -1};   // (la píldora de qué grupo toca cada rayo)
    // VRmin OS: el mouse de la Mac (gira un rayo que sale de tu cabeza)
    static float mYaw = 0, mPitch = 0;
    static float mouseOrigin[3]{}; // Fijo en el espacio durante cada salida de la Mac.
    static bool mArmed = false;   // (ya salió de la pantalla de la Mac: si vuelve a tocarla, el mouse vuelve a la Mac)
    static float mTravel = 0;     // (cuánto se movió el mouse desde que entró al visor, en puntos de la Mac)
    static bool mFromMon = false; // (salió por el monitor virtual, no por la pantalla de la Mac)
    static int mFromWin = 0;      // (o por una ventana sacada: su número)
    static float mRad = 0.0008f;  // (cuánto gira el puntero por cada punto que se mueve el mouse)
    static float mDist = 1.3f;    // (a qué distancia se ve el puntero cuando no toca nada: la de la ventana más cercana)
    float mScroll = 0, orbitDelta=0;
    {
        UiPanel *tvp = nullptr;
        for (UiPanel *p : g_ui) if (p->tv && !p->dead && p->placed) tvp = p;
        // (al cambiar la forma de la pantalla de la Mac, su imagen falta unos segundos: el mouse sigue en el visor. Si no vuelve,
        //  se le avisa a la Mac: si no, lo dejaba escondido hasta apretar Escape)
        static double deskSeen = 0;
        if (g_deskVisible || !g_mouseOn) deskSeen = nowMs();
        if (g_mouseOn && (!tvp || g_inGameNow || nowMs() - deskSeen > 10000)) mouseBack(0.5f, 0.5f);
    }
    if (g_mouseOn) {
        std::lock_guard<std::mutex> lk(g_mouseLock);
        if (g_mouseEnterReq) {
            std::copy_n(hpos,3,mouseOrigin);
            g_mouseEnterReq = false; mArmed = false; mTravel = 0;
            // empieza en el borde de la pantalla de la Mac por donde salió (o del monitor virtual)
            float dir[3] = {0, 0, -1};
            bool monHere = false;
            if (g_mouseOnMon) for (UiPanel *p : g_ui) if (p->id == MONITOR_PANEL && !p->dead && p->placed) monHere = true;
            mFromMon = monHere;
            UiPanel *winHere = nullptr;
            if (!monHere && g_mouseWin > 0) for (UiPanel *p : g_ui) if (p->id == g_mouseWin && !p->dead && p->placed) winHere = p;
            mFromWin = winHere ? winHere->id : 0;
            for (UiPanel *p : g_ui) if (winHere ? p == winHere : monHere ? p->id == MONITOR_PANEL && !p->dead && p->placed : p->tv && !p->dead && p->placed) {
                float ax[3], ay[3], n[3]; axesOf(p, ax, ay, n);
                // (un poco afuera del borde por donde salió: justo en el borde, cualquier movimiento chico de la cabeza lo
                //  volvía a apoyar sobre esa pantalla y el mouse volvía a la Mac enseguida)
                const float out = 0.015f;
                const float eu = g_mouseU <= 0.01f ? -out : g_mouseU >= 0.99f ? out : 0.f, ev = g_mouseV <= 0.01f ? -out : g_mouseV >= 0.99f ? out : 0.f;
                const float *R4 = winHere ? p->vrect : g_deskRect;
                float x = monHere ? g_mouseU + eu : R4[0] + (g_mouseU + eu) * (R4[2] - R4[0]);
                float y = monHere ? g_mouseV + ev : R4[1] + (g_mouseV + ev) * (R4[3] - R4[1]);
                float lx = (x - 0.5f) * p->wm, ly = (0.5f - y) * p->hm;
                if (p->curved && p->radius > 0.3f) {   // (pantalla curva, como la ultra ancha: el punto sobre la curva)
                    const float R = p->radius;
                    for (int k = 0; k < 3; k++)
                        dir[k] = (&p->pose.position.x)[k] + n[k] * R + ax[k] * R * sinf(lx / R) - n[k] * R * cosf(lx / R) + ay[k] * ly - hpos[k];
                } else for (int k = 0; k < 3; k++) dir[k] = (&p->pose.position.x)[k] + ax[k] * lx + ay[k] * ly - hpos[k];
            }
            float l = sqrtf(dot3(dir, dir));
            if (l > 1e-3f) { mYaw = atan2f(dir[0], -dir[2]); mPitch = asinf(std::max(-1.f, std::min(1.f, dir[1] / l))); }
            // un punto de la Mac = el ángulo que ocupa un punto de su pantalla en el visor (se siente igual de rápido)
            for (UiPanel *p : g_ui) if (p->tv && !p->dead && p->placed && l > 0.2f)
                mRad = std::min(0.004f, std::max(0.0002f, (p->wm * std::max(0.05f, g_deskRect[2] - g_deskRect[0]) / g_mouseDeskW) / l));
        }
        {   // (registro: cada 2 s, cuánto se movió el mouse y adónde apunta)
            static double lastLog = 0; static float sumX = 0, sumY = 0;
            sumX += fabsf(g_mouseDX); sumY += fabsf(g_mouseDY);
            if (nowMs() - lastLog > 2000) {
                lastLog = nowMs();
                LOGI("VRmin OS mouse: movido %.0f, %.0f puntos · giro %.4f rad/punto · yaw %.2f pitch %.2f", sumX, sumY, mRad, mYaw, mPitch);
                sendLog("VRmin OS: mouse en el visor: movido %.0f, %.0f puntos · yaw %.2f", sumX, sumY, mYaw);
                sumX = sumY = 0;
            }
        }
        mTravel += fabsf(g_mouseDX) + fabsf(g_mouseDY);
        // En el visor todo queda más lejos que en la pantalla de la Mac: va más rápido, y más todavía si lo movés rápido
        const float quick = mRad * (1.2f + std::clamp((hypotf(g_mouseDX, g_mouseDY) - 6.f) / 30.f, 0.f, 1.f) * .4f);
        mYaw += g_mouseDX * quick; mPitch -= g_mouseDY * quick;
        mPitch = std::max(-1.2f, std::min(1.2f, mPitch));
        mYaw = remainderf(mYaw, 6.2831853f);
        // el puntero nunca se pierde: se mueve libre por la zona que ocupan todas las ventanas juntas (con un poquito
        // de margen), así cruza los huecos entre ventanas aunque estén a distintas distancias. Los bordes se miden con
        // puntos reales de cada ventana (sus esquinas y los medios de sus lados, o su curva), no con aproximaciones.
        if(windowArc::engaged){
            const float center=atan2f(windowArc::forward[0],-windowArc::forward[2]);
            mYaw=center+std::clamp(remainderf(mYaw-center,6.2831853f),-1.26f,1.26f);
            mPitch=std::clamp(mPitch,-.52f,.40f);
        } else {
            float y0 = 1e9f, y1 = -1e9f, p0 = 1e9f, p1 = -1e9f;
            float bestE = 1e9f, nearL = mDist;
            for (UiPanel *p : g_ui) {
                if (p->dead || p->closeAt > 0 || !p->ready || !p->placed || !panelShown(p) || p->hud || hiddenByLoading(p)) continue;
                if (g_inGameNow && !panelInGame(p)) continue;
                float ax[3], ay[3], n[3]; axesOf(p, ax, ay, n);
                const float P[3] = {p->pose.position.x, p->pose.position.y, p->pose.position.z};
                float op[3] = {P[0] - mouseOrigin[0], P[1] - mouseOrigin[1], P[2] - mouseOrigin[2]};
                float l = sqrtf(dot3(op, op));
                if (l < 0.2f) continue;
                const bool cur = p->curved && p->radius > 0.3f;
                // (margen amplio, unos 15° más allá de las ventanas: cerca de los bordes de una app no hay ninguna fuerza;
                //  solo frena bastante más afuera, para que el puntero no se pierda)
                const float R = p->radius, m = std::max(0.30f, 0.27f * l), bar = noBarOs(p) ? 0.f : 0.04f * chromeK(p);
                const float hx = p->wm / 2 + m, top = p->hm / 2 + m, bot = -(p->hm / 2 + m + bar);
                float py0 = 1e9f, py1 = -1e9f, pp0 = 1e9f, pp1 = -1e9f;
                for (int i = 0; i <= 4; i++) for (int j = 0; j <= 2; j++) {
                    float lx = -hx + hx * 0.5f * i, ly = bot + (top - bot) * 0.5f * j, q[3];
                    for (int k = 0; k < 3; k++)
                        q[k] = (cur ? P[k] + n[k] * R + ax[k] * R * sinf(lx / R) - n[k] * R * cosf(lx / R) : P[k] + ax[k] * lx) + ay[k] * ly - mouseOrigin[k];
                    float ql = sqrtf(dot3(q, q));
                    if (ql < 1e-3f) continue;
                    float yy = remainderf(atan2f(q[0], -q[2]) - mYaw, 6.2831853f), pp = asinf(std::max(-1.f, std::min(1.f, q[1] / ql)));
                    py0 = std::min(py0, yy); py1 = std::max(py1, yy); pp0 = std::min(pp0, pp); pp1 = std::max(pp1, pp);
                }
                y0 = std::min(y0, py0); y1 = std::max(y1, py1); p0 = std::min(p0, pp0); p1 = std::max(p1, pp1);
                // la ventana más cercana adonde apunta: a esa distancia se ve el puntero cuando no toca nada
                float ey = std::max(0.f, std::max(py0, -py1)), ep = std::max(0.f, std::max(pp0 - mPitch, mPitch - pp1));
                float e = ey * ey + ep * ep;
                if (e < bestE) { bestE = e; nearL = l; }
            }
            // sobre una ventana (o su barrita, su puntito o sus esquinas) no hay ningún límite: el puntero va libre
            bool onWin = false;
            {
                const float cpch = cosf(mPitch), d[3] = {sinf(mYaw) * cpch, sinf(mPitch), -cosf(mYaw) * cpch};
                for (UiPanel *p : g_ui) {
                    if (onWin || p->dead || p->closeAt > 0 || !p->ready || !p->placed || !panelShown(p) || p->hud || hiddenByLoading(p)) continue;
                    float t, u, v;
                    if (hitUi(p, mouseOrigin, d, t, u, v) > 0) onWin = true;
                }
            }
            if (!onWin && !g_mouseBtn && y0 < y1 && p0 < p1) {
                mYaw += std::max(y0, std::min(y1, 0.f));
                mPitch = std::max(p0, std::min(p1, mPitch));
                mYaw = remainderf(mYaw, 6.2831853f);
                mDist += (nearL - mDist) * 0.25f;   // (suave: no salta de una distancia a otra)
            }
        }
        g_mouseDX = g_mouseDY = 0;
        mScroll = g_mouseScroll; g_mouseScroll = 0;
        orbitDelta=g_orbitDelta; g_orbitDelta=0;
    }
    // (rays se llena más abajo: acá todavía no dice que el puntero es el del mouse. hover es la ventana del cuadro anterior)
    if (const int sp = g_swipePanel.load(); orbitDelta != 0 && sp >= 0 && g_mouseOn && app.hp[app.activeHand].hover == sp) {
        javaPointer(sp, 6, 0, 0, orbitDelta); orbitDelta = 0;
    }
    workspace::update(app,hpos,orbitDelta);
    for (int h = 1; h >= 0; h--) {   // la derecha tiene prioridad
        XrSpaceLocation a{XR_TYPE_SPACE_LOCATION};
        if (g_inGameNow && g_wristSide==h) continue;
        // Con el control: su rayo. Sin control (seguimiento de manos): el rayo de la mano, y pellizcar es hacer clic
        bool ctl = XR_SUCCEEDED(xrLocateSpace(app.aimSpace[h], app.space, time, &a)) &&
                   (a.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && (a.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
        if (handSource[h].parked && g_mixedHands && g_simulState==1) ctl=false;
        bool byHand = !ctl && freeHand(h) && g_rh.h[h].aimValid;
        const bool mouseHere = g_mouseOn && h == app.activeHand;   // (el mouse usa el lugar de la mano del láser, aunque el control esté apagado)
        if (!ctl && !byHand && !mouseHere) continue;
        // Explicit pinch takes over from a parked Mac pointer, never during a drag.
        if(byHand && g_mouseOn && !g_mouseBtn && g_tearId.load()<0 &&
           g_rh.h[h].pinch>.78f && nowMs()>g_typingUntil.load()-2100.) {
            mouseBack(g_mouseU,g_mouseV,mFromMon,mFromWin);
            app.hp[h].trig=true;
            app.activeHand=h;
            continue;
        }
        // con el mouse de la Mac: las manos no apuntan (así no confunden ni hacen clic sin querer)
        if (byHand && !mouseHere && g_mouseOn) {
            App::HandPtr &hq = app.hp[h];
            if (hq.down >= 0) { javaPointer(hq.down, 3, 0, 0, 0); hq.down = -1; }
            hq.grab = -1; hq.trig = false;
            continue;
        }
        if (byHand) a.pose = g_rh.h[h].aim;
        // VRmin OS: mirar y pellizcar (como en visionOS; el Quest 3 no sigue los ojos: va al centro de lo que mira el visor).
        // Al pellizcar, el punto queda donde mirabas y lo mueve tu mano (para arrastrar o deslizar sin mover la cabeza)
        const bool gazeHere = byHand && !mouseHere && g_gaze.load();
        if (gazeHere) {
            static bool held[2] = {false, false};
            static XrQuaternionf head0[2], aim0[2];
            // (Quest Pro, con el permiso: hacia donde miran tus ojos; si no, el centro de la vista)
            XrPosef look = head.pose;
            if (app.gazeSpace && g_eyeAllowed) {
                XrSpaceLocation gl{XR_TYPE_SPACE_LOCATION};
                if (XR_SUCCEEDED(xrLocateSpace(app.gazeSpace, app.space, time, &gl)) && (gl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
                    (gl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) look = gl.pose;
            }
            const float pn = g_rh.h[h].pinch;
            if (!held[h] && pn > 0.5f) { held[h] = true; head0[h] = look.orientation; aim0[h] = g_rh.h[h].aim.orientation; }
            else if (held[h] && pn < 0.3f) held[h] = false;
            a.pose.position = look.position;
            a.pose.orientation = held[h] ? qmulq(qmulq(g_rh.h[h].aim.orientation, qconj(aim0[h])), head0[h]) : look.orientation;
        }
        // con el control: si apretás su gatillo mientras usás el mouse, el mouse vuelve a la Mac (manda el control)
        if (mouseHere && ctl && getFloat(app, app.aTrigger, h) > 0.7f) { mouseBack(g_mouseU, g_mouseV); continue; }
        if (mouseHere) { a.pose = head.pose; byHand = false; }
        Ray &r = rays[nr++];
        r.o[0] = a.pose.position.x; r.o[1] = a.pose.position.y; r.o[2] = a.pose.position.z;
        const float fw[3] = {0, 0, -1};
        rotate(a.pose.orientation, fw, r.d);
        r.mouse = mouseHere;
        r.gaze = gazeHere;
        if (mouseHere) { std::copy_n(mouseOrigin,3,r.o); r.d[0] = sinf(mYaw) * cosf(mPitch); r.d[1] = sinf(mPitch); r.d[2] = -cosf(mYaw) * cosf(mPitch); }
        r.len = mouseHere ? mDist : 2.5f; r.hit = false;
        r.hand = h; r.pose = a.pose;
        App::HandPtr &hp = app.hp[h];
        float trigV = byHand ? g_rh.h[h].pinch : getFloat(app, app.aTrigger, h);
        if (r.mouse) trigV = (g_mouseBtn & 1) && g_tearId.load() < 0 ? 1.f : 0.f;   // (el botón izquierdo del mouse; trayendo una ventana, todavía no)
        r.trig = trigV;
        // Keep the rest point from the last key, not from the end of the 2.5s keyboard fade.
        if (byHand) {
            static bool rest[2]={};
            static float restP[2][3],vis[2]={1,1};
            static double visAt[2]={}, activity[2]={};
            const double now=nowMs();
            double movedAt; { std::lock_guard<std::mutex> cl(g_curLock); movedAt=g_cur.on?g_cur.movedAt:0; }
            const double typedAt=g_typingUntil.load()-2500.;
            const double latest=std::max(movedAt,typedAt);
            const auto &hand=g_rh.h[h].aim.position;
            if(latest>activity[h]) {
                activity[h]=latest; rest[h]=true;
                restP[h][0]=hand.x; restP[h][1]=hand.y; restP[h][2]=hand.z;
            }
            float dx=hand.x-restP[h][0], dy=hand.y-restP[h][1], dz=hand.z-restP[h][2];
            if(trigV>.35f || now>std::max(movedAt+850.,typedAt+3200.) || dy>.035f || dx*dx+dy*dy+dz*dz>.065f*.065f)
                rest[h]=false;
            const float dt = visAt[h] > 0 ? (float)std::min(0.1, (now - visAt[h]) / 1000.0) : 0.f;
            visAt[h] = now;
            vis[h] = rest[h] ? std::max(0.f, vis[h] - dt / 0.2f) : std::min(1.f, vis[h] + dt / 0.12f);
            r.alpha = vis[h] * vis[h] * (3.f - 2.f * vis[h]);
        }
        r.quiet = byHand && r.alpha < 0.01f;
        r.squeeze = getFloat(app, app.aSqueeze, h);
        r.trigTouch = getBool(app, app.aTrigTouch, h);
        r.thumbTouch = getBool(app, app.aStickTouch, h) || getBool(app, app.aATouch, h) || getBool(app, app.aBTouch, h);
        bool pressed = !hp.trig && trigV > 0.7f, released = hp.trig && trigV < 0.3f;
        if (pressed) hp.trig = true;
        if (released) hp.trig = false;
        // VRmin OS: la ventana de la Mac que arrastraste al visor: apenas existe, aparece en la punta del puntero y
        // queda agarrada (se ve transparente mientras la llevás); al soltar el botón queda ahí
        if (r.mouse && g_tearId.load() >= 0) {
            UiPanel *tp = nullptr;
            for (UiPanel *p : g_ui) if (p->id == g_tearId.load() && !p->dead) tp = p;
            if (tp) {
                // (a la distancia de la pantalla de la Mac —a 1,3 m quedaba delante de ella, tapándola— y agarrada de su
                //  barra de arriba, como la agarrabas en la Mac: la ventana cuelga debajo del puntero)
                float T = 1.3f;
                for (UiPanel *q : g_ui) if (q->tv && !q->dead) {
                    const float dx = q->pose.position.x - r.o[0], dy = q->pose.position.y - r.o[1], dz = q->pose.position.z - r.o[2];
                    T = std::min(3.f, std::max(0.8f, sqrtf(dx * dx + dy * dy + dz * dz)));
                }
                const float up[3] = {0, 1, 0};
                float ay[3]; rotate(tp->pose.orientation, up, ay);
                const float hang = std::max(0.f, tp->hm * 0.5f - 0.03f);
                const float right[3] = {1, 0, 0};
                float ax[3]; rotate(tp->pose.orientation, right, ax);
                const float u = std::clamp(g_tearX.load(), 0, 1000) * 0.001f;
                const float across = (0.5f - (tp->vrect[0] + u * (tp->vrect[2] - tp->vrect[0]))) * tp->wm;
                float offset[3];
                for (int a = 0; a < 3; a++) offset[a] = ax[a] * across - ay[a] * hang;
                tp->pose.position = {r.o[0] + r.d[0] * T + offset[0], r.o[1] + r.d[1] * T + offset[1], r.o[2] + r.d[2] * T + offset[2]};
                if (g_mouseBtn & 1) {
                    if (hp.down >= 0) { javaPointer(hp.down, 3, 0, 0, 0); hp.down = -1; }
                    hp.trig = true; hp.grabGroup = false; hp.snapTo = -1;
                    hp.grab = tp->id; hp.grabT = hp.grabT0 = T;
                    hp.reach0 = sqrtf((r.o[0] - hpos[0]) * (r.o[0] - hpos[0]) + (r.o[1] - hpos[1]) * (r.o[1] - hpos[1]) + (r.o[2] - hpos[2]) * (r.o[2] - hpos[2]));
                    hp.gw0 = tp->wm; hp.gh0 = tp->hm;
                    hp.gd0 = std::max(.1f,T);
                    for (int a = 0; a < 3; a++) hp.off[a] = offset[a];
                } else saveLayout(tp);
                sendLog("Ventana de la Mac traída al visor (%x)", tp->id);
                g_tearId = -1;
            } else if (nowMs() > g_tearUntil.load()) g_tearId = -1;
        }
        XrVector2f stick = byHand || r.mouse ? XrVector2f{0, 0} : getVec2(app, app.aStick, h);
        if (h == 0 && r.squeeze > 0.6f) stick = {0, 0};   // (grip izquierdo apretado: el joystick es la perilla)

        // Un solo láser: el gatillo de la otra mano se lo pasa a esa mano (ese apretón no hace clic)
        if (h != app.activeHand) {
            if (pressed) {
                App::HandPtr &old = app.hp[app.activeHand];
                if (old.down >= 0) { javaPointer(old.down, 3, 0, 0, 0); old.down = -1; }
                old.grab = -1;
                app.activeHand = h;
            }
            continue;
        }

        if(windowArc::engaged){
            float u=0,v=0;
            int id=windowArc::raycast(r,u,v);
            windowArc::hover=id;
            if(fabsf(stick.x)<.3f) windowArc::stickHeld=false;
            if(!windowArc::stickHeld && fabsf(stick.x)>.7f){
                windowArc::offset+=stick.x>0?1:-1;
                windowArc::stickHeld=true;
            }
            if(id==ARC_ID){
                active=h; hitPanel[h]=id; hitKind[h]=1; hu[h]=u; hv[h]=v;
            }
            if(r.mouse && fabsf(mScroll)>.5f && nowMs()>windowArc::wheelAt){
                windowArc::offset+=mScroll>0?1:-1;
                windowArc::wheelAt=nowMs()+230;
            }
            if(pressed && !windowArc::closing){
                uiPulse(h,.18f,10);
                if(id==ARC_ID){
                    javaPointer(id,1,u,v,0);
                    javaPointer(id,3,u,v,0);
                } else {
                    if(id>=0) windowArc::choose(app,id);
                    windowArc::exitView();
                }
            }
            continue;
        }
        // VRmin OS: cambiando el tamaño desde una esquina (mantiene la forma)
        if (hp.resize >= 0) {
            UiPanel *g = nullptr;
            for (UiPanel *p : g_ui) if (p->id == hp.resize && !p->dead) g = p;
            if (!g || released) { if (g) { for(auto *m:g_ui) if(!m->dead && (m==g || (g->glue && m->glue==g->glue))) saveLayout(m); if (g->freeform) javaPanelCrop(g->id, g->cw, g->ch); } undoKeepIfChanged(); hp.resize = -1; }
            else {
                auto &gesture=resizeGesture[h];
                bool grouped=g->glue && gesture.group==g->glue && !gesture.nodes.empty();
                // Measure against the starting plane so moving the center never feeds back into the drag.
                if(grouped) g->pose=gesture.pose;
                float ax[3], ay[3], n[3]; axesOf(g, ax, ay, n);
                float den = dot3(r.d, n);
                if (fabsf(den) > 1e-4f) {
                    float co[3] = {g->pose.position.x - r.o[0], g->pose.position.y - r.o[1], g->pose.position.z - r.o[2]};
                    float t = dot3(co, n) / den;
                    float q[3] = {r.o[0] + r.d[0] * t - g->pose.position.x, r.o[1] + r.d[1] * t - g->pose.position.y, r.o[2] + r.d[2] * t - g->pose.position.z};
                    float l = fabsf(dot3(q, ax));
                    if (g->curved && g->radius > 0.3f) l = fabsf(curvedArc(g, r.o, r.d));   // (sobre la curva, como al agarrarla)
                    if (t > 0 && g->freeResize && g->mpp > 0) {
                        float ly = dot3(q, ay);   // (negativo: debajo del centro)
                        float top = (grouped ? gesture.height : g->hm) / 2;
                        int ncw = std::min(g->w, std::max(240, (int)lroundf(2 * l / g->mpp))) & ~1;
                        int nch = std::min(g->h, std::max(200, (int)lroundf((top - ly) / g->mpp))) & ~1;
                        float nhm = nch * g->mpp, sh = top - nhm / 2;   // (el centro baja o sube para que el borde de arriba no se mueva)
                        g->pose.position.x += ay[0] * sh; g->pose.position.y += ay[1] * sh; g->pose.position.z += ay[2] * sh;
                        g->cw = ncw; g->ch = nch; g->wm = ncw * g->mpp; g->hm = nhm;
                        if (nowMs() - g->cropSentAt > 100) { g->cropSentAt = nowMs(); javaPanelCrop(g->id, g->cw, g->ch); }
                    } else if (t > 0 && hp.resL0 > 0.02f) {
                        float nw = std::min(6.f, std::max(0.25f, hp.resW0 * l / hp.resL0));
                        g->hm *= nw / g->wm; g->wm = nw;
                        if (g->freeform && g->cw > 0) g->mpp = g->wm / g->cw;   // (recortada: el recorte se agranda igual)
                        if (hp.resR0 > 0.3f && g->curveAmt > 0.01f) g->curveAmt = std::min(1.f, g->wm / (hp.resR0 * 2.1f));   // (la curva sigue centrada en vos)
                    }
                    r.len = std::max(0.1f, t);
                }
                if(grouped) gesture.apply(g->wm-hp.resW0,g->hm-gesture.height);
                r.hit = true; hitPanel[h] = g->id; hitKind[h] = 4;
                continue;
            }
        }
        // Moviendo una ventana: sigue al rayo (el joystick la acerca o la aleja)
        if (hp.grab >= 0) {
            UiPanel *g = nullptr;
            for (UiPanel *p : g_ui) if (p->id == hp.grab && !p->dead) g = p;
            if (!g || released) {
                if (g && g->id == WIDGET_BASE_ID + 0x87) { for (UiPanel *q : g_ui) if (windowLike(q) && !q->pinned) saveLayout(q); }   // (todas quedan donde las dejaste)
                else if (g && hp.grabGroup) { for (UiPanel *q : g_ui) if (q->glue == hp.glue && !q->dead) saveLayout(q); }
                else if (g) {
                    // VRmin OS: soltada en el lugar justo: queda pegada (se suma al grupo de la otra, o arman uno nuevo)
                    UiPanel *q = nullptr;
                    for (UiPanel *x : g_ui) if (x->id == hp.snapTo && !x->dead) q = x;
                    if (q && gluable(q)) {
                        if (!q->glue) {
                            // un grupo nuevo: la otra es su referencia; uno al lado del otro, ya un poco curvado (te rodea)
                            q->glue = g_glueNext++; q->gx = q->gy = 0;
                            const float dx = q->pose.position.x - hpos[0], dz = q->pose.position.z - hpos[2];
                            g_groupR[q->glue] = hp.snapSide < 2 ? std::min(4.f, std::max(0.6f, sqrtf(dx * dx + dz * dz))) : 0.f;
                        }
                        if(hp.snapSide<2) {
                            const UiPanel *screen=q->tv?q:g->tv?g:nullptr;
                            if(screen && screen->curved && screen->radius>.3f)
                                g_groupR[q->glue]=screen->radius;
                        }
                        g->glue = q->glue; g->gx = q->gx + hp.snapOff[0]; g->gy = q->gy + hp.snapOff[1];
                        glueLayout(g->glue, gluePivot(q));
                        if(auto *root=groupMain(g->glue)) {
                            auto &v=root->pose.position;
                            float center[]={v.x,v.y,v.z};
                            root->pose.orientation=facingTilt(center,hpos);
                            glueLayout(root->glue,gluePivot(root));
                        }
                        for (UiPanel *m : g_ui) if (m->glue == g->glue && !m->dead) saveLayout(m);
                        g_snapFx.pop = 1.f;   // (los puntitos destellan al pegarse)
                    }
                    saveLayout(g);
                }
                g_snapFx.tgt = 0;
                g_moveAllHeld = false;
                undoKeepIfChanged();
                hp.grab = -1; hp.grabGroup = false; hp.snapTo = -1; g_snapSaid = -1;
            }
            else {
                // VRmin OS, como visionOS:
                //  · acercar o alejar el control (o la mano) de tu cabeza tira o empuja la ventana, amplificado (y el joystick también)
                //  · la ventana sigue con un poco de suavidad (no salta) y siempre gira para mirarte
                static XrTime lastMove = 0;
                float mdt = lastMove ? std::min(0.05f, (time - lastMove) * 1e-9f) : 0.011f;
                lastMove = time;
                hp.grabT0 = std::min(8.f, std::max(0.5f, hp.grabT0 * (1.f + stick.y * 0.02f)));
                // (agarrada con el mouse por la píldora: la ruedita la aleja o la acerca; solo mientras la agarrás)
                if (r.mouse && fabsf(mScroll) > 0.01f) {
                    hp.grabT0 = std::min(8.f, std::max(0.5f, hp.grabT0 * expf(-mScroll * 0.012f)));
                    mScroll = 0;
                }
                float reach = sqrtf((r.o[0] - hpos[0]) * (r.o[0] - hpos[0]) + (r.o[1] - hpos[1]) * (r.o[1] - hpos[1]) + (r.o[2] - hpos[2]) * (r.o[2] - hpos[2]));
                hp.grabT = std::min(8.f, std::max(0.5f, hp.grabT0 * expf((reach - hp.reach0) * 3.f)));
                const bool autoSize = g_distanceScale.load() && !hp.grabGroup && !g->parent && !g->hud &&
                                      g->id != WIDGET_BASE_ID+0x87 && hp.gw0>0 && hp.gh0>0 && hp.gd0>0 && windowLike(g);
                const float scale = autoSize ? std::clamp(hp.grabT/hp.gd0, std::min(1.f,.25f/hp.gw0), std::max(1.f,6.f/hp.gw0)) : 1.f;
                float tgt[3];
                for(int a=0;a<3;a++) tgt[a]=r.o[a]+r.d[a]*hp.grabT+hp.off[a]*scale;
                float k = std::min(1.f, mdt * 16.f);
                if (autoSize) {
                    g->wm += (hp.gw0*scale-g->wm)*k;
                    g->hm = g->wm*hp.gh0/hp.gw0;
                    if ((g->freeform || g->freeResize) && g->cw>0) g->mpp=g->wm/g->cw;
                }
                if (hp.grabGroup) {
                    float factor=1.f;
                    if(g_distanceScale.load()) {
                        float requested=std::clamp(hp.grabT/hp.gd0,hp.minScale,hp.maxScale);
                        hp.groupScale+=(requested-hp.groupScale)*k;
                        factor=hp.groupScale;
                        g_groupR[hp.glue]=hp.groupRadius*factor;
                        for(auto &base:hp.groupInitial) for(auto *m:g_ui)
                            if(m->id==base.id && !m->dead && m->glue==hp.glue) {
                                m->wm=base.wm*factor; m->hm=base.hm*factor;
                                m->gx=base.gx*factor; m->gy=base.gy*factor;
                                if((m->freeform || m->freeResize) && m->cw>0) m->mpp=m->wm/m->cw;
                            }
                    }
                    // VRmin OS: la píldora del grupo: el grupo entero sigue al rayo como una sola ventana (y te mira)
                    for (int a = 0; a < 3; a++) hp.gpv[a] += (tgt[a] - hp.gpv[a]) * k;
                    // (el grupo te mira desde el medio —su píldora—, girando de a poco)
                    // (mirándote desde el medio de las ventanas, no desde la píldora: si no, quedaban inclinadas)
                    float mo[3]; rotate(qmulq(hp.gpq, qconj(hp.gpq0)), hp.gMid, mo);
                    for(float &x:mo) x*=factor;
                    const float mid[3] = {hp.gpv[0] + mo[0], hp.gpv[1] + mo[1], hp.gpv[2] + mo[2]};
                    hp.gpq = qnlerp(hp.gpq, facingTilt(mid, hpos), k);
                    const XrQuaternionf pq = hp.gpq;
                    for (auto &mr : hp.gRel) for (UiPanel *m : g_ui) if (m->id == mr.first && !m->dead) {
                        float o[3]; const float rp[3] = {mr.second.position.x, mr.second.position.y, mr.second.position.z};
                        rotate(pq, rp, o);
                        for(float &x:o) x*=factor;
                        m->pose.position = {hp.gpv[0] + o[0], hp.gpv[1] + o[1], hp.gpv[2] + o[2]};
                        m->pose.orientation = qmulq(pq, mr.second.orientation);
                    }
                    r.len = hp.grabT; r.hit = true;
                    hitPanel[h] = g->id; hitKind[h] = 6;
                    continue;
                }
                float pos[3] = {g->pose.position.x + (tgt[0] - g->pose.position.x) * k, g->pose.position.y + (tgt[1] - g->pose.position.y) * k,
                                g->pose.position.z + (tgt[2] - g->pose.position.z) * k};
                g_moveAllHeld = g->id == WIDGET_BASE_ID + 0x87;
                if (g->id == WIDGET_BASE_ID + 0x87) {
                    // VRmin OS: la píldora de abajo mueve todas las ventanas juntas (menos las fijadas): lo que gira a tu
                    // alrededor, sube o baja y se aleja o acerca la píldora, lo hacen todas
                    float o0[3] = {g->pose.position.x - hpos[0], g->pose.position.y - hpos[1], g->pose.position.z - hpos[2]};
                    float o1[3] = {pos[0] - hpos[0], pos[1] - hpos[1], pos[2] - hpos[2]};
                    float r0 = sqrtf(o0[0] * o0[0] + o0[2] * o0[2]), r1 = sqrtf(o1[0] * o1[0] + o1[2] * o1[2]);
                    const float py0 = atan2f(o0[0], -o0[2]), py1 = atan2f(o1[0], -o1[2]);
                    float dyaw = remainderf(py1 - py0, 6.2831853f);
                    float dy = o1[1] - o0[1], dr = r1 - r0;
                    for (UiPanel *q : g_ui) {
                        if (q == g || q->parent || q->hud || q->dead || q->pinned || !windowLike(q)) continue;
                        float qx = q->pose.position.x - hpos[0], qz = q->pose.position.z - hpos[2];
                        // girar alrededor de tu cabeza (para el mismo lado que la píldora); al alejar o acercar, todas se
                        // corren lo mismo y quedan a la misma distancia entre sí (en metros): ni se separan ni se enciman
                        float d0 = sqrtf(qx * qx + qz * qz), d = std::max(0.4f, d0 + dr);
                        float rel = remainderf(atan2f(qx, -qz) - py0, 6.2831853f) * (d0 / d);
                        float ang = py1 + rel;
                        dyaw = ang - atan2f(qx, -qz);   // (lo que giró esta ventana: su orientación gira lo mismo)
                        q->pose.position.x = hpos[0] + sinf(ang) * d;
                        q->pose.position.z = hpos[2] - cosf(ang) * d;
                        q->pose.position.y += dy;
                        // su orientación gira lo mismo (no se la fuerza a mirarte: así quedan como estaban acomodadas)
                        XrQuaternionf rq = {0, -sinf(dyaw / 2), 0, cosf(dyaw / 2)};
                        q->pose.orientation = qmulq(rq, q->pose.orientation);
                    }
                }
                g->pose.position = {pos[0], pos[1], pos[2]};
                g->pose.orientation = facingTilt(pos, hpos);
                // VRmin OS: cerca del borde de otra ventana, los puntitos; en el lugar justo, el control vibra (se pega al soltarla)
                {   // (diagnóstico: al arrancar no se pegaba ninguna, después de un juego sí. Una vez por agarre se anota por qué)
                    if (g_snapSaid != g->id) {
                        g_snapSaid = g->id;
                        auto why = [](const UiPanel *p) {
                            static char b[96];
                            snprintf(b, sizeof b, "wl%d pl%d rd%d pin%d sh%d cv%d/%.2f tv%d fix%d", windowLike(p), p->placed, p->ready, p->pinned,
                                     panelShown(p), p->curved, p->curveAmt, p->tv, fixedScreenEnv());
                            return std::string(b);
                        };
                        sendLog("Pegar: agarrada %x (%s)", g->id, why(g).c_str());
                        const float ez[3] = {0, 0, 1};
                        float gn[3]; rotate(facingTilt(tgt, hpos), ez, gn);
                        for (UiPanel *q : g_ui) if (q != g && windowLike(q)) {
                            float ax[3], ay[3], n[3]; axesOf(q, ax, ay, n);
                            const float d[3] = {tgt[0] - q->pose.position.x, tgt[1] - q->pose.position.y, tgt[2] - q->pose.position.z};
                            sendLog("Pegar:   otra %x (%s) dir %.2f lx %.2f ly %.2f lz %.2f", q->id, why(q).c_str(), dot3(gn, n), dot3(d, ax), dot3(d, ay), dot3(d, n));
                        }
                    }
                }
                if (g->id != WIDGET_BASE_ID + 0x87 && gluable(g)) {
                    int side = 0; float e = 0; XrPosef P;
                    float off[2] = {0, 0};
                    UiPanel *q = snapFind(g, tgt, facingTilt(tgt, hpos), side, e, P, off);
                    const float lockD = SNAP_LOCK * chromeK(g);
                    const bool same = q && q->id == hp.snapTo && side == hp.snapSide;
                    const bool lock = q && e < (same ? lockD * 1.8f : lockD);   // (para despegarla hay que alejarla un poco más)
                    if (lock && !same) uiPulse(h, 0.5f, 22);   // (ya se puede pegar)
                    // (no se mueve sola: el control vibra y los puntitos laten; se pega recién al soltarla)
                    hp.snapTo = lock ? q->id : -1; hp.snapSide = side; hp.snapOff[0] = off[0]; hp.snapOff[1] = off[1];
                    if (q) snapFxAt(q, g, side, lock ? 1.f : 0.25f + 0.55f * (1.f - std::min(1.f, (e - lockD) / (SNAP_NEAR - lockD))), lock);
                    else g_snapFx.tgt = 0;
                }
                r.len = hp.grabT; r.hit = true;
                hitPanel[h] = g->id; hitKind[h] = 2;
                continue;
            }
        }
        // Los avisos se componen por encima de los paneles. El clic respeta ese mismo orden.
        const bool closingMac=g_dialogUnder.load()!=0 && std::any_of(g_ui.begin(),g_ui.end(),[](UiPanel *d){
            return d->id==WIDGET_BASE_ID+0x85 && !d->dead && !d->closeAt;
        });
        float best = 1e9f, noTouchT = 1e9f;
        for (UiPanel *p : g_ui) {
            if (p->dead || p->closeAt > 0 || !p->ready || !p->placed || !panelShown(p) || p->hud) continue;   // (cerrándose: ya no se toca)
            if (g_inGameNow && g_wristSide>=0 && p->id!=WRIST_MENU_ID) continue;
            if (g_inGameNow && !panelInGame(p)) continue;
            if (hiddenByLoading(p)) continue;
            if(closingMac && p->id!=WIDGET_BASE_ID+0x85) continue;
            // (el menú de VRmin abierto sobre la pantalla principal es un menú: ahí el láser siempre toca)
            const bool menuOnTv = p->tv && !g_deskVisible;
            if (!r.mouse && !closingMac && g_laserNoTouch && !(g_inGameNow && panelInGame(p)) && p->id != WRIST_MENU_ID && p->id != GAME_MENU_ID && p->id != KEYBOARD_ID && !menuOnTv) continue;   // solo el menú
            float t, u, v;
            int k = hitUi(p, r.o, r.d, t, u, v);
            // (la pantalla fija y una pantalla sin toque igual muestran sus botones al apuntarles: así se puede volver a activar el toque)
            if (k == 2 && !p->parent && p->tv && fixedScreenEnv()) markHot(p->id);
            if (k == 2 && (p->parent || (p->tv && fixedScreenEnv()))) k = 0;   // las barras de botones y la pantalla principal fija no se mueven
            if (k == 1 && p->noTouch && !menuOnTv) { if (t < noTouchT) noTouchT = t; k = 0; markHot(p->id); }
            // VRmin OS, como en visionOS: la pantalla de la Mac se maneja con el mouse y el teclado de la Mac; el láser no la
            // toca (su barrita, el puntito y las esquinas sí)
            if (k == 1 && ((p->tv && g_deskVisible) || p->macScreen) && !p->inGame && !r.mouse) { if (t < noTouchT) noTouchT = t; k = 0; markHot(p->id); }   // el láser no toca esta pantalla (se puede mover igual, y su barra se usa)
            if (k && t < best) { best = t; hitPanel[h] = p->id; hitKind[h] = k; hu[h] = u; hv[h] = v; }
        }
        // VRmin OS: la píldora de un grupo de ventanas pegadas
        for (int gi = 0; !closingMac && gi < (int)g_groupPills.size(); gi++) {
            const GroupPill &gp = g_groupPills[gi];
            const float dn = dot3(r.d, gp.n);
            if (fabsf(dn) < 1e-4f) continue;
            const float co[3] = {gp.c[0] - r.o[0], gp.c[1] - r.o[1], gp.c[2] - r.o[2]};
            const float t = dot3(co, gp.n) / dn;
            if (t <= 0 || t >= best) continue;
            const float q[3] = {r.o[0] + r.d[0] * t - gp.c[0], r.o[1] + r.d[1] * t - gp.c[1], r.o[2] + r.d[2] * t - gp.c[2]};
            const float qx = dot3(q, gp.ax), qy = dot3(q, gp.ay), dx = qx - (gp.hw + 0.024f * gp.K);
            if (sqrtf(dx * dx + qy * qy) <= 0.014f * gp.K) { best = t; hitPanel[h] = gp.lead->id; hitKind[h] = 7; hitGroup[h] = gi; }   // (su puntito: curvar)
            else if (fabsf(qx) <= gp.hw + 0.01f * gp.K && fabsf(qy) <= 0.016f * gp.K) {
                best = t; hitPanel[h] = gp.lead->id; hitKind[h] = 6; hitGroup[h] = gi;
            }
        }
        if (hitPanel[h] >= 0) { r.len = best; r.hit = hitKind[h] == 1; markHot(hitPanel[h]); }
        // VRmin OS: sin tocar nada, el puntito de la mano o del control queda a la distancia de lo último que tocó (a 2,5 m
        // se iba lejos de golpe y parecía desconectado); el del mouse ya hace lo mismo
        if (!r.mouse) {
            static float lastD[2] = {1.3f, 1.3f};
            if (hitPanel[h] >= 0) lastD[h] = r.len;
            else { lastD[h] = std::min(3.f, std::max(0.5f, lastD[h])); r.len = lastD[h]; }
        }
        // Apuntando a una pantalla que el láser no toca (y no a algo delante, como su barra o un menú): el láser no se ve
        // (un menú o una barra pegados a esa pantalla, apenas detrás, igual cuentan como «delante»)
        r.hidden = noTouchT < best - 0.05f && hp.down < 0;
        if (r.hidden && hp.grab < 0) { hitPanel[h] = -1; hitKind[h] = 0; r.hit = false; }   // (lo de atrás no se toca a través de esa pantalla)
        if (r.hidden && noTouchT < 1e8f) r.len = noTouchT;   // (VRmin OS: el puntito, sobre esa pantalla —muy leve, ver renderOverlay—)
        // Portal: dibujando el círculo (pellizco o gatillo fuera de las ventanas)
        if (hp.down < 0 && portalInput(h, byHand, r.o, pressed, released, hitPanel[h] >= 0 || noTouchT < 1e8f)) { hp.hover = -1; continue; }
        // VRmin OS: el puntito cierra la ventana
        if (pressed && hitKind[h] == 3 && hp.down < 0) {
            uiPulse(h, 0.2f, 10);
            for (UiPanel *p : g_ui) if (p->id == hitPanel[h] && !p->dead) undoPush(1, {undoSnap(p)});   // (VRmin OS: para deshacer)
            javaClose(hitPanel[h]);
            continue;
        }
        if (pressed && hitKind[h] == 5 && hp.down < 0) { uiPulse(h, 0.2f, 10); javaFx(hitPanel[h]); continue; }
        if (pressed && hitKind[h] == 4 && hp.down < 0) {
            for (UiPanel *p : g_ui) if (p->id == hitPanel[h]) {
                uiPulse(h, 0.2f, 10);
                float ax[3], ay[3], n[3]; axesOf(p, ax, ay, n);
                float q[3] = {r.o[0] + r.d[0] * best - p->pose.position.x, r.o[1] + r.d[1] * best - p->pose.position.y, r.o[2] + r.d[2] * best - p->pose.position.z};
                resizeGesture[h].begin(p);
                hp.resize = p->id; hp.resW0 = p->wm; hp.resL0 = fabsf(dot3(q, ax)); hp.resR0 = p->curved ? p->radius : 0;
                if (p->curved && p->radius > 0.3f) hp.resL0 = fabsf(curvedArc(p, r.o, r.d));
            }
            continue;
        }
        // VRmin OS: el puntito de la píldora de un grupo: lo curva o lo pone plano
        if (pressed && hitKind[h] == 7 && hitGroup[h] >= 0 && hp.down < 0) {
            uiPulse(h, 0.2f, 10);
            glueToggleCurve(g_groupPills[hitGroup[h]].glue, hpos);
            continue;
        }
        // VRmin OS: agarrar la píldora de un grupo: se mueven todas juntas (cada una guarda dónde está respecto de la píldora)
        if (pressed && hitKind[h] == 6 && hitGroup[h] >= 0 && hp.down < 0) {
            uiPulse(h, 0.2f, 10);
            const GroupPill &gp = g_groupPills[hitGroup[h]];
            { std::vector<UndoPanel> ps; for (UiPanel *m : g_ui) if (m->glue == gp.glue && !m->dead) ps.push_back(undoSnap(m)); undoPush(0, ps); }
            // Normalizar también grupos restaurados con inclinación de versiones anteriores.
            if(UiPanel *mainPanel=groupMain(gp.glue)) glueLayout(gp.glue,gluePivot(mainPanel));
            hp.grab = gp.lead->id; hp.grabGroup = true; hp.glue = gp.glue; hp.snapTo = -1;
            hp.grabT = best; hp.grabT0 = best;
            hp.reach0 = sqrtf((r.o[0] - hpos[0]) * (r.o[0] - hpos[0]) + (r.o[1] - hpos[1]) * (r.o[1] - hpos[1]) + (r.o[2] - hpos[2]) * (r.o[2] - hpos[2]));
            for (int a = 0; a < 3; a++) { hp.gpv[a] = gp.c[a]; hp.off[a] = gp.c[a] - (r.o[a] + r.d[a] * best); }
            // (cada una, respecto de la píldora del grupo tal como está ahora)
            // (la misma referencia con la que el grupo te mira mientras lo movés —el medio de las ventanas mirando tu cabeza—:
            //  con la de la píldora, que va inclinada, el grupo entero se iba inclinando hacia tu pecho)
            hp.gUp = gp.up;
            { float mid[3] = {gp.c[0], gp.c[1] + gp.up, gp.c[2]};
              if (UiPanel *mm = groupMain(gp.glue)) { mid[0] = mm->pose.position.x; mid[1] = mm->pose.position.y; mid[2] = mm->pose.position.z; }   // (de a dos: desde la principal)
              hp.gpq = groupMain(gp.glue)?groupMain(gp.glue)->pose.orientation:facingTilt(mid,hpos); hp.gpq0 = hp.gpq; hp.gMid[0] = mid[0] - gp.c[0]; hp.gMid[1] = mid[1] - gp.c[1]; hp.gMid[2] = mid[2] - gp.c[2]; }
            const XrQuaternionf pqi = qconj(hp.gpq);
            hp.gRel.clear(); hp.groupInitial.clear();
            hp.groupRadius=g_groupR[gp.glue]; hp.gd0=std::max(.1f,best);
            hp.groupScale=1; hp.minScale=.1f; hp.maxScale=10.f;
            for (UiPanel *m : g_ui) if (m->glue == gp.glue && !m->dead) {
                const float d[3] = {m->pose.position.x - gp.c[0], m->pose.position.y - gp.c[1], m->pose.position.z - gp.c[2]};
                float o[3]; rotate(pqi, d, o);
                XrPosef rel; rel.position = {o[0], o[1], o[2]}; rel.orientation = qmulq(pqi, m->pose.orientation);
                hp.gRel.push_back({m->id, rel});
                hp.groupInitial.push_back(undoSnap(m));
                hp.minScale=std::max(hp.minScale,std::min(1.f,.25f/std::max(.001f,m->wm)));
                hp.maxScale=std::min(hp.maxScale,std::max(1.f,6.f/std::max(.001f,m->wm)));
            }
            continue;
        }
        // Agarrar la barrita para mover (la píldora de abajo se agarra entera: ella es la manija)
        if (pressed && (hitKind[h] == 2 || (hitKind[h] == 1 && hitPanel[h] == WIDGET_BASE_ID + 0x87)) && hp.down < 0) {
            uiPulse(h, 0.2f, 10);
            for (UiPanel *p : g_ui) if (p->id == hitPanel[h] && !p->pinned) {
                undoPush(0, {undoSnap(p)});   // (VRmin OS: para deshacer)
                unglue(p);   // VRmin OS: la barrita de una ventana pegada la saca del grupo (si la soltás cerca, se vuelve a pegar)
                hp.grabGroup = false; hp.snapTo = -1;
                hp.grab = p->id; hp.grabT = best;
                hp.grabT0 = best;
                hp.reach0 = sqrtf((r.o[0] - hpos[0]) * (r.o[0] - hpos[0]) + (r.o[1] - hpos[1]) * (r.o[1] - hpos[1]) + (r.o[2] - hpos[2]) * (r.o[2] - hpos[2]));
                hp.gw0 = p->wm; hp.gh0 = p->hm;
                hp.gd0 = std::max(.1f,best);
                hp.off[0] = p->pose.position.x - (r.o[0] + r.d[0] * best);
                hp.off[1] = p->pose.position.y - (r.o[1] + r.d[1] * best);
                hp.off[2] = p->pose.position.z - (r.o[2] + r.d[2] * best);
            }
            continue;
        }
        // VRmin OS: tocaste en el aire (sin ninguna ventana): se cierran el centro de control y las ventanitas, como en visionOS
        if (pressed && hp.down < 0 && hp.grab < 0 && hitPanel[h] < 0 && !r.hidden && noTouchT > 1e8f) javaClose(-1);
        // VRmin OS: clic derecho del mouse fuera de toda ventana: abre o cierra el Inicio (como el botón ≡ del control), así
        // se usa casi todo con el mouse, sin controles ni manos
        if (r.mouse) {
            static bool rightWas = false;
            const bool right = (g_mouseBtn & 2) != 0;
            if (right && !rightWas && hp.down < 0 && hp.grab < 0 && (g_homeK>.5f || (hitPanel[h] < 0 && !r.hidden && noTouchT > 1e8f))) {
                float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
                float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
                if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
                g_watchWorld[0] = app.headPos[0] + f[0] / l * 0.55f;
                g_watchWorld[1] = app.headPos[1] - 0.35f;
                g_watchWorld[2] = app.headPos[2] + f[2] / l * 0.55f;
                g_watchNowOk = false;
                javaWatch();
                sendLog("VRmin OS: clic derecho del mouse en el aire: Inicio");
            }
            rightWas = right;
            // la rueda en el aire: la perilla (más o menos ambiente), con su anillo; se abre hacia donde mirás
            const bool air = hp.down < 0 && hp.grab < 0 && hitPanel[h] < 0 && !r.hidden && noTouchT > 1e8f;
            // (suave: la rueda mueve un objetivo y la perilla lo sigue, sin escalones de una muesca a otra)
            static double scrollAt = 0, glideAt = 0;
            static float glide = -1.f;
            if (air && fabsf(mScroll) > 0.01f && g_env != 3 && !g_loadingNow) {
                if (nowMs() - g_dialGaugeAt > 1200) {
                    float f[2] = {app.headFwd[0], app.headFwd[2]}, l = sqrtf(f[0] * f[0] + f[1] * f[1]);
                    if (l > 1e-3f) { app.dialFwd[0] = f[0] / l; app.dialFwd[1] = 0; app.dialFwd[2] = f[1] / l; }
                }
                if (glide < 0) glide = g_envBlend.load();
                glide = std::min(1.f, std::max(0.f, glide + mScroll * 0.004f));
                g_dialGaugeAt = scrollAt = nowMs();
                mScroll = 0;
            }
            {
                const double gn = nowMs();
                const float gdt = glideAt > 0 ? (float)std::min(0.1, (gn - glideAt) / 1000.0) : 0.f;
                glideAt = gn;
                if (glide >= 0) {
                    float b = g_envBlend.load();
                    b += (glide - b) * std::min(1.f, gdt * 10.f);
                    if (fabsf(glide - b) < 0.002f) { b = glide; glide = -1.f; }
                    g_envBlend = b;
                    g_dialGaugeAt = gn;
                }
            }
            if (scrollAt > 0 && nowMs() - scrollAt > 700) { javaEnvBlend(g_envBlend.load()); scrollAt = 0; }   // (se guarda al parar)
            static bool midWas = false;
            const bool mid = (g_mouseBtn & 4) != 0;
            if (mid && !midWas && air) { g_recenter = true; sendLog("VRmin OS: clic del medio en el aire: todo al frente"); }
            midWas = mid;
            // doble clic en el aire: de tu cuarto al espacio entero, o al revés (0 % ⇄ 100 %)
            static double clickAt = 0;
            if (pressed && air) {
                if (nowMs() - clickAt < 400 && g_env != 3 && !g_loadingNow) {
                    if (nowMs() - g_dialGaugeAt > 1200) {
                        float f[2] = {app.headFwd[0], app.headFwd[2]}, l = sqrtf(f[0] * f[0] + f[1] * f[1]);
                        if (l > 1e-3f) { app.dialFwd[0] = f[0] / l; app.dialFwd[1] = 0; app.dialFwd[2] = f[1] / l; }
                    }
                    g_envBlend = g_envBlend.load() < 0.5f ? 1.f : 0.f;
                    javaEnvBlend(g_envBlend.load());
                    g_dialGaugeAt = nowMs();
                    clickAt = 0;
                } else clickAt = nowMs();
            }
        }
        if (active < 0 && (hp.down >= 0 || hitKind[h] == 1)) active = h;
        // Clic / arrastre / soltar (el panel donde empezó el clic recibe todo hasta soltar)
        if (hp.down >= 0) {
            UiPanel *d = nullptr;
            for (UiPanel *p : g_ui) if (p->id == hp.down) d = p;
            float t, u = hu[h], v = hv[h];
            if (d) hitUi(d, r.o, r.d, t, u, v);
            // (en las barras de botones no hay límite: mantener tamaño o curva y pasarse del borde sigue ajustando)
            if (!d || !d->parent) { u = std::min(1.f, std::max(0.f, u)); v = std::min(1.f, std::max(0.f, v)); }
            else { u = std::min(6.f, std::max(-5.f, u)); v = std::min(6.f, std::max(-5.f, v)); }
            if (released || !d) { javaPointer(hp.down, 3, u, v, 0); hp.down = -1; }
            else { javaPointer(hp.down, 2, u, v, 0); markHot(hp.down); }   // mientras se arrastra, su barra no se esconde
        } else if (pressed && hitKind[h] == 1) {
            hp.down = hitPanel[h];
            app.pressAt[h] = nowMs();
            javaPointer(hp.down, 1, hu[h], hv[h], 0);
            // VRmin OS, como en visionOS: un clic suave, desde donde está el botón (a tu izquierda o derecha, más bajo si está lejos)
            if (g_pointClickable.load()) {
                const float ex[3] = {1, 0, 0};
                float rt[3]; rotate(head.pose.orientation, ex, rt);
                const float q[3] = {r.o[0] + r.d[0] * best - hpos[0], r.o[1] + r.d[1] * best - hpos[1], r.o[2] + r.d[2] * best - hpos[2]};   // (de tu cabeza al botón)
                const float dist = std::max(0.2f, sqrtf(dot3(q, q)));
                const float pan = std::max(-1.f, std::min(1.f, dot3(q, rt) / dist));
                javaClick(pan, std::max(0.35f, std::min(1.f, 1.f / dist)));
            }
            uiPulse(h, 0.25f, 12);
        }
        hp.hover = hitKind[h] == 1 ? hitPanel[h] : -1;
        // Rueda: joystick arriba/abajo sobre un panel
        if (hitKind[h] == 1 && fabsf(stick.y) > 0.4f && hp.down < 0 && ++hp.tick % 4 == 0)
            javaPointer(hitPanel[h], 4, hu[h], hv[h], stick.y > 0 ? 1.f : -1.f);
        if (r.mouse) {
            if (hitKind[h] == 1 && fabsf(mScroll) > 0.5f) javaPointer(hitPanel[h], 4, hu[h], hv[h], std::max(-3.f, std::min(3.f, mScroll / 8.f)));
            // el puntero volvió a la imagen de la pantalla de la Mac: el mouse vuelve a la Mac en ese lugar
            UiPanel *tvp = nullptr;
            for (UiPanel *p : g_ui) if (p->id == hitPanel[h] && p->tv) tvp = p;
            float x0 = g_deskRect[0], y0 = g_deskRect[1], x1 = g_deskRect[2], y1 = g_deskRect[3];
            bool onDesk = tvp && hitKind[h] == 1 && g_deskVisible && hu[h] > x0 && hu[h] < x1 && hv[h] > y0 && hv[h] < y1;
            // (o a la ventana del monitor virtual: el mouse pasa a ese monitor de la Mac, esté donde esté en la Mac)
            const bool onMon = hitKind[h] == 1 && hitPanel[h] == MONITOR_PANEL && hu[h] > 0.002f && hu[h] < 0.998f && hv[h] > 0.002f && hv[h] < 0.998f;
            // (recién afuera de verdad —fuera de las dos y con el mouse ya movido un poco— puede volver a la Mac)
            // (volver a la misma pantalla por la que salió pide moverlo un poco más: con el espacio chiquito entre la
            //  pantalla de la Mac y el monitor virtual, un temblor de la mano lo devolvía a la de origen en vez de
            //  dejarlo seguir a la otra; a la otra pantalla pasa enseguida)
            // (VRmin OS: o a una ventana sacada de la Mac: el mouse entra en ella de verdad —en la Mac vive en la pantalla
            //  escondida— y se mueve ahí como en el monitor virtual; contra su borde vuelve a salir al visor)
            UiPanel *wp = nullptr;
            if (hitKind[h] == 1) {
                std::lock_guard<std::mutex> tl(g_tornLock);
                if (g_torn.count(hitPanel[h])) for (UiPanel *p : g_ui) if (p->id == hitPanel[h] && !p->dead) wp = p;
            }
            const float wu = wp ? (hu[h] - wp->vrect[0]) / std::max(1e-3f, wp->vrect[2] - wp->vrect[0]) : -1.f;
            const float wv = wp ? (hv[h] - wp->vrect[1]) / std::max(1e-3f, wp->vrect[3] - wp->vrect[1]) : -1.f;
            const bool onWin = wp && wu > 0.004f && wu < 0.996f && wv > 0.004f && wv < 0.996f;
            const bool backToSource = mFromMon ? onMon : mFromWin ? (onWin && wp->id == mFromWin) : onDesk;
            if (!onDesk && !onMon && !onWin && mTravel > 30.f) mArmed = true;
            else if (!closingMac && mArmed && hp.down < 0 && (!backToSource || mTravel > 220.f)) {
                if (onWin) mouseBack(wu, wv, false, wp->id);
                else if (onMon) mouseBack(hu[h], hv[h], true);
                else mouseBack((hu[h] - x0) / std::max(1e-3f, x1 - x0), (hv[h] - y0) / std::max(1e-3f, y1 - y0));
                hp.hover = -1;
            }
        }
    }
    // Hover de la mano con el láser (y avisar al panel anterior que el puntero se fue)
    int hov = active >= 0 && app.hp[active].down < 0 && hitKind[active] == 1 ? hitPanel[active] : -1;
    if (app.lastHover >= 0 && app.lastHover != hov) javaPointer(app.lastHover, 5, 0, 0, 0);
    if (hov >= 0) { g_uiHand = active; javaPointer(hov, 0, hu[active], hv[active], 0); }
    app.lastHover = hov;
    if(windowArc::engaged) return nr;
    // Barritas de las ventanas
    static double lastBarT = 0;
    double barNow = nowMs();
    float barDt = lastBarT > 0 ? std::min(0.1f, (float)(barNow - lastBarT) / 1000.f) : 0.f;
    lastBarT = barNow;
    for (UiPanel *p : g_ui) {
        if (p->dead || !p->ready || !p->placed || p->parent || p->hud || (p->tv && fixedScreenEnv())) continue;
        if (p->id == WRIST_MENU_ID && g_wristFollow) continue;
        if (noBarOs(p)) continue;
        if (g_inGameNow && (!panelInGame(p) || p->id == GAME_MENU_ID)) continue;
        if (p->id == LOADING_ID && g_loadBar[2] > 0) {   // la barrita que va y viene: la punta sale primero y la cola la alcanza
            auto soft = [](float x) { x = std::clamp(x, 0.f, 1.f); return x * x * x * (x * (6 * x - 15) + 10); };
            const float u = float(fmod(barNow, 1400.) / 1400.) * 1.25f, head = soft(u), tail = soft(u - .25f);
            Bar run;
            const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
            rotate(p->pose.orientation, ex, run.ax); rotate(p->pose.orientation, ey, run.ay);
            run.pill = run.amber = true; run.a = .95f;
            run.hh = g_loadBar[3] * p->hm * .5f; run.hw = std::max(run.hh, (head - tail) * g_loadBar[2] * p->wm * .5f);
            const float x = (g_loadBar[0] + g_loadBar[2] * (head + tail) * .5f - .5f) * p->wm, y = (.5f - g_loadBar[1] - g_loadBar[3] * .5f) * p->hm;
            for (int k = 0; k < 3; k++) run.c[k] = (&p->pose.position.x)[k] + run.ax[k] * x + run.ay[k] * y;
            if (head - tail > .01f) bars.push_back(run);
        }
        if (hiddenByLoading(p) || p->id == LOADING_ID) continue;   // (la pantalla de carga no se mueve)
        Bar b;
        const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
        rotate(p->pose.orientation, ex, b.ax); rotate(p->pose.orientation, ey, b.ay);
        const float K = chromeK(p);
        float barY = barYOf(p);
        for (int k = 0; k < 3; k++) b.c[k] = (&p->pose.position.x)[k] + b.ay[k] * barY;
        b.hot = (hitPanel[0] == p->id && hitKind[0] == 2) || (hitPanel[1] == p->id && hitKind[1] == 2);
        bool grabbed = (app.hp[0].grab == p->id && !app.hp[0].grabGroup) || (app.hp[1].grab == p->id && !app.hp[1].grabGroup);
        // (movida con su grupo: también se vuelve transparente, pero su barrita no se estira)
        const bool withGroup = p->glue && ((app.hp[0].grab >= 0 && app.hp[0].grabGroup && app.hp[0].glue == p->glue) ||
                                           (app.hp[1].grab >= 0 && app.hp[1].grabGroup && app.hp[1].glue == p->glue));
        // Más chica cuando no la usás; crece un poco al apuntarle y se estira al agarrarla (con un rebote suave)
        float tgt = grabbed ? 1.f : b.hot ? 0.5f : 0.f;
        p->barK += (tgt - p->barK) * std::min(1.f, barDt * 14.f);
        p->grabK += ((grabbed || withGroup ? 1.f : 0.f) - p->grabK) * std::min(1.f, barDt * 10.f);
        // como en visionOS: una píldora larga y finita, gris clarito y translúcida, con una sombra suave; al apuntarle se
        // aclara y crece apenas, y al agarrarla se estira un poco más (todo con transiciones suaves)
        b.pill = true;
        b.hw = (0.05f + 0.006f * p->barK + 0.004f * p->grabK) * K; b.hh = (0.0036f + 0.0006f * p->barK) * K;
        b.col = 0.93f + 0.07f * p->barK;
        b.a = 0.5f + 0.42f * p->barK;
        if (p->closeAt > 0) b.a *= std::max(0.f, 1.f - (float)(nowMs() - p->closeAt) / 250.f);
        if (p->openAt > 0 && nowMs() - p->openAt < 350) b.a *= (float)(nowMs() - p->openAt) / 350.f;
        { Bar sh = b; sh.col = 0; sh.a = b.a * 0.18f; sh.hw += 0.0025f * K; sh.hh += 0.0025f * K; sh.soft = 0.9f;   // (la sombra)
          for (int k = 0; k < 3; k++) sh.c[k] -= b.ay[k] * 0.0008f * K;
          bars.push_back(sh); }
        if(p->pinned) {
            // A closed shackle beside the unmodified handle.
            auto lockPart=[&](float x,float y,float w,float h) {
                Bar part=b; part.amber=true; part.hw=w*K; part.hh=h*K; part.a=.94f*b.a;
                for(int k=0;k<3;k++) part.c[k]+=b.ax[k]*(b.hw+(.019f+x)*K)+b.ay[k]*y*K;
                bars.push_back(part);
            };
            lockPart(0,-.003f,.009f,.006f);
            lockPart(-.005f,.005f,.00165f,.005f);
            lockPart(.005f,.005f,.00165f,.005f);
            lockPart(0,.009f,.006f,.00165f);
        }
        bars.push_back(b);
        if (p->closable) {   // VRmin OS: las esquinas para el tamaño (aparecen al apuntar la ventana; también en las curvas)
            bool over = (hitPanel[0] == p->id && (hitKind[0] == 1 || hitKind[0] == 4)) || (hitPanel[1] == p->id && (hitKind[1] == 1 || hitKind[1] == 4))
                        || app.hp[0].resize == p->id || app.hp[1].resize == p->id;
            p->cornerK += ((over ? 1.f : 0.f) - p->cornerK) * std::min(1.f, barDt * (over ? 10.f : 3.f));
            // como en visionOS: un arco finito que sigue la curva de la esquina, por fuera; aparece suave al apuntarle a la
            // ventana y se marca (más claro y un poco más grueso) al apuntarle a la esquina
            if (p->cornerK > 0.02f) for (int sd = -1; sd <= 1; sd += 2) {
                bool ch = (hitPanel[0] == p->id && hitKind[0] == 4) || (hitPanel[1] == p->id && hitKind[1] == 4) || app.hp[0].resize == p->id || app.hp[1].resize == p->id;
                // (VRmin OS: del mismo grosor a la vista en todas —como en la pantalla de la Mac—: sin el mínimo de chromeK,
                //  que a las ventanas cercanas las hacía más gruesas)
                const float dxh = p->pose.position.x - g_headPosNow[0], dyh = p->pose.position.y - g_headPosNow[1], dzh = p->pose.position.z - g_headPosNow[2];
                const float Kc = std::max(0.2f, sqrtf(dxh * dxh + dyh * dyh + dzh * dzh) / 1.3f);
                const float rc = std::min(cornerM(p), std::min(p->wm, p->hm) * 0.3f), R = rc + 0.012f * Kc, th = (ch ? 0.0084f : 0.0072f) * Kc;   // (tan gruesa como la barrita)
                const float ccx = sd * (p->wm / 2 - rc), ccy = -(p->hm / 2 - rc);   // (el centro de la curva de la esquina)
                // (de una sola pieza: antes eran 6 pedacitos que se encimaban y, como es semitransparente, en cada unión se
                //  veía un puntito más blanco)
                const float ex[3] = {1, 0, 0}, ez[3] = {0, 0, 1};
                float AX[3], NZ[3]; rotate(p->pose.orientation, ex, AX); rotate(p->pose.orientation, ez, NZ);
                Bar cb = b;
                cb.arc = true; cb.pill = false; cb.soft = 0; cb.col = 0.96f;
                float tx[3];   // (hacia el costado de la esquina; en una ventana curva, sobre la curva)
                if (p->curved && p->radius > 0.3f) {
                    const float a = ccx / p->radius, Rr = p->radius;
                    for (int k = 0; k < 3; k++) {
                        cb.c[k] = (&p->pose.position.x)[k] + NZ[k] * Rr + AX[k] * Rr * sinf(a) - NZ[k] * Rr * cosf(a) + b.ay[k] * ccy;
                        tx[k] = AX[k] * cosf(a) + NZ[k] * sinf(a);
                    }
                } else for (int k = 0; k < 3; k++) { cb.c[k] = (&p->pose.position.x)[k] + AX[k] * ccx + b.ay[k] * ccy; tx[k] = AX[k]; }
                const float S = R + th;
                for (int k = 0; k < 3; k++) cb.ax[k] = tx[k] * (float)sd;
                cb.hw = cb.hh = S;
                cb.arcR = R / S; cb.arcT = th / 2 / S;
                cb.a = p->cornerK * (ch ? 0.95f : 0.6f);
                bars.push_back(cb);
            }
        }
        if (p->closable && !grabbed) {
            bool dhot = (hitPanel[0] == p->id && hitKind[0] == 3) || (hitPanel[1] == p->id && hitKind[1] == 3);
            p->dotK += ((dhot ? 1.f : 0.f) - p->dotK) * std::min(1.f, barDt * 14.f);
            Bar d = b;
            for (int k = 0; k < 3; k++) d.c[k] = b.c[k] - b.ax[k] * dotXOf(p);
            d.pill = true; d.soft = 0; d.col = 0.93f + 0.07f * p->dotK;
            d.hw = d.hh = (0.0045f + 0.007f * p->dotK) * K;   // (un puntito; al apuntarle crece y muestra la X)
            d.a = (0.5f + 0.45f * p->dotK) * (b.a > 0 ? std::min(1.f, b.a / 0.5f) : 0.f);
            bars.push_back(d);
            if (p->dotK > 0.05f) {   // apuntándole, el puntito se agranda y muestra una X (como en visionOS)
                for (int sd = -1; sd <= 1; sd += 2) {
                    Bar x = d;
                    for (int k = 0; k < 3; k++) { x.ax[k] = (d.ax[k] + sd * d.ay[k]) * 0.7071f; x.ay[k] = (d.ay[k] - sd * d.ax[k]) * 0.7071f; }
                    x.pill = true; x.hw = 0.0043f * p->dotK * K; x.hh = 0.0007f * K;
                    x.col = 0.12f; x.a = p->dotK * d.a;
                    bars.push_back(x);
                }
            }
        }
        if (p->fxable && !grabbed) {   // el de los efectos: igual, a la derecha; apuntándole muestra «…»
            bool fhot = (hitPanel[0] == p->id && hitKind[0] == 5) || (hitPanel[1] == p->id && hitKind[1] == 5);
            p->fxK += ((fhot ? 1.f : 0.f) - p->fxK) * std::min(1.f, barDt * 14.f);
            Bar d = b;
            for (int k = 0; k < 3; k++) d.c[k] = b.c[k] + b.ax[k] * dotXOf(p);
            d.pill = true; d.soft = 0; d.col = 0.93f + 0.07f * p->fxK;
            d.hw = d.hh = (0.0045f + 0.007f * p->fxK) * K;
            d.a = (0.5f + 0.45f * p->fxK) * (b.a > 0 ? std::min(1.f, b.a / 0.5f) : 0.f);
            bars.push_back(d);
            if (p->fxK > 0.05f) {
                for (int i = -1; i <= 1; i++) {
                    Bar x = d;
                    for (int k = 0; k < 3; k++) x.c[k] = d.c[k] + d.ax[k] * (i * 0.0036f * p->fxK * K);
                    x.pill = true; x.hw = x.hh = 0.0011f * p->fxK * K;
                    x.col = 0.12f; x.a = p->fxK * d.a;
                    bars.push_back(x);
                }
            }
        }
    }
    // VRmin OS: las píldoras de los grupos de ventanas pegadas (como la barrita, pero más larga y debajo de todo el grupo)
    for (const GroupPill &gp : g_groupPills) {
        const bool hot = (hitKind[0] == 6 && hitGroup[0] >= 0 && g_groupPills[hitGroup[0]].glue == gp.glue) ||
                         (hitKind[1] == 6 && hitGroup[1] >= 0 && g_groupPills[hitGroup[1]].glue == gp.glue);
        const bool held = (app.hp[0].grab >= 0 && app.hp[0].grabGroup && app.hp[0].glue == gp.glue) ||
                          (app.hp[1].grab >= 0 && app.hp[1].grabGroup && app.hp[1].glue == gp.glue);
        float &k = g_groupPillK[gp.glue];
        k += ((held ? 1.f : hot ? 0.5f : 0.f) - k) * std::min(1.f, barDt * 14.f);
        Bar b;
        for (int a = 0; a < 3; a++) { b.c[a] = gp.c[a]; b.ax[a] = gp.ax[a]; b.ay[a] = gp.ay[a]; }
        b.hot = hot; b.pill = true;
        b.hw = gp.hw + (0.008f * k) * gp.K; b.hh = gp.hh + 0.0006f * k * gp.K;
        b.col = 0.93f + 0.07f * k; b.a = 0.5f + 0.42f * k;
        Bar sh = b; sh.col = 0; sh.a = b.a * 0.18f; sh.hw += 0.0025f * gp.K; sh.hh += 0.0025f * gp.K; sh.soft = 0.9f;   // (la sombra)
        for (int a = 0; a < 3; a++) sh.c[a] -= b.ay[a] * 0.0008f * gp.K;
        bars.push_back(sh);
        bars.push_back(b);
        // su puntito, a la derecha: curvar el grupo o ponerlo plano (adentro, tres puntitos: en arco si está curvado)
        static std::map<int, float> dotK;
        const bool dhot = (hitKind[0] == 7 && hitGroup[0] >= 0 && g_groupPills[hitGroup[0]].glue == gp.glue) ||
                          (hitKind[1] == 7 && hitGroup[1] >= 0 && g_groupPills[hitGroup[1]].glue == gp.glue);
        float &dk = dotK[gp.glue];
        dk += ((dhot ? 1.f : 0.f) - dk) * std::min(1.f, barDt * 12.f);
        Bar d = b;
        for (int a = 0; a < 3; a++) d.c[a] = gp.dot[a];
        d.hw = d.hh = (0.0058f + 0.0045f * dk) * gp.K;
        d.col = 0.93f + 0.07f * dk; d.a = 0.5f + 0.42f * dk;
        bars.push_back(d);
        const bool curved = g_groupR[gp.glue] > 0.1f;
        for (int i = -1; i <= 1; i++) {
            Bar x = d;
            const float s = (0.0058f + 0.0045f * dk) / 0.0058f;
            for (int a = 0; a < 3; a++) x.c[a] = d.c[a] + gp.ax[a] * (i * 0.0024f * s * gp.K) + gp.ay[a] * ((curved ? (i == 0 ? -0.0011f : 0.0007f) : 0.f) * s * gp.K);
            x.hw = x.hh = 0.0008f * s * gp.K; x.col = 0.12f; x.a = d.a;
            bars.push_back(x);
        }
    }
    // VRmin OS: los puntitos donde se pega una ventana: mientras la acercás van de una a la otra (más cuanto más cerca);
    // en el lugar justo se quedan en la unión y laten como una ola; al soltarla destellan
    g_snapFx.a += (g_snapFx.tgt - g_snapFx.a) * std::min(1.f, barDt * (g_snapFx.tgt > g_snapFx.a ? 12.f : 5.f));
    g_snapFx.pop = std::max(0.f, g_snapFx.pop - barDt * 2.f);
    if (g_snapFx.a > 0.01f || g_snapFx.pop > 0.01f) {
        const float K = g_snapFx.K, A = std::min(1.f, g_snapFx.a + g_snapFx.pop);
        const float tsec = (float)fmod(nowMs() / 1000.0, 1000.0);
        const int N = std::max(5, std::min(13, (int)(g_snapFx.len / (0.028f * K))));
        for (int i = 0; i < N; i++) {
            const float u = N > 1 ? (float)i / (N - 1) * 2.f - 1.f : 0.f;   // (-1 … 1 a lo largo de la unión)
            float acr = 0, al = 1, sz = 1;
            if (g_snapFx.locked || g_snapFx.pop > 0.01f) {
                // quietos en la unión, latiendo como una ola de un extremo al otro (y al soltar, crecen y se apagan)
                al = 0.55f + 0.45f * sinf(tsec * 6.f - i * 0.8f);
                sz = 1.15f + 1.2f * g_snapFx.pop;
            } else {
                // viajan desde la ventana que movés hacia la otra, cada uno a su ritmo
                const float ph = fmodf(tsec * 1.3f + fmodf(i * 0.618f, 1.f), 1.f);
                acr = g_snapFx.gap * (0.5f - ph);
                al = sinf(ph * 3.1415927f);
            }
            Bar x;
            for (int k = 0; k < 3; k++) {
                x.c[k] = g_snapFx.c[k] + g_snapFx.along[k] * (u * g_snapFx.len) + g_snapFx.across[k] * acr;
                x.ax[k] = g_snapFx.along[k]; x.ay[k] = g_snapFx.across[k];
            }
            x.pill = true; x.hot = false; x.col = 1.f;
            Bar glow = x;   // (un halo suave alrededor de cada uno)
            glow.hw = glow.hh = 0.006f * sz * K; glow.soft = 0.95f; glow.a = 0.3f * A * al;
            bars.push_back(glow);
            x.hw = x.hh = 0.0019f * sz * K; x.a = A * al;
            bars.push_back(x);
        }
    }
    // La ventana que movés se acerca un poco (y al soltarla se asienta con un resorte)
    for (UiPanel *p : g_ui) {
        bool gr = (app.hp[0].grab == p->id && !app.hp[0].grabGroup) || (app.hp[1].grab == p->id && !app.hp[1].grabGroup);
        float acc = 260.f * ((gr ? 1.f : 0.f) - p->liftX) - 20.f * p->liftV;
        p->liftV += acc * barDt; p->liftX += p->liftV * barDt;
        if (!gr && fabsf(p->liftX) < 1e-4f && fabsf(p->liftV) < 1e-3f) { p->liftX = 0; p->liftV = 0; }
    }
    if (!g_inGameNow) palmMenuUpdate(app, time, head);
    if (!g_inGameNow) dialInput(app, time, head);
    if (!g_inGameNow) dialGauge(app, bars, barDt);
    if (false) {   // (manos dibujadas y reloj: reemplazados por las manos reales)
        watchUpdate(app.activeHand, time, head, rays, nr);
        static XrTime lastT = 0;
        float dt = lastT ? std::min(0.1f, (time - lastT) * 1e-9f) : 0.016f;
        lastT = time;
        HandTouch in[2] = {};
        float press[2] = {0, 0};
        for (int i = 0; i < nr; i++) {
            int hh = rays[i].hand;
            if (hh < 0 || hh > 1) continue;
            in[hh] = {true, rays[i].trig, rays[i].squeeze, rays[i].trigTouch, rays[i].thumbTouch};
            press[hh] = std::min(1.f, std::max(0.f, (rays[i].trig - 0.05f) / 0.6f));
        }
        handsUpdate(app.activeHand, g_handModel.load(), in, dt, press);
    }
    return nr;
}

// ---------------------------------------------------------------------------
// 3D automático: cada ojo ve la imagen de la TV corrida según la profundidad (lo cercano "sale" de la pantalla)
// ---------------------------------------------------------------------------
static void init3D(App &app) {
    const char *vs = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    uv = vec2((p.x + 1.0) * 0.5, (1.0 - p.y) * 0.5);   // 0,0 = arriba a la izquierda
    gl_Position = vec4(p, 0.0, 1.0);
})";
    const char *fs = R"(#version 300 es
precision highp float;
uniform sampler2D src;
uniform sampler2D dep;
uniform vec4 rect;       // dónde está el escritorio dentro de la TV (arriba a la izquierda = 0,0)
uniform float eyeSign;   // +1 ojo izquierdo, -1 ojo derecho
uniform float strength;
uniform int mode;        // 1 IA (profundidad), 2 lado a lado (SBS), 3 arriba/abajo
uniform vec4 crop;       // solo el video (sin barras negras), en la imagen de un ojo
uniform float fill;      // 1: toda la imagen es ese pedazo (después se agranda la capa)
in vec2 uv;
out vec4 color;
void main() {
    vec2 tex = vec2(uv.x, 1.0 - uv.y);
    if (fill > 0.5 && mode >= 2) {
        vec2 sz = rect.zw - rect.xy;
        vec2 d = crop.xy + uv * (crop.zw - crop.xy);
        float hs = eyeSign > 0.0 ? 0.0 : 0.5;
        if (mode == 2) d.x = d.x * 0.5 + hs; else d.y = d.y * 0.5 + hs;
        vec2 q = rect.xy + d * sz;
        // Keep bilinear samples on their own side of the stereo seam.
        vec2 pad=.5/vec2(textureSize(src,0));
        vec2 halfSize=sz*(mode==2?vec2(.5,1.):vec2(1.,.5));
        vec2 lo=rect.xy+halfSize*(mode==2?vec2(2.*hs,0.):vec2(0.,2.*hs));
        q=clamp(q,lo+pad,lo+halfSize-pad);
        color = textureLod(src, vec2(q.x, 1.0 - q.y),0.);
        return;
    }
    if (uv.x > rect.x && uv.x < rect.z && uv.y > rect.y && uv.y < rect.w) {
        vec2 sz = rect.zw - rect.xy;
        vec2 d = (uv - rect.xy) / sz;
        if (mode == 1) {
            // Taper disparity at the frame to avoid stretched borders and
            // conflicting left/right silhouettes near the window edges.
            float limit=smoothstep(0.,max(.001,abs(strength)*1.6),min(d.x,1.-d.x));
            float s = 0.0;
            for (int i = 0; i < 3; i++) {
                float z = texture(dep, vec2(d.x - s, d.y)).r;   // 1 = cerca
                s = eyeSign * strength * limit * (z - 0.3);
            }
            tex = vec2(clamp(uv.x - s * sz.x, rect.x, rect.z), 1.0 - uv.y);
        } else {
            // 3D real: cada ojo ve su mitad (izquierda/derecha, o arriba/abajo) estirada a toda la pantalla
            float hs = eyeSign > 0.0 ? 0.0 : 0.5;
            if (mode == 2) d.x = d.x * 0.5 + hs; else d.y = d.y * 0.5 + hs;
            vec2 q = rect.xy + d * sz;
            tex = vec2(q.x, 1.0 - q.y);
        }
    }
    color = texture(src, tex);
})";
    app.prog3d = glCreateProgram();
    glAttachShader(app.prog3d, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.prog3d, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(app.prog3d);
    app.u3Src = glGetUniformLocation(app.prog3d, "src");
    app.u3Dep = glGetUniformLocation(app.prog3d, "dep");
    app.u3Rect = glGetUniformLocation(app.prog3d, "rect");
    app.u3Eye = glGetUniformLocation(app.prog3d, "eyeSign");
    app.u3Str = glGetUniformLocation(app.prog3d, "strength");
    app.u3Mode = glGetUniformLocation(app.prog3d, "mode");
    app.u3Crop = glGetUniformLocation(app.prog3d, "crop");
    app.u3Fill = glGetUniformLocation(app.prog3d, "fill");
}

/// Barras negras del video (SBS o arriba/abajo): mira una copia chiquita de la imagen y busca, en la mitad de un ojo,
/// las filas y columnas del borde que son casi negras. Deja en p->crop lo que es video.
static void detectBars(UiPanel *p, GLuint src, const float rect[4], int mode) {
    static GLuint fbo = 0;
    if (!fbo) glGenFramebuffers(1, &fbo);
    int lvl = 0, w = p->w, h = p->h;
    while (lvl + 1 < p->mips && (w > 160 || h > 160)) { lvl++; w = std::max(1, w / 2); h = std::max(1, h / 2); }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src, lvl);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { glBindFramebuffer(GL_FRAMEBUFFER, 0); return; }
    static std::vector<uint8_t> px;
    px.resize((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    previewBars(p,px.data(),w,h,rect,mode);
}
static void previewBars(UiPanel *p,const uint8_t *px,int w,int h,const float rect[4],int mode) {
    // la mitad del ojo izquierdo, en coordenadas del video (arriba = 0)
    float ex0 = 0, ex1 = mode == 2 ? 0.5f : 1.f, ey0 = 0, ey1 = mode == 3 ? 0.5f : 1.f;
    const int N = 48;
    auto lum = [&](float dx, float dy) {   // dx, dy: 0..1 dentro de la mitad del ojo
        float u = rect[0] + (ex0 + dx * (ex1 - ex0)) * (rect[2] - rect[0]);
        float v = rect[1] + (ey0 + dy * (ey1 - ey0)) * (rect[3] - rect[1]);
        int x = std::min(w - 1, std::max(0, (int)(u * w))), y = std::min(h - 1, std::max(0, (int)((1.f - v) * h)));
        const uint8_t *q = &px[((size_t)y * w + x) * 4];
        return (q[0] * 3 + q[1] * 6 + q[2]) / 10;
    };
    auto dark = [&](bool row, float at) {   // ¿esa fila (o columna) es casi toda negra?
        int n = 0;
        for (int i = 0; i < N; i++) { float t = (i + 0.5f) / N; if ((row ? lum(t, at) : lum(at, t)) > 22) n++; }
        return n <= 1;
    };
    float c[4] = {0, 0, 1, 1};
    const int S = 64;
    for (int i = 0; i < S / 2 && dark(true, (i + 0.5f) / S); i++) c[1] = (i + 1.f) / S;
    for (int i = 0; i < S / 2 && dark(true, 1.f - (i + 0.5f) / S); i++) c[3] = 1.f - (i + 1.f) / S;
    for (int i = 0; i < S / 2 && dark(false, (i + 0.5f) / S); i++) c[0] = (i + 1.f) / S;
    for (int i = 0; i < S / 2 && dark(false, 1.f - (i + 0.5f) / S); i++) c[2] = 1.f - (i + 1.f) / S;
    if (c[2] - c[0] < 0.3f || c[3] - c[1] < 0.3f) { c[0] = c[1] = 0; c[2] = c[3] = 1; }   // (una escena oscura no es una barra)
    // cambia solo si se movió de verdad (que no tiemble)
    float diff = 0;
    for (int k = 0; k < 4; k++) diff = std::max(diff, fabsf(c[k] - p->crop[k]));
    if (diff > 0.02f) for (int k = 0; k < 4; k++) p->crop[k] = c[k];
}

/// Arma la imagen de cada ojo para la TV o una ventana. Devuelve true si se muestra en 3D en este cuadro.
/// La TV usa el 3D general del escritorio (solo con el escritorio a la vista); cada ventana, el suyo.
static bool update3D(App &app, UiPanel *p) {
    if (!p || p->parent || !p->ready || p->lastImg < 0 || !app.prog3d) return false;
    int mode = p->tv ? (g_deskVisible ? g_3dMode.load() : 0) : p->mode3d;
    if (mode <= 0 || p->hud) return false;
    float str = p->tv ? g_3dStrength.load() : p->str3d;
    uint32_t key = p->tv ? 0u : (uint32_t)p->id;
    bool depthNew = false;
    float rect[4];
    {
        std::lock_guard<std::mutex> lk(g_depthLock);
        if (p->tv) for (int k = 0; k < 4; k++) rect[k] = g_deskRect[k];
        else for (int k = 0; k < 4; k++) rect[k] = p->vrect[k];
        auto it = g_depth.find(key);
        bool needDepth = mode == 1;   // SBS y arriba/abajo no necesitan la IA
        if (needDepth && (it == g_depth.end() || nowMs() - it->second.at > 2000)) return false;   // la Mac dejó de mandar profundidad
        if (needDepth && it->second.at != p->depthSeenAt && it->second.w > 0) {
            DepthBuf &d = it->second;
            if (!p->depthTex) {
                glGenTextures(1, &p->depthTex);
                glBindTexture(GL_TEXTURE_2D, p->depthTex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
            glBindTexture(GL_TEXTURE_2D, p->depthTex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, d.w, d.h, 0, GL_RED, GL_UNSIGNED_BYTE, d.px.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glBindTexture(GL_TEXTURE_2D, 0);
            p->depthSeenAt = d.at;
            depthNew = true;
            p->depthReady = true;
        }
    }
    if (mode == 1 && !p->depthReady) return false;
    if (str != p->lastStr) { p->lastStr = str; depthNew = true; }   // se movió el control de intensidad
    if (mode != p->lastMode) {
        p->lastMode=mode; depthNew=true;
        p->crop[0]=p->crop[1]=0; p->crop[2]=p->crop[3]=1; p->cropAt=-1000;
    }
    for (int e = 0; e < 2; e++) {
        if (p->sc3[e] != XR_NULL_HANDLE) continue;
        Swapchain tmp;
        if (!createSwapchain(app, tmp, p->w, p->h, 1)) return false;
        p->sc3[e] = tmp.handle; p->images3[e] = tmp.images; p->fbos3[e] = tmp.fbos;
        depthNew = true;
    }
    // 3D real: sin barras negras y ampliado (la capa de cada ojo es solo el video, y puede pasarse de los bordes)
    p->fillOn = mode >= 2 && !p->hud;
    if (!p->fresh && !depthNew) return true;   // no cambió nada: se reusan las imágenes de antes
    p->fresh = false;
    GLuint src = p->images[p->lastImg].image;
    if (p->fillOn && nowMs() - p->cropAt > 800) { p->cropAt = nowMs(); detectBars(p, src, rect, mode); }
    if (p->fillOn) {
        const float *c = p->crop;
        float sw = rect[2] - rect[0], sh = rect[3] - rect[1];
        float cw = p->wm * sw * (c[2] - c[0]), ch = p->hm * sh * (c[3] - c[1]);
        float ux = rect[0] + sw * (c[0] + c[2]) / 2, uy = rect[1] + sh * (c[1] + c[3]) / 2;
        p->fillSize[0] = cw * p->zoom; p->fillSize[1] = ch * p->zoom;
        p->fillOff[0] = (ux - 0.5f) * p->wm; p->fillOff[1] = (0.5f - uy) * p->hm;
    }
    for (int e = 0; e < 2; e++) {
        uint32_t si = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(xrAcquireSwapchainImage(p->sc3[e], &ai, &si))) return false;
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        if(xrWaitSwapchainImage(p->sc3[e], &wi)!=XR_SUCCESS) return false;
        glBindFramebuffer(GL_FRAMEBUFFER, p->fbos3[e][si]);
        glViewport(0, 0, p->w, p->h);
        glUseProgram(app.prog3d);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, src);
        glUniform1i(app.u3Src, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, p->depthTex ? p->depthTex : src);
        glUniform1i(app.u3Dep, 1);
        glUniform1i(app.u3Mode, mode);
        glActiveTexture(GL_TEXTURE0);
        glUniform4f(app.u3Rect, rect[0], rect[1], rect[2], rect[3]);
        glUniform1f(app.u3Eye, e == 0 ? 1.f : -1.f);
        glUniform1f(app.u3Str, str);
        glUniform4f(app.u3Crop, p->crop[0], p->crop[1], p->crop[2], p->crop[3]);
        glUniform1f(app.u3Fill, p->fillOn ? 1.f : 0.f);
        glBindVertexArray(app.vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if(XR_FAILED(xrReleaseSwapchainImage(p->sc3[e], &ri))) return false;
    }
    return true;
}

/// Altura del piso del ambiente en un punto (en el cine, cada fila de butacas está a otra altura)
static float floorAt(App &app, float x, float z) {
    if (g_env != 2) return app.worldY;
    float qx = x - app.anc[0], qz = z - app.anc[2];
    float lz = qx * app.fwd[0] + qz * app.fwd[2];
    int row = (int)lroundf(lz / 1.1f);
    row = std::max(-12, std::min(6, row));
    return app.worldY - 0.28f * row;
}

/// ¿Ese punto del piso está dentro del lugar? (living: entre las paredes; espacio: la plataforma; cine: la sala)
static bool insideRoom(const App &app, float x, float z) {
    float q[3] = {x - app.anc[0], 0, z - app.anc[2]};
    float lx = q[0] * -app.fwd[2] + q[2] * app.fwd[0], lz = q[0] * app.fwd[0] + q[2] * app.fwd[2];
    return g_env == 1 ? false   // (espacio: no hay adónde ir)
         : g_env == 4 ? sqrtf(lx * lx + lz * lz) < 20.0f
         : g_env == 2 ? (fabsf(lx) < 10.5f && lz > -13.5f && lz < 6.5f)
         : (fabsf(lx) < 3.1f && lz > -2.5f && lz < 2.45f);
}

/// Teletransporte: con el joystick derecho hacia abajo se apunta al piso; al soltarlo, aparecés ahí
static bool teleportInput(App &app, XrTime time, const XrView &head) {
    if (g_loadingNow) { app.tpAim = false; return false; }   // en la pantalla de carga no te movés ni girás
    XrVector2f st = getVec2(app, app.aStick, 1);
    // Sin controles: el joystick virtual de la mano derecha (gestos de la sala)
    if (g_handMove && freeHand(1) && g_rh.h[1].active && g_rh.h[1].v.joy) st = {g_rh.h[1].v.sx, g_rh.h[1].v.sy};
    if (g_env == 3 || g_env >= 5) st = {0, 0};   // passthrough y los lugares de VRmin OS: no te movés (ni girás ni te teletransportás), como en visionOS
    if (g_env == 1) st.y = 0;      // espacio: flotás (girar sí; ir a otro lado no: no hay piso)
    // Sin controles, con la mano derecha en «pistola» (índice estirado, los otros tres dedos cerrados):
    //  · apuntando hacia adelante sale el arco; bajá el pulgar («disparo») para ir ahí
    //  · apuntando a un costado (más de 40°), el pulgar gira la sala hacia ese lado
    const RealHands::Hand &RH = g_rh.h[1];
    // (en tu cuarto y en los lugares de VRmin OS no te movés: tampoco con la mano)
    const bool handPoint = g_handMove && g_env != 3 && g_env < 5 && freeHand(1) && RH.active && RH.gPoint && app.hp[1].down < 0 && app.hp[1].grab < 0;   // (aunque el láser esté sobre una pantalla)
    static bool shotPrev = false;
    const bool shot = handPoint && RH.gShot && !shotPrev;
    shotPrev = handPoint && RH.gShot;
    bool handAim = false;
    float turnA = 0;
    if (handPoint) {
        float m[9]; quatToMat(head.pose.orientation, m);
        float fx = -m[6], fz = -m[8], fl = sqrtf(fx * fx + fz * fz);
        float px = RH.gPointD[0], pz = RH.gPointD[2], pl = sqrtf(px * px + pz * pz);
        if (fl > 1e-3f && pl > 0.2f) {
            fx /= fl; fz /= fl; px /= pl; pz /= pl;
            float side = px * -fz + pz * fx;            // + = a la derecha de donde mirás
            float fwdDot = px * fx + pz * fz;
            float ang = atan2f(side, fwdDot);
            if (fabsf(ang) < 40.f * (float)M_PI / 180.f) handAim = RH.gPointD[1] < -0.25f || app.tpAim;   // hacia el piso (apuntar a una pantalla no saca el arco)
            else if (shot) turnA = (side > 0 ? 1.f : -1.f) * g_snapDeg.load() * (float)M_PI / 180.f;
        }
    }
    // «Traer todo al frente»: el ángulo entre hacia dónde mira la sala y hacia dónde mirás vos
    { int64_t at = g_recenterAt.load(); if (at && time >= (XrTime)at) { g_recenterAt = 0; g_recenterIn = 3; } }
    if (g_recenterIn > 0 && --g_recenterIn == 0) g_recenter = true;
    bool gather = false;
    if (g_recenter.exchange(false)) {
        if(arcRequested) javaClose(ARC_ID);
        roomPins::nextLocate=0;
        for(auto &s:roomPins::slots) if(!s.space && !s.creating && !s.stored) s.valid=false;
        if(!roomPins::slots[roomPins::WALL].stored && !roomPins::slots[roomPins::WALL].space)
            roomPins::wallOn=false;
        macPinned.store(false);
        { std::lock_guard<std::mutex> lock(g_see.lk); g_see.topAt = 0; }
        if (g_macBtnShown) { g_macBtnShown = false; javaMacButton(false); }
        // también hasta donde estás: si te habías corrido del lugar donde empezaste (o el botón de Meta movió el
        // espacio), la sala y las ventanas vienen con vos; si no, quedaban donde estabas antes
        {
            const float d[2] = {head.pose.position.x - app.home[0], head.pose.position.z - app.home[1]};
            app.anc[0] = head.pose.position.x; app.anc[2] = head.pose.position.z; app.push[0] = app.push[1] = app.pushed[0] = app.pushed[1] = 0;
            for (int k = 0; k < 3; k++) app.fwd[k] = app.face[k];   // (el lugar, derecho otra vez)
            std::lock_guard<std::mutex> lk(g_uiLock);
            for (UiPanel *p : g_ui) { p->pose.position.x += d[0]; p->pose.position.z += d[1]; }
        }
        float m[9]; quatToMat(head.pose.orientation, m);
        float hx = -m[6], hz = -m[8];
        if (hx * hx + hz * hz > 1e-4f) turnA = atan2f(app.fwd[0] * hz - app.fwd[2] * hx, app.fwd[0] * hx + app.fwd[2] * hz);
        // (el signo: girar fwd hacia la mirada con la misma convención que el giro del joystick)
        turnA = -turnA;
        gather = true;
    }
    static XrTime lastT = 0;
    float dt = lastT ? std::min(0.05f, (time - lastT) * 1e-9f) : 0.f;
    lastT = time;
    bool moving = false;
    const bool rightFree = app.hp[1].down < 0 && app.hp[1].grab < 0;
    // Girar con el joystick derecho a los costados (gira el mundo alrededor de tu cabeza): por saltos o suave
    static bool turned = false;
    if (g_turnMode == 1) {
        if (fabsf(st.x) > 0.25f && rightFree) {   // (también con el láser sobre una pantalla)
            float k = (fabsf(st.x) - 0.25f) / 0.75f;
            turnA += (st.x > 0 ? 1.f : -1.f) * k * g_turnSpeed.load() * (float)M_PI / 180.f * dt;
            moving = true;
        }
    } else if (fabsf(st.x) > 0.7f && !turned && rightFree) {
        turned = true;
        turnA = (st.x > 0 ? 1.f : -1.f) * g_snapDeg.load() * (float)M_PI / 180.f;
    }
    // Caminar con el joystick izquierdo (o el puño izquierdo con el pulgar encima), hacia donde mirás
    if (g_moveMode >= 1 && dt > 0 && g_env != 3 && g_env < 5) {
        XrVector2f mv = getVec2(app, app.aStick, 0);
        if (g_handMove && freeHand(0) && g_rh.h[0].active && g_rh.h[0].v.joy) mv = {g_rh.h[0].v.sx, g_rh.h[0].v.sy};   // (joystick virtual de la mano)
        float ml = sqrtf(mv.x * mv.x + mv.y * mv.y);
        if (ml > 0.2f && app.hp[0].down < 0 && app.hp[0].grab < 0) {   // (también con el láser sobre una pantalla)
            float m[9]; quatToMat(head.pose.orientation, m);
            float fx = -m[6], fz = -m[8], fl = sqrtf(fx * fx + fz * fz);
            if (fl > 1e-3f) {
                fx /= fl; fz /= fl;
                float rx = -fz, rz = fx;
                float k = std::min(1.f, (ml - 0.2f) / 0.8f) * g_moveSpeed.load() * dt / ml;
                float d[3] = {(fx * mv.y + rx * mv.x) * k, 0, (fz * mv.y + rz * mv.x) * k};
                if (insideRoom(app, head.pose.position.x + d[0], head.pose.position.z + d[2])) {
                    app.anc[0] -= d[0]; app.anc[2] -= d[2];
                    // Cine: caminando por las gradas, el piso sube o baja de a poco (como una rampa), así no lo atravesás
                    float dy = 0;
                    if (g_env == 2) {
                        float qx = head.pose.position.x - app.anc[0], qz = head.pose.position.z - app.anc[2];
                        float row = std::max(-12.f, std::min(6.f, (qx * app.fwd[0] + qz * app.fwd[2]) / 1.1f));
                        dy = app.worldY - 0.28f * row;   // (altura del piso donde estás ahora: tiene que quedar en 0)
                        app.worldY -= dy;
                    }
                    std::lock_guard<std::mutex> lk(g_uiLock);
                    for (UiPanel *p : g_ui) { p->pose.position.x -= d[0]; p->pose.position.z -= d[2]; p->pose.position.y -= dy; }
                }
                moving = true;
            }
        }
    }
    // Viñeta: los bordes se oscurecen mientras te movés de forma continua (marea menos)
    {
        float target = (moving && g_vignette) ? 1.f : 0.f;
        g_vigAmt += (target - g_vigAmt) * std::min(1.f, dt * 8.f);
    }
    if (turnA != 0) {
        if (g_vignette && fabsf(turnA) > 0.1f) g_vigAmt = std::max(g_vigAmt, 0.85f);   // (giro por saltos: parpadeo suave)
        float a = turnA;
        float c = cosf(a), sn = sinf(a), hx = head.pose.position.x, hz = head.pose.position.z;
        auto rot = [&](float &x, float &z) { float dx = x - hx, dz = z - hz; x = hx + dx * c + dz * sn; z = hz - dx * sn + dz * c; };
        rot(app.anc[0], app.anc[2]);
        float fx = app.fwd[0], fz = app.fwd[2];
        app.fwd[0] = fx * c + fz * sn; app.fwd[2] = -fx * sn + fz * c;
        XrQuaternionf q{0, sinf(a / 2), 0, cosf(a / 2)};
        std::lock_guard<std::mutex> lk(g_uiLock);
        for (UiPanel *p : g_ui) {
            rot(p->pose.position.x, p->pose.position.z);
            const XrQuaternionf &o = p->pose.orientation;
            p->pose.orientation = {q.w * o.x + q.x * o.w + q.y * o.z - q.z * o.y, q.w * o.y - q.x * o.z + q.y * o.w + q.z * o.x,
                                   q.w * o.z + q.x * o.y - q.y * o.x + q.z * o.w, q.w * o.w - q.x * o.x - q.y * o.y - q.z * o.z};
        }
    }
    if (gather) { app.home[0] = app.anc[0]; app.home[1] = app.anc[2]; for (int k = 0; k < 3; k++) app.face[k] = app.fwd[k]; }
    if (gather && !fixedScreenEnv()) {   // (la sala ya mira con vos: ahora, la pantalla de la Mac —o la ventana más grande— adelante, con las demás alrededor)
        std::lock_guard<std::mutex> lk(g_uiLock);
        UiPanel *lead = nullptr;
        for (UiPanel *p : g_ui) if (windowLike(p) && p->placed && !p->pinned && panelShown(p) &&
                                    (!lead || (p->tv && !lead->tv) || (p->tv == lead->tv && p->wm > lead->wm))) lead = p;
        const float m[3] = {head.pose.position.x, head.pose.position.y, head.pose.position.z};
        for (int i = 0; i < 3; i++) app.headPos[i] = m[i];
        app.headFwd[0] = app.fwd[0]; app.headFwd[1] = 0; app.headFwd[2] = app.fwd[2];   // (inView: hacia donde quedó mirando la sala)
        auto free = [](const UiPanel *p) { return windowLike(p) && p->placed && !p->pinned; };
        // Lleva una ventana a ese ángulo de adelante, mirándote, con las que cumplan with
        auto bring = [&](const UiPanel *p, float ang, auto with) {
            const float d = std::clamp(hypotf(p->pose.position.x - m[0], p->pose.position.z - m[2]), 1.2f, 3.f), c = cosf(ang), sn = sinf(ang);
            const float pos[3] = {m[0] + (app.fwd[0] * c - app.fwd[2] * sn) * d, m[1] - 0.05f, m[2] + (app.fwd[0] * sn + app.fwd[2] * c) * d};
            const XrPosef change = poseMul({facingTilt(pos, m), {pos[0], pos[1], pos[2]}}, roomPins::inverse(p->pose));
            for (UiPanel *q : g_ui) if (free(q) && with(q)) { q->pose = poseMul(change, q->pose); saveLayout(q); }
        };
        if (lead && !inView(app, lead->pose)) bring(lead, 0, [](UiPanel *) { return true; });
        // Las que igual quedaron atrás o de costado: a los lados de la principal, cada grupo entero
        int n = 0;
        std::set<int> moved;
        for (UiPanel *p : g_ui) {
            if (!free(p) || !panelShown(p) || inView(app, p->pose) || (p->glue && (moved.count(p->glue) || (lead && lead->glue == p->glue)))) continue;
            const float d[3] = {p->pose.position.x - m[0], 0, p->pose.position.z - m[2]};
            const float ez[3] = {0, 0, 1};
            float face[3]; rotate(p->pose.orientation, ez, face);
            const float flat = hypotf(d[0], d[2]);
            if (dot3(d, app.fwd) > 0.2f * flat && -dot3(d, face) > 0.35f * flat) continue;   // (a un costado, pero a la vista y mirándote: donde la pusiste)
            if (p->glue) moved.insert(p->glue);
            const int id = p->id, glue = p->glue;
            bring(p, (n % 2 ? -1.f : 1.f) * (0.75f + 0.35f * (n / 2)), [&](UiPanel *q) { return q->id == id || (glue && q->glue == glue); });
            n++;
        }
    }
    if (fabsf(st.x) < 0.3f) turned = false;
    // Mover el mundo (habitación, TV y ventanas) para que tu cabeza quede sobre el punto elegido
    auto doTeleport = [&]() {
        if (g_vignette) g_vigAmt = 1.f;   // un parpadeo suave de los bordes al aparecer en el lugar nuevo
        float d[3] = {app.tpTgt[0] - head.pose.position.x, 0, app.tpTgt[2] - head.pose.position.z};
        // y bajarlo o subirlo para que el piso de destino (por ejemplo otra fila del cine) quede bajo tus pies
        float dy = app.tpTgt[1];
        app.anc[0] -= d[0]; app.anc[2] -= d[2];
        app.worldY -= dy;
        std::lock_guard<std::mutex> lk(g_uiLock);
        for (UiPanel *p : g_ui) { p->pose.position.x -= d[0]; p->pose.position.z -= d[2]; p->pose.position.y -= dy; }
    };
    bool hold = handAim || (!handPoint && g_moveMode != 1 && st.y < -0.65f && app.hp[1].hover < 0 && app.hp[1].down < 0 && app.hp[1].grab < 0);
    if (!hold) {
        // (con la mano, dejar de apuntar cancela; con el joystick, soltarlo te lleva)
        if (app.tpAim && !app.tpByHand && st.y > -0.3f && app.tpOk) doTeleport();
        if (app.tpAim && (app.tpByHand || st.y > -0.3f)) { app.tpAim = false; app.tpArc.clear(); }
        return false;
    }
    app.tpAim = true;
    app.tpByHand = handAim;
    float p[3], d[3];
    if (handAim) {   // con la mano: el arco sale de la punta del índice, hacia donde apunta
        for (int k = 0; k < 3; k++) { p[k] = RH.gPointO[k]; d[k] = RH.gPointD[k]; }
    } else {
        XrSpaceLocation a{XR_TYPE_SPACE_LOCATION};
        if (XR_FAILED(xrLocateSpace(app.aimSpace[1], app.space, time, &a)) || !(a.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) return true;
        p[0] = a.pose.position.x; p[1] = a.pose.position.y; p[2] = a.pose.position.z;
        const float fw[3] = {0, 0, -1};
        rotate(a.pose.orientation, fw, d);
    }
    float v[3] = {d[0] * 6.5f, d[1] * 6.5f, d[2] * 6.5f};
    app.tpArc.clear();
    app.tpOk = false;
    for (int i = 0; i < 70; i++) {
        float np[3] = {p[0] + v[0] * 0.025f, p[1] + v[1] * 0.025f, p[2] + v[2] * 0.025f};
        v[1] -= 9.8f * 0.025f;
        float fy = floorAt(app, np[0], np[2]);
        if (np[1] <= fy) {
            float t = (p[1] - fy) / std::max(1e-4f, p[1] - np[1]);
            for (int k = 0; k < 3; k++) app.tpTgt[k] = p[k] + (np[k] - p[k]) * t;
            app.tpTgt[1] = fy;
            // ¿Cae dentro del lugar? (living: entre las paredes y antes del mueble; espacio: sobre la plataforma)
            app.tpOk = insideRoom(app, app.tpTgt[0], app.tpTgt[2]);
            for (int k = 0; k < 3; k++) app.tpArc.push_back(app.tpTgt[k]);
            break;
        }
        if (i % 2 == 0) for (int k = 0; k < 3; k++) app.tpArc.push_back(np[k]);
        for (int k = 0; k < 3; k++) p[k] = np[k];
    }
    if (handAim && shot && app.tpOk) { doTeleport(); app.tpAim = false; app.tpArc.clear(); return false; }
    return true;
}

// ---------------------------------------------------------------- VRmin OS: el lago (ambiente tipo visionOS)
// Un lago quieto al atardecer: montañas lejanas con bruma, el cielo y su reflejo en el agua, y la orilla debajo tuyo.
// La orilla y las ondas están ancladas al piso. El cielo y las montañas quedan al infinito.
static void renderLake(App &app, const XrView &view) {
    if (!app.lakeProg) {
        const char *vs = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    uv = (p + 1.0) * 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
})";
        const char *fs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform vec3 lakeEye;
uniform mat3 rot;
uniform vec3 fwd;
uniform vec3 rgt;
uniform float time;
in vec2 uv;
out vec4 o;
float h2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float n2(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(h2(i), h2(i + vec2(1.0, 0.0)), f.x), mix(h2(i + vec2(0.0, 1.0)), h2(i + vec2(1.0, 1.0)), f.x), f.y);
}
// perfil de una cordillera según hacia dónde mirás (en un círculo: no hay costura atrás)
float ridge(float az, float freq, float seed) {
    vec2 c = vec2(cos(az), sin(az));
    float a = 0.0, amp = 0.5, fr = freq;
    for (int i = 0; i < 4; i++) { a += amp * (1.0 - abs(n2(c * fr + seed) * 2.0 - 1.0)); fr *= 2.03; amp *= 0.5; }
    return a;
}
vec3 sky(float e, float az) {
    vec3 c = mix(vec3(0.93, 0.71, 0.58), vec3(0.16, 0.24, 0.42), pow(clamp(e, 0.0, 1.0), 0.45));
    float d = acos(clamp(cos(e - 0.04) * cos(az - 0.45), -1.0, 1.0));   // el sol, bajo y un poco a la derecha
    return c + vec3(1.0, 0.75, 0.5) * (0.35 * exp(-d * 6.0) + 0.9 * exp(-d * 60.0));
}
vec3 scene(float e, float az) {
    // una montaña nevada adelante (como el monte Hood de visionOS), cordilleras lejanas y un bosque oscuro en la orilla
    // Ninguna cima alcanza 0.32 radianes. Evitar las 12 octavas de ruido en el cielo y su reflejo.
    if (e > 0.32) return sky(e, az);
    float peakOffset = (az - 0.15) / 0.17;
    float pk = 0.21 * exp(-peakOffset * peakOffset) * (0.85 + 0.15 * ridge(az, 7.0, 5.1));
    float far = 0.035 + 0.07 * ridge(az, 1.6, 3.7) + pk;
    float near = 0.055 * ridge(az + 1.3, 2.4, 9.1) - 0.006;
    vec3 c = sky(e, az);
    vec3 farC = vec3(0.47, 0.46, 0.57) * (0.85 + 0.25 * smoothstep(0.0, far, e));
    float snow = smoothstep(0.085, 0.12, e) * (0.75 + 0.25 * n2(vec2(az * 40.0, e * 40.0)));
    vec3 snowC = vec3(0.92, 0.86, 0.88) * (0.78 + 0.22 * smoothstep(-0.12, 0.12, az - 0.15));   // (del lado del sol, más clara)
    farC = mix(farC, snowC, snow);
    c = mix(c, farC, 1.0 - smoothstep(far - 0.002, far, e));
    vec3 nearC = vec3(0.09, 0.12, 0.12) + 0.05 * n2(vec2(az * 160.0, e * 160.0));
    c = mix(c, nearC, 1.0 - smoothstep(near - 0.002, near, e));
    return mix(c, vec3(0.70, 0.60, 0.62), 0.35 * exp(-max(e, 0.0) * 40.0));   // bruma sobre el agua
}
void main() {
    vec3 dv = normalize(vec3(mix(tanLRDU.x, tanLRDU.y, uv.x), mix(tanLRDU.z, tanLRDU.w, uv.y), -1.0));
    vec3 dw = rot * dv;
    float az = atan(dot(dw, rgt), dot(dw, fwd));
    float e = asin(clamp(dw.y, -1.0, 1.0));
    vec3 c;
    if (e >= 0.0) c = scene(e, az);
    else {
        // Intersección de cada rayo con el suelo en metros. La misma piedra
        // ocupa el mismo punto del espacio para ambos ojos y al agacharse.
        vec2 p = lakeEye.xz + dw.xz * (lakeEye.y / max(-dw.y, 0.001));
        float radius = length(p);
        float shore = 1.0 - smoothstep(1.85, 2.55, radius);
        vec3 rock = vec3(0.13, 0.12, 0.12) * (0.7 + 0.6 * n2(p * 32.0));
        c = rock;
        if (shore < 1.0) {
            // Desvanecer el detalle lejano evita centelleo en el horizonte.
            float w = (0.0012 * sin(dot(p, vec2(2.5, 7.0)) + time * 0.9)
                     + 0.0008 * sin(dot(p, vec2(-5.0, 4.0)) - time * 1.3))
                     * (1.0 - smoothstep(8.0, 28.0, radius));
            vec3 r = scene(-e + w, az + w * 2.0);
            float fres = 0.25 + 0.75 * pow(1.0 - clamp(-e * 1.6, 0.0, 1.0), 4.0);
            c = mix(mix(vec3(0.05, 0.08, 0.12), r * 0.9, fres), rock, shore);
        }
    }
    c += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;   // sin escalones en el degradé
    o = vec4(c, 1.0);
})";
        app.lakeProg = glCreateProgram();
        glAttachShader(app.lakeProg, compileShader(GL_VERTEX_SHADER, vs));
        glAttachShader(app.lakeProg, compileShader(GL_FRAGMENT_SHADER, fs));
        glLinkProgram(app.lakeProg);
        GLint ok = 0; glGetProgramiv(app.lakeProg, GL_LINK_STATUS, &ok);
        if (!ok) { char log[1024]; glGetProgramInfoLog(app.lakeProg, sizeof log, nullptr, log); LOGE("Lago: %s", log); }
        app.lEye = glGetUniformLocation(app.lakeProg, "lakeEye");
        app.lTan = glGetUniformLocation(app.lakeProg, "tanLRDU");
        app.lRot = glGetUniformLocation(app.lakeProg, "rot");
        app.lFwd = glGetUniformLocation(app.lakeProg, "fwd");
        app.lRgt = glGetUniformLocation(app.lakeProg, "rgt");
        app.lTime = glGetUniformLocation(app.lakeProg, "time");
    }
    glClearColor(0, 0, 0, 1);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(app.lakeProg);
    const auto &eye = view.pose.position;
    glUniform3f(app.lEye, eye.x - app.anc[0], std::max(0.05f, eye.y + (app.stageSpace ? 0.f : 1.6f)), eye.z - app.anc[2]);
    glUniform4f(app.lTan, tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(app.lRot, 1, GL_FALSE, m);
    glUniform3f(app.lFwd, app.fwd[0], 0, app.fwd[2]);
    glUniform3f(app.lRgt, -app.fwd[2], 0, app.fwd[0]);
    glUniform1f(app.lTime, (float)fmod(app.environmentMs / 1000.0, 1000.0));
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);    glBindVertexArray(0);
}

static void initReveal(App &app) {
    const char *vs = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    uv = (p + 1.0) * 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
})";
    const char *fs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform mat3 rot;
uniform vec3 fwd;
uniform float ang;
in vec2 uv;
out vec4 o;
void main() {
    vec3 dv = normalize(vec3(mix(tanLRDU.x, tanLRDU.y, uv.x), mix(tanLRDU.z, tanLRDU.w, uv.y), -1.0));
    vec3 dw = rot * dv;
    float a = acos(clamp(dot(dw, fwd), -1.0, 1.0));
    // borde muy suave que avanza desde atrás tuyo hacia adelante (con un poco de grano para que no se vean escalones)
    float m = 1.0 - smoothstep(ang - 0.75, ang, a);
    m = clamp(m + (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 128.0, 0.0, 1.0);
    o = vec4(m);
})";
    app.maskProg = glCreateProgram();
    glAttachShader(app.maskProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.maskProg, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(app.maskProg);
    app.mTan = glGetUniformLocation(app.maskProg, "tanLRDU");
    app.mRot = glGetUniformLocation(app.maskProg, "rot");
    app.mFwd = glGetUniformLocation(app.maskProg, "fwd");
    app.mAng = glGetUniformLocation(app.maskProg, "ang");
    // El borde de la transición entre salas brilla en ámbar, con chispitas (se suma a la imagen)
    const char *gfs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform mat3 rot;
uniform vec3 fwd;
uniform float ang, str;
in vec2 uv;
out vec4 o;
void main() {
    vec3 dv = normalize(vec3(mix(tanLRDU.x, tanLRDU.y, uv.x), mix(tanLRDU.z, tanLRDU.w, uv.y), -1.0));
    vec3 dw = rot * dv;
    float a = acos(clamp(dot(dw, fwd), -1.0, 1.0));
    float x = (a - (ang - 0.37)) / 0.11;
    float ring = exp(-x * x);
    vec3 cell = floor(dw * 90.0);
    float h = fract(sin(dot(cell, vec3(127.1, 311.7, 74.7))) * 43758.5453);
    float spark = h > 0.93 ? smoothstep(0.32, 0.0, length(fract(dw * 90.0) - 0.5)) * exp(-x * x * 0.25) : 0.0;
    o = vec4(vec3(1.0, 0.68, 0.30) * (ring * 1.0 + spark * 1.5) * str, 0.0);
})";
    app.glowProg = glCreateProgram();
    glAttachShader(app.glowProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.glowProg, compileShader(GL_FRAGMENT_SHADER, gfs));
    glLinkProgram(app.glowProg);
    app.gTan = glGetUniformLocation(app.glowProg, "tanLRDU");
    app.gRot = glGetUniformLocation(app.glowProg, "rot");
    app.gFwd = glGetUniformLocation(app.glowProg, "fwd");
    app.gAng = glGetUniformLocation(app.glowProg, "ang");
    app.gStr = glGetUniformLocation(app.glowProg, "str");
    // La ventana que crece (ver applyWindowOpen): adentro lo nuevo, afuera el vacío; se mezcla encima de lo ya dibujado
    const char *wfs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform mat3 rot;
uniform vec3 fwd, rgt;
uniform vec2 halfSz;
uniform float rad, str, fill, appear;
in vec2 uv;
out vec4 o;
void main() {
    vec3 dv = normalize(vec3(mix(tanLRDU.x, tanLRDU.y, uv.x), mix(tanLRDU.z, tanLRDU.w, uv.y), -1.0));
    vec3 dw = rot * dv;
    // (una ventana plana delante tuyo, a 1 m: bordes rectos; lo de atrás se completa con «fill» al final)
    float fz = dot(dw, fwd);
    vec2 p = fz > 0.05 ? vec2(dot(dw, rgt), dw.y) / fz : vec2(1e3);
    vec2 q = abs(p) - (halfSz - rad);
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rad;   // > 0: afuera
    float m = max((1.0 - smoothstep(-0.006, 0.006, d)) * appear, fill);
    float x = d / 0.010;
    float ring = exp(-x * x) * str * appear * (1.0 - fill);
    vec3 vacio = vec3(0.036, 0.031, 0.026);   // (el negro cálido de la pantalla de carga)
    vec3 c = vacio * (1.0 - m) + vec3(1.0, 0.68, 0.30) * ring * 0.55;
    c += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0 * (1.0 - m);
    o = vec4(c, 1.0 - m);
})";
    app.winProg = glCreateProgram();
    glAttachShader(app.winProg, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(app.winProg, compileShader(GL_FRAGMENT_SHADER, wfs));
    glLinkProgram(app.winProg);
    app.wTan = glGetUniformLocation(app.winProg, "tanLRDU");
    app.wRot = glGetUniformLocation(app.winProg, "rot");
    app.wFwd = glGetUniformLocation(app.winProg, "fwd");
    app.wRgt = glGetUniformLocation(app.winProg, "rgt");
    app.wHalf = glGetUniformLocation(app.winProg, "halfSz");
    app.wRad = glGetUniformLocation(app.winProg, "rad");
    app.wStr = glGetUniformLocation(app.winProg, "str");
    app.wFill = glGetUniformLocation(app.winProg, "fill");
    app.wAppear = glGetUniformLocation(app.winProg, "appear");
}

/// El borde brillante de la transición (se dibuja encima, sumando luz)
static void applyGlow(App &app, const XrView &view, float r) {
    if (!app.glowProg) return;
    float str = std::min(1.f, 6.f * r * (1.f - r));
    if (str < 0.02f) return;
    glUseProgram(app.glowProg);
    glUniform4f(app.gTan, tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(app.gRot, 1, GL_FALSE, m);
    glUniform3fv(app.gFwd, 1, app.revealFwd);
    glUniform1f(app.gAng, r * ((float)M_PI + 0.8f));
    glUniform1f(app.gStr, str);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

/// Entrar o salir de un juego: la imagen nueva se abre desde el centro de la vista (afuera, negro)
static void applyWindowOpen(App &app, const XrView &view, float t) {
    // (t en segundos) 0–0,45: lo nuevo aparece de a poco en una ventana del tamaño de la tarjeta de carga, que se
    // agranda apenas; 0,45–1,9: la ventana crece hasta rodearte, arrancando y terminando despacio
    float a = std::min(1.f, t / 0.45f);
    const float appear = a * a * (3 - 2 * a);
    float k = std::min(1.f, std::max(0.f, (t - 0.45f) / 1.45f));
    k = k < 0.5f ? 4 * k * k * k : 1 - powf(-2 * k + 2, 3) / 2;
    // (en el plano a 1 m: empieza del tamaño de la tarjeta de carga y termina más allá de lo que ves; al final se completa todo)
    const float s0 = 0.92f + 0.08f * appear;
    const float hx = 0.31f * s0 + k * (4.0f - 0.31f), hy = 0.19f * s0 + k * (2.6f - 0.19f);
    glUseProgram(app.winProg);
    glUniform4f(app.wTan, tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(app.wRot, 1, GL_FALSE, m);
    glUniform3fv(app.wFwd, 1, app.transFwd);
    glUniform3f(app.wRgt, -app.transFwd[2], 0, app.transFwd[0]);
    glUniform2f(app.wHalf, hx, hy);
    glUniform1f(app.wRad, 0.03f + k * 0.6f);
    glUniform1f(app.wStr, 1.f - k);
    glUniform1f(app.wFill, std::min(1.f, std::max(0.f, (k - 0.75f) / 0.25f)));
    glUniform1f(app.wAppear, appear);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);   // (el alfa queda: con passthrough, igual que antes)
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

/// Cuánto del ambiente se ve (0 = solo tu cuarto real, 1 = todo el ambiente), con aceleración suave
static float revealAmount(App &app) {
    double t = nowMs();
    float r = app.revealStart > 0 ? (float)std::min(1.0, (t - app.revealStart) / 2000.0) : 0.f;
    if (app.exitStart > 0) r = std::min(r, (float)std::max(0.0, 1.0 - (t - app.exitStart) / 2000.0));
    if (app.envSwitchStart > 0 && app.envSwitchPT) {   // cambio de/al passthrough: se cierra (0,9 s) y se abre la nueva (0,9 s)
        double k = (t - app.envSwitchStart) / 900.0;
        r = std::min(r, (float)std::min(1.0, std::max(0.0, k < 1.0 ? 1.0 - k : k - 1.0)));
    }
    return r * r * r * (r * (6 * r - 15) + 10);   // arranca y termina despacio
}

/// Deja ver tu cuarto real fuera del círculo que se va abriendo (multiplica la imagen ya dibujada)
static void applyReveal(App &app, const XrView &view, float r) {
    glUseProgram(app.maskProg);
    glUniform4f(app.mTan, tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(app.mRot, 1, GL_FALSE, m);
    glUniform3fv(app.mFwd, 1, app.revealFwd);
    glUniform1f(app.mAng, r * ((float)M_PI + 0.8f));
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

/// La perilla (VRmin OS): como girar la corona en visionOS, el ambiente ocupa un círculo que se abre desde adelante
/// (0 = solo tu cuarto, 1 = todo el ambiente); afuera del círculo se ve tu cuarto real
/// VRmin OS, como en visionOS: la sombra de cada ventana en el piso, muy suave (más leve y más ancha cuanto más alta está
/// la ventana). Ayuda a sentir dónde está. En tu cuarto y en los lugares; en Órbita no (no hay piso).
static void drawShadows(App &app, const XrView &view) {
    if (!app.stageSpace || g_inGameNow || g_saver.load()) return;   // (ahorro de batería: sin sombras)
    static GLuint prog = 0; static GLint uVP = -1, uA = -1, uPlace = -1, uWater = -1;
    if (!prog) {
        const char *vs = R"(#version 300 es
layout(location = 0) in vec3 pos;
layout(location = 1) in vec2 uvIn;
uniform mat4 VP;
uniform vec4 place;   // (el centro del lugar y hacia dónde mira)
out vec2 uv;
out highp vec2 at;
void main() { uv = uvIn * 2.0 - 1.0; vec2 q = pos.xz - place.xy; at = vec2(place.z * q.y - place.w * q.x, dot(place.zw, q)); gl_Position = VP * vec4(pos, 1.0); })";
        const char *fs = R"(#version 300 es
precision mediump float;
uniform float a;
uniform int water;    // sobre el agua no hay sombra, solo el reflejo: 1 la pileta de la Cueva, 2 el lago alrededor del bote
in vec2 uv;
in highp vec2 at;
out vec4 o;
void main() {
    float k = exp(-dot(uv, uv) * 3.0) * (1.0 - smoothstep(0.75, 1.0, length(uv)));
    if (water == 1) k *= smoothstep(-0.05, 0.25, min(min(distance(at, vec2(1.59, 2.09)) - 0.97, distance(at, vec2(2.81, 2.85)) - 1.42), distance(at, vec2(3.30, 4.54)) - 1.13));
    else if (water == 2) k *= smoothstep(1.0, 0.93, length(at / vec2(0.92, 2.17)));
    o = vec4(0.0, 0.0, 0.0, a * k);
})";
        prog = glCreateProgram();
        glAttachShader(prog, compileShader(GL_VERTEX_SHADER, vs));
        glAttachShader(prog, compileShader(GL_FRAGMENT_SHADER, fs));
        glBindAttribLocation(prog, 0, "pos"); glBindAttribLocation(prog, 1, "uvIn");
        glLinkProgram(prog);
        uVP = glGetUniformLocation(prog, "VP"); uA = glGetUniformLocation(prog, "a"); uPlace = glGetUniformLocation(prog, "place"); uWater = glGetUniformLocation(prog, "water");
    }
    float P[16], V[16], VP[16];
    projMatrix(view.fov, P); viewMatrix(view.pose, V); mul4(P, V, VP);
    std::vector<float> q;
    std::vector<float> al;
    {
        std::unique_lock<std::mutex> ul(g_uiLock, std::try_to_lock);
        if (!ul.owns_lock()) return;
        for (UiPanel *p : g_ui) {
            if (p->dead || !p->placed || p->hud || p->parent || !(p->tv || windowLike(p)) || hiddenByLoading(p)) continue;
            const float bottom = p->pose.position.y - p->hm / 2;
            if (bottom < 0.05f) continue;
            const float lift = std::min(1.f, bottom / 2.5f);
            const float sunWeight=g_env==AURORA_ENV ? app.daylight : 0.f;
            const float a = (0.22f+.11f*sunWeight) * (1.f - 0.7f * lift) * (1.f - g_homeK);
            if (a < 0.01f) continue;
            float ax[3]; const float ex[3] = {1, 0, 0}; rotate(p->pose.orientation, ex, ax);
            float hl = sqrtf(ax[0] * ax[0] + ax[2] * ax[2]); if (hl < 1e-3f) continue;
            const float r[2] = {ax[0] / hl, ax[2] / hl}, f[2] = {-r[1], r[0]};
            const float hw = p->wm * (0.6f + 0.4f * lift), hd = 0.25f + 0.35f * lift + p->wm * 0.12f;   // (más alta, más difuminada)
            const float shift=.28f*sunWeight*std::min(1.3f,bottom);
            const float cx=p->pose.position.x-shift*(-app.fwd[2]*app.solar[0]+app.fwd[0]*app.solar[2]);
            const float cz=p->pose.position.z-shift*(app.fwd[0]*app.solar[0]+app.fwd[2]*app.solar[2]);
            const float cr[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
            const int idx[6] = {0, 1, 2, 2, 1, 3};
            for (int j : idx) {
                q.push_back(cx + r[0] * cr[j][0] * hw + f[0] * cr[j][1] * hd); q.push_back(0.005f);
                q.push_back(cz + r[1] * cr[j][0] * hw + f[1] * cr[j][1] * hd);
                q.push_back((cr[j][0] + 1) * 0.5f); q.push_back((cr[j][1] + 1) * 0.5f);
            }
            al.push_back(a);
        }
    }
    if (al.empty()) return;
    glUseProgram(prog);
    glUniformMatrix4fv(uVP, 1, GL_FALSE, VP);
    glUniform4f(uPlace, app.anc[0], app.anc[2], app.fwd[0], app.fwd[2]); glUniform1i(uWater, g_env == CAVE ? 1 : g_env == AURORA_ENV ? 2 : 0);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // (oscurece; en tu cuarto, tapa un poco el passthrough)
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, q.data());
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, q.data() + 3);
    for (size_t i = 0; i < al.size(); i++) { glUniform1f(uA, al[i]); glDrawArrays(GL_TRIANGLES, (GLint)(i * 6), 6); }
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(1);
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static float dialShown();
static void applyDial(App &app, const XrView &view, float r) {
    glUseProgram(app.maskProg);
    glUniform4f(app.mTan, tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(app.mRot, 1, GL_FALSE, m);
    glUniform3fv(app.mFwd, 1, app.dialFwd);
    glUniform1f(app.mAng, r * ((float)M_PI + 0.8f));
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

/// VRmin OS, como visionOS: la sala se abre alrededor de tu teclado real con un borde muy difuminado (se ve el
/// passthrough que está debajo). Rectángulo redondeado sobre el plano del teclado.
static GLuint g_kbProg = 0;
/// dim ≥ 0: en vez de abrir la sala, oscurece el lugar y tu cuarto al brillo dim, menos tu teclado: ese se ve al 100 %
static void applyKeyboard(App &app, const XrView &view, float dim = -1.f) {
    if (!g_kbProg) {
        const char *vs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform mat3 rot;
uniform vec3 eye, kb, kr, kf;
uniform vec2 hsz;
uniform float dimOn;
out vec3 worldRay;
void main() {
    if (dimOn > .5) {
        vec2 uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
        worldRay = rot * vec3(mix(tanLRDU.x,tanLRDU.y,uv.x), mix(tanLRDU.z,tanLRDU.w,uv.y), -1.);
        gl_Position = vec4(uv*2.-1.,0.,1.);
    } else {
        // Un rectángulo en el plano real del teclado. Cada ojo lo proyecta con su propio FOV.
        vec2 corner = vec2(float(gl_VertexID & 1),float(gl_VertexID >> 1))*2.-1.;
        vec2 q = corner*(hsz+vec2(.075));
        worldRay = kb-eye + kr*q.x + kf*q.y;
        vec3 v = transpose(rot)*worldRay;
        vec2 lo=tanLRDU.xz, hi=tanLRDU.yw;
        gl_Position=vec4((2.*v.xy+(lo+hi)*v.z)/(hi-lo),0.,-v.z);
    }
})";
        const char *fs = R"(#version 300 es
precision highp float;
uniform vec4 tanLRDU;
uniform mat3 rot;
uniform vec3 eye, kb, kr, kf;   // tu ojo; el centro del teclado y sus ejes (derecha y hacia adelante)
uniform vec2 hsz;               // medio ancho y medio fondo
uniform float fade;             // (0 → 1 al aparecer)
uniform float dimOn;            // VRmin OS: la pasada del brillo (negro encima: aOut afuera, aKb sobre tu teclado)
uniform float aOut, aKb;
in vec3 worldRay;
out vec4 o;
void main() {
    vec3 d = normalize(worldRay);
    float m = 0.0;
    if (d.y < -0.02) {
        vec3 p = eye + d * ((kb.y - eye.y) / d.y) - kb;
        // (bien redondeado: las esquinas son casi la mitad del fondo del teclado)
        vec2 q = abs(vec2(dot(p, kr), dot(p, kf))) - hsz + 0.12;
        float s = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.12;   // (negativo adentro, en metros)
        m = 1.0 - smoothstep(-0.06, 0.07, s);                              // (borde muy suave, sobre todo hacia afuera)
        m *= fade * fade * (3.0 - 2.0 * fade);

    }
    o = dimOn > 0.5 ? vec4(0.0, 0.0, 0.0, mix(aOut, aKb, m)) : vec4(1.0 - m);
})";
        g_kbProg = glCreateProgram();
        glAttachShader(g_kbProg, compileShader(GL_VERTEX_SHADER, vs));
        glAttachShader(g_kbProg, compileShader(GL_FRAGMENT_SHADER, fs));
        glLinkProgram(g_kbProg);
    }
    const float yw = g_rh.kbYaw;
    glUseProgram(g_kbProg);
    glUniform4f(glGetUniformLocation(g_kbProg, "tanLRDU"), tanf(view.fov.angleLeft), tanf(view.fov.angleRight), tanf(view.fov.angleDown), tanf(view.fov.angleUp));
    float m[9]; quatToMat(view.pose.orientation, m);
    glUniformMatrix3fv(glGetUniformLocation(g_kbProg, "rot"), 1, GL_FALSE, m);
    glUniform3f(glGetUniformLocation(g_kbProg, "eye"), view.pose.position.x, view.pose.position.y, view.pose.position.z);
    glUniform3f(glGetUniformLocation(g_kbProg, "kb"), g_rh.kbPos[0], g_rh.kbPos[1], g_rh.kbPos[2]);
    glUniform3f(glGetUniformLocation(g_kbProg, "kr"), cosf(yw), 0, -sinf(yw));
    glUniform3f(glGetUniformLocation(g_kbProg, "kf"), -sinf(yw), 0, -cosf(yw));
    glUniform2f(glGetUniformLocation(g_kbProg, "hsz"), g_rh.kbW / 2 * 0.86f * g_rh.kbScale, g_rh.kbD * g_rh.kbScale);   // (de los costados, un poco más justo)
    const bool dimPass = dim >= 0.f;
    glUniform1f(glGetUniformLocation(g_kbProg, "fade"), dimPass && !g_rh.kbShown ? 0.f : g_rh.kbFade);
    glUniform1f(glGetUniformLocation(g_kbProg, "dimOn"), dimPass ? 1.f : 0.f);
    glUniform1f(glGetUniformLocation(g_kbProg, "aOut"), 1.f - dim);
    glUniform1f(glGetUniformLocation(g_kbProg, "aKb"), 0.f);   // (sobre tu teclado no oscurece: se ve al 100 %)
    glEnable(GL_BLEND);
    if (dimPass) glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // (negro encima, con su transparencia: también oscurece tu cuarto)
    else glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glBindVertexArray(app.vao);
    if (dimPass) glDrawArrays(GL_TRIANGLES, 0, 3);
    else glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
}

/// Cambio de sala directo: cuánto de la sala nueva se ve (0 → 1 en 1,5 s), con aceleración suave
static float crossAmount(App &app) {
    if (app.envSwitchStart <= 0 || app.envSwitchPT) return 1.f;
    float r = (float)std::min(1.0, (nowMs() - app.envSwitchStart) / 1500.0);
    return r * r * r * (r * (6 * r - 15) + 10);
}

/// La sala que se va, encima de la nueva fuera del borde: se dibuja aparte (en una textura) y se mezcla con la máscara
// ---------------------------------------------------------------- VRmin OS: foto espacial
// Como las fotos espaciales de visionOS y las fotos 3D de Meta: la foto es una malla con la profundidad que calculó la
// Mac, detrás del marco de su ventana (como mirar por una ventana): al mover la cabeza se ve el relieve de verdad.
static std::mutex g_spLock;
static jobject g_spBuf = nullptr;              // (la imagen RGBA, en memoria de Java hasta que se sube)
static void *g_spPix = nullptr;
static int g_spW = 0, g_spH = 0, g_spDW = 0, g_spDH = 0, g_spId = 0;
static std::vector<uint8_t> g_spDepth;
static float g_spRect[4] = {0, 0, 1, 1};
static bool g_spOn = false, g_spNew = false;
static GLuint g_spProg = 0, g_spVao = 0, g_spCol = 0, g_spDep = 0, g_spBg = 0;
static GLint g_spVP = -1, g_spC = -1, g_spAX = -1, g_spAY = -1, g_spN = -1, g_spS = -1, g_spD = -1, g_spLayer = -1, g_spAsp = -1;
static double g_spAt = 0;   // (cuándo apareció: el relieve crece suave, como en visionOS)
static int g_spCount = 0;

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeSetSpatial(JNIEnv *env, jclass, jint id, jobject buf, jint w, jint h,
                                                          jbyteArray depth, jint dw, jint dh, jfloat x0, jfloat y0, jfloat x1, jfloat y1) {
    std::lock_guard<std::mutex> lk(g_spLock);
    if (g_spBuf) { env->DeleteGlobalRef(g_spBuf); g_spBuf = nullptr; g_spPix = nullptr; }
    void *px = buf ? env->GetDirectBufferAddress(buf) : nullptr;
    // depth: la profundidad de adelante y después la del fondo (rellenado detrás de los bordes), una tras otra
    if (!px || !depth || w <= 0 || h <= 0 || dw <= 0 || dh <= 0 || env->GetArrayLength(depth) < 2 * dw * dh) { g_spOn = false; return; }
    g_spBuf = env->NewGlobalRef(buf); g_spPix = px; g_spW = w; g_spH = h;
    g_spDepth.resize((size_t)2 * dw * dh);
    env->GetByteArrayRegion(depth, 0, 2 * dw * dh, (jbyte *)g_spDepth.data());
    g_spDW = dw; g_spDH = dh; g_spId = id;
    g_spRect[0] = x0; g_spRect[1] = y0; g_spRect[2] = x1; g_spRect[3] = y1;
    if (!g_spOn || g_spId != id) g_spAt = nowMs();
    g_spOn = true; g_spNew = true;
}

static void drawSpatial(App &app, const XrView &view) {
    if (!g_spOn) return;
    {
        std::lock_guard<std::mutex> lk(g_spLock);
        if (g_spNew && g_spPix) {   // (una foto nueva: se sube una vez y se suelta la memoria de Java)
            if (!g_spCol) glGenTextures(1, &g_spCol);
            glBindTexture(GL_TEXTURE_2D, g_spCol);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, app.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, g_spW, g_spH, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_spPix);   // (ya viene en sRGB: así no cambian los colores)
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameterf(GL_TEXTURE_2D, 0x84FE, 8.f);   // (filtro anisotrópico: la foto, nítida aunque la mires de costado)
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (!g_spDep) glGenTextures(1, &g_spDep);
            glBindTexture(GL_TEXTURE_2D, g_spDep);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, g_spDW, g_spDH, 0, GL_RED, GL_UNSIGNED_BYTE, g_spDepth.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (!g_spBg) glGenTextures(1, &g_spBg);
            glBindTexture(GL_TEXTURE_2D, g_spBg);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, g_spDW, g_spDH, 0, GL_RED, GL_UNSIGNED_BYTE, g_spDepth.data() + (size_t)g_spDW * g_spDH);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            g_spNew = false; g_spPix = nullptr;
            JNIEnv *e = jenv();
            if (e && g_spBuf) { e->DeleteGlobalRef(g_spBuf); g_spBuf = nullptr; }
        }
    }
    if (!g_spCol || !g_spDep || !g_spBg) return;
    // dónde está la ventana de la foto (si se ve)
    float C[3], AX[3], AY[3], N[3], S[2];
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        UiPanel *p = nullptr;
        for (UiPanel *q : g_ui) if (q->id == g_spId && !q->dead && q->closeAt == 0 && q->ready && q->placed && panelShown(q) && !hiddenByLoading(q)) p = q;
        if (!p) return;
        axesOf(p, AX, AY, N);
        const float *r = g_spRect;
        float cx = ((r[0] + r[2]) / 2 - 0.5f) * p->wm, cy = (0.5f - (r[1] + r[3]) / 2) * p->hm;
        for (int k = 0; k < 3; k++) C[k] = (&p->pose.position.x)[k] + AX[k] * cx + AY[k] * cy;
        S[0] = (r[2] - r[0]) * p->wm / 2; S[1] = (r[3] - r[1]) * p->hm / 2;
    }
    if (!g_spProg) {
        // dos capas, como las fotos 3D de Meta y las espaciales de Apple: atrás, el fondo «rellenado» (su profundidad se
        // corrió por detrás de los bordes de las cosas); adelante, la foto, que en los bordes de las cosas se hace
        // transparente en vez de estirarse. Al moverte, detrás de un borde se ve fondo, no una tela estirada.
        const char *vs = R"(#version 300 es
uniform mat4 VP;
uniform vec3 C, AX, AY, N;
uniform vec2 S;
uniform float D;
uniform float layer;          // 0 el fondo · 1 adelante
uniform sampler2D dep, bg;
layout(location = 0) in vec2 g;
out vec2 uv;
out float edge;
float depthAt(vec2 q) { return layer > 0.5 ? textureLod(dep, q, 0.0).r : textureLod(bg, q, 0.0).r; }
void main() {
    uv = g;
    float d = depthAt(g);                                        // 1 = cerca
    // cuánto cambia la profundidad alrededor: mucho = el borde de algo (ahí la capa de adelante se hace transparente)
    vec2 e = vec2(1.0 / 320.0, 1.0 / 240.0);
    edge = max(max(abs(depthAt(g + vec2(e.x, 0.0)) - d), abs(depthAt(g - vec2(e.x, 0.0)) - d)),
               max(abs(depthAt(g + vec2(0.0, e.y)) - d), abs(depthAt(g - vec2(0.0, e.y)) - d)));
    vec3 p = C + AX * (g.x * 2.0 - 1.0) * S.x + AY * (1.0 - g.y * 2.0) * S.y + N * ((d - 0.6) * D - (1.0 - layer) * 0.002);
    gl_Position = VP * vec4(p, 1.0);
})";
        const char *fs = R"(#version 300 es
precision highp float;        // (alta: con media, en una foto de 4096 la posición se redondeaba cada 4 píxeles y se veía borrosa)
uniform sampler2D col;
uniform float layer;          // (alta, igual que en el otro shader: si no, el programa no se arma)
uniform float asp;            // ancho / alto de la foto
in vec2 uv;
in float edge;
out vec4 o;
void main() {
    vec4 c = texture(col, uv);
    // esquinas redondeadas (como las fotos en visionOS), con el borde apenas suave
    vec2 q = (uv - 0.5) * vec2(asp, 1.0);
    vec2 b = vec2(asp, 1.0) * 0.5 - 0.045;
    float r = length(max(abs(q) - b, 0.0)) - 0.045;
    float a = 1.0 - smoothstep(-0.006, 0.0, r);
    // (VRmin OS: ya no se hace transparente en los bordes: el fondo de atrás es la misma foto y el borde se veía dos
    //  veces; ahora la profundidad viene suavizada en los bordes —como en los lugares— y ahí la foto se estira apenas)
    o = vec4(c.rgb * a, a);
})";
        g_spProg = glCreateProgram();
        GLuint v = compileShader(GL_VERTEX_SHADER, vs), f = compileShader(GL_FRAGMENT_SHADER, fs);
        glAttachShader(g_spProg, v); glAttachShader(g_spProg, f);
        glLinkProgram(g_spProg);
        glDeleteShader(v); glDeleteShader(f);
        GLint linked = 0; glGetProgramiv(g_spProg, GL_LINK_STATUS, &linked);
        if (!linked) { char log[1024]; glGetProgramInfoLog(g_spProg, sizeof log, nullptr, log); LOGE("Foto espacial: %s", log); sendLog("Foto espacial: el shader no se armó: %s", log); }
        g_spVP = glGetUniformLocation(g_spProg, "VP"); g_spC = glGetUniformLocation(g_spProg, "C");
        g_spAX = glGetUniformLocation(g_spProg, "AX"); g_spAY = glGetUniformLocation(g_spProg, "AY");
        g_spN = glGetUniformLocation(g_spProg, "N"); g_spS = glGetUniformLocation(g_spProg, "S"); g_spD = glGetUniformLocation(g_spProg, "D");
        g_spLayer = glGetUniformLocation(g_spProg, "layer"); g_spAsp = glGetUniformLocation(g_spProg, "asp");
        glUseProgram(g_spProg);
        glUniform1i(glGetUniformLocation(g_spProg, "col"), 0);
        glUniform1i(glGetUniformLocation(g_spProg, "dep"), 1);
        glUniform1i(glGetUniformLocation(g_spProg, "bg"), 2);
        // una grilla de 320 × 240 cuadraditos
        const int GX = 320, GY = 240;
        std::vector<float> vtx; vtx.reserve((GX + 1) * (GY + 1) * 2);
        for (int y = 0; y <= GY; y++) for (int x = 0; x <= GX; x++) { vtx.push_back((float)x / GX); vtx.push_back((float)y / GY); }
        std::vector<uint32_t> idx; idx.reserve(GX * GY * 6);
        for (int y = 0; y < GY; y++) for (int x = 0; x < GX; x++) {
            uint32_t a = y * (GX + 1) + x, b = a + 1, c = a + GX + 1, d = c + 1;
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
        g_spCount = (int)idx.size();
        GLuint vb, ib;
        glGenVertexArrays(1, &g_spVao); glBindVertexArray(g_spVao);
        glGenBuffers(1, &vb); glBindBuffer(GL_ARRAY_BUFFER, vb);
        glBufferData(GL_ARRAY_BUFFER, vtx.size() * sizeof(float), vtx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glGenBuffers(1, &ib); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(uint32_t), idx.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
    }
    float P[16], V[16], VP[16];
    projMatrix(view.fov, P); viewMatrix(view.pose, V); mul4(P, V, VP);
    GLint depthType = GL_NONE;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &depthType);
    if (depthType != GL_NONE) { glClear(GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); }
    glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_spProg);
    glUniformMatrix4fv(g_spVP, 1, GL_FALSE, VP);
    glUniform3fv(g_spC, 1, C); glUniform3fv(g_spAX, 1, AX); glUniform3fv(g_spAY, 1, AY); glUniform3fv(g_spN, 1, N);
    glUniform2f(g_spS, S[0], S[1]);
    // relieve sutil (un sexto del ancho), que crece suave al aparecer: lo cercano sale apenas del marco, el fondo se va atrás
    float grow = (float)std::min(1.0, (nowMs() - g_spAt) / 700.0);
    grow = grow * grow * (3 - 2 * grow);
    glUniform1f(g_spD, 0.17f * 2 * S[0] * grow);
    glUniform1f(g_spAsp, S[0] / std::max(1e-4f, S[1]));
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, g_spBg);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, g_spDep);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_spCol);
    glBindVertexArray(g_spVao);
    for (int layer = 1; layer < 2; layer++) {   // (solo la capa de adelante: ver arriba)
        glUniform1f(g_spLayer, (float)layer);
        glDrawElements(GL_TRIANGLES, g_spCount, GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND);
}

static void renderRoom(App &app, const XrView &view, const TvInfo *tv,int eye);
static void crossFrom(App &app, int e, const XrView &view, const TvInfo *tv, GLuint dstFbo, int w, int h, float k) {
    if (!app.blitProg) {
        const char *vs = R"(#version 300 es
out vec2 uv;
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); })";
        const char *fs = R"(#version 300 es
precision mediump float;
uniform sampler2D tex;
in vec2 uv;
out vec4 o;
void main() { o = vec4(texture(tex, uv).rgb, 1.0); })";
        app.blitProg = glCreateProgram();
        glAttachShader(app.blitProg, compileShader(GL_VERTEX_SHADER, vs));
        glAttachShader(app.blitProg, compileShader(GL_FRAGMENT_SHADER, fs));
        glLinkProgram(app.blitProg);
        app.bTex = glGetUniformLocation(app.blitProg, "tex");
    }
    if (app.xW[e] != w || app.xH[e] != h) {
        if (!app.xTex[e]) { glGenTextures(1, &app.xTex[e]); glGenFramebuffers(1, &app.xFbo[e]); glGenRenderbuffers(1, &app.xDepth[e]); }
        glBindTexture(GL_TEXTURE_2D, app.xTex[e]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindRenderbuffer(GL_RENDERBUFFER, app.xDepth[e]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glBindFramebuffer(GL_FRAMEBUFFER, app.xFbo[e]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, app.xTex[e], 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, app.xDepth[e]);
        app.xW[e] = w; app.xH[e] = h;
    }
    // la sala vieja, en su textura
    glBindFramebuffer(GL_FRAMEBUFFER, app.xFbo[e]);
    glViewport(0, 0, w, h);
    const int cur = g_env;
    g_env = app.envFrom;
    renderRoom(app, view, tv,e);
    g_env = cur;
    glDisable(GL_DEPTH_TEST);
    // la nueva ya está dibujada: la máscara la deja solo dentro del borde (y su alfa dice cuánto), y afuera va la vieja
    glBindFramebuffer(GL_FRAMEBUFFER, dstFbo);
    glViewport(0, 0, w, h);
    applyReveal(app, view, k);
    glUseProgram(app.blitProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, app.xTex[e]);
    glUniform1i(app.bTex, 0);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
    glBindVertexArray(app.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    applyGlow(app, view, k);
}

/// Cuánto se ve un panel durante la transición: el mismo borde suave que abre la sala lo va descubriendo
static float panelReveal(App &app, const XrPosef &pose, float reveal) {
    if (reveal >= 1.f) return 1.f;
    if (reveal <= 0.f) return 0.f;
    float d[3] = {pose.position.x - app.headPos[0], pose.position.y - app.headPos[1], pose.position.z - app.headPos[2]};
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l < 1e-3f) return reveal;
    float c = (d[0] * app.revealFwd[0] + d[1] * app.revealFwd[1] + d[2] * app.revealFwd[2]) / l;
    float a = acosf(std::min(1.f, std::max(-1.f, c)));
    float ang = reveal * ((float)M_PI + 0.8f);
    float t = std::min(1.f, std::max(0.f, (a - (ang - 0.75f)) / 0.75f));
    return 1.f - t * t * (3.f - 2.f * t);
}

// ---------------------------------------------------------------------------
// Generación de cuadros (Application SpaceWarp de Meta): con un juego abierto, la Mac lo hace dibujar a la mitad
// de cuadros y el Quest inventa los intermedios. Para eso el Quest necesita saber cómo se mueve cada parte de la
// imagen: se compara cada cuadro nuevo con el anterior (en chiquito, por bloques) y se le pasa ese movimiento.
// ---------------------------------------------------------------------------
struct FrameGen {
    bool ready = false, failed = false;
    int mvW = 0, mvH = 0;                    // tamaño recomendado del movimiento (por ojo)
    Swapchain mv[2], depth[2];
    GLuint lumaTex[2][2][2] = {};            // [ojo][actual/anterior][fino/grueso]
    GLuint flowTex[2][2] = {};               // [ojo][grueso/fino] (movimiento en píxeles de ese nivel)
    GLuint lumaWarp[2][2] = {};              // [ojo][fino/grueso]: el anterior visto desde la cabeza del actual
    GLuint fbo = 0;
    GLuint progLuma = 0, progSearch = 0, progOut = 0, progWarp = 0;
    GLint wPrev = -1, wCurR = -1, wPrevRT = -1, wCurTan = -1, wPrevTan = -1;
    XrPosef pose[2][2] = {};                 // [actual/anterior][ojo]: con qué pose dibujó la Mac cada cuadro
    XrFovf fov[2][2] = {};
    double lastArrival = 0, interval = 14;   // cuándo llegó el último cuadro y cada cuánto llegan (ms)
    GLint lOff = -1, lTex = -1, sCur = -1, sPrev = -1, sInit = -1, sR = -1, sScale = -1, sHas = -1, oFlow = -1, oSize = -1;
    int cur = 0;                             // cuál de los dos lumas es el actual
    uint32_t lastSeq = 0;
    bool havePrev = false;
    int updates = 0;
};
static FrameGen g_fg;
static const int FG_FINE = 128, FG_COARSE = 64;

static GLuint fgProgram(const char *fs) {
    static const char *vs = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    uv = vec2((p.x + 1.0) * 0.5, (1.0 - p.y) * 0.5);
    gl_Position = vec4(p, 0.0, 1.0);
})";
    GLuint p = glCreateProgram();
    glAttachShader(p, compileShader(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compileShader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[512]; glGetProgramInfoLog(p, sizeof log, nullptr, log); sendLog("Generación de cuadros: falló un programa (%s)", log); }
    return p;
}

static GLuint fgTex(GLenum ifmt, GLenum fmt, GLenum type, int w, int h, GLenum filter) {
    GLuint t; glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static bool fgInit(App &app) {
    if (g_fg.ready || g_fg.failed) return g_fg.ready;
    g_fg.failed = true;   // si algo sale mal, no se reintenta en cada cuadro
    XrSystemSpaceWarpPropertiesFB sw{XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB};
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    if (app.hasSpaceWarp) sp.next = &sw;
    if (app.hasSpaceWarp && XR_SUCCEEDED(xrGetSystemProperties(app.instance, app.system, &sp)) && sw.recommendedMotionVectorImageRectWidth) {
        g_fg.mvW = (int)sw.recommendedMotionVectorImageRectWidth; g_fg.mvH = (int)sw.recommendedMotionVectorImageRectHeight;
    } else { g_fg.mvW = g_fg.mvH = 0; }
    for (int e = 0; e < 2; e++) {
        for (int pass = 0; pass < 2 && g_fg.mvW > 0; pass++) {
            Swapchain &s = pass == 0 ? g_fg.mv[e] : g_fg.depth[e];
            XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            ci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | (pass == 0 ? XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT : XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
            ci.format = pass == 0 ? GL_RGBA16F : GL_DEPTH_COMPONENT24;
            ci.sampleCount = 1; ci.width = (uint32_t)g_fg.mvW; ci.height = (uint32_t)g_fg.mvH;
            ci.faceCount = 1; ci.arraySize = 1; ci.mipCount = 1;
            XrResult r = xrCreateSwapchain(app.session, &ci, &s.handle);
            if (XR_FAILED(r)) { sendLog("Generación de cuadros: no se pudo crear la imagen de %s (error %d)", pass ? "profundidad" : "movimiento", (int)r); return false; }
            s.w = g_fg.mvW; s.h = g_fg.mvH;
            uint32_t n = 0;
            xrEnumerateSwapchainImages(s.handle, 0, &n, nullptr);
            s.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
            xrEnumerateSwapchainImages(s.handle, n, &n, (XrSwapchainImageBaseHeader *)s.images.data());
        }
        for (int k = 0; k < 2; k++) {
            g_fg.lumaTex[e][k][0] = fgTex(GL_R8, GL_RED, GL_UNSIGNED_BYTE, FG_FINE, FG_FINE, GL_LINEAR);
            g_fg.lumaTex[e][k][1] = fgTex(GL_R8, GL_RED, GL_UNSIGNED_BYTE, FG_COARSE, FG_COARSE, GL_LINEAR);
        }
        g_fg.lumaWarp[e][0] = fgTex(GL_R8, GL_RED, GL_UNSIGNED_BYTE, FG_FINE, FG_FINE, GL_LINEAR);
        g_fg.lumaWarp[e][1] = fgTex(GL_R8, GL_RED, GL_UNSIGNED_BYTE, FG_COARSE, FG_COARSE, GL_LINEAR);
        g_fg.flowTex[e][0] = fgTex(GL_RG16F, GL_RG, GL_HALF_FLOAT, FG_COARSE, FG_COARSE, GL_NEAREST);
        g_fg.flowTex[e][1] = fgTex(GL_RG16F, GL_RG, GL_HALF_FLOAT, FG_FINE, FG_FINE, GL_LINEAR);
    }
    glGenFramebuffers(1, &g_fg.fbo);
    // la profundidad: todo «lejos» (el video no trae profundidad); se arma una sola vez
    for (int e = 0; e < 2 && g_fg.mvW > 0; e++) {
        Swapchain &d = g_fg.depth[e];
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        xrAcquireSwapchainImage(d.handle, &ai, &idx);
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(d.handle, &wi);
        glBindFramebuffer(GL_FRAMEBUFFER, g_fg.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, d.images[idx].image, 0);
        glDepthMask(GL_TRUE); glClearDepthf(1.f); glClear(GL_DEPTH_BUFFER_BIT);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(d.handle, &ri);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // brillo de la imagen del juego, en chiquito (el promedio de 4 muestras, para no perder detalle)
    g_fg.progLuma = fgProgram(R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES tex;
uniform vec4 off;   // x: desde dónde (0 u 0,5 = cada ojo), y: ancho de un ojo, zw: medio píxel de salida
in vec2 uv;
out vec4 color;
float l(vec2 p) { return dot(texture(tex, vec2(off.x + clamp(p.x, 0.0, 1.0) * off.y, clamp(p.y, 0.0, 1.0))).rgb, vec3(0.299, 0.587, 0.114)); }
void main() {
    float v = 0.25 * (l(uv + vec2(-off.z, -off.w)) + l(uv + vec2(off.z, -off.w)) + l(uv + vec2(-off.z, off.w)) + l(uv + vec2(off.z, off.w)));
    color = vec4(v, 0.0, 0.0, 1.0);
})");
    // búsqueda por bloques: para cada punto, dónde estaba en el cuadro anterior (dentro de ±r píxeles)
    g_fg.progSearch = fgProgram(R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D cur;
uniform highp sampler2D prev;
uniform highp sampler2D init;   // estimación del nivel anterior (más grueso)
uniform int r;
uniform float scale;            // de la estimación al tamaño de este nivel
uniform float hasInit;
in vec2 uv;
out vec4 color;
void main() {
    ivec2 sz = textureSize(cur, 0);
    ivec2 p = ivec2(uv * vec2(sz));
    vec2 base = hasInit > 0.5 ? texture(init, uv).xy * scale : vec2(0.0);
    ivec2 b = ivec2(floor(base + 0.5));
    float best = 1e9; vec2 bestMv = base;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            ivec2 d = ivec2(dx, dy) - b;   // dónde buscar en el anterior: p + d   (movimiento = -d)
            float c = 0.0;
            for (int ky = -1; ky <= 1; ky++)
                for (int kx = -1; kx <= 1; kx++) {
                    ivec2 q = clamp(p + ivec2(kx, ky), ivec2(0), sz - 1);
                    ivec2 qq = clamp(q + d, ivec2(0), sz - 1);
                    c += abs(texelFetch(cur, q, 0).r - texelFetch(prev, qq, 0).r);
                }
            c += 0.004 * length(vec2(dx, dy));   // a igualdad, preferir el movimiento más chico
            if (c < best) { best = c; bestMv = -vec2(d); }
        }
    }
    color = vec4(bestMv, 0.0, 1.0);
})");
    // al formato de Meta: diferencia en coordenadas de pantalla (-1 a 1), actual menos anterior
    g_fg.progOut = fgProgram(R"(#version 300 es
precision highp float;
uniform highp sampler2D flow;
uniform vec2 size;
in vec2 uv;
out vec4 color;
void main() {
    vec2 m = texture(flow, uv).xy;           // en píxeles del nivel fino (y hacia abajo)
    color = vec4(m.x / size.x * 2.0, m.y / size.y * 2.0, 0.0, 0.0);   // (y del movimiento: hacia arriba, como la pantalla)
})");
    // el cuadro anterior visto desde donde estaba la cabeza en el actual (así el giro de cabeza no cuenta como movimiento)
    g_fg.progWarp = fgProgram(R"(#version 300 es
precision highp float;
uniform highp sampler2D prev;
uniform mat3 curR;      // ojo actual → sala
uniform mat3 prevRT;    // sala → ojo anterior
uniform vec4 curTan;    // tangentes del campo de visión (izq, der, arriba, abajo)
uniform vec4 prevTan;
in vec2 uv;
out vec4 color;
void main() {
    vec3 d = vec3(mix(curTan.x, curTan.y, uv.x), mix(curTan.z, curTan.w, uv.y), -1.0);
    vec3 q = prevRT * (curR * d);
    if (q.z > -1e-4) { color = vec4(0.5, 0.0, 0.0, 1.0); return; }
    vec2 t = vec2(q.x / -q.z, q.y / -q.z);
    vec2 u = vec2((t.x - prevTan.x) / (prevTan.y - prevTan.x), (prevTan.z - t.y) / (prevTan.z - prevTan.w));
    color = vec4(texture(prev, vec2(u.x, 1.0 - u.y)).r, 0.0, 0.0, 1.0);   // (las imágenes chicas están guardadas al revés en vertical)
})");
    g_fg.wPrev = glGetUniformLocation(g_fg.progWarp, "prev"); g_fg.wCurR = glGetUniformLocation(g_fg.progWarp, "curR");
    g_fg.wPrevRT = glGetUniformLocation(g_fg.progWarp, "prevRT"); g_fg.wCurTan = glGetUniformLocation(g_fg.progWarp, "curTan");
    g_fg.wPrevTan = glGetUniformLocation(g_fg.progWarp, "prevTan");
    g_fg.lOff = glGetUniformLocation(g_fg.progLuma, "off"); g_fg.lTex = glGetUniformLocation(g_fg.progLuma, "tex");
    g_fg.sCur = glGetUniformLocation(g_fg.progSearch, "cur"); g_fg.sPrev = glGetUniformLocation(g_fg.progSearch, "prev");
    g_fg.sInit = glGetUniformLocation(g_fg.progSearch, "init"); g_fg.sR = glGetUniformLocation(g_fg.progSearch, "r");
    g_fg.sScale = glGetUniformLocation(g_fg.progSearch, "scale"); g_fg.sHas = glGetUniformLocation(g_fg.progSearch, "hasInit");
    g_fg.oFlow = glGetUniformLocation(g_fg.progOut, "flow"); g_fg.oSize = glGetUniformLocation(g_fg.progOut, "size");
    g_fg.failed = false; g_fg.ready = true;
    sendLog("Generación de cuadros lista (movimiento %dx%d por ojo)", g_fg.mvW, g_fg.mvH);
    return true;
}

static void fgDrawTo(GLuint tex, int w, int h) {
    glBindFramebuffer(GL_FRAMEBUFFER, g_fg.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glViewport(0, 0, w, h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/// Un cuadro nuevo del juego: calcular cuánto se movió cada zona respecto del anterior y dejarlo listo para Meta
static void fgUpdate(App &app, bool compensateHead) {
    if (app.frameSeq == g_fg.lastSeq) return;
    g_fg.lastSeq = app.frameSeq;
    {   // cada cuánto llegan los cuadros del juego (para saber cuánto adelantar la imagen)
        double now = nowMs();
        if (g_fg.lastArrival > 0) { double d = now - g_fg.lastArrival; if (d > 2 && d < 100) g_fg.interval = g_fg.interval * 0.9 + d * 0.1; }
        g_fg.lastArrival = now;
    }
    for (int e = 0; e < 2; e++) { g_fg.pose[1][e] = g_fg.pose[0][e]; g_fg.fov[1][e] = g_fg.fov[0][e]; g_fg.pose[0][e] = app.shown.eye[e].pose; g_fg.fov[0][e] = app.shown.eye[e].fov; }
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(app.vao);
    int nc = g_fg.cur ^ 1;   // el nuevo actual
    // 1) brillo en chiquito (fino y grueso) de cada ojo
    glUseProgram(g_fg.progLuma);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.tex);
    glUniform1i(g_fg.lTex, 0);
    for (int e = 0; e < 2; e++) {
        const int sizes[2] = {FG_FINE, FG_COARSE};
        for (int lv = 0; lv < 2; lv++) {
            glUniform4f(g_fg.lOff, e == 0 ? 0.f : 0.5f, 0.5f, 0.25f / sizes[lv], 0.25f / sizes[lv]);
            fgDrawTo(g_fg.lumaTex[e][nc][lv], sizes[lv], sizes[lv]);
        }
    }
    g_fg.cur = nc;
    if (!g_fg.havePrev) { g_fg.havePrev = true; return; }
    int pc = nc ^ 1;
    // 1b) completar cuadros: el anterior se lleva a la pose de cabeza del actual (el giro de cabeza ya lo corrige el visor)
    if (compensateHead) {
        glUseProgram(g_fg.progWarp);
        glUniform1i(g_fg.wPrev, 0);
        for (int e = 0; e < 2; e++) {
            float C[9], Pm[9], PT[9];
            quatToMat(g_fg.pose[0][e].orientation, C);
            quatToMat(g_fg.pose[1][e].orientation, Pm);
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) PT[c * 3 + r] = Pm[r * 3 + c];   // traspuesta
            glUniformMatrix3fv(g_fg.wCurR, 1, GL_FALSE, C);
            glUniformMatrix3fv(g_fg.wPrevRT, 1, GL_FALSE, PT);
            const XrFovf &fc = g_fg.fov[0][e], &fp = g_fg.fov[1][e];
            glUniform4f(g_fg.wCurTan, tanf(fc.angleLeft), tanf(fc.angleRight), tanf(fc.angleUp), tanf(fc.angleDown));
            glUniform4f(g_fg.wPrevTan, tanf(fp.angleLeft), tanf(fp.angleRight), tanf(fp.angleUp), tanf(fp.angleDown));
            const int sizes[2] = {FG_FINE, FG_COARSE};
            for (int lv = 0; lv < 2; lv++) {
                glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_fg.lumaTex[e][pc][lv]);
                fgDrawTo(g_fg.lumaWarp[e][lv], sizes[lv], sizes[lv]);
            }
        }
    }
    // 2) búsqueda: primero en grueso (±5), después se afina (±2)
    glUseProgram(g_fg.progSearch);
    glUniform1i(g_fg.sCur, 0); glUniform1i(g_fg.sPrev, 1); glUniform1i(g_fg.sInit, 2);
    for (int e = 0; e < 2; e++) {
        for (int lv = 1; lv >= 0; lv--) {
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_fg.lumaTex[e][nc][lv]);
            glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, compensateHead ? g_fg.lumaWarp[e][lv] : g_fg.lumaTex[e][pc][lv]);
            // (en el nivel grueso no se usa la estimación: se enlaza otra textura para no leer y escribir la misma)
            glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, g_fg.flowTex[e][lv == 1 ? 1 : 0]);
            glUniform1i(g_fg.sR, lv == 1 ? 5 : 2);
            glUniform1f(g_fg.sScale, (float)FG_FINE / FG_COARSE);
            glUniform1f(g_fg.sHas, lv == 1 ? 0.f : 1.f);
            int sz = lv == 1 ? FG_COARSE : FG_FINE;
            fgDrawTo(g_fg.flowTex[e][lv == 1 ? 0 : 1], sz, sz);
        }
    }
    // 3) al formato de Meta, en su imagen de movimiento (solo en el modo de Meta)
    if (compensateHead || g_fg.mvW <= 0) { glBindFramebuffer(GL_FRAMEBUFFER, 0); glActiveTexture(GL_TEXTURE0); g_fg.updates++; return; }
    glUseProgram(g_fg.progOut);
    glUniform1i(g_fg.oFlow, 0);
    glUniform2f(g_fg.oSize, (float)FG_FINE, (float)FG_FINE);
    for (int e = 0; e < 2; e++) {
        Swapchain &s = g_fg.mv[e];
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(xrAcquireSwapchainImage(s.handle, &ai, &idx))) continue;
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(s.handle, &wi);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_fg.flowTex[e][1]);
        fgDrawTo(s.images[idx].image, s.w, s.h);
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(s.handle, &ri);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    g_fg.updates++;
}

static void applyHaptics(App &app) {
    Haptic h[2];
    { std::lock_guard<std::mutex> lk(g_hapticLock); h[0] = g_haptic[0]; h[1] = g_haptic[1]; g_haptic[0].pending = g_haptic[1].pending = false; }
    for (int i = 0; i < 2; i++) {
        if (!h[i].pending) continue;
        XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
        hi.action = app.aHaptic; hi.subactionPath = app.hand[i];
        if (h[i].amp <= 0) { xrStopHapticFeedback(app.session, &hi); continue; }
        XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
        v.duration = h[i].dur < 0 ? XR_MIN_HAPTIC_DURATION : (XrDuration)(h[i].dur * 1e6);
        v.amplitude = h[i].amp > 1 ? 1 : h[i].amp;
        v.frequency = h[i].freq > 0 ? h[i].freq : XR_FREQUENCY_UNSPECIFIED;
        xrApplyHapticFeedback(app.session, &hi, (const XrHapticBaseHeader *)&v);
    }
}

static void renderFrame(App &app) {
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(app.session, nullptr, &fs))) return;
    if (XR_FAILED(xrBeginFrame(app.session, nullptr))) return;

    XrActiveActionSet aas{app.actionSet, XR_NULL_PATH};
    XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1; si.activeActionSets = &aas;
    xrSyncActions(app.session, &si);
    applyHaptics(app);

    // Salida de emergencia, también durante un juego: los dos joysticks apretados 1,5 segundos
    if (getBool(app, app.aStickClick, 0) && getBool(app, app.aStickClick, 1)) {
        if (app.sticksSince == 0) app.sticksSince = nowMs();
        else if (nowMs() - app.sticksSince > 1500) g_exitVR = true;
    } else app.sticksSince = 0;
    if (g_guionOn) {   // (el guion para grabar: el joystick derecho sigue, el izquierdo vuelve; en un juego, son del juego)
        static bool was[2]{};
        for (int h = 0; h < 2; h++) {
            const bool now = getBool(app, app.aStickClick, h);
            if (now && !was[h] && !g_inGameNow) javaGuion(h ? 1 : -1);
            was[h] = now;
        }
    }
    handCalTick(app, fs.predictedDisplayTime);

    // Pausar los controles y las manos (en Studio): mantener A+B (o X+Y) o juntar el pulgar con el meñique derecho 1 segundo
    {
        static double since = 0;
        static bool armed = true;
        const RealHands::Hand &R = g_rh.h[1];
        const bool combo = (getBool(app, app.aA, 0) && getBool(app, app.aB, 0)) || (getBool(app, app.aA, 1) && getBool(app, app.aB, 1));
        const bool gest = !g_handsOff && R.active && !R.phone.on && R.gPinchLittle > 0.85f && R.gTrig < 0.4f && R.gPinchMid < 0.4f && R.gPinchRing < 0.4f;
        bool toggle = g_inputLockReq.exchange(false) && !g_inputLock;   // (el botón solo pausa: en pausa no se toca nada)
        if ((combo || gest) && !g_inGameNow) {
            if (since == 0) since = nowMs();
            else if (armed && nowMs() - since > 1000) { armed = false; toggle = true; }
        } else { since = 0; armed = true; }
        if (toggle) {
            {
                const bool on = !g_inputLock;
                g_inputLock = on;
                if (on) {   // lo que estaba apretado se suelta
                    std::lock_guard<std::mutex> lk(g_uiLock);
                    for (int h = 0; h < 2; h++) {
                        App::HandPtr &hp = app.hp[h];
                        if (hp.down >= 0) { javaPointer(hp.down, 3, 0, 0, 0); hp.down = -1; }
                        hp.grab = -1; hp.hover = -1;
                    }
                    if (app.lastHover >= 0) { javaPointer(app.lastHover, 5, 0, 0, 0); app.lastHover = -1; }
                }
                javaBool(g_jInputLock, on);
                sendLog(on ? "Controles y manos en pausa" : "Controles y manos activos de nuevo");
            }
        }
    }

    // Altura elegida: se corre el origen del espacio de la sala (todo: sala, ventanas, manos y juegos)
    if (app.stageSpace && app.haveEye && g_heightDirty.exchange(false)) {
        float realEye = app.lastEyeY - app.heightOff;
        float hm = g_heightM.load();
        float off = hm > 0.5f ? std::max(-1.2f, std::min(1.2f, hm * 0.936f - realEye)) : 0.f;
        if (fabsf(off - app.heightOff) > 0.005f) {
            XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
            rs.referenceSpaceType = app.spaceType;
            rs.poseInReferenceSpace.orientation.w = 1;
            rs.poseInReferenceSpace.position.y = -off;
            XrSpace ns = XR_NULL_HANDLE;
            if (XR_SUCCEEDED(xrCreateReferenceSpace(app.session, &rs, &ns))) {
                float d = off - app.heightOff;
                app.space = ns;   // (el anterior queda vivo: algunas formas se crearon respecto de él)
                app.heightOff = off;
                app.eyeH += d; app.lastEyeY += d;
                std::lock_guard<std::mutex> lk(g_uiLock);
                for (UiPanel *p : g_ui) {
                    // la pantalla fija del living o del cine va sobre su mueble (se mueve con la sala);
                    // las ventanas quedan a la misma altura respecto de tus ojos
                    if (p->tv && fixedScreenEnv()) { if (p->placed) placePanel(app, p); }
                    else p->pose.position.y += d;
                }
                LOGI("Altura: %.2f m (ojos reales a %.2f m) → se suben %.2f m", hm, realEye, off);
            }
        }
    }
    XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = fs.predictedDisplayTime;
    vli.space = app.space;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t vc = 0;
    xrLocateViews(app.session, &vli, &vs, 2, &vc, views);
    bool valid = (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) && (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);
    if (valid) { app.lastEyeY = (views[0].pose.position.y + views[1].pose.position.y) * 0.5f; app.haveEye = true; }
    if (g_vigia) {   // Modo Centinela: el juego recibe la cabeza virtual (el visor está apoyado)
        XrView fv[2];
        g_vg.headTracked = (vs.viewStateFlags & XR_VIEW_STATE_POSITION_TRACKED_BIT) != 0;
        vigiaViews(app, fs.predictedDisplayTime, views[0], fv);
        sendPose(app, fv, fs.predictedDisplayTime);
    } else if (valid) {
        if (!g_gameActive) g_rc.on = false;   // (cada juego empieza sin recentrar)
        if (g_rcWant.exchange(false) && g_gameActive) {
            // el centro: entre los dos ojos; adelante: hacia donde mirás (sin la inclinación)
            float m[9]; quatToMat(views[0].pose.orientation, m);
            const float fx = -m[6], fz = -m[8], l = sqrtf(fx * fx + fz * fz);
            if (l > 1e-3f) {
                g_rc.c[0] = (views[0].pose.position.x + views[1].pose.position.x) * 0.5f;
                g_rc.c[1] = (views[0].pose.position.z + views[1].pose.position.z) * 0.5f;
                g_rc.yaw0 = atan2f(-fx / l, -fz / l);
                g_rc.on = true;
                sendLog("Juego: recentrado hacia donde mirás");
            }
        }
        sendPose(app, views, fs.predictedDisplayTime);
    }
    applyRefreshRate(app);
    readMetrics(app);
    latchFrame(app);
    // El runtime sigue marcando el ritmo aunque no necesite imágenes.
    // Mantenemos los controles y cerramos el cuadro sin adquirir texturas.
    if (!fs.shouldRender) {
        camSetActive(false, false);
        XrFrameEndInfo empty{XR_TYPE_FRAME_END_INFO};
        empty.displayTime = fs.predictedDisplayTime;
        empty.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        xrEndFrame(app.session, &empty);
        return;
    }
    if (fs.predictedDisplayPeriod > 0)
        g_pwrHz = int(1e9 / double(fs.predictedDisplayPeriod) + 0.5);
    const double previousEnvironmentMs = app.environmentMs;
    app.environmentMs = nowMs();
    // One simulation step, even when the two eyes are rendered at different times.
    const double orbitDt=std::clamp(app.environmentMs-previousEnvironmentMs,0.,60.);
    if(!g_gameActive && !g_loading && !g_inGameNow) {
    if(!g_quietMotion.load() && !g_inGameNow)
        app.waterTime=fmod(app.waterTime+orbitDt,96000.);
    for(int env:{ORBIT_ENV,STUDIO,TRAIN}) {
        Sala &q=salaAt(app,env); const int k=bakedIndex(env);
        q.fall=g_quietMotion?0.f:1.f;
        const bool here=!g_quietMotion.load() && !g_inGameNow && (g_env==env || (app.envSwitchStart>0 && app.envFrom==env));
        if(env==TRAIN) {   // (el tren frena y arranca de a poco; la lluvia sigue)
            const float to=placeMoving[k].load() && !g_quietMotion.load()?1.f:0.f,most=float(orbitDt/6000.);
            q.speed+=std::clamp(to-q.speed,-most,most);
            q.road=fmod(q.road+orbitDt*q.speed*q.speed*(3-2*q.speed),720000.);
        }
        if((placeMoving[k].load() || env==TRAIN) && here)
            q.time=fmod(q.time+orbitDt,720000.);
        q.glow+=((placeLights[k].load()?1.f:0.f)-q.glow)*float(orbitDt/140.);
    }
    // One reversible clock for both eyes. Avoid jumps when resuming.
    const float minute=app.clock.update(float(auroraMinute.load()),
        float(app.environmentMs-previousEnvironmentMs),g_env==AURORA_ENV);
    app.siroco.clock.update(float(sirocoMinute.load()),float(app.environmentMs-previousEnvironmentMs),g_env==SIROCO);
    app.cueva.clock.update(float(cuevaMinute.load()),float(app.environmentMs-previousEnvironmentMs),g_env==CAVE);
    app.ciudad.clock.update(float(ciudadMinute.load()),float(app.environmentMs-previousEnvironmentMs),g_env==CITY);
    app.studio.clock.update(float(estudioMinute.load()),float(app.environmentMs-previousEnvironmentMs),g_env==STUDIO);
    app.train.clock.update(float(trenMinute.load()),float(app.environmentMs-previousEnvironmentMs),g_env==TRAIN);
    if(g_env==AURORA_ENV) {
        const float angle=(minute-720.f)*float(M_PI/720.);
        float altitude=cosf(angle);
        app.daylight=std::clamp(.5f+altitude*1.75f,0.f,1.f);
        // Keep the clock responsive but give the lunar disc its own soft reveal.
        const float lunarTarget=1.f-std::clamp(app.daylight*1.6f,0.f,1.f);
        float ms=float(std::clamp(app.environmentMs-previousEnvironmentMs,0.,100.));
        if(app.moonFade<0) app.moonFade=lunarTarget;
        else app.moonFade+=std::clamp(lunarTarget-app.moonFade,-ms/450.f,ms/1250.f);
        float sx=-.85f*sinf(angle), sy=.54f*altitude+.12f;
        float inv=1.f/sqrtf(sx*sx+sy*sy+.81f);
        app.solar[0]=sx*inv; app.solar[1]=sy*inv; app.solar[2]=.9f*inv;
    }


    }
    bool live = app.haveFrame && nowMs() - app.lastFrameMs < 1500;
    // Con un juego abierto se ve el video de la Mac; si no, el living (dibujado acá)
    const bool activeDriver=g_gameActive.load();
    const bool showVideo=live && activeDriver;
    // A long gap is not an exit. Keep desktop resources asleep until the driver stops.
    const bool gameSession=activeDriver && (showVideo || g_inGameNow);
    // Entrar o salir de un juego: la parte Java pausa lo que no se ve (ventanas de la sala, menú) y lo reanuda al volver
    if (gameSession != g_inGameNow) {
        g_inGameNow = gameSession;
        if(showVideo) {
            { std::lock_guard<std::mutex> lk(g_mouseLock);
              g_mouseOn=false; g_mouseBtn=0; g_mouseEnterReq=false;
              g_mouseDX=g_mouseDY=g_mouseScroll=g_orbitDelta=0; }
            g_tearId=-1; g_typingUntil=0; g_seeWant=false; g_kbWant=false;
            g_rh.kbShown=false; g_rh.kbFade=0; g_rh.kbUntil=0;
            { std::lock_guard<std::mutex> lk(g_curLock); g_cur.on=false; }
            for(auto &hand:app.hp) {
                hand.grab=hand.resize=hand.down=hand.hover=-1; hand.grabGroup=false;
            }
        }
        app.gameTransAt = gameSession ? 0 : nowMs();
        {   // (la ventana de la transición queda hacia donde mirás, a la altura de los ojos)
            float l = sqrtf(app.headFwd[0] * app.headFwd[0] + app.headFwd[2] * app.headFwd[2]);
            if (l > 1e-3f) { app.transFwd[0] = app.headFwd[0] / l; app.transFwd[1] = 0; app.transFwd[2] = app.headFwd[2] / l; }
        }
        if (!showVideo && g_gameMenu) { g_gameMenu = false; javaBool(g_jGameMenu, false); }
        javaBool(g_jGameState, gameSession);
        sendLog(showVideo ? "Juego VR: la sala se apaga (menú del juego: mantener el botón de menú izquierdo)" : "Juego VR cerrado: vuelve la sala");
    }
    // Menú del juego: mantener apretado el botón de menú del control izquierdo (el cóncavo) medio segundo
    {
        static double since = 0;
        static bool armed = true;
        // (con las manos: el gesto que tenga «Menú» en el perfil de la sala o del juego)
        bool mb = getBool(app, app.aMenu, 0) ||
                  ((!showVideo || g_handGestures) && ((freeHand(0) && vctl(0).menu) || (freeHand(1) && vctl(1).menu)));
        // VRmin OS (como la corona de visionOS): tocarlo abre o cierra el Inicio; mantenerlo trae todo delante tuyo.
        // En un juego: mantenerlo medio segundo abre el menú del juego (como siempre).
        const bool roomOk = !gameSession && !g_vigia && !g_inputLock && !g_loadingNow;
        if (mb) {
            if (since == 0) since = nowMs();
            else if (armed && (g_vigia || gameSession) && nowMs() - since > 550) {
                armed = false;
                if (g_vigia) g_vigiaCalReq = true;   // Modo Centinela: el botón de menú izquierdo calibra
                else { g_gameMenu = !g_gameMenu; javaBool(g_jGameMenu, g_gameMenu); }
            } else if (armed && roomOk && nowMs() - since > 800) {
                armed = false;
                g_recenter = true;   // (lo hace el giro de la sala: todo queda delante de tu vista)
                uiPulse(0, 0.3f, 30);
                sendLog("VRmin OS: botón de menú mantenido: todo al frente");
            }
        } else {
            if (since > 0 && armed && roomOk && nowMs() - since < 800) {
                float f[3] = {app.headFwd[0], 0, app.headFwd[2]};
                float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
                if (l < 1e-3f) { f[0] = 0; f[2] = -1; l = 1; }
                g_watchWorld[0] = app.headPos[0] + f[0] / l * 0.55f;
                g_watchWorld[1] = app.headPos[1] - 0.35f;
                g_watchWorld[2] = app.headPos[2] + f[2] / l * 0.55f;
                g_watchNowOk = false;
                javaWatch();
            }
            since = 0; armed = true;
        }
    }
    // Generación de cuadros: la Mac hace dibujar al juego la mitad de cuadros; acá se inventan los intermedios
    // (solo el modo «mitad» le pide a la Mac que el juego dibuje la mitad de cuadros)
    if (g_sock >= 0 && !g_frameGenSent.exchange(true)) sendPacket(g_frameGenMode == 2 ? "{\"type\":\"framegen\",\"on\":true}" : "{\"type\":\"framegen\",\"on\":false}");
    const int fgMode = g_frameGenMode.load();
    const bool fgOn = showVideo && fgMode == 2 && app.hasSpaceWarp && fgInit(app);       // Meta: el visor inventa 1 de cada 2
    const bool fgFill = showVideo && fgMode == 1 && fgInit(app);                          // propio: completar hasta los Hz del visor
    if (fgOn || fgFill) fgUpdate(app, fgFill);
    g_frameGenOn = fgOn || fgFill;
    // Pantalla de carga y cambio de sala (con la misma transición que al entrar: la sala que se va se cierra y la nueva se abre)
    g_loadingNow = g_loading && !gameSession && !g_vigia;
    {
        const int want = g_loadingNow ? 4 : g_envUser.load();
        static bool wasVideo = false;
        const bool fromGame = wasVideo && !gameSession;   // (al cerrarse un juego no se ve la sala de antes: directo a la nueva)
        wasVideo = gameSession;
        const double tNow = nowMs();
        if (app.envSwitchStart > 0 && (gameSession || g_loadingNow || !app.anchor)) {   // (un juego empezó en medio del cambio: se termina ya)
            app.envSwitchStart = 0;
            if (g_env != app.envSwitchTo) { g_env = app.envSwitchTo; g_envChanged = true; }
        }
        if (app.envSwitchStart == 0 && want != g_env) {
            const bool animate = !g_loadingNow && app.anchor && !gameSession && !fromGame && app.revealStart > 0 && tNow - app.revealStart > 2000 && app.exitStart == 0;
            if (!animate) { g_env = want; g_envChanged = true; }
            else {
                app.envSwitchStart = tNow; app.envSwitchTo = want; app.envSwitched = false;
                // del passthrough (o hacia él) se pasa por tu cuarto; entre dos salas, la nueva aparece directo sobre la vieja
                app.envSwitchPT = g_env == 3 || want == 3;
                app.envFrom = g_env;
                if (!app.envSwitchPT) { app.envSwitched = true; g_env = want; g_envChanged = true; }
                // el borde avanza como al entrar: la sala nueva aparece desde atrás tuyo y termina adelante
                float hm[9]; quatToMat(views[0].pose.orientation, hm);
                float l = sqrtf(hm[6] * hm[6] + hm[8] * hm[8]);
                if (l > 1e-3f) { app.revealFwd[0] = hm[6] / l; app.revealFwd[1] = 0; app.revealFwd[2] = hm[8] / l; }
                sendLog("Cambio de sala: %d → %d%s", app.envFrom, want, g_loadingNow ? " (pantalla de carga)" : "");
            }
        }
        if (app.envSwitchStart > 0) {
            const double k = tNow - app.envSwitchStart;
            if (k >= 900 && !app.envSwitched) { app.envSwitched = true; g_env = app.envSwitchTo; g_envChanged = true; }
            if (k >= (app.envSwitchPT ? 1800 : 1500)) app.envSwitchStart = 0;
        }
    }
    // Anclar antes de dibujar cualquiera de los ojos. No recentrar la sala con la escena visible.
    const XrVector3f center = {
        (views[0].pose.position.x + views[1].pose.position.x) * 0.5f,
        (views[0].pose.position.y + views[1].pose.position.y) * 0.5f,
        (views[0].pose.position.z + views[1].pose.position.z) * 0.5f
    };
    app.anc[0] -= app.push[0]; app.anc[2] -= app.push[1]; app.push[0] = app.push[1] = 0;
    auto settle = [&] { app.home[0] = app.anc[0]; app.home[1] = app.anc[2]; for (int k = 0; k < 3; k++) app.face[k] = app.fwd[k]; };
    if (g_env < 5) settle();   // (en las salas te movés vos: las ventanas van con la sala)
    if (valid && !app.anchor) {
        // Punto de referencia: dónde estabas y hacia dónde mirabas al entrar
        XrPosef hp = views[0].pose;
        hp.position = center;
        float m[9]; quatToMat(hp.orientation, m);
        float fx = -m[6], fz = -m[8], l = sqrtf(fx * fx + fz * fz);
        if (l > 1e-3f) { app.fwd[0] = fx / l; app.fwd[2] = fz / l; }
        app.anc[0] = hp.position.x; app.anc[1] = 0; app.anc[2] = hp.position.z;
        app.eyeH = std::max(1.0f, hp.position.y);
        app.anchor = true; settle();
        app.anchorAt = nowMs();
        // empieza detrás tuyo y avanza hacia adelante
        app.revealFwd[0] = m[6]; app.revealFwd[1] = 0; app.revealFwd[2] = m[8];
        { float l = sqrtf(m[6] * m[6] + m[8] * m[8]); if (l > 1e-3f) { app.revealFwd[0] /= l; app.revealFwd[2] /= l; } }
    }
    if (valid && app.anchor && g_envChanged.exchange(false)) {
        std::lock_guard<std::mutex> lk(g_uiLock);
        resetTheater();
        cinemaOn=false;
        // el piso vuelve a estar a la altura real (por si estabas en otra fila del cine)
        for (UiPanel *p : g_ui) p->pose.position.y -= app.worldY;
        app.worldY = 0;
        // (VRmin OS: entre los lugares con foto, la pantalla de la Mac y las ventanas se quedan donde estaban y del mismo
        //  tamaño: antes la pantalla volvía a ponerse delante tuyo con el tamaño de fábrica, y todo se corría lo que te
        //  hubieras alejado del medio. Solo las salas con la pantalla fija —el living, el cine— la acomodan)
        static bool lastFixed = false;
        const bool fixedNow = fixedScreenEnv(), fixedRoom = fixedNow || lastFixed;
        lastFixed = fixedNow;
        // y volvés al medio del lugar nuevo (si no, al haberte alejado mucho aparecías afuera y no te podías mover):
        // el lugar se ubica donde estás (en las salas fijas, las ventanas se mueven lo mismo)
        {
            float dx = center.x - app.anc[0], dz = center.z - app.anc[2];
            app.anc[0] += dx; app.anc[2] += dz;
            for (int k = 0; k < 3; k++) app.fwd[k] = app.face[k];
            settle();
            if (fixedRoom) for (UiPanel *p : g_ui) { p->pose.position.x += dx; p->pose.position.z += dz; }
        }
        if (fixedRoom) for (UiPanel *p : g_ui) if (p->tv) {   // la TV va a su lugar en el ambiente nuevo
            if (fixedNow) { p->curved = false; p->radius = 0; p->curveAmt = 0; }   // y si es fija, plana
            placePanel(app, p);
        }
    }
    if (valid && app.anchor && !g_inGameNow) holdInside(app, center);
    float reveal = revealAmount(app);
    const float cross = crossAmount(app);
    dialHideUpdate(app, views, app.hasPassthrough && !gameSession && g_env != 3 && reveal >= 1.f && cross >= 1.f && !g_loadingNow);
    if (app.hasPassthrough) {
        // El cuarto real hace falta durante la transición, y en la sala para ver tus manos reales (y en un juego, con
        // «Manos reales en el juego», cuando la cámara de VRmin no da imágenes: las manos con el passthrough de Meta)
        // (el passthrough de Meta para las manos, solo si las cámaras de VRmin deberían estar dando imágenes y no dan;
        //  pausadas porque no hay manos a la vista, no hace falta nada: el passthrough es de lo que más batería gasta)
        const bool camMissing = g_handsMeta ? g_handsWanted : (!g_camMode && g_camActive);
        const bool gameHandsPt = g_inGameNow && g_gameHands && camMissing;
        int why = (reveal < 1.f ? 1 : 0) | (g_rh.ok && g_realHands && (!gameSession || gameHandsPt) && camMissing ? 2 : 0)
                      | (g_env == 3 && !gameSession ? 4 : 0) | (!gameSession && g_env != 3 && g_envBlend.load() < 0.999f && g_dialPt ? 8 : 0)
                      | (!gameSession && (g_kbWant || g_rh.kbShown) ? 16 : 0) | (g_mrOn.load() && gameSession ? 32 : 0) | (g_portal.state > 0 ? 64 : 0);   // (64: el portal, desde que lo empezás a dibujar) (32: Pico, un juego en realidad mixta)
        // (VRmin OS: con el ahorro de batería, el passthrough de Meta —de lo que más gasta— no se prende para las manos, el
        //  teclado ni la perilla —el lugar se ve entero—; sí para entrar y si elegiste tu cuarto como lugar. Los juegos, igual)
        const int whyAll = why;
        why = g_saver.load() && !gameSession ? whyAll & ~8 : whyAll;
        g_pwrPtWhy = why;
        bool need = why != 0;
        if (app.hasAlphaBlend) app.ptRunning = need;   // (Pico: lo mezcla el visor; no hay nada que prender)
        else {
            if (need && !app.ptRunning && app.ptStart) { app.ptStart(app.pt); app.ptRunning = true; }
            if (!need && app.ptRunning && app.ptPause) { app.ptPause(app.pt); app.ptRunning = false; }
        }
    }
    TvInfo tvInfo{}; bool haveTv = false;
    {
        std::lock_guard<std::mutex> lk(g_uiLock);
        for (UiPanel *p : g_ui) if (p->tv && p->placed && !p->dead) { tvInfo = {p->pose, p->wm, p->hm}; haveTv = true; }
    }
    XrCompositionLayerProjectionView pv[2];
    XrCompositionLayerSpaceWarpInfoFB swInfo[2];
    // Quest Pro: con el permiso de los ojos, la sala usa el foveated rendering que sigue tu mirada (se arma una vez)
    if (app.eyeFovSupported && g_eyeAllowed && !app.eyeFovTried) {
        app.eyeFovTried = true;
        XrFoveationEyeTrackedProfileCreateInfoMETA et{XR_TYPE_FOVEATION_EYE_TRACKED_PROFILE_CREATE_INFO_META};
        XrFoveationLevelProfileCreateInfoFB lv{XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB};
        lv.next = &et;
        lv.level = XR_FOVEATION_LEVEL_HIGH_FB;   // (el borde va donde no mirás: puede ser más fuerte sin que se note)
        lv.verticalOffset = 0;
        lv.dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB;
        XrFoveationProfileCreateInfoFB pc{XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB};
        pc.next = &lv;
        if (XR_SUCCEEDED(app.xrCreateFoveationProfileFB(app.session, &pc, &app.fovEye))) app.fovState = -1;   // (se aplica ya)
        else app.fovEye = XR_NULL_HANDLE;
        sendLog("Foveated rendering con los ojos: %s", app.fovEye ? "sí" : "no se pudo");
    }
    // (con una foto espacial a la vista, la sala va sin foveated rendering: la foto se dibuja en ella y se veía borrosa)
    const bool fovOff = gameSession || g_spOn;
    // Shift work away from the periphery of Aurora, never the independent video layer.
    // (en la Ciudad, Órbita y el Estudio, con tantas luces finas, se ve dónde empieza la zona de menos detalle: ahí solo si con la imagen al mínimo no alcanza)
    static bool heavyCity=false; heavyCity=(g_env==CITY || baked(g_env)) && (heavyCity || auroraBudget.steps>6);
    const bool lakeEdge=sunny(g_env) && ((g_env!=CITY && !baked(g_env)) || heavyCity) &&
        !g_inGameNow && !app.fovEye && app.fovLake;
    const bool deepEdge=lakeEdge && (g_env==CAVE || (g_env==TRAIN && g_roomShort)) && app.fovDeep;   // (la Cueva es la más pesada, y en su penumbra el borde casi no se ve)
    const int profileState=fovOff?0:deepEdge?3:lakeEdge?2:1;
    if (app.hasFoveation && app.fovState!=profileState) {
        app.fovState=profileState;
        for (int e = 0; e < 2; e++) {
            XrSwapchainStateFoveationFB st{XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB};
            st.profile = fovOff ? app.fovNone : deepEdge ? app.fovDeep : lakeEdge ? app.fovLake : app.fovEye ? app.fovEye : app.fovRoom;
            const XrResult r=app.xrUpdateSwapchainFB(app.sc[e].handle, (XrSwapchainStateBaseHeaderFB *)&st);
            if(!e) { app.fovOk=XR_SUCCEEDED(r) && app.fovImages; sendLog("Foveated rendering: nivel %d · imágenes %s · respuesta %d",profileState,app.fovImages?"preparadas":"sin soporte",int(r)); }
        }
    }
    // Una decisión para ambos ojos. Estimación angular de la porción de ventana
    // que rodea la mirada, sin consultas a la GPU ni otra pasada de renderizado.
    const bool quietMotion=g_quietMotion.load();
    // Ground projection, shared by both eyes. Dim gradually if the user hides
    // the screen or if thermal protection stops requesting new samples.
    const bool spillOn=haveTv && g_deskVisible && !showVideo && !g_inGameNow &&
        g_screenGlow.load() && app.ledReady && !g_saver.load() &&
        sunny(g_env) && app.glowSample>=0 && g_homeK<.01f;
    if(!g_deskVisible || !g_screenGlow.load()) app.glowSample=-1000;
    if(spillOn) {
        const float dx=tvInfo.pose.position.x-app.anc[0], dz=tvInfo.pose.position.z-app.anc[2];
        app.spillAt[0]=-app.fwd[2]*dx+app.fwd[0]*dz;
        app.spillAt[1]=app.fwd[0]*dx+app.fwd[2]*dz;
    }
    for(int channel=0;channel<3;channel++) {
        float target=0;
        if(spillOn) for(const auto &cell:app.scrGrid) target+=cell[channel]/9.f;
        app.spill[channel]+=(std::min(target,.85f)-app.spill[channel])*float(orbitDt/320.);
        if(app.spill[channel]<.0001f) app.spill[channel]=0;
    }
    int backgroundPct = 0;
    auto &work=app.workspace;
    const bool workspaceVisible=valid && !showVideo && !g_inGameNow && app.anchor &&
        app.roomProg && !g_spOn && g_env>=5 && !app.envSwitchStart && g_homeK<.01f;
    if (workspaceVisible) {
        const double at = app.environmentMs;
        const float forward[3]={0,0,-1};
        float dir[3], origin[3]={center.x,center.y,center.z};
        rotate(views[0].pose.orientation,forward,dir);
        {
            std::unique_lock<std::mutex> lock(g_uiLock,std::try_to_lock);
            if(lock.owns_lock()) {
                bool large=false, desktop=false, manipulating=false, pinned=false;
                int pin=g_pinWindow.load();
                int hit=-1;
                float nearest=1e6f;
                for(UiPanel *p:g_ui) {
                    if(!p->placed || !p->ready || !windowLike(p) || hiddenByLoading(p) ||
                       (p->tv && !g_deskVisible)) continue;
                    if(pin==p->id && panelShown(p)) pinned=true;
                    if(p->grabK>.01f) manipulating=true;
                    float t,u,v;
                    if(hitUi(p,origin,dir,t,u,v)!=1 || t<=0 || t>=nearest) continue;
                    nearest=t;
                    hit=p->id;
                    desktop=p->tv;
                    app.lastPanelMs=at;
                    large=std::min(u,1.f-u)*p->wm > .36f*t &&
                          std::min(v,1.f-v)*p->hm > .20f*t;
                }
                work.step(at,manipulating ? -1 : (pinned?pin:hit),desktop && large && !manipulating,
                          g_deskDecoded.load(),app.hasColorScale && !manipulating ? (pinned?g_pinStrength.load():g_focusStrength.load()) : 0.f,
                          g_restEnabled.load());
                if(!large) app.largeSinceMs=-1;
                else {
                    if(app.largeSinceMs<0 || at-previousEnvironmentMs>250) app.largeSinceMs=at;
                    if(at-app.largeSinceMs>=650) app.lastLargeMs=at;
                }
            }
        }
        const bool eco=g_saver.load();
        float target=1.f;
        if(eco) {
            target=.69f;
            if(at-app.lastPanelMs<450) target=.52f;
            if(at-app.lastLargeMs<250) target=.46f;
            if(work.reading) target=.43f;
            if(sunny(g_env)) target=auroraBudget.scale(target);
            target+=(std::min(target,.64f)-target)*g_rh.kbFade;
        }
        else if(work.reading) target=.96f;
        else if(at-app.lastLargeMs<250) target=.98f;
        // Only the landscape responds to measured GPU load, never the direct desk layer.
        if(!eco && (sunny(g_env)))
            target=std::min(target,auroraBudget.desktopScale());
        const float dt=float(std::clamp(at-previousEnvironmentMs,0.,80.))*.001f;
        float &scale=app.landscapeScale;
        scale+=std::clamp(target-scale,-dt*.80f,dt*1.65f);
        if(eco) scale=std::min(scale,.69f);
    } else {
        if(!showVideo && !g_inGameNow) {
            // (sin la pantalla de la Mac subía al 100 % aunque el lugar no llegara)
            float cap=g_saver.load()?.69f:1.f; if(sunny(g_env)) cap=std::min(cap,auroraBudget.desktopScale());
            app.landscapeScale=std::min(cap,app.landscapeScale+float(orbitDt)*.00165f);
        }
        work=WorkspaceFocus{};
        app.largeSinceMs=-1;
        app.lastPanelMs=app.lastLargeMs=-1000;
    }
    g_restActive=work.reading;
    const float shadeStep=float(std::clamp(app.environmentMs-previousEnvironmentMs,0.,80.))*.0035f;
    // Smooth changes between saved brightness levels, once for both eyes.
    if(showVideo || g_inGameNow) cinemaOn=false;
    const bool cinema=g_deskVisible && cinemaActive() && !showVideo && !g_inGameNow && g_env!=3;
    const float requestedDim=g_envDim.load()*(cinema ? 1.f-g_pinStrength.load() : 1.f);
    if(app.roomBrightness<0 || showVideo) app.roomBrightness=requestedDim;
    else app.roomBrightness+=std::clamp(requestedDim-app.roomBrightness,-shadeStep,shadeStep);
    bool holeMoved=false;
    {   // (la pantalla de la Mac se movió desde el cuadro anterior —girar, moverse, volver al centro—: su hueco no vale)
        std::unique_lock<std::mutex> lock(g_uiLock,std::try_to_lock);
        bool same=false;
        if(lock.owns_lock()) for(UiPanel *p:g_ui) if(p->direct && !p->dead) same|=!memcmp(&p->pose,&g_deskHole.pose,sizeof(XrPosef));
        if(!same) g_deskHole.at=-1e9;
        static bool before=false; holeMoved=same!=before; before=same;
    }
    double roomT0 = 0;
    if(app.vrt.tex && (g_envUser<25 || g_envUser>27) && (g_env<25 || g_env>27) && !app.envSwitchStart && !showVideo){
        vrtice::forget(app);
    }
    if(!vrtice::enabled && app.vrt.fbo){
        glDeleteFramebuffers(1,&app.vrt.fbo);glDeleteRenderbuffers(1,&app.vrt.rb);
        app.vrt.fbo=app.vrt.rb=0;
    }
    auto capturePair=vrtice::begin(app,showVideo && valid && app.vrtReadable &&
        !g_vigia && !g_mrOn.load() && !fgFill && !fgOn);
    if (!showVideo || !g_sgsr) g_sgsrActive = false;
    const bool wantSgsr = g_sgsr.load() && app.sgsrEyeWidth > 0;
    // Con la cabeza casi quieta, el lugar se dibuja un ojo por cuadro (calm_room.h). Nunca en medio de un cambio.
    // Ni en el Tren andando: en 11 ms lo de afuera corre 24 cm, y con un ojo atrasado se vería doble y a otra distancia
    static CalmRoom calm; static int seatWas=0; static float fwdWas[2]={}; const bool seatMoved=app.seat!=seatWas || app.fwd[0]!=fwdWas[0] || app.fwd[2]!=fwdWas[1]; seatWas=app.seat; fwdWas[0]=app.fwd[0]; fwdWas[1]=app.fwd[2];
    const int keep = calm.reuse(views, valid && app.anchor && app.roomProg && g_env != 3 && !showVideo && !gameSession && !activeDriver && !g_loading &&
        reveal >= 1.f && cross >= 1.f && !g_spOn && !app.envSwitchStart && app.exitStart == 0 && dialShown() >= .999f && !g_rh.kbShown &&
        fabsf(app.roomBrightness - requestedDim) < .001f && !holeMoved && !seatMoved && !(g_env==TRAIN && app.train.speed>0) && !(app.gameTransAt > 0 && nowMs() - app.gameTransAt < 1900));
    if (keep) { pv[0] = calm.pv[0]; pv[1] = calm.pv[1]; backgroundPct = calm.pct; }
    if(!activeDriver && !g_loading && valid && g_env==AURORA_ENV && !app.envSwitchStart && dialShown()>.001f)
        prepareAuroraSky(app);
    if(!activeDriver && !g_loading && valid && !showVideo && !gameSession && g_env==CITY && dialShown()>.001f) updateCiudad(app,keep);   // (el tránsito y los reflejos)
    if(!activeDriver && !g_loading && valid && !showVideo && !gameSession && baked(g_env) && dialShown()>.001f) { if(g_env==STUDIO) updateEstudio(app); if(g_env==TRAIN) updateTren(app); updateSala(app,lugar(g_env)); }
    if(!activeDriver && !g_loading && valid && !showVideo && !gameSession && g_env==CAVE && dialShown()>.001f) updateCueva(app);    // (sus rayos de luz)
    updateAmbience(app,views[0],valid && !showVideo && !gameSession && !activeDriver && !g_loading && sunny(g_env) && !app.envSwitchStart && app.exitStart == 0 && (app.state==XR_SESSION_STATE_VISIBLE || app.state==XR_SESSION_STATE_FOCUSED));
    for (int e = 0; e < 2; e++) {
        if (keep >> e & 1) continue;
        Swapchain &s = app.sc[e];
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        xrAcquireSwapchainImage(s.handle, &ai, &idx);
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(s.handle, &wi);
        glBindFramebuffer(GL_FRAMEBUFFER, s.fbos[idx]);
        glViewport(0, 0, s.w, s.h);
        // (borrar todo al empezar: sin esto la placa primero trae de la memoria el cuadro anterior entero, que no se usa)
        glDisable(GL_SCISSOR_TEST); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 0); glClearDepthf(1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        // El paisaje y las ventanas tienen presupuestos separados.
        int rw = s.w, rh = s.h;
        if (showVideo) {
            glUseProgram(app.prog);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, app.tex);
            glUniform1i(app.uTex, 0);
            glUniform1f(app.uOff, e == 0 ? 0.0f : 0.5f);
            glUniform1f(app.uSx, 0.5f);
            glUniform1f(app.uSy, 1.0f);
            glUniform1f(app.uSrgb, app.srgb ? 1.0f : 0.0f);
            glUniform1f(app.uKeepA, 0.0f);
            {   // (Pico: un juego en realidad mixta: su color de fondo se vuelve transparente)
                const bool mrNow = g_mrOn.load() && app.hasAlphaBlend;
                glUniform1f(app.uKeyOn, mrNow ? 1.f : 0.f);
                glUniform1f(app.uKeyTol, g_mrSim.load()); glUniform1f(app.uKeySoft, g_mrSoft.load());
                glUniform1f(app.uKeySpill, g_mrSpill.load()); glUniform1f(app.uKeyOpa, g_mrOpa.load());
                const int rgb = g_mrRgb.load();
                glUniform3f(app.uKeyColor, ((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f);
            }
            { const float full[4] = {0, 0, 1, 1}; setFilter(app, true, full, 1.f / std::max(1, g_vw), 1.f / std::max(1, g_vh)); }
            glUniform1i(app.uStereo, g_vw >= 2 ? 1 : 0);
            const bool upscale = wantSgsr && s.w >= app.sgsrEyeWidth && s.h >= app.sgsrHeight &&
                (s.w > app.sgsrEyeWidth || s.h > app.sgsrHeight);
            if (upscale) glUniform2f(app.uSgsrSize, app.sgsrEyeWidth, app.sgsrHeight);
            // Completar cuadros: adelantar la imagen según cómo se viene moviendo, hasta que llegue el próximo cuadro
            if (fgFill && g_fg.havePrev) {
                float k = (float)std::min(1.0, std::max(0.0, (nowMs() - g_fg.lastArrival) / std::max(4.0, g_fg.interval)));
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, g_fg.flowTex[e][1]);
                glUniform1i(app.uFlow, 1);
                glUniform2f(app.uFlowK, 1.f, k / FG_FINE);
                glActiveTexture(GL_TEXTURE0);
            }
            // Foveated encoding: la tabla para volver a estirar el borde (se rehace si cambió)
            if (app.fovVer != g_fovVer.load()) {
                FovParams P;
                { std::lock_guard<std::mutex> lk(g_fovLock); P = g_fovP; app.fovVer = g_fovVer.load(); }
                app.fovOn = P.level > 0;
                if (app.fovOn) {
                    static float lut[3 * 1024];
                    fovInverse(P, P.cx[0], lut); fovInverse(P, P.cx[1], lut + 1024); fovInverse(P, P.cy, lut + 2048);
                    if (!app.fovTex) glGenTextures(1, &app.fovTex);
                    glBindTexture(GL_TEXTURE_2D, app.fovTex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1024, 3, 0, GL_RED, GL_FLOAT, lut);
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
            }
            if (app.fovOn && app.fovTex) {
                glActiveTexture(GL_TEXTURE2);
                glBindTexture(GL_TEXTURE_2D, app.fovTex);
                glUniform1i(app.uFovLut, 2);
                glUniform1f(app.uFovOn, 1.f);
                glUniform1f(app.uFovRow, (float)e);
                glActiveTexture(GL_TEXTURE0);
            }
            glBindVertexArray(app.vao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glUniform1i(app.uStereo, 0);
            g_sgsrActive = upscale && !app.fovOn;
            if (upscale) glUniform2f(app.uSgsrSize, 0.f, 0.f);
            glUniform2f(app.uFlowK, 0.f, 0.f);
            glUniform1f(app.uFovOn, 0.f);
            if(capturePair){
                if(!capturePair->active || !vrtice::copyEye(app,*capturePair,e,s.fbos[idx],s.w,s.h)){
                    if(capturePair->active)vrtice::pause(4);
                    capturePair->busy=false;
                    capturePair.reset();
                }else if(e==1)vrtice::complete(app,capturePair);
            }
            if(vrtice::enabled)vrtice::drawGuide(app,app.shown.eye[e]);
        } else if(gameSession) {
            // Never render a frozen head pose, the desktop or the full environment on a video stall.
            glClearColor(.012f,.015f,.02f,1.f);
            glClear(GL_COLOR_BUFFER_BIT);
        } else if (app.anchor && g_env == 3 && app.hasPassthrough) {
            // Passthrough: no se dibuja ninguna sala, se ve tu cuarto real (las ventanas y las manos van encima)
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            drawShadows(app, views[e]);   // (VRmin OS: la sombra de las ventanas, sobre tu piso real)
            if (app.roomBrightness < 0.999f) applyKeyboard(app, views[e], app.roomBrightness);   // el brillo de tu cuarto
        } else if (app.anchor && app.roomProg) {
            // (con una foto espacial abierta, a resolución completa: se dibuja acá mismo y a 90 % perdía mucho detalle)
            if (g_spOn) { }
            else if (g_env < 5 && g_saver.load()) { rw = (int)(s.w * 0.69f) & ~1; rh = (int)(s.h * 0.69f) & ~1; }
            else if (!showVideo) {
                rw = (int)(s.w * app.landscapeScale) & ~1;
                rh = (int)(s.h * app.landscapeScale) & ~1;
            }
            glViewport(0, 0, rw, rh);
            if (roomT0 == 0) roomT0 = nowMs();
            // (con la perilla en 0% se ve solo tu cuarto: el lugar no se dibuja, gasta mucha batería)
            const bool dialOut = dialShown() < 0.001f && app.hasPassthrough && reveal >= 1.f && cross >= 1.f;
            if (!dialOut) backgroundPct=(100*rw+s.w/2)/s.w;
            if (dialOut) { glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); }
            else { g_gtPlace.begin(); renderRoom(app, views[e], haveTv ? &tvInfo : nullptr,e); g_gtPlace.end(); }
            if (reveal < 1.f) applyReveal(app, views[e], reveal);
            else if (cross < 1.f && app.envFrom != 3) crossFrom(app, e, views[e], haveTv ? &tvInfo : nullptr, s.fbos[idx], rw, rh, cross);
            drawShadows(app, views[e]);
            float bl = dialShown();
            if (bl < 0.999f && app.hasPassthrough && !dialOut) applyDial(app, views[e], bl);   // la perilla: el ambiente se abre desde adelante
            if (g_rh.kbShown && app.hasPassthrough && app.ptRunning) applyKeyboard(app, views[e]);   // tu teclado real, con el borde difuminado (si las cámaras de VRmin no andan)
            if (app.roomBrightness < 0.999f) applyKeyboard(app, views[e], app.roomBrightness);   // el brillo del Centro de control
            if (g_portal.n > 0 && app.ptRunning) applyPortal(app, views[e]);
        } else {
            // Sin video: gris oscuro con un pulso suave (para saber que la app está viva); al entrar, se ve tu cuarto
            float k = 0.04f + 0.03f * (float)(0.5 + 0.5 * sin(nowMs() / 400.0));
            if (reveal < 1.f && app.hasPassthrough) glClearColor(0, 0, 0, 0); else glClearColor(k, k, k * 1.6f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        if (!g_inGameNow) drawSpatial(app, views[e]);   // VRmin OS: la foto espacial, detrás del marco de su ventana
        // Sólo al regresar. No superponer una apertura a la proyección del juego.
        if (!gameSession && app.gameTransAt > 0 && nowMs() - app.gameTransAt < 1900)
            applyWindowOpen(app, views[e], (float)((nowMs() - app.gameTransAt) / 1000.0));
        dropDepth();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(s.handle, &ri);

        pv[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        if (fgOn && g_fg.havePrev && g_fg.mvW > 0) {
            XrCompositionLayerSpaceWarpInfoFB &w = swInfo[e];
            w = {XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB};
            w.motionVectorSubImage.swapchain = g_fg.mv[e].handle;
            w.motionVectorSubImage.imageRect = {{0, 0}, {g_fg.mvW, g_fg.mvH}};
            w.depthSubImage.swapchain = g_fg.depth[e].handle;
            w.depthSubImage.imageRect = {{0, 0}, {g_fg.mvW, g_fg.mvH}};
            w.appSpaceDeltaPose.orientation.w = 1;   // la sala no se mueve sola
            w.minDepth = 0.f; w.maxDepth = 1.f;
            w.nearZ = 0.1f; w.farZ = INFINITY;
            pv[e].next = &w;
        }
        // La imagen se muestra con la pose para la que la Mac la dibujó: el Quest corrige el resto
        pv[e].pose = showVideo ? app.shown.eye[e].pose : views[e].pose;
        pv[e].fov = showVideo ? app.shown.eye[e].fov : views[e].fov;
        pv[e].subImage.swapchain = s.handle;
        pv[e].subImage.imageRect = {{0, 0}, {rw, rh}};
    }
    calm.pv[0] = pv[0]; calm.pv[1] = pv[1]; calm.pct = backgroundPct;
    // Registro: cuánto tarda en armarse la sala por cuadro (uno o los dos ojos), cada 10 s
    if (roomT0 > 0) {
        app.roomMsSum += nowMs() - roomT0; app.roomMsN++;
        static double lastLog = 0;
        if (nowMs() - lastLog > 10000 && app.roomMsN > 0) {
            static const char *names[] = {"living", "espacio", "cine", "passthrough", "carga", "lago"};
            int en = g_env.load();
            sendLog("Sala %s: %.2f ms por cuadro para armarla (procesador) · foveated rendering %s", en==SIROCO?"Siroco":en==CAVE?"Cueva del valle":en==CITY?"Ciudad":en == ORBIT_ENV ? "Órbita" : en == STUDIO ? "Estudio con lluvia" : en == TRAIN ? "Tren" : en == AURORA_ENV ? "Aurora austral" : en >= 0 && en <= 5 ? names[en] : en >= 25 && en <= 27 ? "VRtice" : "?",
                    app.roomMsSum / app.roomMsN, app.fovState > 0 && app.fovOk ? "sí" : "no");
            app.roomMsSum = 0; app.roomMsN = 0; lastLog = nowMs();
        }
    }
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    layer.space = app.space;
    layer.viewCount = 2;
    layer.views = pv;
    // Sala: la TV y las ventanas son capas propias del Quest, a resolución completa, encima de la habitación
    const int MAXL = 24;
    const unsigned recovery=g_inGameNow?0u:app.compositionRecovery;
    const uint32_t limit=recovery?std::min(app.layerLimit,12u):app.layerLimit;
    uint32_t rimLimit=0;
    const XrCompositionLayerBaseHeader *layers[MAXL] = { (XrCompositionLayerBaseHeader *)&layer };
    uint32_t nLayers = 1;
    XrCompositionLayerPassthroughFB ptl{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    const bool ptFrame = ((reveal < 1.f || (g_env == 3 && app.anchor) || (app.anchor && dialShown() < 0.999f) || (app.anchor && (g_rh.kbShown || g_portal.n > 0) && app.ptRunning)) && !gameSession)
                         || (showVideo && g_mrOn.load() && app.hasAlphaBlend);   // (Pico: un juego en realidad mixta)
    if (ptFrame) {
        layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        if (app.hasPassthrough && app.ptLayer) {
            ptl.layerHandle = app.ptLayer;
            ptl.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            layers[0] = (XrCompositionLayerBaseHeader *)&ptl;
            layers[1] = (XrCompositionLayerBaseHeader *)&layer;
            nLayers = 2;
        }
    }
    // La transición de entrada arranca recién cuando la cámara del Quest ya muestra tu cuarto (tarda un poco en
    // encenderse: antes se ve negro) y la TV tiene imagen; si no, se veía un corte antes de empezar.
    if (app.anchor && app.revealStart == 0) {
        double since = nowMs() - app.anchorAt;
        bool tvReady = false;
        {
            std::lock_guard<std::mutex> lk(g_uiLock);
            for (UiPanel *p : g_ui) if (p->tv && p->ready) tvReady = true;
        }
        if (since > 2500 || (since > 700 && tvReady)) app.revealStart = nowMs();
    }
    if(g_nativeDesk && !activeDriver && !g_loading && g_sock>=0 &&
       (app.state==XR_SESSION_STATE_VISIBLE || app.state==XR_SESSION_STATE_FOCUSED)) updateDesk(app);
    else if(app.deskSurface) stopDirect(app);
    if (activeDriver && (g_overlayMon || g_monCodec || g_monReader)) updateMon(app);
    if(!activeDriver && !g_loading) {
        updateMon(app);
        monArrange(app);
        seenUpdate(app);
        mouseDirectUpdate(app);
        tornArrange(app);
    }
    g_gtPanels.begin();
    updateUiPanels(app);
    g_gtPanels.end();
    gpuReport((sunny(g_env)) && valid && !g_inGameNow && !showVideo && !g_spOn && !app.envSwitchStart);
    // Durante un juego la sala se esconde. En la transición, la TV y las ventanas aparecen (y se van) de a poco,
    // con el mismo borde que abre la sala; solo se pueden usar cuando la transición terminó.
    bool smoothPanels = app.hasColorScale && !recovery;
    bool showPanels = !gameSession && (smoothPanels ? reveal > 0.f : reveal > 0.85f && app.exitStart == 0);
    bool showUi = !gameSession && reveal >= 1.f && app.exitStart == 0;
    XrCompositionLayerSettingsFB settings{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
    // (el filtro liviano y solo donde hace falta, menos en las pantallas de la Mac: ver sharp)
    settings.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB |
        (app.hasAutoFilter ? XR_COMPOSITION_LAYER_SETTINGS_AUTO_LAYER_FILTER_BIT_META : 0);
    // Las pantallas de la Mac se achican bastante apenas se alejan (2716 puntos en unos 1100 del visor) y sin este filtro las
    // letras quedan con dientes. El automático lo apaga cuando la placa está muy ocupada: justo en los paisajes pesados.
    XrCompositionLayerSettingsFB sharp{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
    sharp.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB;
    XrCompositionLayerSettingsFB crisp{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};   // (de cerca: el liviano, pero sin que se apague solo)
    crisp.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB;
    XrCompositionLayerQuad quads[MAXL];
    XrCompositionLayerCylinderKHR cyls[MAXL];
    XrCompositionLayerQuad rimQ[MAXL];             // (VRmin OS: el vidrio de las pantallas de la Mac)
    XrCompositionLayerCylinderKHR rimC[MAXL];
    int nrq = 0, nrc = 0;
    // (de qué parte de la ventana es la imagen de la Mac: la pantalla principal, su escritorio; las demás, su video)
    auto rimRect = [&](const UiPanel *p, float *r) -> bool {
        if ((p->id & 0x78000000) == 0x48000000) return false;
        if (p->hud || !(p->tv || p->vset || p->id == MONITOR_PANEL)) return false;
        if (p->tv) { if (!g_deskVisible) return false; std::lock_guard<std::mutex> dl(g_depthLock); for (int k = 0; k < 4; k++) r[k] = g_deskRect[k]; }
        else for (int k = 0; k < 4; k++) r[k] = p->vrect[k];
        return r[2] - r[0] > 0.05f && r[3] - r[1] > 0.05f;
    };
    XrCompositionLayerColorScaleBiasKHR fades[MAXL*3];
    XrCompositionLayerAlphaBlendFB blends[MAXL*2];
    int nbl = 0;
    XrCompositionLayerImageLayoutFB deskFlips[MAXL];
    int nq = 0, ncyl = 0, nf = 0;
    bool submittedPerf=false, submittedHud=false, submittedGroup=false;
    lastRoomFrameMs.store(int64_t(nowMs()),std::memory_order_relaxed);
    g_backgroundPct.store(backgroundPct,std::memory_order_relaxed);
    // Place the interface relative to the midpoint, not the left lens.
    const auto &leftEye=views[0].pose, &rightEye=views[1].pose;
    app.headPos[0]=(leftEye.position.x+rightEye.position.x)*.5f;
    app.headPos[1]=(leftEye.position.y+rightEye.position.y)*.5f;
    app.headPos[2]=(leftEye.position.z+rightEye.position.z)*.5f;
    for (int k = 0; k < 3; k++) g_headPosNow[k] = app.headPos[k];
    { const float f0[3] = {0, 0, -1}; rotate(qnlerp(leftEye.orientation,rightEye.orientation,.5f), f0, app.headFwd); }
    {   // VRmin OS: centro de control al mirar hacia arriba (en la sala, no durante un juego)
        static double lastU = 0;
        double tu = nowMs();
        float du = lastU > 0 ? std::min(0.1f, (float)(tu - lastU) / 1000.f) : 0.f;
        lastU = tu;
        if (!arcRequested && !g_inGameNow && valid) {
            bool nearButton;
            { std::lock_guard<std::mutex> lock(g_uiLock); nearButton=controlAnchor(app); }
            lookUpCheck(app.headFwd, du, nearButton);
        }
        if (!arcRequested && !g_inGameNow) lookDownCheck(app.headFwd, du);
    }
    // Ventanas fijadas a la vista: te siguen con un poco de demora (sin moverse con cada pequeño giro)
    {
        static double lastF = 0;
        double tf = nowMs();
        float dt = lastF > 0 ? std::min(0.1f, (float)(tf - lastF) / 1000.f) : 0.f;
        lastF = tf;
        float fx = app.headFwd[0], fz = app.headFwd[2], fl = sqrtf(fx * fx + fz * fz);
        if (valid && fl > 1e-3f) {
            fx /= fl; fz /= fl;
            const float rx = -fz, rz = fx;
            std::lock_guard<std::mutex> lk(g_uiLock);
            for (UiPanel *p : g_ui) {
                if (p->glue || !p->follow || p->dead || p->pinned || !p->placed) continue;
                bool grabbed = app.hp[0].grab == p->id || app.hp[1].grab == p->id;
                float d[3] = {p->pose.position.x - app.headPos[0], p->pose.position.y - app.headPos[1], p->pose.position.z - app.headPos[2]};
                if (!p->folInit || grabbed) {   // (al moverla con la barrita, queda fijada en el lugar nuevo)
                    p->folOff[0] = d[0] * rx + d[2] * rz; p->folOff[1] = d[1]; p->folOff[2] = d[0] * fx + d[2] * fz;
                    p->folInit = true;
                    continue;
                }
                float tgt[3] = {app.headPos[0] + rx * p->folOff[0] + fx * p->folOff[2], app.headPos[1] + p->folOff[1],
                                app.headPos[2] + rz * p->folOff[0] + fz * p->folOff[2]};
                float k = 1.f - expf(-dt * 3.5f);
                float np[3] = {p->pose.position.x + (tgt[0] - p->pose.position.x) * k, p->pose.position.y + (tgt[1] - p->pose.position.y) * k,
                               p->pose.position.z + (tgt[2] - p->pose.position.z) * k};
                p->pose.position = {np[0], np[1], np[2]};
                p->pose.orientation = facingTilt(np, app.headPos);
            }
        }
    }
    // Un panel como capa del Quest: plano, o curvo (parte de un cilindro) si se eligió curvarlo
    // Cabeza: punto medio entre los dos ojos
    // Centro óptico de cada ojo en la imagen (para el foveated encoding: lo nítido va ahí)
    for (int e = 0; e < 2; e++) {
        float tl = tanf(views[e].fov.angleLeft), tr = tanf(views[e].fov.angleRight);
        float tu = tanf(views[e].fov.angleUp), td = tanf(views[e].fov.angleDown);
        if (tr - tl > 0.1f) g_fovC[e] = -tl / (tr - tl);
        if (e == 0 && tu - td > 0.1f) g_fovC[2] = tu / (tu - td);
    }
    XrPosef headPose = views[0].pose;
    headPose.position = {(views[0].pose.position.x + views[1].pose.position.x) / 2, (views[0].pose.position.y + views[1].pose.position.y) / 2,
                         (views[0].pose.position.z + views[1].pose.position.z) / 2};
    auto submit = [&](UiPanel *p, XrSwapchain sc, XrEyeVisibility eye) {
        const auto *tile=windowArc::find(p->id);
        // Transparencia durante la transición (la imagen es premultiplicada: se escalan color y alfa)
        const bool changing=p->direct && !tile && !recovery && eye==XR_EYE_VISIBILITY_BOTH && displayStretch.active();
        const float picture=changing?(sc?displayStretch.picture(nowMs()):0.f):1.f;
        if((!sc && !changing) || nLayers>=limit || !(p->wm>0 && p->hm>0) ||
           (p->freeform && (p->cw<=0 || p->ch<=0 || p->cw>p->w || p->ch>p->h))) return;
        if(!p->hud) {
            const auto &q=p->pose.orientation;
            const auto &t=p->pose.position;
            float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
            if(!(fabsf(norm-1.f)<.001f) || !std::isfinite(t.x+t.y+t.z)) return;
        }
        if(recovery>=3 && p->parent && !p->dock) return;
        if(recovery && (p->hud || p->id==WIDGET_BASE_ID+0x9A || p->id==WIDGET_BASE_ID || p->parent==WIDGET_BASE_ID)) return;
        // Cuántos puntos de la imagen entran en un grado: el visor muestra unos 25. Con pocos más alcanza el filtro liviano (fijo)
        const auto &from=p->pose.position; const float gone[3]={from.x-headPose.position.x,from.y-headPose.position.y,from.z-headPose.position.z};
        const float dense=float(p->freeform && p->cw>0?p->cw:p->w)*sqrtf(gone[0]*gone[0]+gone[1]*gone[1]+gone[2]*gone[2])/(p->wm*57.3f);
        void *chain = app.hasLayerSettings && !recovery ? p->tv || p->vset || p->id==MONITOR_PANEL ? dense>34.f ? &sharp : &crisp : &settings : nullptr;
        void *const plain = chain;
        float shown = 1.f;
        // Animación al abrir (crece un poco y aparece), al cerrar (se achica y se va) y al moverla (se «levanta»)
        float animA = 1.f, animS = 1.f;
        float animOff[3] = {0, 0, 0};   // corrimiento de la animación (en metros, en el mundo)
        {
            const UiPanel *ap = p;
            if (p->parent) for (UiPanel *q : g_ui) if (q->id == p->parent) { ap = q; break; }   // la barra sigue a su ventana
            double tn = nowMs();
            const bool fromWrist = ap->id == WRIST_MENU_ID, drop = ap->id == LOCK_NOTE_ID || ap->id == PORTAL_HINT_ID;
            float up = 0;   // hacia arriba (+) o abajo (-)
            const float wristDrop = 0.06f + ap->hm * 0.5f;   // (del centro del menú al reloj)
            // (VRmin OS, como en visionOS: sin rebote; entra corto y suave —350 ms— y se va con un fundido —250 ms—)
            if (!(ap->tv && (ap->resizedDesk || displayStretch.active())) && ap->openAt > 0 && tn - ap->openAt < 350) {
                float x = (float)(tn - ap->openAt) / 350.f;
                float eo = 1.f - (1.f - x) * (1.f - x) * (1.f - x);
                float xa = std::min(1.f, x * 1.4f);
                animA *= xa * xa * (3.f - 2.f * xa);
                animS *= fromWrist ? 0.15f + 0.85f * eo : p->direct?.88f+.12f*eo:.95f+.05f*eo;
                // el menú del reloj sale del reloj y sube a su lugar; los avisos bajan un poco desde arriba; lo demás sube 1 cm
                if(!p->direct) up += drop ? 0.03f * (1.f - eo) : fromWrist ? -wristDrop * (1.f - eo) : -0.01f * (1.f - eo);
            }
            if (ap->closeAt > 0) {
                float x = std::min(1.f, (float)(tn - ap->closeAt) / 250.f), e = x * x * (3.f - 2.f * x);
                animA *= 1.f - e; animS *= fromWrist ? 1.f - 0.85f * e : 1.f - 0.05f * e;
                up += fromWrist ? -wristDrop * e : 0.f;
            }
            if (!g_inGameNow && !ap->hud && windowLike(ap) && g_homeK > 0.001f) {   // (con el Inicio: se desvanecen y se alejan un poco)
                const float hk = g_homeK * g_homeK * (3.f - 2.f * g_homeK);
                animA *= 1.f - hk; animS *= 1.f - 0.06f * hk;
            }
            animS *= 1.f - 0.03f * ap->grabK; animA *= 1.f - 0.45f * ap->grabK;   // (agarrada: se vuelve bastante más transparente, para ver por dónde la llevás)
            if (quietMotion) { animS=1.f; up=0; }
            if (!app.hasColorScale) animA = 1.f;
            // La ventana que movés se acerca hacia tu cabeza (las pantallas grandes, menos; la TV fija, nada)
            float toward = 0;
            if (!quietMotion && !ap->hud && !(ap->tv && fixedScreenEnv())) toward = ap->liftX * (ap->wm > 1.3f || ap->tv ? 0.025f : 0.04f);
            float th[3] = {headPose.position.x - ap->pose.position.x, headPose.position.y - ap->pose.position.y, headPose.position.z - ap->pose.position.z};
            float tl = sqrtf(dot3(th, th));
            if (tl > 0.05f) for (int k = 0; k < 3; k++) animOff[k] = th[k] / tl * toward;
            animOff[1] += up;
        }
        if(recovery || tile) animA=1.f;
        const float gain=recovery?1.f:tile?(windowArc::hover>=0 && windowArc::hover!=ARC_ID &&
            p->id!=windowArc::hover && p->id!=ARC_ID?.72f:1.f):1.f-.9f*p->focusShade;
        if ((smoothPanels && reveal < 1.f) || animA < 0.999f || gain<.999f) {
            float a = (smoothPanels && reveal < 1.f) ? (p->hud ? reveal : panelReveal(app, p->pose, reveal)) : 1.f;
            a *= animA;
            shown = a;
            if (a <= 0.002f) return;
            XrCompositionLayerColorScaleBiasKHR &f = fades[nf++];
            f = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
            f.next = chain;
            f.colorScale = {a*gain, a*gain, a*gain, a};
            f.colorBias = {0, 0, 0, 0};
            chain = &f;
        }
        // Android video arrives top-first. Keep input, GL rims and cursor in UI coordinates.
        // Las esquinas del video: primero una capa invisible que anota la forma redondeada en la transparencia del visor,
        // y después el video, que se dibuja solo ahí adentro.
        const bool cut=p->direct && !tile && app.hasBlend && app.hasColorScale && !recovery && !p->fillOn &&
            eye==XR_EYE_VISIBILITY_BOTH && nLayers+2<=rimLimit;
        auto scaled=[&](float c,float a,void *next)->void* {
            auto &f=fades[nf++];
            f={XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
            f.next=next; f.colorScale={c,c,c,a}; f.colorBias={0,0,0,0};
            return &f;
        };
        auto blended=[&](XrBlendFactorFB sc,XrBlendFactorFB dc,XrBlendFactorFB sa,XrBlendFactorFB da,void *next)->void* {
            auto &b=blends[nbl++];
            b={XR_TYPE_COMPOSITION_LAYER_ALPHA_BLEND_FB};
            b.next=next; b.srcFactorColor=sc; b.dstFactorColor=dc; b.srcFactorAlpha=sa; b.dstFactorAlpha=da;
            return &b;
        };
        const float seen=shown*picture;
        void *maskChain=nullptr, *base=chain;
        if(cut) {
            maskChain=blended(XR_BLEND_FACTOR_ZERO_FB,XR_BLEND_FACTOR_ONE_FB,XR_BLEND_FACTOR_ONE_FB,XR_BLEND_FACTOR_ZERO_FB,scaled(1,seen,plain));
            base=blended(XR_BLEND_FACTOR_DST_ALPHA_FB,XR_BLEND_FACTOR_ONE_MINUS_DST_ALPHA_FB,XR_BLEND_FACTOR_ONE_FB,XR_BLEND_FACTOR_ONE_FB,scaled(gain,1,plain));
        } else if(picture<.999f && app.hasColorScale) base=scaled(seen*gain,seen,plain);
        const void *videoChain=base;
        if(p->direct && app.hasDeskFlip) {
            auto &flip=deskFlips[nLayers];
            flip={XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB};
            flip.next=base;
            flip.flags=XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB;
            videoChain=&flip;
        }
        const bool fillEye = eye != XR_EYE_VISIBILITY_BOTH && p->fillOn;
        XrRect2Di source=p->freeform ? XrRect2Di{{(p->w-p->cw)/2,(p->h-p->ch)/2},{p->cw,p->ch}}
                                   : XrRect2Di{{0,0},{p->w,p->h}};
        if(p->softImage && !p->direct && !p->stereoReady) {
            source.offset.x/=3; source.offset.y/=3;
            source.extent.width=std::max(1,source.extent.width/3);
            source.extent.height=std::max(1,source.extent.height/3);
        }
        if(p->direct) {
            const bool right=(eye==XR_EYE_VISIBILITY_RIGHT) != (p->swapEyes && p->directMode>=2);
            const auto area=deskRegion(g_deskW,g_deskH,p->directMode,right,p->crop);
            source={{area.x,area.y},{area.w,area.h}};
            if(app.previousDesk) source={{0,0},{app.previousW,app.previousH}};
        }
        float displayW=p->wm, displayH=p->hm;
        if(p->direct && !tile && !fillEye) {
            float r[4];
            { std::lock_guard<std::mutex> lk(g_depthLock); std::copy_n(g_deskRect,4,r); }
            if(r[2]-r[0]>.05f && r[3]-r[1]>.05f) {
                displayW*=r[2]-r[0]; displayH*=r[3]-r[1];
                float off[]={p->wm*(r[0]+r[2]-1)*.5f*animS,p->hm*(1-r[1]-r[3])*.5f*animS,0},delta[3];
                rotate(p->pose.orientation,off,delta);
                for(int j=0;j<3;j++) animOff[j]+=delta[j];
            }
        }
        float radius=p->curved?p->radius:0.f;
        // Una pieza de la pantalla (off: corrimiento a lo ancho, en metros), plana o sobre el mismo cilindro
        auto piece=[&](RimTex &t,XrRect2Di part,float off,float w,float h,float R,void *next) {
            const float ex[3]={1,0,0},ez[3]={0,0,1}; float ax[3],n[3];
            rotate(p->pose.orientation,ex,ax); rotate(p->pose.orientation,ez,n);
            const XrVector3f at={p->pose.position.x+animOff[0],p->pose.position.y+animOff[1],p->pose.position.z+animOff[2]};
            if(R>.3f && app.hasCylinder && w<6.f*R) {
                auto &c=cyls[ncyl++];
                c={XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
                c.next=next; c.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; c.space=app.space; c.eyeVisibility=eye;
                c.subImage.swapchain=t.sc.handle; c.subImage.imageRect=part;
                const float turn=-off/R;
                c.pose.orientation=qmulq(p->pose.orientation,{0,sinf(turn*.5f),0,cosf(turn*.5f)});
                c.pose.position={at.x+n[0]*R,at.y+n[1]*R,at.z+n[2]*R};
                c.radius=R; c.centralAngle=w/R; c.aspectRatio=w/h;
                layers[nLayers++]=(XrCompositionLayerBaseHeader *)&c;
            } else {
                auto &q=quads[nq++];
                q={XR_TYPE_COMPOSITION_LAYER_QUAD};
                q.next=next; q.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; q.space=app.space; q.eyeVisibility=eye;
                q.subImage.swapchain=t.sc.handle; q.subImage.imageRect=part;
                q.pose.orientation=p->pose.orientation;
                q.pose.position={at.x+ax[0]*off,at.y+ax[1]*off,at.z+ax[2]*off};
                q.size={w,h};
                layers[nLayers++]=(XrCompositionLayerBaseHeader *)&q;
            }
        };
        if(changing) {
            // El vidrio, en tres partes: se estira la del medio y las esquinas quedan siempre igual de redondas.
            const double frame=nowMs();
            const float gw=displayH*(displayStretch.ms>0?displayStretch.aspect(frame):displayW/displayH);
            const float bend=displayStretch.ms>0?displayStretch.curve(frame):p->curveAmt;
            const float gr=bend>.018f?std::max(.4f,gw/(2.1f*bend)):0.f;
            if(nLayers+3<=limit && rimDraw(app,g_deskGlass,1.6f*displayH,displayH,cornerM(p),RIM_GLASS)) {
                const int tw=g_deskGlass.sc.w, th=g_deskGlass.sc.h, cap=th/6;
                const float m=displayH/th, side=cap*m, mid=std::max(.01f,gw-2*side);
                piece(g_deskGlass,{{0,0},{cap,th}},-(mid+side)*.5f*animS,side*animS,displayH*animS,gr,chain);
                piece(g_deskGlass,{{cap,0},{tw-2*cap,th}},0,mid*animS,displayH*animS,gr,chain);
                piece(g_deskGlass,{{tw-cap,0},{cap,th}},(mid+side)*.5f*animS,side*animS,displayH*animS,gr,chain);
            }
            if(seen<=.002f || nLayers>=limit) return;
            if(displayStretch.ms>0) {   // (la imagen que se va, con su forma de antes)
                displayW=displayH*displayStretch.oldAspect;
                const float k=displayStretch.oldCurve;
                radius=k>.018f?std::max(.4f,displayW/(2.1f*k)):0.f;
            }
        }
        if(cut) {
            if(nLayers+1>=limit) return;
            if(!rimDraw(app,g_deskMask,displayW,displayH,cornerM(p),RIM_MASK)) { app.hasBlend=false; return; }
            piece(g_deskMask,{{0,0},{g_deskMask.sc.w,g_deskMask.sc.h}},0,displayW*animS,displayH*animS,radius,maskChain);
        }
        if(p->direct && !tile && !changing && !recovery && !fillEye && p->openAt<nowMs()-400. && shown>.999f && gain>.999f && p->grabK<.001f && p->liftX<.001f)
            g_deskHole={p->pose,displayW,displayH,app.hasCylinder?radius:0.f,nowMs()};   // (desk_hole.h)
        if (!tile && recovery<3 && radius > 0.3f && app.hasCylinder && !p->hud && !fillEye && displayW*animS < 6.28f*radius) {
            XrCompositionLayerCylinderKHR &c = cyls[ncyl++];
            c = {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
            c.next = videoChain;
            c.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // (VRmin OS: siempre con transparencia, nunca un rectángulo negro)
            c.space = app.space;
            c.eyeVisibility = eye;
            c.subImage.swapchain = sc;
            c.subImage.imageRect = source;
            const float ez[3] = {0, 0, 1};
            float n[3]; rotate(p->pose.orientation, ez, n);
            c.pose.orientation = p->pose.orientation;
            c.pose.position = {p->pose.position.x + n[0] * radius + animOff[0], p->pose.position.y + n[1] * radius + animOff[1], p->pose.position.z + n[2] * radius + animOff[2]};
            c.radius = radius;
            c.centralAngle = displayW * animS / radius;
            c.aspectRatio = displayW / displayH;
            layers[nLayers++] = (XrCompositionLayerBaseHeader *)&c;
            float rr[4]; RimTex *rt = nullptr;
            if (!recovery && !fillEye && !changing && nLayers < rimLimit && rimRect(p, rr) && rimTexture(app, p->id, (rr[2] - rr[0]) * p->wm, (rr[3] - rr[1]) * p->hm, cornerM(p), p->direct && !cut?RIM_PATCH:RIM_EDGE, rt) && rt) {
                // (curva: el mismo cilindro, apenas más cerca; un poquito más ancho y alto por el filo de afuera)
                XrCompositionLayerCylinderKHR &k = rimC[nrc++];
                k = c;
                k.next = chain;
                k.subImage.swapchain = rt->sc.handle;
                k.subImage.imageRect = {{0, 0}, {rt->sc.w, rt->sc.h}};
                const float W = ((rr[2]-rr[0])*p->wm + 2 * rt->pad) * animS, Hh = ((rr[3] - rr[1]) * p->hm + 2 * rt->pad) * animS;
                k.radius = c.radius - 0.003f;
                k.centralAngle = W / k.radius;
                k.aspectRatio = W / Hh;
                const float ey[3] = {0, 1, 0}; float ay[3]; rotate(p->pose.orientation, ey, ay);
                const float cy = (0.5f - (rr[1] + rr[3]) / 2) * p->hm * animS;
                k.pose.position = {c.pose.position.x + ay[0] * cy, c.pose.position.y + ay[1] * cy, c.pose.position.z + ay[2] * cy};
                layers[nLayers++] = (XrCompositionLayerBaseHeader *)&k;
            }
        } else {
            XrCompositionLayerQuad &q = quads[nq++];
            q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
            q.next = videoChain;
            q.space = app.space;
            q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // (VRmin OS: siempre con transparencia: bordes redondos y el cuarto alrededor)
            q.eyeVisibility = eye;
            q.subImage.swapchain = sc;
            q.subImage.imageRect = source;
            q.pose = p->pose;
            q.pose.position = {p->pose.position.x + animOff[0], p->pose.position.y + animOff[1], p->pose.position.z + animOff[2]};
            q.size = {displayW * animS, displayH * animS};
            if (fillEye) {   // solo el video, sin barras, ampliado alrededor de su centro
                const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0};
                float ax[3], ay[3]; rotate(p->pose.orientation, ex, ax); rotate(p->pose.orientation, ey, ay);
                q.pose.position = {p->pose.position.x + ax[0] * p->fillOff[0] + ay[0] * p->fillOff[1] + animOff[0],
                                   p->pose.position.y + ax[1] * p->fillOff[0] + ay[1] * p->fillOff[1] + animOff[1],
                                   p->pose.position.z + ax[2] * p->fillOff[0] + ay[2] * p->fillOff[1] + animOff[2]};
                q.size = {p->fillSize[0] * animS, p->fillSize[1] * animS};
            }
            if (p->hud) {
                // Indicador de rendimiento: sigue a la cabeza, un poco arriba y al medio, donde lo ven los dos ojos
                // (el cartel de VRtice, abajo y al medio)
                const bool script = p->id == GUION_ID, low = script || p->id == VRTICE_NOTE_ID;
                const float off[3] = {0.f, script ? -0.38f : low ? -0.27f : 0.16f, -1.0f};
                if (script) {   // (fuera de la grabación, de la transmisión y de las capturas)
                    static XrCompositionLayerSecureContentFB hidden{XR_TYPE_COMPOSITION_LAYER_SECURE_CONTENT_FB};
                    hidden.next = q.next; hidden.flags = XR_COMPOSITION_LAYER_SECURE_CONTENT_EXCLUDE_LAYER_BIT_FB;
                    q.next = &hidden;
                }
                float w[3]; rotate(headPose.orientation, off, w);
                float pos[3] = {headPose.position.x + w[0], headPose.position.y + w[1], headPose.position.z + w[2]};
                float eye[3] = {headPose.position.x, headPose.position.y, headPose.position.z};
                q.pose.position = {pos[0], pos[1], pos[2]};
                q.pose.orientation = facing(pos, eye);
                q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            }
            if(tile){
                q.pose=tile->pose;
                q.size={tile->w,tile->h};
            }
            layers[nLayers++] = (XrCompositionLayerBaseHeader *)&q;
            if(tile) return;
            float rr[4]; RimTex *rt = nullptr;
            if (!recovery && !fillEye && !changing && nLayers < rimLimit && rimRect(p, rr) && rimTexture(app, p->id, (rr[2] - rr[0]) * p->wm, (rr[3] - rr[1]) * p->hm, cornerM(p), p->direct && !cut?RIM_PATCH:RIM_EDGE, rt) && rt) {
                XrCompositionLayerQuad &k = rimQ[nrq++];
                k = q;
                k.next = chain;
                k.subImage.swapchain = rt->sc.handle;
                k.subImage.imageRect = {{0, 0}, {rt->sc.w, rt->sc.h}};
                const float ex[3] = {1, 0, 0}, ey[3] = {0, 1, 0}, ez[3] = {0, 0, 1};
                float ax[3], ay[3], n[3]; rotate(q.pose.orientation, ex, ax); rotate(q.pose.orientation, ey, ay); rotate(q.pose.orientation, ez, n);
                const float cx = ((rr[0] + rr[2]) / 2 - 0.5f) * q.size.width, cy = (0.5f - (rr[1] + rr[3]) / 2) * q.size.height;
                k.pose.position = {q.pose.position.x + ax[0] * cx + ay[0] * cy + n[0] * 0.003f,
                                   q.pose.position.y + ax[1] * cx + ay[1] * cy + n[1] * 0.003f,
                                   q.pose.position.z + ax[2] * cx + ay[2] * cy + n[2] * 0.003f};
                const float k0 = q.size.width / std::max(1e-3f, p->wm);   // (la escala de la animación)
                k.size = {((rr[2] - rr[0]) * p->wm + 2 * rt->pad) * k0, ((rr[3] - rr[1]) * p->hm + 2 * rt->pad) * k0};
                layers[nLayers++] = (XrCompositionLayerBaseHeader *)&k;
            }
        }
    };
    {
        // El indicador de rendimiento se ve también durante un juego
        std::lock_guard<std::mutex> lk(g_uiLock);
        // de la más lejana a la más cercana: así una ventana más cerca siempre tapa a la de atrás (si no, quedaba el
        // orden en que se abrieron); los avisos (como el código del Host), siempre encima de todo
        std::vector<UiPanel *> ord(g_ui.begin(), g_ui.end());
        { static double purged = 0; if (nowMs() - purged > 2000) { purged = nowMs(); rimPurge(); } }
        auto far2 = [&](const UiPanel *p) {
            if (p->id == WIDGET_BASE_ID + 0x85) return -1.f;
            float d[3] = {p->pose.position.x - headPose.position.x, p->pose.position.y - headPose.position.y, p->pose.position.z - headPose.position.z};
            return dot3(d, d);
        };
        std::stable_sort(ord.begin(), ord.end(), [&](const UiPanel *a, const UiPanel *b) {
            // (una barra o toolbar va justo después de su ventana: se ordena con la distancia de su ventana)
            const UiPanel *pa = a, *pb = b;
            for (UiPanel *q : g_ui) { if (a->parent && q->id == a->parent) pa = q; if (b->parent && q->id == b->parent) pb = q; }
            float fa = far2(pa), fb = far2(pb);
            if (fa != fb) return fa > fb;
            return (a->parent != 0) < (b->parent != 0);
        });
        for(auto *p:ord) {
            // Update once per panel, before either stereo eye is submitted.
            const float shade=cinema && !p->tv && windowLike(p) ? g_pinStrength.load() : 0.f;
            if(!app.hasColorScale || g_inGameNow) p->focusShade=0;
            else p->focusShade+=std::clamp(shade-p->focusShade,-shadeStep,shadeStep);
        }
        // Reservar primero la interacción y las dos vistas de cada panel.
        // Si no caben los bordes decorativos, omitirlos antes que el contenido.
        bool hudWanted=false;
        for(auto *p:ord) if(p->hud && p->ready && !p->dead) hudWanted=true;
        uint32_t reserve=std::min(limit-nLayers-1,2u+unsigned(hudWanted));
        uint32_t remaining=limit-nLayers-reserve;
        windowArc::prepare(app,showUi && valid && !recovery,int(remaining));
        auto stereo=[](UiPanel *p){ return !windowArc::engaged && (p->direct?p->directMode!=0:p->stereoReady && p->lastMode==stereoMode(p)); };
        UiPanel *monoFallback=nullptr;
        for(auto it=ord.rbegin();it!=ord.rend();++it){
            UiPanel *p=*it;
            if(windowArc::engaged){
                if(!remaining || p->dead || p->closeAt || !windowArc::find(p->id)){ *it=nullptr; continue; }
                --remaining;
                continue;
            }
            if(p->id==ARC_ID){ *it=nullptr; continue; }
            if (p->dead || p->hud || !p->ready || !p->placed || !panelShown(p) ||
                (!showPanels && !(g_inGameNow && panelInGame(p))) || hiddenByLoading(p) || !remaining) {
                *it=nullptr; continue;
            }
            if(stereo(p) && remaining==1) monoFallback=p;
            remaining-=stereo(p) && remaining>=2 ? 2 : 1;
        }
        for (UiPanel *p : ord) {
            if(!p) continue;
            rimLimit=nLayers+1+remaining;
            uint32_t before=nLayers;
            if (p!=monoFallback && stereo(p) && nLayers+2<=limit-reserve) {
                rimLimit=0;
                // TV o ventana en 3D: una imagen distinta para cada ojo
                // Cambiar el destino evita reprocesar el video y no invierte el mapa de IA.
                const int left=p->swapEyes && p->lastMode>=2 ? 1 : 0;
                submit(p,p->direct?app.deskSurface:p->sc3[left],XR_EYE_VISIBILITY_LEFT);
                submit(p,p->direct?app.deskSurface:p->sc3[1-left],XR_EYE_VISIBILITY_RIGHT);
                continue;
            }
            // En el arco usar una sola vista ya compuesta, también para SBS.
            XrSwapchain image=p->direct?(app.previousDesk?app.previousDesk:app.directLayout?app.deskSurface:XR_NULL_HANDLE):p->sc;
            if(!p->direct && windowArc::engaged && p->stereoReady && p->lastMode==stereoMode(p)){
                int eye=p->swapEyes && p->lastMode>=2?1:0;
                if(p->sc3[eye]) image=p->sc3[eye];
            }
            submit(p,image,XR_EYE_VISIBILITY_BOTH);
            if(nLayers>before) {
                if(p->id==WIDGET_BASE_ID+0x9A) submittedPerf=true;
                if(p->id==WIDGET_BASE_ID) submittedGroup=true;
            }
            if(nLayers>before+1) remaining-=std::min(remaining,nLayers-before-1);
        }
        rimLimit=0;
        // Indicador de rendimiento: la última capa, así nada lo tapa (también durante un juego)
        if (valid && app.exitStart == 0)
            for (UiPanel *p : g_ui) if (p->hud && !p->dead && p->ready && nLayers < limit - 2 && (p->id != GUION_ID || app.hasSecure)) {
                const auto beforeHud=nLayers;
                submit(p, p->sc, XR_EYE_VISIBILITY_BOTH);
                submittedHud |= nLayers>beforeHud;
                static bool logged = false;
                if (submittedHud && !logged) { logged = true; sendLog("Indicador de rendimiento: visible"); }
            }
    }

    // Manos reales (passthrough proyectado sobre tus manos o alrededor de los controles): encima de las ventanas,
    // debajo del láser
    ctlModelsTry(app);
    portalUpdate(app);
    // Durante un juego, la cámara y las manos solo si se activaron las manos en el juego (experimental)
    const bool handsHere = showUi || (g_inGameNow && g_gameHands);
    // (sin manos ni controles a la vista ni manos reales, las cámaras se pausan: gastan mucha batería)
    static double handsSeen = 0;
    // (a la vista de verdad: un control apoyado en la mesa, o las manos fuera de la vista, dejaban las cámaras prendidas siempre)
    auto inSight = [&](const XrVector3f &p) {
        const float d[3] = {p.x - app.headPos[0], p.y - app.headPos[1], p.z - app.headPos[2]}, l = sqrtf(dot3(d, d));
        return l > 0.05f && l < 1.6f && dot3(d, app.headFwd) > 0.5f * l;   // (a menos de 60° de adonde mirás)
    };
    for (int h = 0; h < 2; h++)
        if ((g_rh.h[h].active && (!g_rh.h[h].palmOk || inSight(g_rh.h[h].palmPose.position))) || (g_ctlHere[h] && inSight(g_ctlAt[h]))) handsSeen = nowMs();
    // (con tu cuarto a la vista, tus manos ya se ven solas: la cámara solo hace falta con una mano cerca de una ventana)
    static double overSeen = 0;
    const bool roomOnly = (g_env == 3 || dialShown() < 0.001f) && app.hasPassthrough && !g_inGameNow;
    if (roomOnly && app.haveEye) {
        std::lock_guard<std::mutex> lk(g_uiLock);
        for (int sd = 0; sd < 2; sd++) {
            const RealHands::Hand &H = g_rh.h[sd];
            if (!H.active || !H.palmOk) continue;
            const float o[3] = {app.headPos[0], app.headPos[1], app.headPos[2]};
            float d[3] = {H.palmPose.position.x - o[0], H.palmPose.position.y - o[1], H.palmPose.position.z - o[2]};
            const float l = sqrtf(dot3(d, d));
            if (l < 0.05f) continue;
            for (float &x : d) x /= l;
            for (UiPanel *p : g_ui) {
                if (!windowLike(p) || !p->placed || !p->ready) continue;
                float t = 0, u = -9, v = -9;
                hitUi(p, o, d, t, u, v);
                if (u > -0.2f && u < 1.2f && v > -0.2f && v < 1.2f) overSeen = nowMs();   // (con un margen: así ya está lista al llegar)
            }
        }
    }
    // (las dos cámaras, una por ojo: con una sola para los dos ojos, las manos y el teclado se veían planos y la imagen
    //  se cortaba antes, donde la otra cámara sí veía)
    g_camWanted = g_realHands && (!g_inGameNow || g_gameHands) && nowMs() - handsSeen < 2000 && (!roomOnly || nowMs() - overSeen < 1500);
    g_handsWanted = g_camWanted;
    if (!app.hasPassthrough && g_realHands && g_kbWant && !g_inGameNow) g_camWanted = true;   // (VRmin OS: el teclado también va con las cámaras)
    // En la vista del cuarto ya se dibujan las manos con Meta (ptRoom).
    if (g_env == 3 && !g_inGameNow && app.ptRunning && g_rh.ok && app.hasPassthrough) g_camWanted = false;
    // Las manos y los controles, siempre con el passthrough del Quest. Las cámaras de VRmin, solo donde no existe (Pico).
    g_handsMeta = app.hasPassthrough && g_rh.ok && !app.hasAlphaBlend;
    const bool stereoHands = g_camWanted && (!g_saver.load() || g_inGameNow);
    if (!gameSession && g_seeWant && !g_handsMeta) g_camWanted = true;   // (VRmin OS: el detector de teclados busca tu teclado o tu Mac)
    // Reutilizar el passthrough estéreo ya activo. La búsqueda inicial necesita solo la cámara izquierda.
    const bool systemKeyboard = !g_inGameNow && app.hasPassthrough && app.ptRunning &&
                                g_rh.kbShown && g_rh.ok;
    bool locating = false;
    if (systemKeyboard && g_seeWant) {
        std::lock_guard<std::mutex> lock(g_see.lk);
        locating = g_see.redo || g_see.at <= 0 || nowMs()-g_see.at > 5000;
    }
    camSetActive((g_handsMeta ? g_seeWant : g_camWanted) && (!systemKeyboard || locating),
                 stereoHands && !g_handsMeta && !systemKeyboard);
    if (g_camActive && (!g_inGameNow || g_gameHands)) camFrameUpdate(app, fs.predictedDisplayTime); else g_camMode = false;
    if(!gameSession && !g_loading) roomPins::tick(app,fs.predictedDisplayTime);
    kbSeeUpdate(app);
    // VRmin OS: el sonido de la Mac, desde su pantalla (en los juegos no: el juego ya tiene su sonido alrededor tuyo)
    {
        float gl = 1.f, gr = 1.f;
        if (g_spatialAudio.load() && !g_inGameNow) {
            std::unique_lock<std::mutex> ul(g_uiLock, std::try_to_lock);
            UiPanel *tv = nullptr;
            if (ul.owns_lock()) for (UiPanel *p : g_ui) if (p->tv && !p->dead && p->placed) tv = p;
            if (tv) {
                float d[3] = {tv->pose.position.x - app.headPos[0], tv->pose.position.y - app.headPos[1], tv->pose.position.z - app.headPos[2]};
                const float L = std::max(0.3f, sqrtf(dot3(d, d)));
                const float rt[3] = {-app.headFwd[2], 0, app.headFwd[0]};   // (tu derecha)
                const float rl = sqrtf(rt[0] * rt[0] + rt[2] * rt[2]);
                const float pan = rl > 1e-3f ? std::max(-1.f, std::min(1.f, dot3(d, rt) / (L * rl))) * 0.8f : 0.f;
                const float a = (pan + 1.f) * (float)M_PI / 4.f, m = std::max(cosf(a), sinf(a));
                const float k = std::max(0.6f, std::min(1.f, 1.4f / L));
                gl = cosf(a) / m * k; gr = sinf(a) / m * k;
            } else if (!ul.owns_lock()) { gl = g_aSpatL.load(); gr = g_aSpatR.load(); }
        }
        g_aSpatL = gl; g_aSpatR = gr;
    }
    // La batería de los controles, cada 5 s (con las manos, los controles no cuentan: se sigue mostrando la última)
    g_ctlBatExt = app.hasBatteryExt;
    if (app.hasBatteryExt) {
        static double batAt = 0;
        if (nowMs() - batAt > 5000) {
            batAt = nowMs();
            for (int h = 0; h < 2; h++) {
                BatteryStateDisplay bs{(XrStructureType)1000836000};   // (XR_TYPE_BATTERY_STATE_DISPLAY_EXT)
                XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE, &bs};
                if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(app.session, app.hand[h], &ps)) && (bs.stateFlags & 1) && !(bs.stateFlags & 8)) {
                    g_ctlBat[h] = (int)lroundf(std::min(1.f, std::max(0.f, bs.batteryLevel)) * 100.f);
                    g_ctlChg[h] = (bs.stateFlags & 2) != 0;
                }
            }
        }
    }
    // Sala passthrough: tus manos y controles sobre las pantallas con el passthrough del propio visor (proyectado sobre
    // su forma), así calzan con tu mano real de al lado. Con la cámara de VRmin la imagen quedaba más chica y corrida.
    const bool ptRoom = g_env == 3 && !g_inGameNow && app.ptRunning && g_rh.ok;
    const bool useCam = g_camMode && !g_handsMeta && !ptRoom && !systemKeyboard;
    realHandsUpdate(app, fs.predictedDisplayTime, handsHere && valid && g_realHands, useCam, g_camT);
    XrCompositionLayerPassthroughFB ptHands{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    // (en un juego, con «Manos reales en el juego» y sin imágenes de la cámara de VRmin: encima del juego)
    // (tu teclado se ve aunque las manos vayan con la cámara de VRmin)
    if (recovery<2 && g_rh.ok && app.ptRunning && nLayers < limit - 1 &&
        ((g_realHands && (showUi || (g_inGameNow && g_gameHands)) && !useCam &&
          (g_rh.h[0].handShown || g_rh.h[1].handShown || g_rh.h[0].ctlShown || g_rh.h[1].ctlShown || g_rh.h[0].cmShown || g_rh.h[1].cmShown ||
           g_rh.h[0].phoneShown || g_rh.h[1].phoneShown))
         || g_portal.geo)) {
        // (el borde suave, debajo: solo si sobran capas y hay algo que no sea el portal)
        static XrCompositionLayerPassthroughFB ptSoft[2];
        for (int k = 0; k < 2 && g_rh.soft[1] && nLayers + 6 < limit; k++) {
            ptSoft[k] = {XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
            ptSoft[k].layerHandle = g_rh.soft[k]; ptSoft[k].flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            layers[nLayers++] = (XrCompositionLayerBaseHeader *)&ptSoft[k];
        }
        ptHands.layerHandle = g_rh.layer;
        ptHands.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        layers[nLayers++] = (XrCompositionLayerBaseHeader *)&ptHands;
        g_rhSent++;
    }
    // (VRmin OS: el puntero de la Mac, en su capa; si las ventanas están ocupadas justo ahora, el de la vuelta anterior: que
    //  no falte ni un cuadro, si no parpadea)
    static XrCompositionLayerQuad curQ;
    static bool curOk = false;
    if (recovery<2 && showUi && nLayers < limit - 1) {
        std::unique_lock<std::mutex> lk(g_uiLock, std::try_to_lock);
        if (lk.owns_lock()) curOk = cursorLayer(app, curQ, app.hasLayerSettings ? &settings : nullptr);
        if (curOk) { curQ.next = app.hasLayerSettings ? &settings : nullptr; layers[nLayers++] = (XrCompositionLayerBaseHeader *)&curQ; }
    }
    XrCompositionLayerProjection over{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView ov[2];
    updateGameWatch(app, views[0], valid);
    const int wristSide=g_wristSide.load();
    if (g_inGameNow) g_watchProg = 0;
    const bool overlayGame = g_inGameNow && valid && (g_gameMenu || wristSide>=0 || (g_gameHands && g_camMode));
    if (((showUi && valid) || overlayGame) && app.overlay[0].handle && app.overlay[1].handle) {
        Ray rays[2];
        std::vector<Bar> bars;
        // en un juego, el láser solo con el menú del juego abierto (si no, los botones son del juego)
        const bool locked = g_inputLock && !g_inGameNow;   // (en pausa: ni láser, ni clics, ni moverse)
        int nr = (showUi || g_gameMenu || wristSide>=0) && !locked ? uiInput(app, fs.predictedDisplayTime, views[0], rays, bars) : 0;
        if(wristSide>=0) {
            const auto &pointer=app.hp[1-wristSide];
            g_wristCapture=(nr>0 && (pointer.hover==WRIST_MENU_ID || pointer.down==WRIST_MENU_ID))?1-wristSide:-1;
        }
        bool tp = showUi && !windowArc::engaged && !locked && teleportInput(app, fs.predictedDisplayTime, views[0]);
        turnPlace(app, center, showUi && !windowArc::engaged && !locked);
        const bool seats = seatInput(app, rays, nr, showUi && !windowArc::engaged && !locked);
        // Seguir calculando la entrada aunque no haya nada que componer.
        g_pwrOverlay=0;
        bool paint=tp || seats || !bars.empty() || g_vigAmt>.01f || g_watchProg.load()>.05f ||
                   (g_portal.state==1 && !g_portal.trail.empty()) || g_camMode;
        for(int i=0;i<nr && !paint;i++) {
            const Ray &r=rays[i];
            if(r.hand>=0 && r.hand!=app.activeHand) continue;
            paint=r.mouse || r.gaze || !(r.quiet || (g_laserNoTouch && !r.hit && !r.hidden));
        }
        if(paint && nLayers<limit) {
        bool overlayReady=true;
        for (int e = 0; e < 2; e++) {
            int px[4];
            overlayBounds(app,e,views[e],rays,nr,bars,tp || seats || g_vigAmt>.01f || g_watchProg.load()>.05f ||
                (g_portal.state==1 && !g_portal.trail.empty()) || g_camMode,px);
            if(!renderOverlay(app,e,views[e],rays,nr,bars,tp,px)) overlayReady=false;
            g_pwrOverlay=100*(px[2]*px[3]/64)/std::max(1,app.overlay[e].w*app.overlay[e].h/64);
            ov[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            ov[e].pose = views[e].pose;
            {   // (la parte del campo de visión que corresponde a ese rectángulo)
                const XrFovf &f = views[e].fov; const float W = app.overlay[e].w, H = app.overlay[e].h;
                const float l = tanf(f.angleLeft), r = tanf(f.angleRight), d = tanf(f.angleDown), u = tanf(f.angleUp);
                ov[e].fov.angleLeft = atanf(l + (r - l) * px[0] / W); ov[e].fov.angleRight = atanf(l + (r - l) * (px[0] + px[2]) / W);
                ov[e].fov.angleDown = atanf(d + (u - d) * px[1] / H); ov[e].fov.angleUp = atanf(d + (u - d) * (px[1] + px[3]) / H);
            }
            ov[e].subImage.swapchain = app.overlay[e].handle;
            ov[e].subImage.imageRect = {{px[0], px[1]}, {px[2], px[3]}};
        }
        over.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        over.space = app.space;
        over.viewCount = 2;
        over.views = ov;
        if(overlayReady) layers[nLayers++] = (XrCompositionLayerBaseHeader *)&over;
        }
    }
    g_pwrLayers=int(nLayers);
    bool lobby = !g_gameActive;

    XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO};
    fe.displayTime = fs.predictedDisplayTime;
    // (Pico: con el cuarto real a la vista lo mezcla el visor; si no, opaco)
    fe.environmentBlendMode = app.hasAlphaBlend && ptFrame ? XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND : XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    // Never submit a second xrEndFrame for the same predicted display time.
    fe.layerCount = nLayers;
    fe.layers = layers;
    // Una sola capa con una pose inválida hace que el visor rechace el cuadro entero: todo negro (error -39, 27/12). Se saca
    // esa sola, se anota cuál era, y la ventana se vuelve a acomodar.
    {
        auto good=[](const XrPosef &pose) {
            auto &q=const_cast<XrPosef &>(pose).orientation; const auto &t=pose.position;
            const float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
            if(!(n>.5f && n<2.f) || !(fabsf(t.x)+fabsf(t.y)+fabsf(t.z)<1e4f)) return false;
            const float k=1.f/sqrtf(n); q.x*=k; q.y*=k; q.z*=k; q.w*=k;
            return true;
        };
        uint32_t kept=0;
        for(uint32_t i=0;i<nLayers;i++) {
            const XrPosef *bad=nullptr;
            if(layers[i]->type==XR_TYPE_COMPOSITION_LAYER_QUAD) { const auto &p=((const XrCompositionLayerQuad *)layers[i])->pose; if(!good(p)) bad=&p; }
            else if(layers[i]->type==XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR) { const auto &p=((const XrCompositionLayerCylinderKHR *)layers[i])->pose; if(!good(p)) bad=&p; }
            else if(layers[i]->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION) for(int e=0;e<2;e++) { const auto &p=((const XrCompositionLayerProjection *)layers[i])->views[e].pose; if(!good(p)) bad=&p; }
            if(!bad) { layers[kept++]=layers[i]; continue; }
            static double told=-1e9;
            if(nowMs()-told>5000) {
                told=nowMs();
                sendLog("XR: capa %u de %u (tipo %d) con una pose inválida: %.3f %.3f %.3f · %.3f %.3f %.3f %.3f",i,nLayers,int(layers[i]->type),bad->position.x,bad->position.y,bad->position.z,
                    bad->orientation.x,bad->orientation.y,bad->orientation.z,bad->orientation.w);
            }
        }
        if(kept!=nLayers) {
            fe.layerCount=nLayers=kept;
            std::lock_guard<std::mutex> lock(g_uiLock);
            for(UiPanel *p:g_ui) if(!p->hud && p->placed && !good(p->pose)) { sendLog("XR: ventana %x sin un lugar válido: se acomoda de nuevo",p->id); p->pose.orientation={0,0,0,1}; p->pose.position={0,0,0}; p->placed=false; }
        }
    }
    const XrResult frameResult = xrEndFrame(app.session, &fe);
    if(frameResult==XR_ERROR_POSE_INVALID) {   // (si pasa igual, con qué)
        static double told=-1e9;
        if(nowMs()-told>5000) {
            told=nowMs();
            for(uint32_t i=0;i<nLayers;i++) for(int e=0;e<2;e++) {
                const auto t=layers[i]->type; const bool eyes=t==XR_TYPE_COMPOSITION_LAYER_PROJECTION; if(e && !eyes) break;
                const XrPosef *p=eyes?&((const XrCompositionLayerProjection *)layers[i])->views[e].pose:t==XR_TYPE_COMPOSITION_LAYER_QUAD?&((const XrCompositionLayerQuad *)layers[i])->pose:t==XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR?&((const XrCompositionLayerCylinderKHR *)layers[i])->pose:nullptr;
                if(p) sendLog("XR -39: capa %u (tipo %d) %.3f %.3f %.3f · %.4f %.4f %.4f %.4f",i,int(t),p->position.x,p->position.y,p->position.z,p->orientation.x,p->orientation.y,p->orientation.z,p->orientation.w);
            }
        }
    }
    if(frameResult==XR_SUCCESS && valid && fe.layerCount>0){
        if(runtimeStartedMs>0){
            LOGI("VRmin · inicio nativo → primer envío XR: %.0f ms",nowMs()-runtimeStartedMs);
            runtimeStartedMs=0;
        }
        if(showVideo && gameRequestedMs.load(std::memory_order_relaxed)){
            const auto start=gameRequestedMs.exchange(0,std::memory_order_relaxed);
            if(start>0) LOGI("VRmin · Jugar → primer envío XR del juego: %.0f ms",nowMs()-start);
        }
    }
    // Si el visor vuelve a aceptar los cuadros, se sale del modo reducido (antes quedaba sin bordes, widgets ni curvas
    // hasta reiniciar la app). Pocas veces por sesión: si el error sigue, no se insiste.
    {
        static double okSince=0; static int retries=0;
        if(XR_FAILED(frameResult) || !app.compositionRecovery) okSince=nowMs();
        else if(retries<4 && nowMs()-okSince>3000) {
            retries++; app.compositionRecovery=0;
            sendLog("XR: la imagen volvió a estar bien, se sale del modo reducido");
        }
        if(XR_FAILED(frameResult) && nbl && app.hasBlend) {
            app.hasBlend=false;
            sendLog("XR: el visor no acepta recortar las esquinas (%d)",int(frameResult));
        }
    }
    if (XR_FAILED(frameResult)) {
        if(!g_inGameNow && app.compositionRecovery<3 &&
           (frameResult==XR_ERROR_LAYER_INVALID || frameResult==XR_ERROR_LAYER_LIMIT_EXCEEDED ||
            frameResult==XR_ERROR_POSE_INVALID || frameResult==XR_ERROR_SWAPCHAIN_RECT_INVALID ||
            frameResult==XR_ERROR_VALIDATION_FAILURE || frameResult==XR_ERROR_RUNTIME_FAILURE)) {
            ++app.compositionRecovery;
            sendLog("XR recuperación %u · error %d · capas %u · paneles %d · curvas %d · Inicio %.2f",
                app.compositionRecovery,int(frameResult),fe.layerCount,nq,ncyl,g_homeK);
        }
        static double lastFailure = -5000;
        if (nowMs()-lastFailure > 2000) {
            sendLog("xrEndFrame error %d, capas %d, Inicio %.2f", int(frameResult), int(fe.layerCount), g_homeK);
            lastFailure = nowMs();
        }
    }
    if(!g_inGameNow && valid) {
        static int lastHome=-1, lastDiagnostics=-1;
        int home=g_homeK>.98f?1:g_homeK<.01f?0:-1;
        const int diagnostics=int(submittedPerf)+2*int(submittedHud)+4*int(submittedGroup);
        if(home>=0 && (home!=lastHome || diagnostics!=lastDiagnostics)) {
            lastDiagnostics=diagnostics;
            lastHome=home;
            char trace[384];
            snprintf(trace,sizeof trace,"XR vista Inicio %d · resultado %d · capas %u · paneles %d · curvas %d · fondo %d · recuperación %u · Rendimiento %d HUD %d widgets %d",
                home,int(frameResult),fe.layerCount,nq,ncyl,backgroundPct,recovery,
                int(submittedPerf),int(submittedHud),int(submittedGroup));
            sendLog("%s",trace);
            if (JNIEnv *jni=jenv(); jni && g_act && g_jTrace) {
                jstring line=jni->NewStringUTF(trace);
                if(line) {
                    jni->CallVoidMethod(g_act,g_jTrace,line);
                    jni->DeleteLocalRef(line);
                }
                if(jni->ExceptionCheck()) jni->ExceptionClear();
            }
        }
    }
    app.rendered++;
    g_rendered++;
    static int camFrames=0,metaFrames=0;
    if(useCam && (g_rh.h[0].camDraw || g_rh.h[1].camDraw)) ++camFrames;
    else if(!useCam && app.ptRunning && (g_rh.h[0].handShown || g_rh.h[1].handShown)) ++metaFrames;

    double t = nowMs();
    if (t - app.lastStats > 5000) {
        double secs = app.lastStats > 0 ? (t - app.lastStats) / 1000.0 : 5.0;
        static uint32_t lastIn = 0, lastDec = 0, lastAud = 0;
        uint32_t in = g_framesIn, dec = g_framesDecoded, aud = g_audioChunks;
        static uint32_t lastDeskIn = 0, lastDeskDec = 0;
        uint32_t dIn = g_deskIn, dDec = g_deskDecoded;
        static uint32_t lastUnder = 0;
        const uint32_t under = g_aUnder;
        sendLog("App nativa: visor %.0f fps · video recibido %.0f/s · decodificado %.0f/s · sonido %s (cortes %u, colchón %.0f ms) · descartados %u · sala %s (lista %s, escritorio %.0f/%.0f por s)",
                app.rendered / secs, (in - lastIn) / secs, (dec - lastDec) / secs, aud != lastAud ? "OK" : "-", under - lastUnder, g_aTarget * 1000, (unsigned)g_framesDropped.load(),
                lobby ? "visible" : "oculta", app.listReady ? "OK" : "-", (dIn - lastDeskIn) / secs, (dDec - lastDeskDec) / secs);
        if(g_gameActive || in!=lastIn) {
            sendLog("Juego VR: entrada %.1f/s · salida %.1f/s · espera IDR %u · errores de códec %u",
                (in-lastIn)/secs,(dec-lastDec)/secs,g_waitKeyFrames.exchange(0),g_decodeErrors.exchange(0));
        }
        lastIn = in; lastDec = dec; lastAud = aud; lastDeskIn = dIn; lastDeskDec = dDec; lastUnder = under;
        {
            std::string ifn; { std::lock_guard<std::mutex> lk(g_usbLock); ifn = g_usbIf; }
            sendLog("Conexión de la sala VR: %s · red del cable USB: %s", g_connUsb ? "cable USB-C" : "Wi-Fi",
                    g_usbNet.load() ? (ifn.empty() ? "sí (sin nombre)" : ifn.c_str()) : "no (sin cable o sin permiso)");
        }
        sendLog("Manos visibles por cuadro · VRmin %d · Meta %d · total %d",camFrames,metaFrames,int(app.rendered));
        camFrames=metaFrames=0;
        sendLog("Manos reales: %s · ahora: modo %s · cámara: permiso %d, imágenes %d/%d, dibujadas %d · passthrough %s · mano izq. %s%s · mano der. %s%s · controles %s/%s · manos y controles a la vez %d · capa de Meta %d veces · error %d",
                g_rhStatus, useCam ? "VRmin" : (app.ptRunning && g_rh.ok ? "Meta" : "sin imagen"), g_camAllowed.load(), g_cf[0].frames, g_cf[1].frames, g_camDrawn,
                app.ptRunning ? "andando" : "pausado",
                g_rh.h[0].active ? "seguida" : "no", (g_rh.h[0].handShown || g_rh.h[0].camDraw) ? "/visible" : "",
                g_rh.h[1].active ? "seguida" : "no", (g_rh.h[1].handShown || g_rh.h[1].camDraw) ? "/visible" : "",
                (g_rh.h[0].ctlShown || g_rh.h[0].cmShown || g_rh.h[0].ctlCamDraw) ? "visible" : "-", (g_rh.h[1].ctlShown || g_rh.h[1].cmShown || g_rh.h[1].ctlCamDraw) ? "visible" : "-",
                g_rh.simul, g_rhSent, g_rhErr);
        sendLog("Cámaras: %s · modelos de control %s/%s", g_camStatus, g_rh.h[0].cmLoaded ? "sí" : "no", g_rh.h[1].cmLoaded ? "sí" : "no");
        sendLog("Menú desde la mano: %s · abierto %d veces · mejor ángulo del borde %.2f (hace falta 0,35) · mejor centrado %.2f (hace falta 0,82)",
                g_watchOn ? "activado" : "apagado", g_palmOpens, g_palmBestFacing, g_palmBestCentered);
        g_palmBestFacing = -2; g_palmBestCentered = -2;
        g_rhSent = 0; g_camDrawn = 0; g_cf[0].frames = 0; g_cf[1].frames = 0;
        app.rendered = 0;
        app.lastStats = t;
    }
}

static void pollXrEvents(App &app) {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(app.instance, &ev) == XR_SUCCESS) {
        if (roomPins::event(app,ev) || kbTrackEvent(app, ev)) { ev = {XR_TYPE_EVENT_DATA_BUFFER}; continue; }
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto *sc = (XrEventDataSessionStateChanged *)&ev;
            app.state = sc->state;
            if(app.state!=XR_SESSION_STATE_VISIBLE && app.state!=XR_SESSION_STATE_FOCUSED && app.deskSurface)
                stopDirect(app);
            if (g_vigia) sendLog("Modo Centinela: estado de la sesión del visor %d (5 = con foco; 4 = visible sin controles, p. ej. un aviso del sistema)", (int)sc->state);
            if (sc->state == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                XRCHK(xrBeginSession(app.session, &bi));
                app.sessionRunning = true;
                g_rh.simul = 0; // handCalTick applies the requested mode per session.
                app.appliedFps=0; app.appliedPerf=-1;
                app.perfRetry=app.refreshRetry=0;
            } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                camSetActive(false, false);
                xrEndSession(app.session);
                app.sessionRunning = false;
            } else if (sc->state == XR_SESSION_STATE_EXITING || sc->state == XR_SESSION_STATE_LOSS_PENDING) {
                // VRmin OS: cerraste la app (desde el inicio de Meta): primero se avisa a la Mac, que vuelve a la normalidad
                // (saca el monitor virtual y la pantalla ultrawide) sin esperar a que se corte la conexión
                if (sc->state == XR_SESSION_STATE_EXITING) sendPacket("{\"type\":\"bye\"}");
                app.exitRequested = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_VISIBILITY_MASK_CHANGED_KHR) {
            for (auto &m : g_unseen) m.asked = false;
        } else if (ev.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED) {
            auto *ic = (XrEventDataInteractionProfileChanged *)&ev;
            for (int h = 0; h < 2; h++) {
                XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
                if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(ic->session, app.hand[h], &ps)) && ps.interactionProfile != XR_NULL_PATH) {
                    char buf[256]; uint32_t n = 0;
                    if (XR_SUCCEEDED(xrPathToString(app.instance, ps.interactionProfile, sizeof(buf), &n, buf)))
                        LOGI("Perfil de interacción %s: %s", h == 0 ? "izq" : "der", buf);
                }
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            // recentrado (botón de Meta): medir de nuevo la altura; en el Modo Centinela (visor apoyado) la altura no se
            // mide (es la elegida) y se recentra el juego hacia donde estás mirando
            g_rc.on = false;   // (el recentrado de Meta reemplaza el del menú del juego)
            if (g_vigia) { g_vg.needFrame = true; vigiaSay("recentrado"); }
            else {
                // (el visor avisa antes de que el cambio pase: se trae todo al frente recién cuando ya pasó; si no, se medía
                //  hacia dónde mirás en el espacio viejo y todo quedaba en un lugar equivocado)
                const auto *rc = reinterpret_cast<const XrEventDataReferenceSpaceChangePending *>(&ev);
                g_heightDirty = true;
                kbRearm=true;
                g_recenterAt = rc->changeTime > 0 ? (int64_t)rc->changeTime : 1;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            app.exitRequested = true;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

static void onAppCmd(android_app *a, int32_t cmd) {
    App &app = *(App *)a->userData;
    if (cmd == APP_CMD_RESUME) app.resumed = true;
    if (cmd == APP_CMD_PAUSE) app.resumed = false;
    if (cmd == APP_CMD_DESTROY) app.exitRequested = true;
}

/// Vuelve a la ventana normal del Quest (lista de juegos y escritorio).
static void openWindow2D(android_app *a, JNIEnv *env) {
    jobject act = a->activity->clazz;
    jclass ic = env->FindClass("android/content/Intent");
    jobject intent = env->NewObject(ic, env->GetMethodID(ic, "<init>", "()V"));
    env->CallObjectMethod(intent, env->GetMethodID(ic, "setClassName", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;"),
                          env->NewStringUTF("org.questvrbridge.client"), env->NewStringUTF("org.questvrbridge.client.MainActivity"));
    env->CallObjectMethod(intent, env->GetMethodID(ic, "addFlags", "(I)Landroid/content/Intent;"), (jint)0x10000000);  // NEW_TASK
    jclass ac = env->GetObjectClass(act);
    env->CallVoidMethod(act, env->GetMethodID(ac, "startActivity", "(Landroid/content/Intent;)V"), intent);
    if (env->ExceptionCheck()) { env->ExceptionClear(); LOGE("No pude abrir la ventana 2D"); }
}

/// Sin este "candado", el Wi-Fi del Quest descarta los avisos (broadcast) de la Mac para ahorrar batería.
static jobject g_multicastLock = nullptr;
static void acquireMulticastLock(android_app *a, JNIEnv *env) {
    jobject act = a->activity->clazz;
    jclass ctxCls = env->FindClass("android/content/Context");
    jmethodID getSys = ctxCls ? env->GetMethodID(ctxCls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
    jobject wifi = getSys ? env->CallObjectMethod(act, getSys, env->NewStringUTF("wifi")) : nullptr;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!wifi) { LOGE("Sin WifiManager"); return; }
    jclass wmCls = env->GetObjectClass(wifi);
    jmethodID create = env->GetMethodID(wmCls, "createMulticastLock", "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;");
    jobject lock = create ? env->CallObjectMethod(wifi, create, env->NewStringUTF("questvrbridge")) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); lock = nullptr; }
    if (!lock) { LOGE("No se pudo crear el MulticastLock"); return; }
    jclass lCls = env->GetObjectClass(lock);
    jmethodID acq = env->GetMethodID(lCls, "acquire", "()V");
    if (acq) env->CallVoidMethod(lock, acq);
    if (env->ExceptionCheck()) { env->ExceptionClear(); LOGE("No se pudo activar el MulticastLock"); return; }
    g_multicastLock = env->NewGlobalRef(lock);
    LOGI("MulticastLock activo: se reciben los avisos de la Mac");
}

void android_main(android_app *a) {
    runtimeStartedMs=nowMs();
    gameRequestedMs.store(0,std::memory_order_relaxed);
    App app;
    app.android = a;
    a->userData = &app;
    a->onAppCmd = onAppCmd;

    JNIEnv *env = nullptr;
    a->activity->vm->AttachCurrentThread(&env, nullptr);
    acquireMulticastLock(a, env);
    // Métodos de VrActivity (Java) que se llaman desde acá
    g_vm = a->activity->vm;
    g_act = env->NewGlobalRef(a->activity->clazz);
    jclass ac = env->GetObjectClass(g_act);
    g_jPacket = env->GetMethodID(ac, "onUiPacket", "([B)V");
    g_jConn = env->GetMethodID(ac, "onNativeConnection", "(ZLjava/lang/String;)V");
    g_jPointer = env->GetMethodID(ac, "onPointer", "(IIFFF)V");
    g_jMacs = env->GetMethodID(ac, "onMacs", "(Ljava/lang/String;)V");
    g_jTrace = env->GetMethodID(ac, "onXrTrace", "(Ljava/lang/String;)V");
    g_jWatch = env->GetMethodID(ac, "onWatch", "()V");
    g_jGuion = env->GetMethodID(ac, "onGuion", "(I)V");
    g_jMacBtn = env->GetMethodID(ac, "onMacButton", "(Z)V");
    g_jClick = env->GetMethodID(ac, "onClickSound", "(FF)V");
    g_jLookUp = env->GetMethodID(ac, "onLookUp", "(Z)V");
    g_jLookDown = env->GetMethodID(ac, "onLookDown", "(Z)V");   // VRmin OS: miraste hacia abajo (la píldora que mueve todo)
    g_jClose = env->GetMethodID(ac, "onCloseDot", "(I)V");
    g_jFx = env->GetMethodID(ac, "onFxDot", "(I)V");
    g_jPortalDone = env->GetMethodID(ac, "onPortalDone", "()V");
    g_jEnvBlend = env->GetMethodID(ac, "onEnvBlend", "(F)V");
    g_jPanelCrop = env->GetMethodID(ac, "onPanelCrop", "(III)V");
    g_jAuth = env->GetMethodID(ac, "authFor", "(Ljava/lang/String;)Ljava/lang/String;");
    g_jTrust = env->GetMethodID(ac, "trustMac", "(Ljava/lang/String;Ljava/lang/String;)Z");
    g_jKnows = env->GetMethodID(ac, "knowsIdentity", "(Ljava/lang/String;)Z");
    g_jGameState = env->GetMethodID(ac, "onGameState", "(Z)V");
    g_jGameWrist = env->GetMethodID(ac, "onGameWrist", "(Z)V");
    g_jGameMenu = env->GetMethodID(ac, "onGameMenu", "(Z)V");
    g_jInputLock = env->GetMethodID(ac, "onInputLock", "(Z)V");
    g_jAskMic = env->GetMethodID(ac, "askMic", "()V");
    if (env->ExceptionCheck()) { env->ExceptionClear(); g_jPacket = g_jConn = g_jPointer = nullptr; LOGE("Sin VrActivity: la sala no tendrá menú"); }

    initEGL(app);
    initGL(app);
    if (!initXR(app)) { LOGE("No se pudo iniciar OpenXR"); ANativeActivity_finish(a->activity); return; }

    initRoom(app);
    initHands(app);
    init3D(app);
    initReveal(app);
    std::thread net(networkLoop);
    std::thread dec(decoderOutputLoop);

    bool gameSeen = false, back2D = false;
    double lobbySince = 0;
    while (!a->destroyRequested && !app.exitRequested) {
        int events = 0;
        android_poll_source *src = nullptr;
        int timeout = app.sessionRunning ? 0 : 100;
        while (ALooper_pollOnce(timeout, nullptr, &events, (void **)&src) >= 0) {
            if (src) src->process(a, src);
            if (a->destroyRequested) break;
            timeout = 0;
        }
        pollXrEvents(app);
        awayUpdate(app);
        if (app.sessionRunning) renderFrame(app);

        // Cuando se cierra el juego (la Mac vuelve a mostrar la sala por unos segundos), volver a la ventana
        if (g_exitVR) {
            // Primero el ambiente se "vacía" de a poco (2 segundos) y después se vuelve a la ventana
            if (app.exitStart == 0) { app.exitStart = nowMs(); sendLog("Saliendo del modo VR: vuelvo a la ventana del Quest"); }
            if (nowMs() - app.exitStart > 2050 || !app.sessionRunning) { back2D = true; break; }
        }
        int ps = g_panelState;
        if (ps == 2) gameSeen = true;
        if (ps == 1 && gameSeen && g_sock >= 0) {
            if (lobbySince == 0) lobbySince = nowMs();
            else if (nowMs() - lobbySince > 6000) { back2D = true; sendLog("El juego se cerró: vuelvo a la ventana del Quest"); break; }
        } else lobbySince = 0;
    }

    g_running = false;
    int fd = g_sock.exchange(-1);
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    net.detach();
    dec.join();
    decoderDestroy();
    arcRequested=false;
    roomPins::stop();
    stopDirect(app);
    if (app.session) xrDestroySession(app.session);
    if (app.instance) xrDestroyInstance(app.instance);
    if (back2D) openWindow2D(a, env);
    ANativeActivity_finish(a->activity);
    // La parte VR vive en su propio proceso: terminarlo para que la próxima vez arranque de cero
    usleep(300 * 1000);
    _exit(0);
}
