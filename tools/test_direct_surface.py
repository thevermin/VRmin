"""Exercise the real direct surface lifecycle without Android or an XR runtime."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
src=Path('quest-app/app/src/main/cpp/main.cpp').read_text()
body=src[src.index('static void stopDirect(App &app)'):src.index('struct Ray {')]
assert 'g_deskReader' not in src and 'app.deskTex' not in src
assert 'xrAcquireSwapchainImage' not in body and 'xrReleaseSwapchainImage' not in body
test=r'''
#include <atomic>
#include <vector>
#include <mutex>
#include <cassert>
using jobject=void*;
using XrResult=int;
constexpr int XR_NULL_HANDLE=0,XR_TYPE_SWAPCHAIN_CREATE_INFO=1,XR_SWAPCHAIN_USAGE_SAMPLED_BIT=2;
constexpr int AMEDIAFORMAT_KEY_MIME=1, AMEDIAFORMAT_KEY_WIDTH=2,AMEDIAFORMAT_KEY_HEIGHT=3;
constexpr int JNIGlobalRefType=1,JNILocalRefType=2,AMEDIA_OK=0;
bool XR_SUCCEEDED(int n){return n>=0;}
struct XrSwapchainCreateInfo {int type,width,height,usageFlags,format,sampleCount,arraySize,faceCount,mipCount;};
int created=0,destroyed=0,refs=0,windows=0,requests=0,started=0;
bool failStart=false,failXR=false;
int make(int,XrSwapchainCreateInfo *ci,int *handle,jobject *out) {
 assert(!ci->format && !ci->sampleCount && !ci->arraySize && !ci->faceCount && !ci->mipCount);
 assert(ci->width>0 && ci->height>0 && ci->usageFlags==XR_SWAPCHAIN_USAGE_SAMPLED_BIT);
 if(failXR) return -1;
 *handle=++created; ++refs; *out=&refs; return 0;
}
struct App {
 int session=1,deskSurface=0,directLayout=0,previousDesk=0,previousW=0,previousH=0;
 double previousUntil=0;
 double deskStart=0,deskRetry=0,glowSample=-1000;
 bool ledReady=false;
 decltype(&make) makeDesk=make;
};
std::atomic<int> deskOutput{},deskStatus{},macTapMs{};
std::atomic<unsigned> deskSize{};
std::atomic<double> stretchUntil{0};
std::mutex g_deskLock,previewLock;
std::vector<unsigned char> deskPreview;
int g_deskW=0,g_deskH=0;
bool g_deskNeedKey=true;
double now=0;
double nowMs(){return now;}
struct JNIEnv {
 int GetObjectRefType(jobject){return created%2?1:2;}
 void DeleteGlobalRef(jobject)=delete;
 void DeleteLocalRef(jobject){assert(created%2==0 && refs==1+(created-destroyed==2));--refs;}
};
JNIEnv *jenv(){static JNIEnv env;return &env;}
struct ANativeWindow {};
ANativeWindow *ANativeWindow_fromSurface(JNIEnv*,jobject){++windows;return new ANativeWindow;}
void ANativeWindow_release(ANativeWindow *w){ --windows;delete w; }
int *g_deskCodec=nullptr;
int *AMediaCodec_createDecoderByType(const char*){return new int(0);}
int *AMediaFormat_new(){return new int(0);}
void AMediaFormat_setString(...){} void AMediaFormat_setInt32(...){}
void AMediaFormat_delete(int *p){delete p;}
int AMediaCodec_configure(...){return 0;}
int AMediaCodec_start(int*){if(failStart)return -1; ++started;return 0;}
void AMediaCodec_stop(int*){assert(started==1);--started;}
void AMediaCodec_delete(int *p){delete p;}
void xrDestroySwapchain(int h){assert((!started || h<created) && h>0 && !windows);
 // Quest destroys its own global reference. A double release aborts the process.
 assert(refs==h%2+(h<created?created%2:0)); refs-=h%2; ++destroyed;}
void startVideoDrain(){} void sendLog(...){} void requestDeskKey(){++requests;}
''' +body+r'''
int main(){
 App app;
 updateDesk(app); assert(!created);
 deskSize=2716u<<16|1766; updateDesk(app);
 assert(created==1 && started && requests==1 && !app.directLayout);
 now=501;updateDesk(app);assert(requests==2);
 deskOutput=1;updateDesk(app);assert(deskStatus==1 && app.directLayout==1);
 deskOutput=2;updateDesk(app);assert(app.directLayout==2 && created==1);
 for(int i=0;i<100;i++){
   deskSize=i%2?(2898u<<16|1242):(3520u<<16|990);
   updateDesk(app);assert(!app.directLayout && !deskStatus && started==1 && created==destroyed+1);
   deskOutput=1;updateDesk(app);assert(app.directLayout);
 }
 for(int i=0;i<2;++i) {
   stretchUntil=now+4000;
   const auto old=app.deskSurface;
   deskSize=i?(2898u<<16|1242):(3520u<<16|990);
   updateDesk(app);
   assert(started==1 && app.previousDesk==old && created==destroyed+2);
   if(i) { now+=601;updateDesk(app);assert(!app.previousDesk); }
   deskOutput=1;updateDesk(app);
   assert(!app.previousDesk && created==destroyed+1);
 }
 stopDirect(app);stopDirect(app);
 assert(!started && !deskStatus && !app.deskSurface);
 failXR=true;updateDesk(app);assert(deskStatus==-2 && !started);
 now+=2000;failXR=false;failStart=true;updateDesk(app);assert(deskStatus==-2 && !started);
 now+=2000;failStart=false;updateDesk(app);now+=4200;updateDesk(app);assert(!started && deskStatus==-2);
 now+=1000;updateDesk(app);assert(started);deskSize=0;updateDesk(app);assert(!started);
 app.makeDesk=nullptr;deskSize=1920u<<16|1080;updateDesk(app);assert(deskStatus==-1);
 assert(!refs && !windows && created==destroyed);
}
'''
with TemporaryDirectory() as d:
    exe=Path(d)/'test'
    subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe],input=test,text=True,check=True)
    subprocess.run([exe],check=True)
print('Direct OpenXR mock passed creation contract, 100 resizes, first image, timeout, errors and release')
