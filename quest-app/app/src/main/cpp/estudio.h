#pragma once
#include "estudio_glsl.h"
// El Estudio con lluvia: un altillo de madera con el frente vidriado, sobre un jardín, a cualquier hora; llueve al mediodía y a la
// noche. tools/estudio/ lo arma y le hornea la luz del cielo, la de las lámparas y de dónde viene (para que se noten la veta y las
// costuras). El jardín son cuatro capas a distintas distancias; las gotas corren por el vidrio y lo que se ve atrás se dobla con ellas.
static const Lugar ESTUDIO{STUDIO,"Estudio con lluvia","estudio",ESTUDIO_COMMON,ESTUDIO_SKY_VS,ESTUDIO_SKY_FS,ESTUDIO_VS,ESTUDIO_FS,false,
    {"skyLight","lampLight","wayMap","garden0","garden1","garden2","envMap","materiaMap","garden3","dropMap","sunMap"},{0,1.35f,0},ESTUDIO_LIGHT,ESTUDIO_SUN};
static std::atomic<int> estudioMinute{20*60};
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeEstudioTime(JNIEnv*,jclass,jint minute) { estudioMinute=std::clamp(int(minute),0,1439); }
static void estudioTextures(SalaFiles &f) {
    f.image(0,"estudio_cielo",2048,2048,1); f.image(1,"estudio_lamparas",2048,2048,1); f.image(2,"estudio_rumbo",2048,2048,1);
    f.image(9,"estudio_gotas",1024,1024,9); glBindTexture(GL_TEXTURE_2D,f.s.tex[9]); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT); glBindTexture(GL_TEXTURE_2D,0);
    f.materials("estudio_materia",7);
    // El jardín como es, y qué alumbra; y al lado, el que se ve: con la hora puesta (updateEstudio)
    glGenTextures(5,f.s.plain);
    static const char *names[]={"estudio_fondo","estudio_arboleda","estudio_arboles","estudio_borde","estudio_luces"};
    for(int i=0;i<5;i++) f.file(names[i],astcImageBytes(2048,1024,1),[&](const uint8_t *d,size_t) { astcImage(f.s.plain[i],2048,1024,1,d); });
    for(int slot:{3,4,5,8}) {
        glBindTexture(GL_TEXTURE_2D,f.s.tex[slot]); glTexStorage2D(GL_TEXTURE_2D,12,GL_RGBA8,2048,1024);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    sunShadow(f.s.tex[10]);
    dressPrograms(f,"Estudio",ESTUDIO_LIGHT,ESTUDIO_SUN,ESTUDIO_GARDEN_VS,ESTUDIO_GARDEN_FS,ESTUDIO_SUN_VS,ESTUDIO_SUN_FS);
}
// Antes de los ojos: si cambió la hora, la sombra del sol y una capa del jardín por cuadro. Con la hora quieta no hace nada
static void updateEstudio(App &app) {
    Sala &s=app.studio;
    if(!s.count) return;
    const float now=std::clamp(s.clock.value,0.f,1440.f);
    if(now!=s.dressed) { s.dressed=now; s.undone=4; s.stale=6; }   // (y los reflejos, que se rehacen de a uno: updateSala)
    s.sun.update(now);
    if(s.undone<=0) return;
    DressState keep(s);
    if(s.undone==4 || s.part%2==0) castSun(s);
    static const int slots[]={3,4,5,8}; const int k=s.part=(s.part+1)%4; const GLuint to=s.tex[slots[k]];
    glBindFramebuffer(GL_FRAMEBUFFER,s.dressFbo[0]); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,to,0);
    glViewport(0,0,2048,1024); glUseProgram(s.dress[0]); s.sun.set(s.dress[0]);
    dressLayer(s,k);
    glBindTexture(GL_TEXTURE_2D,to); glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D,0);
    s.undone--;
}
