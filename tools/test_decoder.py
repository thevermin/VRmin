"""Run real receiver/drain functions against a blocking fake Android codec."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
src=(Path(__file__).resolve().parents[1]/'quest-app/app/src/main/cpp/main.cpp').read_text()
chunk=src[src.index('static uint64_t gamePtsUs('):src.index('// Sonido: PCM')]
test=r'''
#include <cstdint>
#include <cassert>
#include <atomic>
#include <thread>
#include <mutex>
#include <unistd.h>
#include <cstring>
#include <future>
using namespace std::chrono_literals;
std::atomic<int> gameCodecHz{90};
uint64_t queuedPts=0;
struct Codec {};
struct AMediaCodecBufferInfo {int flags;};
constexpr int AMEDIA_OK=0,AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG=2,
 AMEDIACODEC_INFO_TRY_AGAIN_LATER=-1,AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED=-2,
 AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED=-3;
std::atomic<bool> gameCodecFailed{false},g_running{true},g_needKey{true},deleted{false},released{false};
std::atomic<unsigned> g_framesDecoded{0},g_framesDropped{0},g_framesIn{0},g_waitKeyFrames{0},g_decodeErrors{0};
std::mutex g_codecLock,g_outputLock;
std::atomic<double> g_videoAt{0},ahora{0};
double nowMs(){ return ahora; }
void sendLog(const char*){}
int opened=0;
void decoderOpen();
Codec inst,*g_codec=&inst;
bool full=false,fail=false;
uint8_t data[8];
std::promise<void> draining,resume;
int AMediaCodec_dequeueInputBuffer(Codec*,int){ return full?-1:0; }
uint8_t* AMediaCodec_getInputBuffer(Codec*,size_t,size_t*cap){ *cap=sizeof data; return data; }
int AMediaCodec_queueInputBuffer(Codec*,size_t,int,size_t,uint64_t pts,int){ queuedPts=pts; return fail?-1:0; }
int AMediaCodec_dequeueOutputBuffer(Codec*,AMediaCodecBufferInfo*,int){
 if(fail) { g_running=false; return -10000; }
 draining.set_value(); resume.get_future().wait(); g_running=false; return 0;
}
int AMediaCodec_releaseOutputBuffer(Codec* c,size_t,bool show){
 assert(c && !deleted && show); released=true; return 0;
}
void AMediaCodec_stop(Codec*){ assert(released); }
void AMediaCodec_delete(Codec*){ deleted=true; }
void decoderOpen(){ g_codec=&inst; opened++; }
'''+chunk+r'''
int main(){
 for(int hz=60;hz<=144;hz++) {
   for(uint32_t id: {0u,1u,89u,123456789u,UINT32_MAX})
     assert(gamePoseId(gamePtsUs(id,hz)*1000,hz)==id);
   assert(gamePtsUs(hz,hz)==1000000);
 }
 uint8_t frame[17]={}; frame[8]=78; frame[4]=90;
 decodeFrame(frame,9); assert(g_waitKeyFrames==1);
 frame[5]=1; decodeFrame(frame,9); assert(data[0]==78 && !g_needKey && queuedPts==1000000);
 frame[5]=0; full=true; decodeFrame(frame,9);
 assert(g_needKey && g_framesDropped==1);
 full=false; decodeFrame(frame,9); assert(g_waitKeyFrames==2);
 frame[5]=1; decodeFrame(frame,17); assert(g_needKey && g_decodeErrors==1);
 fail=true; decodeFrame(frame,9); assert(g_needKey && g_decodeErrors==2);
 fail=false; decodeFrame(frame,9); assert(!g_needKey);
 std::thread drain(decoderOutputLoop);
 draining.get_future().wait();
 auto input=std::async(std::launch::async,[&](){ decodeFrame(frame,9); });
 assert(input.wait_for(1s)==std::future_status::ready);
 auto close=std::async(std::launch::async,decoderDestroy);
 assert(close.wait_for(20ms)==std::future_status::timeout);
 resume.set_value(); drain.join(); close.get();
 assert(g_framesDecoded==1 && !g_codec && deleted && g_needKey);
 // Se abre recién con un cuadro completo, y 10 s sin video lo cierran
 frame[5]=0; decodeFrame(frame,9); assert(!opened && !g_codec);
 frame[5]=1; decodeFrame(frame,9); assert(opened==1 && g_codec && !g_needKey);
 deleted=false; g_running=true; ahora=10001;
 std::thread idle(decoderOutputLoop);
 for(int i=0;i<200 && !deleted;i++) usleep(5000);
 g_running=false; idle.join();
 assert(deleted && !g_codec && g_needKey);
 decodeFrame(frame,9); assert(opened==2 && !g_needKey);   // (otro juego)
 deleted=false; fail=true; g_running=true;
 decoderOutputLoop();
 assert(gameCodecFailed && !deleted);
 frame[5]=0; decodeFrame(frame,9);
 assert(!gameCodecFailed && deleted && !g_codec && g_needKey);
 fail=false; frame[5]=1; decodeFrame(frame,9);
 assert(opened==3 && !g_needKey && g_codec);
}
'''
with TemporaryDirectory() as tmp:
    exe=Path(tmp)/'decoder'
    subprocess.run(['c++','-std=c++17','-pthread','-x','c++','-','-o',exe],input=test,text=True,check=True)
    subprocess.run([exe],check=True,timeout=5)
print('Decoder input, recovery and drain/close concurrency passed')
