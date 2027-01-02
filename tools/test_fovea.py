#!/usr/bin/env python3
# La imagen del juego va al codificador sin pasos intermedios (fdirect). Acá se corre ese mismo código en el procesador,
# junto al de la imagen completa con copias reducidas (fcopy + ffov), y se comparan los dos con una referencia hecha con
# muchas lecturas por punto: el nuevo tiene que quedar igual o más cerca, y el negro de los bordes en el mismo lugar.
import os, re, subprocess, sys, tempfile
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
if not os.path.exists('/usr/include/glm/glm.hpp'):
    print('(sin glm no se puede correr: apt install libglm-dev)'); sys.exit(0)
s = open('mac/renderer/main.swift').read()
msl = s[s.index('struct FO { float4 pos'):]
msl = msl[:msl.index('\n        """')]
msl = re.sub(r'\[\[[^\]]*\]\]', '', msl)
msl = re.sub(r'(?<![\w.])(\d+\.\d+)(?!\w)', r'\1f', msl)   # (en Metal los decimales son float)
msl = re.sub(r'\.(xy|zw|rgb)\b', r'.\1()', msl)
msl = re.sub(r'(texture2d<float(?:, access::read)?>) (\w+)', r'const \1 &\2', msl)   # (sin copiar las imágenes)
def fn(name):   # un fragment shader entero
    i = msl.index('fragment float4 %s(' % name)
    return msl[i:msl.index('\n        }\n', i) + 11] if '\n        }\n' in msl[i:] else msl[i:]
lut = msl[msl.index('static float lutAt'):]; lut = lut[:lut.index('\n        }\n') + 11]
code = r'''
#define GLM_FORCE_SWIZZLE
#include <glm/glm.hpp>
#include <vector>
#include <cstdio>
#include <cmath>
#include <algorithm>
using namespace std;
typedef glm::vec2 float2; typedef glm::vec3 float3; typedef glm::vec4 float4; typedef glm::uvec2 uint2; typedef unsigned uint;
#define fragment static
#define constant const
#define thread
#define constexpr const
namespace filter { const int linear = 0; } namespace mip_filter { const int linear = 0; } namespace address { const int clamp_to_edge = 0; }
struct sampler { template<class... A> sampler(A...) {} };
struct level { float l; level(float v) : l(v) {} };
namespace access { const int read = 1, sample = 0; }
static float clamp(float v, float a, float b) { return min(max(v, a), b); }
static float2 saturate(float2 v) { return glm::clamp(v, 0.f, 1.f); }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
template<class T, int A = 0> struct texture2d {
    struct M { int w, h; vector<float4> d; };
    vector<M> m;
    uint get_width() const { return m[0].w; } uint get_height() const { return m[0].h; }
    float4 read(uint2 p) const { return m[0].d[p.y * m[0].w + p.x]; }
    float4 one(int k, float2 uv) const {
        const M &a = m[k]; float x = uv.x * a.w - .5f, y = uv.y * a.h - .5f; int ix = floor(x), iy = floor(y); float fx = x - ix, fy = y - iy;
        auto at = [&](int i, int j) { return a.d[min(max(j, 0), a.h - 1) * a.w + min(max(i, 0), a.w - 1)]; };
        return (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
    }
    float4 sample(const sampler &, float2 uv, level l = level(0)) const {
        float k = min(max(l.l, 0.f), (float)m.size() - 1); int a = k, b = min(a + 1, (int)m.size() - 1);
        return one(a, uv) * (1 - (k - a)) + one(b, uv) * (k - a);
    }
    void mips() { while (m.back().w > 1 && m.back().h > 1) { M &a = m.back(), b; b.w = a.w / 2; b.h = a.h / 2; b.d.resize(b.w * b.h);
        for (int y = 0; y < b.h; y++) for (int x = 0; x < b.w; x++) b.d[y * b.w + x] = (a.d[2*y*a.w+2*x] + a.d[2*y*a.w+2*x+1] + a.d[(2*y+1)*a.w+2*x] + a.d[(2*y+1)*a.w+2*x+1]) * .25f;
        m.push_back(b); } }
};
struct FO { float4 pos; };
''' + lut + fn('ffov') + fn('fdirect') + r'''
static float4 scene(int e, float2 u) {   // líneas finas, letras y degradé: lo que más se nota si se filtra mal
    float a = .5f + .5f * sinf(u.x * 900 + e), b = .5f + .5f * sinf((u.x + u.y * .7f) * 1500), c = fmodf(floorf(u.x * 90) + floorf(u.y * 90), 2);
    return float4(a * .5f + c * .5f, b, u.y, 1);
}
int main() {
    const int EYE = 1832, W = 2304, H = 1152;
    // (las mismas cuentas que Fovea, nivel 3)
    texture2d<float, access::read> lut; lut.m.push_back({1024, 3, vector<float4>(1024 * 3)});
    double cs[3] = {.6213, .3787, .4034};
    for (int row = 0; row < 3; row++) {
        vector<double> E(2049); double acc = 0;
        for (int i = 0; i < 2048; i++) { double d = fabs((i + .5) / 2048 - cs[row]), x = max(0., min(1., (d - .16) / .22)); acc += (1 - .64 * x * x * (3 - 2 * x)) / 2048; E[i + 1] = acc; }
        for (int i = 0, j = 0; i < 1024; i++) { double e = i / 1023. * acc; while (j < 2047 && E[j + 1] < e) j++; lut.m[0].d[row * 1024 + i] = float4((j + (e - E[j]) / (E[j + 1] - E[j])) / 2048); }
    }
    float4 p(W / 2, H, EYE, EYE); int malo = 0;
    for (int caso = 0; caso < 2; caso++) {
        const int T = caso ? EYE : 1649, tx[2] = {caso ? 0 : 110, caso ? 0 : 73}, ty = caso ? 0 : 91;
        float4 r[2]; texture2d<float> eye[2], full;
        full.m.push_back({EYE * 2, EYE, vector<float4>(EYE * 2 * EYE, float4(0, 0, 0, 1))});
        for (int e = 0; e < 2; e++) {
            r[e] = float4((float)tx[e] / EYE, (float)ty / EYE, (float)T / EYE, (float)T / EYE);
            eye[e].m.push_back({T, T, vector<float4>(T * T)});
            for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) full.m[0].d[(y + ty) * EYE * 2 + e * EYE + x + tx[e]] = eye[e].m[0].d[y * T + x] = scene(e, float2((x + .5f) / T, (y + .5f) / T));
        }
        vector<float4> base = full.m[0].d; full.mips();
        double errV = 0, errN = 0; long n = 0; int negro = 0;
        for (int y = 3; y < H; y += 7) for (int x = 2; x < W; x += 5) {
            FO in{float4(x + .5f, y + .5f, 0, 1)};
            float4 v = ffov(in, full, lut, p), w = fdirect(in, eye[0], eye[1], lut, p, r);
            uint e = x >= W / 2; float dx, dy, sx = lutAt(lut, (x + .5f - e * W / 2) / (W / 2), e, dx), sy = lutAt(lut, (y + .5f) / H, 2, dy);
            float4 ref(0); const int K = 12;   // (el promedio de lo que tapa el punto)
            for (int i = 0; i < K; i++) for (int j = 0; j < K; j++) {
                float u = clamp(sx + dx / (W / 2) * ((i + .5f) / K - .5f), 0, .99999f), t = clamp(sy + dy / H * ((j + .5f) / K - .5f), 0, .99999f);
                ref += base[(int)(t * EYE) * EYE * 2 + e * EYE + (int)(u * EYE)]; }
            ref /= (float)(K * K);
            float2 q = (float2(sx, sy) - float2(r[e].x, r[e].y)) / float2(r[e].z, r[e].w);
            bool fuera = q.x < -.01 || q.y < -.01 || q.x > 1.01 || q.y > 1.01, dentro = q.x > .01 && q.y > .01 && q.x < .99 && q.y < .99;
            if (fuera && glm::length(float3(w.x, w.y, w.z)) > 0) negro++;
            if (!dentro) continue;
            float4 a = v - ref, b = w - ref; errV += a.x * a.x + a.y * a.y + a.z * a.z; errN += b.x * b.x + b.y * b.y + b.z * b.z; n++;
        }
        errV = sqrt(errV / n / 3); errN = sqrt(errN / n / 3);
        printf("caso %d: error del de antes %.4f, del directo %.4f; puntos de afuera sin negro %d\n", caso, errV, errN, negro);
        malo += errN > errV || negro;
    }
    return malo;
}
'''
with tempfile.TemporaryDirectory() as t:
    open(t + '/p.cpp', 'w').write(code)
    subprocess.run(['c++', '-O2', '-std=c++17', '-w', t + '/p.cpp', '-o', t + '/p'], check=True)
    sys.exit(subprocess.run([t + '/p']).returncode)
