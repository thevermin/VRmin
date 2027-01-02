#pragma once
#include <algorithm>

// One decision per complete 10 s GPU sample. Only affects the background.
struct AuroraBudget {
    int steps=0,hold=0,most=7;   // (most: hasta dónde puede bajar; la Cueva y el Tren, un poco más que los demás)
    float desktopScale() const {
        return 1.f-.03f*steps;
    }
    float scale(float target) const {
        return std::min(target,std::max(.40f,target*(1.f-.055f*steps)));
    }
    // late: en esos 10 s faltaron cuadros. Entonces baja un poco más, mida lo que mida (caliente, la placa anda más lenta y el
    // compositor también gasta), y por un minuto no vuelve a subir
    void sample(double place,double panels,bool late=false) {
        if(!(place>0 && place<1000 && panels>=0 && panels<1000)) return;
        if(late && place>200) { steps=std::min(steps+1,most); hold=6; return; }
        if(hold>0) hold--;
        const double budget=170.;
        if(steps>5 && place<330) { if(!hold) steps--; return; }
        if(place>budget+15 || (place>120 && panels+place>295))
            steps=std::min(steps+(place>300?2:1),place>420?std::max(steps,most):std::max(steps,5));   // (hasta 85 %; solo un lugar muy pesado baja a 79 %, y la Cueva a 73 %)
        else if(!hold && place<budget-35 && panels+place<230)
            steps=std::max(steps-1,0);
    }
};
