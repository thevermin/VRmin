#include "../quest-app/app/src/main/cpp/hand_source.h"
#include <cassert>
int main() {
    HandSource left,right;
    assert(left.controller(true,true,false,true,.10f,0));
    assert(left.controller(true,true,false,true,.10f,140));
    assert(!left.controller(true,true,false,true,.10f,160));
    assert(right.controller(true,true,false,true,.01f,160));
    assert(!left.controller(true,true,false,false,0,310));
    assert(!left.controller(true,true,false,true,.03f,350));
    assert(left.controller(true,true,true,true,.1f,370));
    assert(left.controller(true,true,false,true,.1f,390));
    assert(!left.controller(true,true,false,true,.1f,560));
    assert(left.controller(true,true,false,true,.008f,570));
    assert(!left.controller(false,true,false,false,0,600));
    assert(left.controller(true,false,false,true,.1f,800));
    assert(left.controller(true,false,false,true,.1f,1000));
}
