#include "../quest-app/app/src/main/cpp/desk_region.h"
#include <cassert>
#include <cstdio>
int main() {
    int cases=0;
    for(int w:{64,1920,2716,2898,3520,4096}) for(int h:{64,990,1242,1766,2160})
    for(int mode=0;mode<=3;mode++) for(int ix=0;ix<16;ix++) for(int iy=0;iy<16;iy++){
        float c[]={ix/64.f,iy/64.f,1.f-ix/64.f,1.f-iy/64.f};
        auto l=deskRegion(w,h,mode,false,c),r=deskRegion(w,h,mode,true,c);
        assert(l.w==r.w && l.h==r.h && l.w>0 && l.h>0 && l.x>=0 && l.y>=0);
        assert(r.x+r.w<=w && r.y+r.h<=h);
        if(!mode) assert(l.x==0 && l.y==0 && l.w==w && l.h==h);
        else if(mode==3) assert(r.y-l.y==h/2 && r.x==l.x && l.y+l.h<=h/2);
        else assert(r.x-l.x==w/2 && r.y==l.y && l.x+l.w<=w/2);
        if(mode==1) assert(l.w==w/2 && l.h==h);
        cases++;
    }
    printf("Desktop direct: %d source regions OK\n",cases);
}
