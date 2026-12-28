"""Run the actual attach policy and snap search in the target panel's local frame."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
src=Path("quest-app/app/src/main/cpp/main.cpp").read_text()
policy=src[src.index("static bool gluable("):src.index("static bool glueShown(")]
snap=src[src.index("static UiPanel *snapFind("):src.index("static void snapFxAt(")]
test=r"""
#include <cassert>
#include <cmath>
#include <vector>
#include <algorithm>
struct V {float x=0,y=0,z=0;};
struct XrQuaternionf {float yaw=0;};
struct XrPosef {XrQuaternionf orientation; V position;};
struct UiPanel {
 struct { bool active=false; } theater;
 bool placed=true,ready=true,pinned=false,dead=false,tv=false,curved=false;
 int id=1,glue=0;
 float wm=.68f,hm=.46f,gx=0,gy=0,radius=0,curveAmt=0;
 XrPosef pose;
};
constexpr int WIDGET_BASE_ID=800;
constexpr float SNAP_NEAR=.12f;
bool fixed=false;
bool fixedScreenEnv(){return fixed;}
bool windowLike(const UiPanel*){return true;}
bool panelShown(const UiPanel*){return true;}
float chromeK(const UiPanel*){return 1.f;}
std::vector<UiPanel*> g_ui;
float dot3(const float*a,const float*b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
void axesOf(UiPanel*,float*x,float*y,float*z){
 for(int i=0;i<3;i++){x[i]=i==0;y[i]=i==1;z[i]=i==2;}
}
void rotate(XrQuaternionf q,const float*,float*v){v[0]=sinf(q.yaw);v[1]=0;v[2]=cosf(q.yaw);}
""" +policy+snap+r"""
int main(){
 for(float w:{1.5f,2.33f,3.55f}) for(bool reverse:{true,false}) for(int sign:{-1,1}) {
  UiPanel tv,p;
  tv.tv=true;tv.wm=w;tv.hm=1;tv.curved=w>2;
  tv.radius=tv.curved?std::max(1.5f,w/2.1f):0;
  tv.curveAmt=tv.curved?1:0;
  auto q=reverse?&p:&tv,g=reverse?&tv:&p;
  g_ui={q,g};
  assert(gluable(q)&&gluable(g));
  float x=sign*((w+p.wm)*.5f+.02f),r=tv.radius,a=r?x/r:0;
  float pos[]={r?r*sinf(a):x,0,r*(1-cosf(a))},d,off[2];
  int side;XrPosef out;
  assert(snapFind(g,pos,{-a},side,d,out,off)==q && side==(sign<0) && fabsf(off[0]-x)<.001f && d<.001f);
  pos[0]=pos[2]=0;pos[1]=sign*((tv.hm+p.hm)*.5f+.05f);
  assert(snapFind(g,pos,{},side,d,out,off)==q && side==(sign<0?2:3));
  pos[2]=3;
  assert(!snapFind(g,pos,{},side,d,out,off));
  fixed=true;assert(!gluable(&tv));fixed=false;
  tv.pinned=true;assert(!gluable(&tv));
  p.curved=true;assert(!gluable(&p));
 }
}
"""
with TemporaryDirectory() as tmp:
    exe=Path(tmp)/"snap"
    subprocess.run(["c++","-std=c++17","-x","c++","-","-o",exe],input=test,text=True,check=True)
    subprocess.run([exe],check=True)
print("Passed Normal, Wide, Ultrawide, both drag directions, four edges and exclusions")
