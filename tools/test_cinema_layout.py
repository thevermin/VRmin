"""Exercise the real Cinema transition against a small set of synthetic XR panels."""
from pathlib import Path
import subprocess,tempfile
cpp=Path('quest-app/app/src/main/cpp')
s=(cpp/'main.cpp').read_text()
test=r'''
#include <cmath>
#include <vector>
#include <atomic>
#include <algorithm>
#include <cassert>
struct XrVector3f {float x,y,z;};
struct XrQuaternionf {float x=0,y=0,z=0,w=1;};
struct XrPosef {XrQuaternionf orientation; XrVector3f position;};
''' +s[s.index('struct UndoPanel {'):s.index('    bool softImage=false;')]+r'''
 int id=1,glue=7; XrPosef pose{}; float wm=1,hm=.6f,mpp=.001f,curveAmt=.4f,gx=.4f,gy=.3f;
 bool follow=false, tv=false,placed=true,dead=false,closeAt=false,pinned=false;
};
std::vector<UiPanel*> g_ui;
''' +s[s.index('static UndoPanel undoSnap('):s.index('static void undoPush(')]+r'''
struct App {float headPos[3]={0,1,0}; bool anchor=true,stageSpace=true;};
int g_env=18,WIDGET_BASE_ID=800;
bool on=true,g_deskVisible=true,g_inGameNow=false;
std::atomic<bool> g_quietMotion{false};
double clockMs=1;
double nowMs(){return clockMs;}
bool cinemaActive(){return on;}
bool fixedScreenEnv(){return false;}
bool windowLike(UiPanel*){return true;}
XrQuaternionf facingTilt(float*,float*){return {};}
XrQuaternionf qnlerp(XrQuaternionf a,XrQuaternionf,float){return a;}
''' +(cpp/'cinema_layout.h').read_text().replace('#pragma once','')+r'''
int main(){
 App app;
 UiPanel screen,left,right,locked;
 screen.tv=true;screen.wm=2;
 screen.pose.position={0,1,-2};left.pose.position={-.5f,1,-2};right.pose.position={.5f,1,-2};
 locked.pinned=true;locked.glue=0;
 g_ui={&screen,&left,&right,&locked};
 auto tick=[&](int n){while(n--){clockMs+=16;updateTheater(app);}};
 auto verify=[&](){
  assert(!screen.theater.active && screen.glue==7 && screen.wm==2 && screen.pose.position.z==-2);
  assert(left.glue==7 && left.pose.position.x==-.5f && left.wm==1 && left.mpp==.001f);
  assert(right.glue==7 && right.pose.position.x==.5f && right.gx==.4f && right.gy==.3f);
 };
 tick(60);
 assert(!screen.glue && !left.glue && !right.glue && !locked.theater.active);
 assert(left.pose.position.x<-.5f && right.pose.position.x>.5f && screen.wm>8.f);
 assert(fabsf(screen.pose.position.z+7.f)<.001f && screen.pose.position.x==0);
 assert(undoSnap(&screen).glue==7 && undoSnap(&screen).wm==2);
 app.headPos[0]=.2f;tick(15);assert(screen.pose.position.x==0);
 on=false;tick(60);verify();
 for(int i=1;i<60;i++){on=true;tick(i);on=false;tick(60);verify();}
 on=true;tick(15);g_deskVisible=false;tick(1);verify();
 g_quietMotion=true;g_deskVisible=true;tick(1);assert(screen.wm>8.f);
 g_inGameNow=true;tick(1);verify();
}
'''
with tempfile.TemporaryDirectory() as d:
    exe=Path(d)/'test'
    subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe],input=test,text=True,check=True)
    subprocess.run([exe],check=True)
print('Cinema restore passed: groups, locked panel, reversal, head movement, disconnect and games')
