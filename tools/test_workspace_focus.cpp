#include "../quest-app/app/src/main/cpp/workspace_focus.h"
#include <cassert>

int main() {
    for (int hz : {72,90,120}) {
        WorkspaceFocus w;
        double now=0;
        uint32_t frames=1;
        auto advance=[&](int ms,int id,bool large,bool changes=false,bool rest=true) {
            double until=now+ms;
            for(;now<until;now+=1000./hz) {
                if(changes) ++frames;
                w.step(now,id,large,frames,.65f,rest);
            }
        };
        advance(250,1,true);
        assert(w.active==-1 && !w.reading);
        advance(3500,1,true);
        assert(w.active==1 && w.amount>.64f && w.reading);
        ++frames;
        advance(120,1,true);
        assert(w.reading); // Isolated idle frame.
        advance(100,1,true,true);
        assert(!w.reading);
        advance(200,2,false);
        assert(w.active==1);
        advance(300,2,false);
        assert(w.active==2);
        advance(900,-1,false);
        assert(w.active==-1 && w.amount<.001f);
        advance(5000,1,true,false,false);
        assert(!w.reading);
        advance(5000,1,true,true);
        assert(!w.reading);
        advance(4000,1,true);
        assert(w.reading);
        now+=2000;
        advance(30,1,true);
        assert(!w.reading && w.active==-1);
    }
}
