#include "../quest-app/app/src/main/cpp/solar_clock.h"
#include <cassert>
int main(){
    for(int fps:{72,90,120}) {
        SolarClock clock;
        float dt=1000.f/fps;
        clock.update(1320,dt,true);
        for(int n=0;n<fps/4;n++){
            float t=clock.update(120,dt,true);
            assert(t>=1320 || t<=120);
        }
        assert(clock.value==120);
        for(int n=0;n<30;n++) clock.update(n*43,dt,true);
        for(int n=0;n<fps/5;n++) clock.update(720,dt,true);
        assert(clock.value==720);
        assert(clock.update(0,dt,false)==0);
    }
}
