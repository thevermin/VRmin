#ifndef VRMIN_DISPLAY_LOCK_H
#define VRMIN_DISPLAY_LOCK_H
#include <stdint.h>
/* Phase lock to arrivals of Quest's xrWaitFrame poses. Only local timestamps
 * participate. Ignore stale, batched and mismatched refresh samples. */
typedef struct {
    int64_t last, anchor, period;
    unsigned good;
} VrDisplayClock;
static inline void vr_clock_pose(VrDisplayClock *c, int64_t now, int hz) {
    if (hz < 60 || hz > 144) { c->period=0; c->good=0; return; }
    const int64_t p=1000000000LL/hz, gap=now-c->last;
    c->last=now;
    if (c->period!=p || gap>4*p || gap<=0) {
        c->anchor=now; c->period=p; c->good=0; return;
    }
    if (gap<p*2/3 || gap>p*4/3) { if(c->good) --c->good; return; }
    int64_t predicted=c->anchor+((now-c->anchor+p/2)/p)*p;
    c->anchor=predicted+(now-predicted)/8;
    if(c->good<12) ++c->good;
}
static inline int64_t vr_clock_deadline(const VrDisplayClock *c, int64_t now, int64_t next, int64_t frame) {
    int64_t p=c->period;
    if(!p || c->good<6 || now<c->last || now-c->last>3*p || next<=now ||
       (frame!=p && (frame<2*p-1 || frame>2*p+1))) return next;
    /* Leave a small margin for tracking publication. Slew <= 0.25 ms/frame. */
    int64_t delta=(c->anchor+600000-next)%p;
    if(delta>p/2) delta-=p;
    if(delta< -p/2) delta+=p;
    if(delta>250000) delta=250000;
    if(delta< -250000) delta=-250000;
    return next+delta>now ? next+delta : now;
}
#endif
