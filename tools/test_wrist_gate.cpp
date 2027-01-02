#include "../quest-app/app/src/main/cpp/wrist_gate.h"
#include <cassert>
int main() {
    assert(WristGate::matches(false,.4f,.95f,.9f,.3f));
    assert(!WristGate::matches(false,.4f,.95f,.45f,.3f));
    assert(WristGate::matches(true,.4f,.95f,.45f,.3f));
    for(int h=0;h<2;++h) {
        WristGate g;
        assert(g.step(1,1-h,true)==-1);
        assert(g.step(200,h,true)==-1);
        assert(g.step(419,h,true)==-1);
        assert(g.step(420,h,true)==h);
        assert(g.step(550,-1,true)==h);
        assert(g.step(681,-1,true)==-1);
        assert(g.step(700,h,true)==-1);
        assert(g.step(930,h,true)==h);
        assert(g.step(950,h,false)==-1);
        assert(g.step(970,h,true)==-1);
        assert(g.step(1600,h,true)==-1);
    }
}
