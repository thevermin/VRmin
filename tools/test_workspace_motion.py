from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[1]
src=(root/'quest-app/app/src/main/cpp/workspaces.h').read_text().split('extern "C"')[0]
src=src.replace('#pragma once','')
test=r'''
#include <cmath>
#include <cassert>
#include <vector>
#include <algorithm>
#include <cstdio>
struct XrVector3f {float x,y,z;};
struct XrQuaternionf {float x,y,z,w;};
struct XrPosef {XrQuaternionf orientation; XrVector3f position;};
struct UiPanel {
 int id=1,glue=0;
 bool placed=true,pinned=false,tv=false,follow=false;
 float wm=1;
 XrPosef pose={{0,0,0,1},{0,1,-2}};
};
struct Hand {int grab=-1,resize=-1;};
struct App {Hand hp[2];float headFwd[3]={0,0,-1};};
using UndoPanel=XrPosef;
std::vector<UiPanel*> g_ui;
std::vector<UndoPanel> last;
bool g_inGameNow=false,g_inputLock=false,g_loadingNow=false,g_winsAway=false;
namespace windowArc {bool engaged=false;}
constexpr int WIDGET_BASE_ID=1000;
int saves=0,pushes=0;
double timeMs=1000;
double nowMs(){return timeMs;}
bool fixedScreenEnv(){return false;}
bool panelShown(UiPanel*){return true;}
bool windowLike(UiPanel*){return true;}
void saveLayout(UiPanel*){saves++;}
UndoPanel undoSnap(UiPanel* p){return p->pose;}
void undoPush(int,std::vector<UndoPanel> v){if(v.size()){last=v;pushes++;}}
XrQuaternionf qmulq(XrQuaternionf a,XrQuaternionf b) {
 return {a.w*b.x+a.y*b.z,a.w*b.y+a.y*b.w,a.w*b.z-a.y*b.x,a.w*b.w-a.y*b.y};
}
''' +src+r'''
int main(){
 App app;
 UiPanel main,locked,wall,hidden;
 locked.pinned=true;wall.pinned=true;hidden.placed=false;
 g_ui={&main,&locked,&wall,&hidden};
 float center[3]={0,1,0};
 auto run=[&](float dx){workspace::update(app,center,dx);timeMs+=16;};
 run(40);run(60);
 assert(main.pose.position.x>0 && last.size()==1 && pushes==1 && saves==0);
 assert(locked.pose.position.x==0 && wall.pose.position.x==0 && hidden.pose.position.x==0);
 assert(last.front().position.x==0 && last.front().position.z==-2);
 run(-100);for(int n=0;n<4;n++)run(0);assert(fabs(main.pose.position.x)<.00001);
 timeMs+=300;run(0);assert(saves==1);
 g_inGameNow=true;run(120);g_inGameNow=false;
 windowArc::engaged=true;run(120);windowArc::engaged=false;
 assert(fabs(main.pose.position.x)<.00001);
 main.pose.position.z=2;
 for(int i=0;i<20;i++)run(52); for(int n=0;n<10;n++)run(0);
 assert(main.pose.position.z< -1.99);
 workspace::relative(main.pose);
 app.headFwd[0]=1;app.headFwd[2]=0;center[0]=2;
 run(0);workspace::world(main.pose);
 assert(main.pose.position.x>3.99);
 workspace::command=1;run(0);
 assert(main.pose.position.x>3 && locked.pose.position.x==0);
 puts("PASS direction, locked, unplaced, undo snapshot, return, behind viewer, relative pose, games, arc");
}
'''
with tempfile.TemporaryDirectory() as d:
 exe=Path(d)/'workspace'
 subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe],input=test,text=True,check=True)
 subprocess.run([exe],check=True)
