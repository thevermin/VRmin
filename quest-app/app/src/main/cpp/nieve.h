#pragma once
#include <algorithm>
// Nieva un poco en Aurora: de 15 a 17 y de 22 a 24, con la hora del paisaje. Empieza y termina de a poco (20 minutos).
// Devuelve cuánto: 0 nada, 1 lo más fuerte (que es poco).
static float snowAt(float minute) {
    const auto spell=[&](float from,float to) {
        const float k=std::clamp(std::min(minute-from,to-minute)/20.f,0.f,1.f);
        return k*k*(3.f-2.f*k);
    };
    return std::max(spell(900,1020),spell(1320,1440));
}
