#pragma once
#include "ambiente.h"
extern "C" int stb_vorbis_decode_memory(const unsigned char *mem,int len,int *channels,int *sample_rate,short **output);
// El sonido de los paisajes en el visor. El dibujo deja en g_amb dónde está tu cabeza; un hilo aparte lo mezcla y lo manda al
// parlante de a 20 ms. Sin volumen, en un juego, sin el visor puesto o en otro lugar, el parlante se cierra y no gasta.
static std::atomic<float> g_placeSound{.4f};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativePlaceSound(JNIEnv *,jclass,jint v) { g_placeSound=std::clamp(int(v),0,100)/100.f; }
static std::mutex g_ambLock;
static AmbienceScene g_amb;
static double g_ambAt=0;   // (cuándo se dibujó el último cuadro: si se deja de dibujar, se calla)
static AmbienceMix::Sound ambienceFile(AAssetManager *files,const char *name) {
    AAsset *a=AAssetManager_open(files,(std::string("sonidos/")+name+".ogg").c_str(),AASSET_MODE_BUFFER);
    const void *d=a?AAsset_getBuffer(a):nullptr; int channels=0,rate=0; short *pcm=nullptr;
    const int n=d?stb_vorbis_decode_memory(static_cast<const uint8_t *>(d),int(AAsset_getLength(a)),&channels,&rate,&pcm):0;
    AmbienceMix::Sound out;
    if(n>0 && channels==1 && rate==AMB_RATE) out=std::make_shared<const std::vector<int16_t>>(pcm,pcm+n); else LOGE("Sonido del lugar: falta %s",name);
    free(pcm); if(a) AAsset_close(a);
    return out;
}
static void ambienceLoop(AAssetManager *files) {
    AmbienceMix mix; AAudioStream *st=nullptr; constexpr int N=960; float out[N*2];
    auto close=[&] { if(st) { AAudioStream_requestStop(st); AAudioStream_close(st); st=nullptr; } };
    for(;;) {
        AmbienceScene s; { std::lock_guard<std::mutex> lock(g_ambLock); s=g_amb; if(nowMs()-g_ambAt>400) s.volume=0; }
        if(s.volume<=0 && mix.silent()) { if(st) sendLog("Sonido del lugar: apagado"); close(); mix.clear(); usleep(200000); continue; }
        if(!st) {
            AAudioStreamBuilder *b=nullptr; if(AAudio_createStreamBuilder(&b)!=AAUDIO_OK) { usleep(2000000); continue; }
            AAudioStreamBuilder_setSampleRate(b,AMB_RATE); AAudioStreamBuilder_setChannelCount(b,2); AAudioStreamBuilder_setFormat(b,AAUDIO_FORMAT_PCM_FLOAT);
            AAudioStreamBuilder_setUsage(b,AAUDIO_USAGE_GAME);
            const auto r=AAudioStreamBuilder_openStream(b,&st); AAudioStreamBuilder_delete(b);
            if(r!=AAUDIO_OK) { st=nullptr; mix.clear(); usleep(2000000); continue; }
            AAudioStream_setBufferSizeInFrames(st,N*4); AAudioStream_requestStart(st);
            sendLog("Sonido del lugar: %d, al %.0f %%",s.place,g_placeSound*100);
        }
        mix.render(out,N,s,[&](const char *name) { return ambienceFile(files,name); });
        if(AAudioStream_write(st,out,N,500000000)<0) close();   // (cambió la salida de sonido: se vuelve a abrir)
    }
}
// Una vez por cuadro. on: el lugar está a la vista
static void updateAmbience(App &app,const XrView &view,bool on) {
    const float volume=on?powf(g_placeSound,1.5f)*1.5f*dialShown():0.f;
    static bool started=false;
    if(!started && volume>0) { started=true; std::thread(ambienceLoop,app.android->activity->assetManager).detach(); }
    if(!started) return;
    AmbienceScene s; s.place=g_env; s.volume=volume;
    float ax,az,fx,fz; placeFrame(app,g_env,ax,az,fx,fz); float m[9]; quatToMat(view.pose.orientation,m);
    auto local=[&](float x,float y,float z,float *o) { o[0]=-fz*x+fx*z; o[1]=y; o[2]=fx*x+fz*z; };
    local(app.headPos[0]-ax,app.headPos[1]+(app.stageSpace?0.f:1.6f),app.headPos[2]-az,s.at);
    local(m[0],m[1],m[2],s.right); local(-m[6],-m[7],-m[8],s.ahead);
    const float minute=g_env==CITY?app.ciudad.clock.value:g_env==CAVE?app.cueva.clock.value:g_env==SIROCO?app.siroco.clock.value:g_env==STUDIO?app.studio.clock.value:g_env==TRAIN?app.train.clock.value:app.clock.value;
    if(g_env==STUDIO) s.rain=app.studio.sun.at("now",0);
    if(g_env==TRAIN) { s.rain=app.train.sun.at("now",0); s.go=app.train.speed; }
    const float high=std::clamp((cosf((minute-720)*float(M_PI/720))+.08f)/.30f,0.f,1.f); s.day=high*high*(3-2*high);
    if(g_env==CITY) {
        for(int i=0;i<AMB_CARS;i++) { s.car[i].id=app.ciudad.heard[i].id; std::copy_n(app.ciudad.heard[i].at,3,s.car[i].at); }
        static unsigned fell[AMB_DROPS]={}; static int turn[AMB_DROPS]={};   // (las mismas gotas que el piso de CIUDAD_FS; se oye una de cada tantas)
        for(int i=0;i<AMB_DROPS;i++) { const int now=int(floor(app.waterTime/96000.*(17+i*6)+i*.37)); if(now!=turn[i]) { turn[i]=now; if(trafficHash(uint32_t(now*3+i)+7777)<.10f) fell[i]++; } s.drop[i]=fell[i]; }
    }
    std::lock_guard<std::mutex> lock(g_ambLock); g_amb=s; g_ambAt=nowMs();
}
