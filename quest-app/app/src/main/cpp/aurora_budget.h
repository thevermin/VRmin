#pragma once
#include <algorithm>

// One decision per complete 10 s GPU sample. Only affects the background.
struct AuroraBudget {
    int steps=0,most=7;   // (most: hasta dónde puede bajar; la Cueva, un poco más que los demás)
    float desktopScale() const {
        return 1.f-.03f*steps;
    }
    float scale(float target) const {
        return std::min(target,std::max(.40f,target*(1.f-.055f*steps)));
    }
    void sample(double place,double panels) {
        if(!(place>0 && place<1000 && panels>=0 && panels<1000)) return;
        const double budget=170.;
        if(steps>5 && place<330) { steps--; return; }
        if(place>budget+15 || (place>120 && panels+place>295))
            steps=std::min(steps+(place>300?2:1),place>420?std::max(steps,most):std::max(steps,5));   // (hasta 85 %; solo un lugar muy pesado baja a 79 %, y la Cueva a 73 %)
        else if(place<budget-35 && panels+place<230)
            steps=std::max(steps-1,0);
    }
};
