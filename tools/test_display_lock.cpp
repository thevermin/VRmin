#include <initializer_list>
#include "../mac/display_lock.h"
#include <cassert>
int main() {
    for(int hz : {72,80,90,120,144}) {
        VrDisplayClock c{};
        int64_t p=1000000000LL/hz, t=1000000000, next=t+p/2;
        for(int i=0;i<100;i++,t+=p){
            vr_clock_pose(&c,t,hz);
            int64_t d=vr_clock_deadline(&c,t,next,p);
            assert(d>=t && d-next<=250000 && d-next>=-250000);
            next=d+p;
        }
        assert(next-t==600000);
        assert(vr_clock_deadline(&c,t+5*p,t+6*p,p)==t+6*p);
        assert(vr_clock_deadline(&c,t,t+p,p+10000)==t+p);
        assert(vr_clock_deadline(&c,t,t+p,2*p)==t+p+250000);
        vr_clock_pose(&c,t,0);
        assert(vr_clock_deadline(&c,t,t+p,p)==t+p);
    }
}
