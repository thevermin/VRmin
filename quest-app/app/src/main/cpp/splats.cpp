// VRmin OS: salas de Gaussian splats (escenas 3D de verdad, escaneadas con fotos: como los entornos de visionOS y los
// lugares de Meta Hyperscape). Lee .spz y .ply (con la biblioteca de Niantic) y .splat. Cada splat es una mancha
// gaussiana con su color y su transparencia: se dibujan de atrás hacia adelante (el orden lo arma otro hilo según
// dónde está tu cabeza) y se mezclan.
#include <GLES3/gl3.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "load-spz.h"

#define SLOG(...) __android_log_print(ANDROID_LOG_INFO, "VRminSplats", __VA_ARGS__)

namespace {
const int TEX_W = 2048;   // (2 texeles por splat: 1024 splats por fila)

std::mutex g_mx;
std::thread g_loader, g_sorter;
std::atomic<int> g_loadingEnv{-1};
// lo que deja el cargador para el hilo de dibujo
std::vector<uint32_t> g_packed;   // 8 uint32 por splat: posición (3 float), color rgba8, covarianza (3 × 2 half)
int g_n = 0, g_newEnv = -1;
float g_ground = -1.6f;
bool g_newReady = false;
std::string g_err;

// en el hilo de dibujo
GLuint g_tex = 0, g_idxBuf = 0, g_vao = 0, g_prog = 0;
int g_glN = 0, g_glEnv = -1, g_upRow = 0, g_rows = 0;
std::vector<uint32_t> g_up;    // (se sube de a partes)
GLint uModel = -1, uView = -1, uProj = -1, uFocal = -1, uVp = -1, uLin = -1, uTex = -1;

// a menos resolución (los splats son suaves: casi no se nota, y es un tercio del trabajo)
const float SCALE = 0.6f;
GLuint g_fbo = 0, g_fboTex = 0;
int g_fboW = 0, g_fboH = 0;
bool g_fboSrgb = false;

// orden (de atrás hacia adelante)
std::vector<float> g_pos;          // posiciones, para ordenar
std::mutex g_sortMx;
std::condition_variable g_sortCv;
float g_sortHead[3] = {0, 0, 0};
bool g_sortWant = false, g_sortQuit = false, g_sortHas = false;
std::vector<uint32_t> g_sorted;    // resultado listo para subir
float g_lastHead[3] = {1e9f, 0, 0};

uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
uint16_t half(float f) {
    uint32_t x = f2u(f);
    uint32_t sign = (x >> 16) & 0x8000;
    int e = (int)((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffff;
    if (e <= 0) { if (e < -10) return (uint16_t)sign; m |= 0x800000; return (uint16_t)(sign | (m >> (1 - e + 13))); }
    if (e >= 31) return (uint16_t)(sign | 0x7bff);
    return (uint16_t)(sign | (e << 10) | (m >> 13));
}

/// De posición, escala (ya sin log), rotación (x y z w), color y alfa, a lo que lee el procesador gráfico
void pack(uint32_t *o, const float p[3], const float s[3], const float q0[4], float r, float g, float b, float a) {
    float qx = q0[0], qy = q0[1], qz = q0[2], qw = q0[3];
    float l = sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
    if (l < 1e-8f) { qx = qy = qz = 0; qw = 1; } else { qx /= l; qy /= l; qz /= l; qw /= l; }
    const float R[9] = {1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qw * qz), 2 * (qx * qz + qw * qy),
                        2 * (qx * qy + qw * qz), 1 - 2 * (qx * qx + qz * qz), 2 * (qy * qz - qw * qx),
                        2 * (qx * qz - qw * qy), 2 * (qy * qz + qw * qx), 1 - 2 * (qx * qx + qy * qy)};
    float M[9];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) M[i * 3 + j] = R[i * 3 + j] * std::min(s[j], 25.f);
    float C[6];   // M Mᵀ: 00 01 02 11 12 22
    const int ij[6][2] = {{0, 0}, {0, 1}, {0, 2}, {1, 1}, {1, 2}, {2, 2}};
    for (int k = 0; k < 6; k++) {
        int i = ij[k][0], j = ij[k][1];
        C[k] = (M[i * 3] * M[j * 3] + M[i * 3 + 1] * M[j * 3 + 1] + M[i * 3 + 2] * M[j * 3 + 2]) * 100.f;   // (×100: entra en medio flotante)
    }
    auto u8 = [](float v) { return (uint32_t)std::min(255.f, std::max(0.f, v * 255.f + 0.5f)); };
    o[0] = f2u(p[0]); o[1] = f2u(p[1]); o[2] = f2u(p[2]);
    o[3] = u8(r) | u8(g) << 8 | u8(b) << 16 | u8(a) << 24;
    o[4] = half(C[0]) | (uint32_t)half(C[1]) << 16;
    o[5] = half(C[2]) | (uint32_t)half(C[3]) << 16;
    o[6] = half(C[4]) | (uint32_t)half(C[5]) << 16;
    o[7] = 0;
}

/// Como recomienda Meta para el Quest: no más de unos cientos de miles de splats. Si la escena tiene más, quedan los que
/// más se ven (opacos, grandes y cerca de donde empezás).
const int MAX_SPLATS = 400000;
void prune(std::vector<uint32_t> &pk, std::vector<float> &pos, int &n, const std::vector<float> &imp) {
    if (n <= MAX_SPLATS) return;
    std::vector<uint32_t> id(n);
    for (int i = 0; i < n; i++) id[i] = (uint32_t)i;
    std::nth_element(id.begin(), id.begin() + MAX_SPLATS, id.end(), [&](uint32_t a, uint32_t b) { return imp[a] > imp[b]; });
    id.resize(MAX_SPLATS);
    std::sort(id.begin(), id.end());
    for (int k = 0; k < MAX_SPLATS; k++) {
        memmove(&pk[(size_t)k * 8], &pk[(size_t)id[k] * 8], 32);
        memmove(&pos[(size_t)k * 3], &pos[(size_t)id[k] * 3], 12);
    }
    SLOG("Sala de splats: de %d a %d splats", n, MAX_SPLATS);
    n = MAX_SPLATS;
    pk.resize((size_t)n * 8); pos.resize((size_t)n * 3);
}
float importance(const float p[3], const float s[3], float a) {
    float mx = std::max(s[0], std::max(s[1], s[2])), mn = std::min(s[0], std::min(s[1], s[2]));
    float mid = s[0] + s[1] + s[2] - mx - mn;
    float d = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    if (mx > 1.5f && d < 20.f) return 0;   // (manchas gigantes cerca: niebla que tapa la vista y cuesta muchísimo)
    // (el tamaño cuenta hasta unos 20 cm: los gigantes son los que más cuestan dibujar y casi no suman detalle)
    return a * sqrtf(std::min(mx * mid, 0.04f)) / sqrtf(std::max(1.f, d / 6.f));
}

bool endsWith(const std::string &s, const char *e) {
    size_t n = strlen(e);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) if (tolower(s[s.size() - n + i]) != e[i]) return false;
    return true;
}

/// .splat (el del visor de antimatter15): 32 bytes por splat, ejes como el PLY (y abajo, z adelante)
bool loadDotSplat(const std::string &path, std::vector<uint32_t> &out, std::vector<float> &pos, int &n) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    size_t sz = (size_t)f.tellg();
    n = (int)(sz / 32);
    if (n <= 0) return false;
    f.seekg(0);
    std::vector<uint8_t> b(sz);
    f.read((char *)b.data(), sz);
    out.resize((size_t)n * 8); pos.resize((size_t)n * 3);
    std::vector<float> imp(n);
    for (int i = 0; i < n; i++) {
        const uint8_t *r = &b[(size_t)i * 32];
        float p[3], s[3];
        memcpy(p, r, 12); memcpy(s, r + 12, 12);
        p[1] = -p[1]; p[2] = -p[2];   // (a y arriba, z atrás)
        float q[4] = {(r[29] - 128) / 128.f, -(r[30] - 128) / 128.f, -(r[31] - 128) / 128.f, (r[28] - 128) / 128.f};
        pack(&out[(size_t)i * 8], p, s, q, r[24] / 255.f, r[25] / 255.f, r[26] / 255.f, r[27] / 255.f);
        memcpy(&pos[(size_t)i * 3], p, 12);
        imp[i] = importance(p, s, r[27] / 255.f);
    }
    prune(out, pos, n, imp);
    return true;
}

bool loadCloud(const std::string &path, std::vector<uint32_t> &out, std::vector<float> &pos, int &n) {
    spz::UnpackOptions o;
    o.to = spz::CoordinateSystem::RUB;   // (los ejes de OpenXR: x derecha, y arriba, z atrás)
    spz::GaussianCloud g = endsWith(path, ".ply") ? spz::loadSplatFromPly(path, o) : spz::loadSpz(path, o);
    n = g.numPoints;
    if (n <= 0 || g.positions.size() < (size_t)n * 3 || g.alphas.size() < (size_t)n) return false;
    out.resize((size_t)n * 8); pos.resize((size_t)n * 3);
    std::vector<float> imp(n);
    for (int i = 0; i < n; i++) {
        const float *p = &g.positions[(size_t)i * 3], *ls = &g.scales[(size_t)i * 3], *c = &g.colors[(size_t)i * 3];
        float s[3] = {expf(ls[0]), expf(ls[1]), expf(ls[2])};
        float a = 1.f / (1.f + expf(-g.alphas[i]));
        pack(&out[(size_t)i * 8], p, s, &g.rotations[(size_t)i * 4],
             0.5f + 0.282095f * c[0], 0.5f + 0.282095f * c[1], 0.5f + 0.282095f * c[2], a);
        memcpy(&pos[(size_t)i * 3], p, 12);
        imp[i] = importance(p, s, a);
    }
    g = spz::GaussianCloud();   // (libera la memoria antes de recortar)
    prune(out, pos, n, imp);
    return true;
}

/// El piso debajo de donde empezás (el origen de la escena): lo más común entre los splats opacos de abajo, cerca
float findGround(const std::vector<float> &pos, const std::vector<uint32_t> &pk, int n) {
    const int B = 200;   // de -4 m a 0, de a 2 cm
    std::vector<int> h(B, 0);
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        const float *p = &pos[(size_t)i * 3];
        if (p[0] * p[0] + p[2] * p[2] > 2.5f * 2.5f || p[1] >= -0.4f || p[1] < -4.f) continue;
        if ((pk[(size_t)i * 8 + 3] >> 24) < 100) continue;
        h[std::min(B - 1, (int)((p[1] + 4.f) / 4.f * B))]++; cnt++;
    }
    if (cnt < 200) return -1.6f;
    int best = 0;
    for (int k = 1; k < B; k++) if (h[k] > h[best]) best = k;
    return -4.f + (best + 0.5f) * 4.f / B;
}

void sortLoop() {
    std::vector<uint32_t> keys, idx, tmp;
    std::vector<uint32_t> count(65536);
    for (;;) {
        float head[3];
        {
            std::unique_lock<std::mutex> lk(g_sortMx);
            g_sortCv.wait(lk, [] { return g_sortWant || g_sortQuit; });
            if (g_sortQuit) return;
            g_sortWant = false;
            memcpy(head, g_sortHead, sizeof head);
        }
        const size_t n = g_pos.size() / 3;
        keys.resize(n); idx.resize(n);
        // más lejos primero: la clave crece al acercarse (en escala log: cerca hay más detalle)
        for (size_t i = 0; i < n; i++) {
            const float *p = &g_pos[i * 3];
            float dx = p[0] - head[0], dy = p[1] - head[1], dz = p[2] - head[2];
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            float t = logf(d + 0.05f) * (1.f / 7.f) + 0.45f;   // (≈ 5 cm … 1 km)
            keys[i] = 65535u - (uint32_t)std::min(65535.f, std::max(0.f, t * 65535.f));
        }
        std::fill(count.begin(), count.end(), 0);
        for (size_t i = 0; i < n; i++) count[keys[i]]++;
        uint32_t sum = 0;
        for (auto &c : count) { uint32_t v = c; c = sum; sum += v; }
        for (size_t i = 0; i < n; i++) idx[count[keys[i]]++] = (uint32_t)i;
        std::lock_guard<std::mutex> lk(g_sortMx);
        g_sorted.swap(idx);
        g_sortHas = true;
    }
}

void stopSorter() {
    if (g_sorter.joinable()) {
        { std::lock_guard<std::mutex> lk(g_sortMx); g_sortQuit = true; }
        g_sortCv.notify_all();
        g_sorter.join();
        g_sortQuit = false;
    }
}

const char *VS = R"(#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
uniform usampler2D tex;
uniform mat4 model, view, proj;
uniform vec2 focal, vp;
layout(location = 0) in uint idx;
out vec4 col;
out vec2 q;
void main() {
    int x = int(idx & 1023u) * 2, y = int(idx >> 10);
    uvec4 a = texelFetch(tex, ivec2(x, y), 0);
    vec4 cam = view * (model * vec4(uintBitsToFloat(a.xyz), 1.0));
    vec4 clip = proj * cam;
    if (cam.z > -0.2) { gl_Position = vec4(0.0, 0.0, 2.0, 1.0); return; }   // (pegado a tu cara: taparía todo)
    uint c = a.w;
    col = vec4(float(c & 255u), float((c >> 8) & 255u), float((c >> 16) & 255u), float(c >> 24)) / 255.0;
    if (col.a < 2.0 / 255.0) { gl_Position = vec4(0.0, 0.0, 2.0, 1.0); return; }
    uvec4 b = texelFetch(tex, ivec2(x + 1, y), 0);
    vec2 c0 = unpackHalf2x16(b.x), c1 = unpackHalf2x16(b.y), c2 = unpackHalf2x16(b.z);
    mat3 S = mat3(c0.x, c0.y, c1.x, c0.y, c1.y, c2.x, c1.x, c2.x, c2.y) * 0.01;
    mat3 W = mat3(view) * mat3(model);
    float z = cam.z, z2 = z * z;
    // de 3D a la pantalla (en píxeles), alrededor del centro del splat
    mat3 J = transpose(mat3(vec3(-focal.x / z, 0.0, focal.x * cam.x / z2),
                            vec3(0.0, -focal.y / z, focal.y * cam.y / z2),
                            vec3(0.0)));
    mat3 T = J * W;
    mat3 C = T * S * transpose(T);
    float A = C[0][0] + 0.3, B = C[0][1], D = C[1][1] + 0.3;   // (+0,3: nunca más chico que un píxel)
    float mid = 0.5 * (A + D), rad = length(vec2(0.5 * (A - D), B));
    float l1 = mid + rad, l2 = max(mid - rad, 0.1);
    vec2 d1 = normalize(abs(B) < 1e-6 ? (A >= D ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) : vec2(B, l1 - A));
    // (como mucho, un sexto de la imagen: un splat gigante cerca tuyo tapaba la pantalla entera, miles de veces)
    float cap = 0.16 * max(vp.x, vp.y);
    vec2 ax1 = d1 * min(sqrt(l1), cap), ax2 = vec2(d1.y, -d1.x) * min(sqrt(l2), cap);
    // (el parche llega justo hasta donde el splat todavía se ve: 1/255 de su opacidad)
    float k = sqrt(2.0 * log(max(col.a * 255.0, 1.0001)));
    vec2 ctr = clip.xy / clip.w, ext = (abs(ax1) + abs(ax2)) * k * 2.0 / vp;
    if (any(greaterThan(abs(ctr) - ext, vec2(1.0)))) { gl_Position = vec4(0.0, 0.0, 2.0, 1.0); return; }   // (afuera entero)
    vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;
    q = corner * k;                                      // (en sigmas)
    vec2 offPx = q.x * ax1 + q.y * ax2;
    gl_Position = vec4(ctr + offPx * 2.0 / vp, 0.0, 1.0);
})";

const char *FS = R"(#version 300 es
precision highp float;
uniform float lin;   // (la imagen va a una textura sRGB: el color se pasa a lineal)
in vec4 col;
in vec2 q;
out vec4 o;
void main() {
    float r2 = dot(q, q);
    float a = col.a * exp(-0.5 * r2);
    if (a < 1.0 / 255.0) discard;
    vec3 c = lin > 0.5 ? pow(col.rgb, vec3(2.2)) : col.rgb;
    o = vec4(c * a, a);
})";

GLuint compile(GLenum t, const char *src) {
    GLuint s = glCreateShader(t);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char l[1024]; glGetShaderInfoLog(s, sizeof l, nullptr, l); SLOG("Shader: %s", l); }
    return s;
}
}  // namespace

/// Cargar una sala (en otro hilo). env: el número de sala que va a mostrarla.
void splatsLoad(const char *path, int env) {
    std::string p = path;
    if (g_loader.joinable()) g_loader.join();
    g_loadingEnv = env;
    g_loader = std::thread([p, env] {
        std::vector<uint32_t> pk; std::vector<float> pos; int n = 0;
        bool ok = endsWith(p, ".splat") ? loadDotSplat(p, pk, pos, n) : loadCloud(p, pk, pos, n);
        std::lock_guard<std::mutex> lk(g_mx);
        if (!ok) { g_err = "no se pudo leer " + p; SLOG("%s", g_err.c_str()); g_loadingEnv = -1; return; }
        g_ground = findGround(pos, pk, n);
        g_packed.swap(pk); g_n = n; g_newEnv = env; g_newReady = true;
        stopSorter();
        g_pos.swap(pos);
        g_sorter = std::thread(sortLoop);
        g_lastHead[0] = 1e9f;
        SLOG("Sala de splats: %d splats, piso a %.2f m (%s)", n, g_ground, p.c_str());
    });
}

/// La sala que ya se puede ver (o -1). Se llama en cada cuadro desde el hilo de dibujo: sube los datos de a partes.
int splatsStep() {
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_newReady) {
            g_newReady = false;
            g_up.swap(g_packed); g_packed.clear(); g_packed.shrink_to_fit();
            g_glN = g_n; g_glEnv = -1; g_upRow = 0;
            g_rows = (g_glN + 1023) / 1024;
            if (!g_tex) glGenTextures(1, &g_tex);
            glBindTexture(GL_TEXTURE_2D, g_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, TEX_W, g_rows, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glBindTexture(GL_TEXTURE_2D, 0);
            g_up.resize((size_t)g_rows * 1024 * 8, 0);
            if (!g_idxBuf) glGenBuffers(1, &g_idxBuf);
            glBindBuffer(GL_ARRAY_BUFFER, g_idxBuf);
            std::vector<uint32_t> id(g_glN);
            for (int i = 0; i < g_glN; i++) id[i] = (uint32_t)i;
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)g_glN * 4, id.data(), GL_DYNAMIC_DRAW);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
        }
    }
    if (g_upRow < g_rows) {   // (unas 96 filas por cuadro: ~3 MB; así no se traba el visor)
        int n = std::min(96, g_rows - g_upRow);
        glBindTexture(GL_TEXTURE_2D, g_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, g_upRow, TEX_W, n, GL_RGBA_INTEGER, GL_UNSIGNED_INT, &g_up[(size_t)g_upRow * 1024 * 8]);
        glBindTexture(GL_TEXTURE_2D, 0);
        g_upRow += n;
        if (g_upRow >= g_rows) { g_up.clear(); g_up.shrink_to_fit(); g_glEnv = g_newEnv; g_loadingEnv = -1; }
    }
    return g_glEnv;
}

int splatsLoading() { return g_loadingEnv.load(); }
float splatsGround() { std::lock_guard<std::mutex> lk(g_mx); return g_ground; }

/// Dibujar (un ojo). model: de la escena a la sala; headLocal: tu cabeza en coordenadas de la escena (para el orden).
void splatsDraw(const float V[16], const float P[16], const float M[16], float vw, float vh, const float headLocal[3], bool linear,
                const float bg[3]) {
    if (g_glEnv < 0 || !g_glN) return;
    GLint dst = 0, vpv[4];
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dst);
    glGetIntegerv(GL_VIEWPORT, vpv);
    const int w = std::max(16, (int)(vw * SCALE)), h = std::max(16, (int)(vh * SCALE));
    if (!g_fbo || w != g_fboW || h != g_fboH || linear != g_fboSrgb) {
        if (!g_fbo) { glGenFramebuffers(1, &g_fbo); glGenTextures(1, &g_fboTex); }
        glBindTexture(GL_TEXTURE_2D, g_fboTex);
        // (sRGB: se mezcla en lineal y se guarda con buena precisión en los oscuros)
        glTexImage2D(GL_TEXTURE_2D, 0, linear ? GL_SRGB8_ALPHA8 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fboTex, 0);
        g_fboW = w; g_fboH = h; g_fboSrgb = linear;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glViewport(0, 0, w, h);
    glClearColor(bg[0], bg[1], bg[2], 1);
    glClear(GL_COLOR_BUFFER_BIT);
    vw = (float)w; vh = (float)h;
    if (!g_prog) {
        g_prog = glCreateProgram();
        glAttachShader(g_prog, compile(GL_VERTEX_SHADER, VS));
        glAttachShader(g_prog, compile(GL_FRAGMENT_SHADER, FS));
        glLinkProgram(g_prog);
        GLint ok = 0; glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
        if (!ok) { char l[1024]; glGetProgramInfoLog(g_prog, sizeof l, nullptr, l); SLOG("Programa: %s", l); }
        uModel = glGetUniformLocation(g_prog, "model"); uView = glGetUniformLocation(g_prog, "view");
        uProj = glGetUniformLocation(g_prog, "proj"); uFocal = glGetUniformLocation(g_prog, "focal");
        uVp = glGetUniformLocation(g_prog, "vp"); uLin = glGetUniformLocation(g_prog, "lin"); uTex = glGetUniformLocation(g_prog, "tex");
        glGenVertexArrays(1, &g_vao);
    }
    // el orden: se pide de nuevo si te moviste un poco; se usa el último que esté listo
    {
        float dx = headLocal[0] - g_lastHead[0], dy = headLocal[1] - g_lastHead[1], dz = headLocal[2] - g_lastHead[2];
        std::lock_guard<std::mutex> lk(g_sortMx);
        if (dx * dx + dy * dy + dz * dz > 0.02f * 0.02f) {
            memcpy(g_sortHead, headLocal, sizeof g_sortHead);
            memcpy(g_lastHead, headLocal, sizeof g_lastHead);
            g_sortWant = true;
            g_sortCv.notify_one();
        }
        if (g_sortHas && g_sorted.size() == (size_t)g_glN) {
            glBindBuffer(GL_ARRAY_BUFFER, g_idxBuf);
            glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)g_glN * 4, g_sorted.data());
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            g_sortHas = false;
        }
    }
    glUseProgram(g_prog);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, M);
    glUniformMatrix4fv(uView, 1, GL_FALSE, V);
    glUniformMatrix4fv(uProj, 1, GL_FALSE, P);
    glUniform2f(uFocal, P[0] * vw * 0.5f, P[5] * vh * 0.5f);
    glUniform2f(uVp, vw, vh);
    glUniform1f(uLin, linear ? 1.f : 0.f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_tex);
    glUniform1i(uTex, 0);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_idxBuf);
    glEnableVertexAttribArray(0);
    glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, 4, nullptr);
    glVertexAttribDivisor(0, 1);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, g_glN);
    glDisable(GL_BLEND);
    // a la imagen de la sala, agrandado
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)dst);
    glBlitFramebuffer(0, 0, w, h, vpv[0], vpv[1], vpv[0] + vpv[2], vpv[1] + vpv[3], GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)dst);
    glViewport(vpv[0], vpv[1], vpv[2], vpv[3]);
    glVertexAttribDivisor(0, 0);
    glDisableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
}
