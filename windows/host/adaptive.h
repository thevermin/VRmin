#pragma once
#include <algorithm>
#include <cstdint>

// One second per sample. Don't mistake a keyframe burst for sustained congestion.
struct LinkBudget {
    int ceiling=0,rate=0,blocked=0,clear=0;
    bool busy=false;
    int tick(int cap,int queueMs,int skips,int stalled,bool playing,bool enabled) {
        if (!enabled || cap!=ceiling || !playing) {
            ceiling=rate=cap;
            blocked=clear=0; busy=false;
            return rate;
        }
        busy=skips>0 || stalled>=2 || queueMs>90;
        blocked=busy?blocked+1:0;
        clear=!busy && queueMs<25?clear+1:0;
        if (blocked>=2 || skips>=3) {
            rate=std::max(std::min(cap,std::max(10000000,cap/3)),rate*4/5);
            blocked=clear=0;
        } else if (clear>=6) {
            rate=std::min(cap,rate+std::max(1000000,cap/20));
            clear=0;
        }
        return rate;
    }
};

// Select the next game's render scale, never the resolution of the surrounding environment.
struct GameSamples {
    int good=0,slow=0,count=0;
    double next(double scale,int fps,int hz,int drops,double encodeMs,bool linkBusy) {
        if (hz<=0 || fps<hz*.4 || fps>hz*1.15 || linkBusy || drops>1 || encodeMs>1000./hz) {
            *this={}; return scale;
        }
        ++count;
        if (fps<hz*.88) ++slow;
        if (fps>=hz*.97 && encodeMs<550./hz) ++good;
        if(count<30) return scale;
        const double newScale=slow>=24?std::max(.5,scale-.05):good>=28?std::min(1.,scale+.025):scale;
        *this={};
        return newScale;
    }
};
