#pragma once
#include <cmath>
#include <vector>

// Snapshot once per gesture. Follow the closest touching edges from the
// desktop outwards. Each edge contributes half the change of either size.
struct ResizeNode {
    int id;
    float x,y,w,h;
    float dx=0,dy=0;
};
inline void resizeLinks(std::vector<ResizeNode>& nodes,int changed) {
    for (size_t n=1;n<nodes.size();++n) {
        float best=1e30f;
        size_t src=0,dst=n;
        bool horizontal=false;
        for (size_t i=0;i<n;++i) for(size_t j=n;j<nodes.size();++j) {
            auto &a=nodes[i], &b=nodes[j];
            float x=fabsf(a.x-b.x), y=fabsf(a.y-b.y);
            float gapX=x-(a.w+b.w)*.5f, gapY=y-(a.h+b.h)*.5f;
            bool side=gapX>gapY;
            float cost=fabsf(side?gapX:gapY)+.1f*(side?y:x);
            if(cost<best) { best=cost; src=i; dst=j; horizontal=side; }
        }
        std::swap(nodes[n],nodes[dst]);
        auto &a=nodes[src], &b=nodes[n];
        b.dx=a.dx; b.dy=a.dy;
        if(a.id==changed || b.id==changed) {
            if(horizontal) b.dx+=copysignf(.5f,b.x-a.x);
            else b.dy+=copysignf(.5f,b.y-a.y);
        }
    }
}
