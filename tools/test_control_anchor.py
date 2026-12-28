"""Run the native placement code with simulated planar panels and head rays."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
root=Path(__file__).resolve().parents[1]
src=(root/'quest-app/app/src/main/cpp/main.cpp').read_text()
anchor=src[src.index('static bool controlAnchor('):src.index('static void mirrorCopy(')]
test=r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>
struct Vec {float x,y,z;};
struct Pose {Vec position; int orientation;};
struct UiPanel {
 int id; Pose pose; float wm,hm;
 bool placed=true,ready=true,dead=false,parent=false,hud=false,closeAt=false,tv=false,curved=false;
 float radius=0;
};
struct App {float headPos[3]={};float headFwd[3]={0,0,-1};};
int WIDGET_BASE_ID=500;
bool g_deskVisible=true;
std::vector<UiPanel*> g_ui;
double tick=0;
double nowMs(){return tick;}
bool windowLike(UiPanel *p){return p->id<500;}
bool hiddenByLoading(UiPanel*){return false;}
void axesOf(UiPanel*,float*x,float*y,float*n){
 for(int i=0;i<3;i++){ x[i]=i==0;y[i]=i==1;n[i]=i==2; }
}
int facingTilt(float*,float*){return 0;}
float dot3(float*a,float*b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
int hitUi(UiPanel*p,float*,float*d,float&t,float&,float&){
 auto v=p->pose.position;t=v.z/d[2];
 return fabsf(t*d[0]-v.x)<p->wm/2 && fabsf(t*d[1]-v.y)<p->hm/2;
}
'''
checks=r'''
int main(){
 App a;
 UiPanel primary{1,{{0,0,-2},0},2,1};
 UiPanel upper{2,{{0,.94f,-2},0},1,.8f};
 UiPanel button{500+0x83,{{0,0,0},0},.07f,.07f};
 g_ui={&primary};
 controlAnchor(a);
 tick=400; a.headFwd[1]=.8f;
 g_ui.push_back(&button);controlAnchor(a);
 auto angle=[&](){return asinf(button.pose.position.y);};
 assert(fabsf(angle()-atanf(.25f)-atanf(.035f)-.20944f)<.0001f);
 g_ui.push_back(&upper);controlAnchor(a);
 assert(angle()>atanf(.67f)+.08f);
 upper.dead=true;primary.hm=1.8f;controlAnchor(a);
 assert(fabsf(angle()-atanf(.45f)-atanf(.035f)-.20944f)<.0001f);
 primary.dead=true; assert(!controlAnchor(a));
 UiPanel side{3,{{1,0,-2},0},1,.7f};
 g_ui.push_back(&side);a.headFwd[0]=.5f;a.headFwd[1]=0;
 controlAnchor(a);assert(button.pose.position.x>.4f);
}
'''
with TemporaryDirectory() as tmp:
    exe=Path(tmp)/'anchor'
    subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe],input=test+anchor+checks,text=True,check=True)
    subprocess.run([exe],check=True)
