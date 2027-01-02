#include "../adaptive.h"
#include <cassert>
#include <iostream>
int main(){
    LinkBudget b;
    auto tick=[&](int q,int skipped=0){return b.tick(60000000,q,skipped,0,true,true);};
    assert(tick(0)==60000000);
    assert(tick(200)==60000000 && tick(0)==60000000);
    assert(tick(140)==60000000 && tick(140)==48000000);
    for(int i=0;i<6;i++) tick(10);
    assert(b.rate==51000000);
    for(int i=0;i<100;i++) tick(180,5);
    assert(b.rate==20000000);
    assert(b.tick(60000000,1000,5,4,true,false)==60000000);
    GameSamples s;
    for(int i=0;i<60;i++) assert(s.next(.8,52,90,0,4,true)==.8);
    for(int i=0;i<29;i++) assert(s.next(.8,65,90,0,4,false)==.8);
    assert(s.next(.8,64,90,0,4,false)==.75);
    for(int i=0;i<30;i++) assert(s.next(.5,60,90,4,4,false)==.5);
    for(int i=0;i<30;i++) assert(s.next(.7,60,90,0,14,false)==.7);
    for(int i=0;i<29;i++) s.next(.75,90,90,0,3,false);
    assert(s.next(.75,90,90,0,3,false)==.775);
    std::cout<<"Adaptive tests OK\n";
}
