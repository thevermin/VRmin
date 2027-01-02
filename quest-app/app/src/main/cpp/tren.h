#pragma once
#include "tren_glsl.h"
// El Tren: un coche salón de madera que cruza un valle, a cualquier hora; llueve a media tarde. tools/tren/ lo arma y le hornea las
// luces, como al Estudio. Afuera pasan tiras a 8, 22, 70 y 260 metros sobre un suelo de verdad, así lo cercano corre y lo lejano casi
// no se mueve; la cordillera gira apenas. En el recorrido (12 minutos y vuelve a empezar) hay bosques, campos, pueblos y un lago.
static const Lugar TREN{TRAIN,"Tren","tren",TREN_COMMON,TREN_SKY_VS,TREN_SKY_FS,TREN_VS,TREN_FS,false,
    {"skyLight","lampLight","wayMap","nearMap","treeMap","farMap","envMap","materiaMap","backMap","dropMap","sunMap","groundMap"},{0,1.35f,.1f},TREN_LIGHT,TREN_SUN};
static std::atomic<int> trenMinute{18*60+36};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeTrenTime(JNIEnv*,jclass,jint minute) { trenMinute=std::clamp(int(minute),0,1439); }
static void trenTextures(SalaFiles &f) {
    f.image(0,"tren_cielo",2048,2048,1); f.image(1,"tren_lamparas",2048,2048,1); f.image(2,"tren_rumbo",2048,2048,1);
    f.image(9,"tren_gotas",1024,1024,9); f.image(11,"tren_suelo",1024,1024,9);
    for(int slot:{9,11}) { glBindTexture(GL_TEXTURE_2D,f.s.tex[slot]); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT); }
    f.materials("tren_materia",7);
    // Las tiras como son, y qué alumbra en ellas; y al lado, las que se ven: con la hora puesta (updateTren)
    glGenTextures(5,f.s.plain);
    static const char *names[]={"tren_cerca","tren_arboles","tren_lejos","tren_fondo","tren_luces"};
    for(int i=0;i<5;i++) { const int w=i<4?4096:2048,h=w/4; f.file(names[i],astcImageBytes(w,h,1),[&](const uint8_t *d,size_t) { astcImage(f.s.plain[i],w,h,1,d); }); }
    for(int slot:{3,4,5,8}) {
        glBindTexture(GL_TEXTURE_2D,f.s.tex[slot]); glTexStorage2D(GL_TEXTURE_2D,9,GL_RGBA8,4096,1024);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    sunShadow(f.s.tex[10]);
    dressPrograms(f,"Tren",TREN_LIGHT,TREN_SUN,TREN_STRIP_VS,TREN_STRIP_FS,TREN_SUN_VS,TREN_SUN_FS);
}
// Antes de los ojos: si cambió la hora, la sombra del sol y media tira por cuadro; y si cambió la marcha, solo lo cercano, que es lo
// que se ve corrido. Andando parejo y con la hora quieta no hace nada
static void updateTren(App &app) {
    Sala &s=app.train;
    if(!s.count) return;
    const float now=std::clamp(s.clock.value,0.f,1440.f);
    if(now!=s.dressed) { s.dressed=now; s.undone=8; s.stale=6; }
    else if(s.undone<=0 && fabsf(s.speed-s.blurred)>(s.speed==0 || s.speed==1?0.f:.12f)) { s.blurred=s.speed; s.undone=4; s.part=7; }
    s.sun.update(now);
    if(s.undone<=0) return;
    if(s.undone==8) s.blurred=s.speed;
    DressState keep(s);
    if(s.undone==8 || (s.undone>4 && s.part%4==3)) castSun(s);
    static const int slots[]={3,4,5,8}; const int k=s.part=(s.part+1)%8,layer=k/2; const GLuint to=s.tex[slots[layer]];
    glBindFramebuffer(GL_FRAMEBUFFER,s.dressFbo[0]); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,to,0);
    glViewport(0,0,4096,1024); glEnable(GL_SCISSOR_TEST); glScissor(0,k%2*512,4096,512);
    glUseProgram(s.dress[0]); s.sun.set(s.dress[0]); glUniform1f(glGetUniformLocation(s.dress[0],"fast"),s.blurred);
    dressLayer(s,layer);
    glDisable(GL_SCISSOR_TEST);
    if(k%2) { glBindTexture(GL_TEXTURE_2D,to); glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D,0); }
    s.undone--;
}
static const Lugar &lugar(int env) { return env==TRAIN?TREN:env==STUDIO?ESTUDIO:ORBITA; }
static bool loadLugar(App &app,int env) {
    if(!loadSala(app,lugar(env),env==TRAIN?trenTextures:env==STUDIO?estudioTextures:orbitaTextures)) return false;
    // (recién cargado: que no aparezca a oscuras)
    if(env==STUDIO && app.studio.dressed<0) do updateEstudio(app); while(app.studio.undone>0);
    if(env==TRAIN && app.train.dressed<0) { app.train.part=7; do updateTren(app); while(app.train.undone>0); }
    return true;
}
