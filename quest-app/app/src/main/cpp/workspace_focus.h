#pragma once
#include <algorithm>
#include <cstdint>

// Render thread only. All timestamps are monotonic milliseconds.
// A brief glance never changes the active window. An isolated keepalive
// (~5 seconds on the Mac) is not sustained motion.
struct WorkspaceFocus {
    int candidate=-1, active=-1;
    double since=0, seen=0, sampled=-1, motion=0, lastFrame=-10000;
    uint32_t frames=0;
    float amount=0;
    bool reading=false;

    void step(double now,int hit,bool largeDesktop,uint32_t decoded,float strength,bool rest) {
        const double elapsed=now-sampled;
        const bool reset=sampled<0 || elapsed<0 || elapsed>250;
        const float dt=reset ? 0.f : float(std::min(elapsed,80.))*0.001f;
        sampled=now;
        if(reset) {
            active=candidate=-1;
            amount=0;
            motion=now;
            lastFrame=now;
        }
        if(hit!=candidate) { candidate=hit; since=now; }
        if(hit!=-1 && now-since>=330) active=hit;
        if(hit!=-1 && hit==active) seen=now;
        if(now-seen>450) active=-1;
        const float target=active!=-1 ? strength : 0.f;
        amount+=std::clamp(target-amount,-dt*4.f,dt*2.5f);

        if(decoded!=frames) {
            if(decoded-frames>1 || now-lastFrame<1800) motion=now;
            frames=decoded;
            lastFrame=now;
        }
        if(!largeDesktop || !rest || hit==-1) motion=now;
        reading=rest && largeDesktop && hit!=-1 && now-since>=3500 && now-motion>=3500;
    }
};
