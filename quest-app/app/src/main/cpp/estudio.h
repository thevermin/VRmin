#pragma once
#include "estudio_glsl.h"
// El Estudio con lluvia: un altillo de madera con el frente vidriado, sobre un jardín, a cualquier hora; llueve al mediodía y a la
// noche. tools/estudio/ lo arma y le hornea la luz del cielo, la de las lámparas y de dónde viene (para que se noten la veta y las
// costuras). El jardín son cuatro capas a distintas distancias; las gotas corren por el vidrio y lo que se ve atrás se dobla con ellas.
static const Lugar ESTUDIO{STUDIO,"Estudio con lluvia","estudio",ESTUDIO_COMMON,ESTUDIO_SKY_VS,ESTUDIO_SKY_FS,ESTUDIO_VS,ESTUDIO_FS,false,
    {"skyLight","lampLight","wayMap","garden0","garden1","garden2","envMap","materiaMap","garden3","dropMap","sunMap"},{0,1.35f,0},ESTUDIO_LIGHT,ESTUDIO_SUN};
constexpr int STUDIO_SHADOW=1024;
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
    // La sombra del cuarto, visto desde el sol
    glBindTexture(GL_TEXTURE_2D,f.s.tex[10]); glTexStorage2D(GL_TEXTURE_2D,1,GL_DEPTH_COMPONENT16,STUDIO_SHADOW,STUDIO_SHADOW);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D,0);
    const std::string head="#version 300 es\nprecision highp float;\n"+SceneLight::uniforms(ESTUDIO_LIGHT)+ESTUDIO_SUN;
    const char *src[2][2]={{ESTUDIO_GARDEN_VS,ESTUDIO_GARDEN_FS},{ESTUDIO_SUN_VS,ESTUDIO_SUN_FS}};
    for(int i=0;i<2;i++) {
        const std::string v=head+src[i][0],q=head+(i?"":"out vec4 color;\n")+src[i][1];
        const GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,q.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok); if(!ok) { f.all=false; LOGE("Estudio: no se pudo enlazar un programa"); }
        f.s.dress[i]=p;
    }
}
// Antes de los ojos: si cambió la hora, la sombra del sol y una capa del jardín por cuadro. Con la hora quieta no hace nada
static void updateEstudio(App &app) {
    Sala &s=app.studio;
    if(!s.count) return;
    const float now=std::clamp(s.clock.value,0.f,1440.f);
    if(now!=s.dressed) { s.dressed=now; s.undone=4; s.stale=6; }   // (y los reflejos, que se rehacen de a uno: updateSala)
    s.sun.update(now);
    if(s.undone<=0) return;
    GLint before=0,port[4]; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&before); glGetIntegerv(GL_VIEWPORT,port);
    const bool cull=glIsEnabled(GL_CULL_FACE),scissor=glIsEnabled(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    if(!s.dressFbo[0]) glGenFramebuffers(2,s.dressFbo);
    if(s.undone==4 || s.part%2==0) {
        glBindFramebuffer(GL_FRAMEBUFFER,s.dressFbo[1]); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,s.tex[10],0);
        const GLenum none=GL_NONE; glDrawBuffers(1,&none);
        glViewport(0,0,STUDIO_SHADOW,STUDIO_SHADOW); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
        glUseProgram(s.dress[1]); s.sun.set(s.dress[1]); glBindVertexArray(s.vao[0]); glDrawElements(GL_TRIANGLES,GLsizei(s.count),GL_UNSIGNED_INT,nullptr); glBindVertexArray(0);
        glDisable(GL_DEPTH_TEST);
    }
    static const int slots[]={3,4,5,8}; const int k=s.part=(s.part+1)%4; const GLuint to=s.tex[slots[k]];
    glBindFramebuffer(GL_FRAMEBUFFER,s.dressFbo[0]); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,to,0);
    glViewport(0,0,2048,1024); glUseProgram(s.dress[0]); s.sun.set(s.dress[0]);
    glUniform1i(glGetUniformLocation(s.dress[0],"layer_"),k); glUniform1i(glGetUniformLocation(s.dress[0],"plateMap"),0); glUniform1i(glGetUniformLocation(s.dress[0],"shineMap"),1);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,s.plain[4]); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.plain[k]);
    glBindVertexArray(s.vao[1]); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D,to); glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D,0); glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,0); glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER,GLuint(before)); glViewport(port[0],port[1],port[2],port[3]);
    if(cull) glEnable(GL_CULL_FACE);
    if(scissor) glEnable(GL_SCISSOR_TEST);
    s.undone--;
}
static const Lugar &lugar(int env) { return env==STUDIO?ESTUDIO:ORBITA; }
static bool loadLugar(App &app,int env) {
    if(!loadSala(app,lugar(env),env==STUDIO?estudioTextures:orbitaTextures)) return false;
    if(env==STUDIO && app.studio.dressed<0) do updateEstudio(app); while(app.studio.undone>0);   // (recién cargado: que no aparezca a oscuras)
    return true;
}
