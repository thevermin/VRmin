#pragma once
// La mano como si sostuviera un celular: la palma hacia tu cara, los dedos doblados a medias alrededor de un borde y el
// pulgar del otro lado. Reconoce la postura, no el celular. El pulgar cuenta solo para empezar: después lo usás.
#include <math.h>
struct PhoneGrip {
    // Lo que se mide en un cuadro (articulaciones en el orden de XR_EXT_hand_tracking, en metros)
    struct Measure {
        float bend = 0, least = 0, most = 0;      // cuánto se doblan mayor, anular y meñique (grados, sumando las tres articulaciones)
        float gap = 0;                            // de la punta del pulgar a la del índice
        float facing = 0, centered = 0, dist = 0; // la palma hacia tus ojos, qué tan al medio la mirás y a qué distancia
        bool ok = false;
        float at[3], right[3], up[3], out[3];     // el rectángulo: centro y ejes (ancho, alto y hacia tus ojos)
    };
    static float dot(const float *a, const float *b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
    static bool unit(float *v) {
        const float l = sqrtf(dot(v, v));
        if (l < 1e-4f) return false;
        for (int k = 0; k < 3; k++) v[k] /= l;
        return true;
    }
    static Measure measure(const float j[26][3], const float palmOut[3], const float eye[3], const float look[3]) {
        Measure m;
        m.least = 999;
        for (int f = 11; f <= 21; f += 5) {       // mayor, anular y meñique: 4 tramos, 3 dobleces
            float before[3], sum = 0;
            for (int s = 0; s < 4; s++) {
                float d[3]; for (int k = 0; k < 3; k++) d[k] = j[f+s+1][k] - j[f+s][k];
                if (!unit(d)) return m;
                if (s) sum += acosf(fmaxf(-1.f, fminf(1.f, dot(before, d)))) * 57.29578f;
                for (int k = 0; k < 3; k++) before[k] = d[k];
            }
            m.bend += sum / 3; m.least = fminf(m.least, sum); m.most = fmaxf(m.most, sum);
        }
        float tips[3], eyeWay[3], knuckles[3], hooks[3];
        for (int k = 0; k < 3; k++) {
            tips[k] = j[5][k] - j[10][k];
            eyeWay[k] = eye[k] - j[0][k];
            m.up[k] = j[7][k] - j[22][k];                                   // del meñique al índice: el largo del celular
            knuckles[k] = (j[7][k] + j[12][k] + j[17][k] + j[22][k]) / 4;
            hooks[k] = (j[14][k] + j[19][k]) / 2;                           // donde los dedos rodean el borde
            m.right[k] = hooks[k] - j[0][k];
        }
        m.gap = sqrtf(dot(tips, tips)); m.dist = sqrtf(dot(eyeWay, eyeWay));
        if (!unit(eyeWay) || !unit(m.up)) return m;
        m.facing = dot(palmOut, eyeWay); m.centered = -dot(look, eyeWay);
        const float along = dot(m.right, m.up);
        for (int k = 0; k < 3; k++) m.right[k] -= m.up[k] * along;
        if (!unit(m.right)) return m;
        for (int k = 0; k < 3; k++) {   // (en la mano el celular no va derecho: arriba se inclina hacia la punta de los dedos, unos 22°)
            const float a = m.up[k], b = m.right[k]; m.up[k] = a * .927f + b * .375f; m.right[k] = b * .927f - a * .375f;
        }
        const float *r = m.right, *u = m.up;
        m.out[0] = r[1]*u[2] - r[2]*u[1]; m.out[1] = r[2]*u[0] - r[0]*u[2]; m.out[2] = r[0]*u[1] - r[1]*u[0];
        if (dot(m.out, palmOut) < 0) for (int k = 0; k < 3; k++) { m.out[k] = -m.out[k]; m.right[k] = -m.right[k]; }
        // (sobresale por encima del índice y termina cerca del meñique; 2 cm delante de los huesos: el dedo y el celular)
        float mid[3], rise = .035f;
        for (int k = 0; k < 3; k++) { mid[k] = j[0][k] + (hooks[k] - j[0][k]) * .55f; rise += (knuckles[k] - mid[k]) * m.up[k]; }
        for (int k = 0; k < 3; k++) m.at[k] = mid[k] + m.up[k] * rise + m.out[k] * .02f;
        m.ok = true;
        return m;
    }
    static bool starts(const Measure &m) {
        return m.ok && m.bend > 48 && m.least > 30 && m.most < 200 && m.gap > .045f &&
               m.facing > .5f && m.centered > .75f && m.dist > .15f && m.dist < .7f;
    }
    // Se queda: los dedos siguen doblados y la palma no se dio vuelta. Juntar de verdad pulgar e índice (el gesto del
    // Inicio) la suelta: con un celular en el medio no llegan a tocarse
    static bool stays(const Measure &m) { return m.ok && m.bend > 32 && m.bend < 225 && m.facing > .1f && m.gap > .018f; }

    bool on = false;
    double since = -1, bad = -1;
    // m nulo: el visor no ve la mano (el celular la tapa): se la espera un rato en el último lugar
    bool step(double ms, const Measure *m) {
        if (!on) {
            if (!m || !starts(*m)) since = -1;
            else if (since < 0) since = ms;
            else if (ms - since >= 350) { on = true; bad = -1; }
        } else if (m && stays(*m)) bad = -1;
        else {
            if (bad < 0) bad = ms;
            const double wait = !m ? 1500 : m->gap <= .018f ? 120 : 450;
            if (ms - bad >= wait) { on = false; since = -1; }
        }
        return on;
    }
};
