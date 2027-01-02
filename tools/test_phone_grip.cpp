// La postura de sostener un celular (phone_grip.h), con una mano armada a partir de ángulos.
#undef NDEBUG
#include "../quest-app/app/src/main/cpp/phone_grip.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using M = PhoneGrip::Measure;
// Palma en el origen mirando hacia +Z (los ojos), dedos hacia side*X, índice arriba (+Y). side 1: mano izquierda.
static M hand(float side, float bend, float thumbUp, bool away = false) {
    float j[26][3] = {};
    const float len[4] = {.065f, .042f, .026f, .022f};
    for (int f = 0; f < 4; f++) {
        float x = -.045f, z = 0, a = 0;
        for (int s = 0; s < 5; s++) {
            float *p = j[6 + f * 5 + s];
            p[0] = side * x; p[1] = .03f - .02f * f; p[2] = z;
            if (s == 4) break;
            if (s) a += bend / 3 / 57.29578f;
            x += len[s] * cosf(a); z += len[s] * sinf(a);
        }
    }
    for (int k = 0; k < 3; k++) j[5][k] = j[10][k];
    j[5][1] += thumbUp;
    const float out[3] = {0, 0, away ? -1.f : 1.f}, eye[3] = {0, .15f, .38f};
    float look[3] = {0, -.15f, -.38f}; PhoneGrip::unit(look);
    return PhoneGrip::measure(j, out, eye, look);
}
static bool run(PhoneGrip &g, double &t, double ms, const M *m) {
    for (double e = t + ms; t < e; t += 11) g.step(t, m);
    return g.on;
}
int main() {
    for (float side : {1.f, -1.f}) {
        const M grip = hand(side, 80, .08f), flat = hand(side, 12, .08f), fist = hand(side, 250, .06f),
                thumb = hand(side, 75, .025f), pinch = hand(side, 80, .01f), turned = hand(side, 80, .08f, true), relaxed = hand(side, 40, .08f);
        assert(fabsf(grip.bend - 80) < 2 && grip.facing > .8f);
        double t = 1000;
        for (const M *m : {&flat, &fist, &turned, &pinch, &relaxed}) { PhoneGrip g; assert(!run(g, t, 3000, m)); }
        PhoneGrip g;
        assert(!run(g, t, 200, &grip));          // una mano que pasa no lo prende
        assert(!run(g, t, 50, &flat));
        assert(run(g, t, 500, &grip));
        assert(run(g, t, 5000, &thumb));         // el pulgar usa la pantalla
        assert(run(g, t, 5000, &relaxed));       // los dedos se aflojan un poco
        assert(run(g, t, 1000, nullptr));        // el celular tapa la mano un momento
        assert(run(g, t, 300, &grip));
        assert(run(g, t, 200, &flat));           // un cuadro malo no lo apaga
        assert(!run(g, t, 400, &flat));          // la mano plana, sí
        assert(run(g, t, 500, &grip) && !run(g, t, 600, &turned));
        assert(run(g, t, 500, &grip) && !run(g, t, 600, &fist));
        assert(run(g, t, 500, &grip) && !run(g, t, 200, &pinch));
        assert(run(g, t, 500, &grip) && !run(g, t, 1700, nullptr));
        // El rectángulo: delante de la palma, bien por encima del índice y hasta el meñique; ejes a la derecha
        assert(grip.out[2] > .6f && fabsf(grip.up[1]) > .9f && grip.up[0]*side > .2f && grip.at[2] > .01f);
        assert(grip.at[1] + .095f > .03f + .08f && grip.at[1] - .095f < -.03f && grip.at[1] - .095f > -.10f);
        const float *r = grip.right, *u = grip.up, *o = grip.out;
        assert(fabsf(r[1]*u[2] - r[2]*u[1] - o[0]) < 1e-4f && fabsf(r[0]*u[1] - r[1]*u[0] - o[2]) < 1e-4f);
        printf("centro %.3f %.3f %.3f\n", grip.at[0], grip.at[1], grip.at[2]);
    }
}
