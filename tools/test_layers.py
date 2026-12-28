"""Exercise the actual OpenXR panel budgeting loop with synthetic visible panels."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

src=Path('quest-app/app/src/main/cpp/main.cpp').read_text()
loop=src[src.index('        bool hudWanted=false;'):src.index('        // Indicador de rendimiento: la última capa')]
test=r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>
#include <random>
enum Eye { XR_EYE_VISIBILITY_BOTH,XR_EYE_VISIBILITY_LEFT,XR_EYE_VISIBILITY_RIGHT };
using XrSwapchain=int;
constexpr int XR_NULL_HANDLE=0;
constexpr int ARC_ID=-4,WIDGET_BASE_ID=800;
namespace windowArc {
  bool engaged=false;
  template<class T> void prepare(T,bool,int){}
  bool find(int id){return id>0;}
}
struct UiPanel {
    bool direct=false; int directMode=0;
    int id=1, closeAt=0;
 bool hud=false, ready=true, dead=false, placed=true, stereoReady=false, swapEyes=false;
 int lastMode=2, sc=0, sc3[2]={1,2}, count=0;
};
int stereoMode(UiPanel* p) {return p->lastMode;}
bool panelShown(UiPanel*) {return true;}
bool panelInGame(UiPanel*) {return false;}
bool hiddenByLoading(UiPanel*) {return false;}
int main(){
 std::mt19937 random(5);
 for(uint32_t limit=4;limit<=24;limit++) for(int trial=0;trial<1000;trial++) {
    std::vector<UiPanel> g(random()%36+1);
    std::vector<UiPanel*> ord;
    for(auto &p:g) {
        p.stereoReady=random()%2; p.swapEyes=random()%2;
        p.lastMode=random()%3+1;
        p.dead=random()%7==0;
        ord.push_back(&p);
    }
    if(trial%2){
        g.back().direct=true;
        g.back().directMode=random()%4;
        g.back().stereoReady=false;
    }
    g.front().hud=random()%2;
    if(g.front().hud)g.front().id=-1; // HUD is excluded by windowArc::eligible
    bool showPanels=true,g_inGameNow=false,valid=true,showUi=true,recovery=false,submittedPerf=false,submittedGroup=false;
    struct { int deskSurface=7,previousDesk=0,directLayout=1; } app;
    windowArc::engaged=trial%3==0;
    uint32_t nLayers=1+random()%2,rimLimit=0;
    auto submit=[&](UiPanel* p,int image,Eye eye){
        assert(!p->dead && !p->hud);
        if(p->direct) {
            assert(image==app.deskSurface);
            if(!p->directMode || windowArc::engaged) assert(eye==XR_EYE_VISIBILITY_BOTH);
        } else if(eye!=XR_EYE_VISIBILITY_BOTH){
            int flipped=p->swapEyes && p->lastMode>=2;
            assert(image==(eye==XR_EYE_VISIBILITY_LEFT?1+flipped:2-flipped));
        } else if(windowArc::engaged && p->stereoReady) {
            assert(image==(p->swapEyes && p->lastMode>=2?2:1));
        } else assert(!image);
        p->count++;
        nLayers++;
        if(nLayers<rimLimit && random()%2) nLayers++;
    };
''' +loop +r'''
    assert(nLayers+reserve<=limit);
    for(auto &p:g) if(!windowArc::engaged && (p.stereoReady || p.directMode) && &p!=monoFallback) assert(p.count==0 || p.count==2);
    if(!g.back().dead && !g.back().hud) assert(g.back().count>0);
 }
}
'''
with TemporaryDirectory() as tmp:
    exe=Path(tmp)/'layers'
    subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe],input=test,text=True,check=True)
    subprocess.run([exe],check=True)
print('OpenXR: 21,000 budgets including arc mode, nearest visible panel, stereo pairs and eye order passed')
