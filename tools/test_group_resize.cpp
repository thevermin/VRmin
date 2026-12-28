#include "../quest-app/app/src/main/cpp/group_resize.h"
#include <cassert>
int main() {
    for(int changed:{1,2,3,4}) {
        std::vector<ResizeNode> group={{1,1,2,2,1},{2,2.6f,2,1,1},{3,3.7f,2,1,1},{4,1,3.1f,1,1},{5,-.6f,2,1,1}};
        resizeLinks(group,changed);
        for(auto v:group) {
            if(v.id==1) assert(!v.dx && !v.dy);
            if(v.id==2) assert(v.dx==(changed<=2?.5f:0.f) && !v.dy);
            if(v.id==3) assert(v.dx==(changed==2?1.f:changed==4?0.f:.5f) && !v.dy);
            if(v.id==4) assert(v.dy==(changed==1||changed==4?.5f:0.f) && !v.dx);
            if(v.id==5) assert(v.dx==(changed==1?-.5f:0.f) && !v.dy);
        }
    }
}
