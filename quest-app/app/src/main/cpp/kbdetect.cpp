// VRmin OS: el detector de teclados y notebooks (ver kbdetect.h). La decodificación de la salida sigue el ejemplo de
// ncnn de NanoDet (RangiLyu, Apache 2.0): por cada punto de la grilla, la clase con más puntaje y las cuatro
// distancias a los bordes del recuadro (cada una, una distribución de 8 valores).
#include "kbdetect.h"
#include <net.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <algorithm>

namespace {
constexpr int S = 416;                       // (el modelo nanodet-plus-m_416)
constexpr int NC = 80, RM = 7;               // (clases de COCO; reg_max)
constexpr int LAPTOP = 63, KEYBOARD = 66;    // (en COCO, contando desde 0)
constexpr int STRIDES[4] = {8, 16, 32, 64};
ncnn::Net *g_net = nullptr;
std::atomic<bool> g_busy{false};

float iou(const KbBox &a, const KbBox &b) {
    const float w = std::max(0.f, std::min(a.x2, b.x2) - std::max(a.x1, b.x1)), h = std::max(0.f, std::min(a.y2, b.y2) - std::max(a.y1, b.y1));
    const float i = w * h, u = (a.x2 - a.x1) * (a.y2 - a.y1) + (b.x2 - b.x1) * (b.y2 - b.y1) - i;
    return u > 0 ? i / u : 0;
}

std::vector<KbBox> run(const std::vector<uint8_t> &rgba) {
    ncnn::Mat in = ncnn::Mat::from_pixels(rgba.data(), ncnn::Mat::PIXEL_RGBA2BGR, S, S);
    const float mean[3] = {103.53f, 116.28f, 123.675f}, norm[3] = {0.017429f, 0.017507f, 0.017125f};
    in.substract_mean_normalize(mean, norm);
    ncnn::Extractor ex = g_net->create_extractor();
    ex.input("data", in);
    ncnn::Mat out;
    if (ex.extract("output", out) != 0) return {};
    std::vector<KbBox> all;
    int idx = 0;
    for (int st : STRIDES) {
        const int fw = (S + st - 1) / st;
        for (int y = 0; y < fw; y++)
            for (int x = 0; x < fw; x++, idx++) {
                if (idx >= out.h) break;
                const float *row = out.row(idx);
                // (solo interesan teclado y notebook, y que sean lo más probable en ese punto)
                int best = 0;
                for (int c = 1; c < NC; c++) if (row[c] > row[best]) best = c;
                if ((best != LAPTOP && best != KEYBOARD) || row[best] < 0.35f) continue;
                float d[4];
                for (int k = 0; k < 4; k++) {
                    const float *v = row + NC + k * (RM + 1);
                    float mx = v[0];
                    for (int j = 1; j <= RM; j++) mx = std::max(mx, v[j]);
                    float sum = 0, acc = 0;
                    for (int j = 0; j <= RM; j++) { const float e = expf(v[j] - mx); sum += e; acc += e * j; }
                    d[k] = acc / sum * st;
                }
                const float cx = (float)(x * st), cy = (float)(y * st);
                all.push_back({best == LAPTOP ? 1 : 0, row[best],
                               std::max(0.f, cx - d[0]) / S, std::max(0.f, cy - d[1]) / S,
                               std::min((float)S, cx + d[2]) / S, std::min((float)S, cy + d[3]) / S});
            }
    }
    // (de los que se pisan, el de más puntaje)
    std::sort(all.begin(), all.end(), [](const KbBox &a, const KbBox &b) { return a.score > b.score; });
    std::vector<KbBox> keep;
    for (const KbBox &b : all) {
        bool dup = false;
        for (const KbBox &k : keep) if (k.kind == b.kind && iou(k, b) > 0.5f) { dup = true; break; }
        if (!dup) keep.push_back(b);
        if (keep.size() >= 6) break;
    }
    return keep;
}
}  // namespace

int kbDetectSize() { return S; }

bool kbDetectLoad(AAssetManager *am) {
    if (g_net) return true;
    auto *n = new ncnn::Net();
    n->opt.use_vulkan_compute = false;
    n->opt.use_fp16_arithmetic = true;
    n->opt.lightmode = true;
    n->opt.num_threads = 2;   // (dos núcleos: el resto queda para el visor y el video)
    if (n->load_param(am, "kbdetect/nanodet-plus-m_416.param") != 0 || n->load_model(am, "kbdetect/nanodet-plus-m_416.bin") != 0) {
        delete n;
        return false;
    }
    g_net = n;
    return true;
}

bool kbDetectStart(std::vector<uint8_t> &&rgba, std::function<void(const std::vector<KbBox> &, double)> done) {
    if (!g_net || (int)rgba.size() != S * S * 4) return false;
    bool idle = false;
    if (!g_busy.compare_exchange_strong(idle, true)) return false;
    std::thread([img = std::move(rgba), done = std::move(done)]() {
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<KbBox> r = run(img);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        done(r, ms);
        g_busy = false;
    }).detach();
    return true;
}
