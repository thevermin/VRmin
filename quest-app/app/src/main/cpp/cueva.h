#pragma once
#include "cueva_glsl.h"
// La Cueva: una gruta sobre un lago, a cualquier hora. tools/cueva/ la esculpe y hornea, para cada punto, a qué horas le da el
// sol y cómo rebota adentro la luz del cielo, del sol (a cuatro horas) y del farol. Acá solo se mezclan esas cuentas.
// Las copias de las ventanas que se reflejan (deskEffects y updateUiPanels, en main.cpp), desde la unidad de textura unit
static void screenEcho(App &app,GLuint q,int unit) {
    const GLint at=glGetUniformLocation(q,"centers[0]");
    if(at<0) return;
    float c[8]{},w[4]{1,1,1,1},r[6]{},u[6]{};
    const bool on=!g_inGameNow && !g_saver.load() && g_lakeEcho.load();
    for(int i=0;i<2;i++) {
        const auto &e=app.aurora.echo[i];
        glActiveTexture(GL_TEXTURE0+unit+i); glBindTexture(GL_TEXTURE_2D,on?e.tex:0);
        if(!on || !e.tex) continue;
        std::copy_n(e.pos,4,c+i*4); std::copy_n(e.size,2,w+i*2); std::copy_n(e.right,3,r+i*3); std::copy_n(e.up,3,u+i*3);
    }
    glUniform4fv(at,2,c); glUniform2fv(glGetUniformLocation(q,"sizes[0]"),2,w);
    glUniform3fv(glGetUniformLocation(q,"echoRight[0]"),2,r); glUniform3fv(glGetUniformLocation(q,"echoUp[0]"),2,u);
}
constexpr int BEAM_SLICES=48;
static bool loadCueva(App &app) {
    auto &s=app.cueva;
    if(s.sky) return true;
    if(s.failed) return false;
    s.failed=true;
    static const char *units[]={"farLight","farShape","farColor","horizon","grainMap","rockMap","airMap","mirror","mirror0","mirror1","beamMap"};
    auto program=[&](const char *vs,const char *valley,const char *fs,const char *extra) {
        // (la roca y las hojas se calculan con 16 bits: la placa hace el doble de cuentas por vez; lo que necesita más lo pide)
        const bool half=fs==CUEVA_ROCK_FS; const char *precision=half?"mediump":"highp";
        const std::string head="#version 300 es\n", sun=SceneLight::uniforms(CUEVA_LIGHT,precision), v=head+sun+vs, f=head+extra+"precision "+precision+" float;\n"+sun+SOFT_LOOK+CUEVA_COMMON+(vs==CUEVA_ROCK_VS?SCREEN_ECHO:"")+valley+fs;
        GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,f.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(p); LOGE("Cueva: no se pudo enlazar un programa"); return GLuint(0); }
        glUseProgram(p);
        for(int i=0;i<11;i++) glUniform1i(glGetUniformLocation(p,units[i]),i);
        return p;
    };
    const GLuint sky=program(CUEVA_SKY_VS,CUEVA_VALLEY,CUEVA_SKY_FS,"");
    for(int cut=0;cut<2;cut++) {   // (con la perilla a medias se recorta)
        s.rock[cut]=program(CUEVA_ROCK_VS,"",CUEVA_ROCK_FS,cut?"#define CUT\n":"");
        s.props[cut]=program(CUEVA_ROCK_VS,"",CUEVA_ROCK_FS,cut?"#define PROPS\n#define CUT\n":"#define PROPS\n");
        s.pool[cut]=program(CUEVA_ROCK_VS,CUEVA_VALLEY,CUEVA_POOL_FS,cut?"#define CUT\n":"");
    }
    if(!s.sun.build(CUEVA_LIGHT)) return false;
    {   // los rayos en el aire (updateCueva)
        const std::string head="#version 300 es\nprecision highp float;\n";
        GLuint a=compileShader(GL_VERTEX_SHADER,(head+CUEVA_BEAM_VS).c_str()),b=compileShader(GL_FRAGMENT_SHADER,(head+CUEVA_BEAM_FS).c_str());
        s.beam=glCreateProgram(); glAttachShader(s.beam,a); glAttachShader(s.beam,b); glLinkProgram(s.beam); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(s.beam,GL_LINK_STATUS,&ok); if(!ok) { LOGE("Cueva: no se pudo enlazar un programa"); return false; }
        glGenTextures(1,&s.beams); glBindTexture(GL_TEXTURE_3D,s.beams); glTexStorage3D(GL_TEXTURE_3D,1,GL_RGBA8,48,24,BEAM_SLICES);
        glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        for(GLenum w:{GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T,GL_TEXTURE_WRAP_R}) glTexParameteri(GL_TEXTURE_3D,w,GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_3D,0); glGenFramebuffers(1,&s.beamFbo);
    }
    if(!sky || !s.rock[0] || !s.rock[1] || !s.props[0] || !s.props[1] || !s.pool[0] || !s.pool[1]) return false;
    bool all=true;
    auto file=[&](const char *name,size_t want,auto use) {
        const SpaceFile file(app,name); const uint8_t *d=file.data; const size_t n=file.size;
        if(d && (want?n==want:n>32)) use(d,n); else { all=false; LOGE("Cueva: falta %s",name); }
    };
    glGenTextures(8,s.tex);
    auto image=[&](int slot,const char *name,int w,int h,int bytes,GLenum inner,GLenum format,GLenum type,bool tile) {
        file(name,size_t(w)*h*bytes,[&](const uint8_t *d,size_t) {
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.tex[slot]);
            int levels=1; if(tile) while((std::max(w,h)>>levels)>0) levels++;
            glTexStorage2D(GL_TEXTURE_2D,levels,inner,w,h);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,format,type,d);
            if(tile) glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,tile?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            if(!tile) glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        });
    };
    image(0,"cueva_valle_luz",4096,1280,4,GL_RGB10_A2,GL_RGBA,GL_UNSIGNED_INT_2_10_10_10_REV,false);
    image(1,"cueva_valle",4096,1280,4,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,false);
    image(2,"cueva_valle_color",4096,1280,2,GL_RGB565,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,false);
    image(4,"siroco_arena",1024,1024,4,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,true);   // (las mismas nubes que Siroco)
    file("cueva_roca",astcBytes(1),[&](const uint8_t *d,size_t) { astcTexture(s.tex[5],1,d); });
    image(7,"cueva_espejo",1024,512,4,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,false);
    file("cueva_horizonte",4096*2,[&](const uint8_t *d,size_t) {
        std::vector<float> h(4096);
        for(int i=0;i<4096;i++) h[i]=float(d[i*2]|d[i*2+1]<<8)/65535.f;
        glBindTexture(GL_TEXTURE_2D,s.tex[3]);
        glTexStorage2D(GL_TEXTURE_2D,1,GL_R16F,4096,1);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,4096,1,GL_RED,GL_FLOAT,h.data());
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    });
    glBindTexture(GL_TEXTURE_2D,0);
    file("cueva_aire",64*36*64*4,[&](const uint8_t *d,size_t) {
        glBindTexture(GL_TEXTURE_3D,s.tex[6]);
        glTexStorage3D(GL_TEXTURE_3D,1,GL_RGBA8,64,36,64);
        glTexSubImage3D(GL_TEXTURE_3D,0,0,0,0,64,36,64,GL_RGBA,GL_UNSIGNED_BYTE,d);
        glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        for(GLenum w:{GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T,GL_TEXTURE_WRAP_R}) glTexParameteri(GL_TEXTURE_3D,w,GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_3D,0);
    });
    glGenVertexArrays(2,s.vao); glGenBuffers(3,s.vbo);
    file("cueva.malla",0,[&](const uint8_t *d,size_t n) {   // cuántos puntos, y cuántos índices de lo sólido y del agua
        uint32_t c[4]; memcpy(c,d,16);   // (y el cuarto: cuántos de los sólidos son roca)
        if(c[0]>1000000 || c[1]>3000000 || c[2]>100000 || c[1]%3 || c[2]%3 || c[3]>c[1] || c[3]%3 || n!=32+size_t(c[0])*28+(size_t(c[1])+c[2])*4) { all=false; return; }
        memcpy(s.box,d+16,16);   // (los lugares van en 16 bits, dentro de esta caja; el resto de cada punto, en otra tira: ver aligerar.py)
        const uint8_t *v=d+32; std::vector<uint32_t> ix(size_t(c[1])+c[2]); memcpy(ix.data(),v+size_t(c[0])*28,ix.size()*4);
        for(uint32_t i:ix) if(i>=c[0]) { all=false; return; }
        // Tramos con la caja que los contiene (ver AuroraMesh::visible); con lugar para lo que se mueven las hojas
        for(uint32_t at=0,len;at<c[1];at+=len) {
            len=std::min(384u,(at<c[3]?c[3]:c[1])-at);
            AuroraMesh::Part p{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},at,len};
            for(uint32_t i=0;i<p.n;i++) { uint16_t u[3]; memcpy(u,v+size_t(ix[at+i])*8,6); float q[3]; for(int k=0;k<3;k++) { q[k]=s.box[k]+s.box[3]*u[k]/65535.f; p.lo[k]=std::min(p.lo[k],q[k]-.12f); p.hi[k]=std::max(p.hi[k],q[k]+.12f); } }
            s.parts[at>=c[3]].push_back(p);
        }
        s.solid=c[1]; s.water=c[2];
        glBindVertexArray(s.vao[0]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[0]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(c[0])*8,v,GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0,4,GL_UNSIGNED_SHORT,GL_TRUE,8,nullptr);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[2]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(c[0])*20,v+size_t(c[0])*8,GL_STATIC_DRAW);
        for(int k=0;k<5;k++) { glEnableVertexAttribArray(1+k); glVertexAttribPointer(1+k,4,GL_UNSIGNED_BYTE,GL_TRUE,20,(void*)(size_t(k*4))); }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(ix.size()*4),ix.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
    });
    glBindBuffer(GL_ARRAY_BUFFER,0);
    if(!all) return false;
    s.sky=sky; s.failed=false;
    return true;
}
// Una vez por cuadro, antes de los ojos: la grilla de los rayos en el aire. Se rehace de a 12 capas, y solo si te corriste 3 cm
// o cambió la hora; con la cabeza quieta no cuesta nada.
static void updateCueva(App &app) {
    auto &s=app.cueva;
    if(!loadCueva(app)) return;
    const float x=app.headPos[0]-app.anc[0],z=app.headPos[2]-app.anc[2],now=std::clamp(s.clock.value,0.f,1440.f);
    const float eye[3]={-app.fwd[2]*x+app.fwd[0]*z,app.headPos[1]+(app.stageSpace?0.f:1.6f),app.fwd[0]*x+app.fwd[2]*z};
    const float d[3]={eye[0]-s.beamEye[0],eye[1]-s.beamEye[1],eye[2]-s.beamEye[2]};
    if(s.slice>=BEAM_SLICES && (d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>.0009f || now!=s.beamMinute)) s.slice=0;
    if(s.slice>=BEAM_SLICES) return;
    if(!s.slice) { std::copy_n(eye,3,s.beamEye); s.beamMinute=now; }
    GLint fbo=0,port[4]; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo); glGetIntegerv(GL_VIEWPORT,port);
    glBindFramebuffer(GL_FRAMEBUFFER,s.beamFbo); glFramebufferTextureLayer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,s.beams,0,s.slice);
    s.sun.update(s.beamMinute);
    glViewport(0,0,48,24); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_SCISSOR_TEST);
    glUseProgram(s.beam); s.sun.set(s.beam); glUniform3fv(glGetUniformLocation(s.beam,"eye"),1,s.beamEye); glUniform1i(glGetUniformLocation(s.beam,"airMap"),0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_3D,s.tex[6]); glBindVertexArray(s.vao[1]);
    const GLint at=glGetUniformLocation(s.beam,"slice");
    for(const int end=std::min(s.slice+12,BEAM_SLICES);s.slice<end;s.slice++) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,s.beams,0,s.slice); glUniform1f(at,float(s.slice)); glDrawArrays(GL_TRIANGLES,0,3);
    }
    glBindVertexArray(0); glBindTexture(GL_TEXTURE_3D,0); glBindFramebuffer(GL_FRAMEBUFFER,GLuint(fbo)); glViewport(port[0],port[1],port[2],port[3]);
}
static bool renderCueva(App &app,const XrView &view,int eye) {
    if(!loadCueva(app)) return false;
    auto &s=app.cueva;
    float proj[16],cam[16],vp[16];
    projMatrix(view.fov,proj); viewMatrix(view.pose,cam); mul4(proj,cam,vp);
    const float fx=app.fwd[0],fz=app.fwd[2],by=app.stageSpace?0.f:-1.6f;
    const auto &p=view.pose.position;
    const float x=p.x-app.anc[0],z=p.z-app.anc[2];
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    drawUnseen(app,view,eye); drawDeskHole(app,vp);
    for(int i=0;i<8;i++) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(i==6?GL_TEXTURE_3D:GL_TEXTURE_2D,s.tex[i]); }
    glActiveTexture(GL_TEXTURE10); glBindTexture(GL_TEXTURE_3D,s.beams);
    s.sun.update(std::clamp(s.clock.value,0.f,1440.f));
    GLfloat cut[4]={0,0,0,-1};
    auto common=[&](GLuint q) {
        glUseProgram(q);
        s.sun.set(q);
        glUniform1f(glGetUniformLocation(q,"phase"),float(app.waterTime*(2.*M_PI/96000.)));
        glUniform1i(glGetUniformLocation(q,"linearOutput"),app.srgb);
        glUniformMatrix4fv(glGetUniformLocation(q,"vp"),1,GL_FALSE,vp);
        glUniform3f(glGetUniformLocation(q,"base"),app.anc[0],by,app.anc[2]); glUniform4fv(glGetUniformLocation(q,"box"),1,s.box);
        glUniform2f(glGetUniformLocation(q,"front"),fx,fz);
        glUniform3f(glGetUniformLocation(q,"eye"),-fz*x+fx*z,p.y-by,fx*x+fz*z);
        glUniform3fv(glGetUniformLocation(q,"spill"),1,app.spill);
        landscapeAperture(app,glGetUniformLocation(q,"aperture"));
        screenEcho(app,q,8);
    };
    common(s.sky); glGetUniformfv(s.sky,glGetUniformLocation(s.sky,"aperture"),cut);
    const int k=cut[3]>-.9999f;
    const float turn[16]={-fz,0,fx,0, 0,1,0,0, fx,0,fz,0, app.anc[0],by,app.anc[2],1};
    float mvp[16]; mul4(vp,turn,mvp);
    // La gruta, de cerca a lejos; el valle llena la boca; y al final la pileta, encima de su fondo
    glBindVertexArray(s.vao[0]);
    for(int i=0;i<2;i++) { common(i?s.props[k]:s.rock[k]); AuroraMesh::visible(s.parts[i],mvp,s.solid,[](uint32_t at,uint32_t n) { glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_INT,(void*)(size_t(at)*4)); }); }
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3) { const float rx=m[i],rz=m[i+2]; m[i]=-fz*rx+fx*rz; m[i+2]=fx*rx+fz*rz; }
    glUseProgram(s.sky);
    glUniformMatrix3fv(glGetUniformLocation(s.sky,"basis"),1,GL_FALSE,m);
    glUniform4f(glGetUniformLocation(s.sky,"tangents"),tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    glBindVertexArray(s.vao[1]); glDrawArrays(GL_TRIANGLES,0,3);
    common(s.pool[k]);
    glDepthFunc(GL_LESS); glEnable(GL_BLEND); glBlendFuncSeparate(GL_ONE,GL_SRC_ALPHA,GL_ZERO,GL_ONE);   // (la transparencia final de la imagen no cambia)
    glBindVertexArray(s.vao[0]); glDrawElements(GL_TRIANGLES,GLsizei(s.water),GL_UNSIGNED_INT,(void*)(size_t(s.solid)*4));
    glDisable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA); glBindVertexArray(0);
    glDepthMask(GL_TRUE); glDisable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE10); glBindTexture(GL_TEXTURE_3D,0);
    for(int i=9;i>=0;i--) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(i==6?GL_TEXTURE_3D:GL_TEXTURE_2D,0); }
    if(cull) glEnable(GL_CULL_FACE);
    return true;
}
