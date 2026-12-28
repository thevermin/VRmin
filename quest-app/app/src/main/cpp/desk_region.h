#pragma once
#include <cmath>
#include <algorithm>

struct DeskRegion { int x,y,w,h; };
// Video coordinates start at the top. Compose rectangles on the actual coded
// size, never the UI render target. The first eye is also the overview tile.
inline DeskRegion deskRegion(int width,int height,int mode,bool right,const float *crop) {
    const int w=mode==1 || mode==2 ? width/2 : width;
    const int h=mode==3 ? height/2 : height;
    int x=right?width-w:0,y=right?height-h:0;
    if(mode<2) return {x,y,w,h};
    auto edge=[](float v,int n){return std::clamp(int(std::lround(v*n)),0,n);};
    int l=edge(crop[0],w),r=edge(crop[2],w),t=edge(crop[1],h),b=edge(crop[3],h);
    if(r<=l || b<=t) return {x,y,w,h};
    return {x+l,y+t,r-l,b-t};
}
