#pragma once
#include <algorithm>
#include <cmath>

// Shared by both eyes. Retarget from the current position even mid-drag.
struct SolarClock {
    float value=-1, target=-1, start=0, distance=0, elapsed=0;
    float update(float minute,float ms,bool visible) {
        if(!visible || value<0) {
            value=target=minute;
            elapsed=190;
        }
        if(target!=minute) {
            start=value;
            target=minute;
            distance=std::remainder(minute-start,1440.f);
            elapsed=0;
        }
        if(elapsed>=190) return value;
        elapsed+=std::clamp(ms,0.f,100.f);
        if(elapsed>=190) return value=target;
        float left=1-elapsed/190;
        value=start+distance*(1-left*left*left);
        if(value<0) value+=1440;
        if(value>=1440) value-=1440;
        return value;
    }
};
