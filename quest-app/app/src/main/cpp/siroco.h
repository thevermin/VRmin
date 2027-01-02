#pragma once
#include "siroco_glsl.h"
#include "scene_light.h"
// Siroco: un mar de dunas a cualquier hora. tools/siroco/ esculpe el terreno y hornea, para cada punto, desde y hasta qué hora
// le da el sol (y la luna, que hace el mismo recorrido): con eso las sombras se mueven solas, sin calcularlas acá.
// Cerca (260 m) es una malla de verdad; más lejos, una imagen con la forma de cada punto, que se ilumina igual.
static bool loadSiroco(App &app) {
    auto &s=app.siroco;
    if(s.sky) return true;
    if(s.failed) return false;
    s.failed=true;
    auto program=[&](const char *vs,const char *fs,const char *extra) {
        const std::string head="#version 300 es\n", v=head+vs, f=head+extra+"precision highp float;\n"+SceneLight::uniforms(SIROCO_LIGHT)+SOFT_LOOK+SIROCO_COMMON+fs;
        GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,f.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(p); LOGE("Siroco: no se pudo enlazar un programa"); return GLuint(0); }
        glUseProgram(p);
        const char *names[]={"farLight","farShape","nearLight","nearShape","grainMap","horizon"};
        for(int i=0;i<6;i++) glUniform1i(glGetUniformLocation(p,names[i]),i);
        return p;
    };
    const GLuint sky=program(SIROCO_SKY_VS,SIROCO_SKY_FS,"");
    for(int cut=0;cut<2;cut++) {   // (con la perilla a medias se recorta; entero, sin recorte, el visor descarta antes lo tapado)
        s.land[cut]=program(SIROCO_GROUND_VS,SIROCO_GROUND_FS,cut?"#define CUT\n":"");
        s.rock[cut]=program(SIROCO_ROCK_VS,SIROCO_ROCK_FS,cut?"#define CUT\n":"");
    }
    if(!s.sun.build(SIROCO_LIGHT)) return false;
    if(!sky || !s.land[0] || !s.land[1] || !s.rock[0] || !s.rock[1]) return false;
    bool all=true;
    auto file=[&](const char *name,size_t want,auto use) {
        const SpaceFile file(app,name); const uint8_t *d=file.data; const size_t n=file.size;
        if(d && (want?n==want:n>8)) use(d,n); else { all=false; LOGE("Siroco: falta %s",name); }
    };
    glGenTextures(6,s.tex);
    auto image=[&](int slot,const char *name,int w,int h,bool ten,bool mips,bool tile) {
        file(name,size_t(w)*h*4,[&](const uint8_t *d,size_t) {
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.tex[slot]);
            int levels=1; if(mips) while((std::max(w,h)>>levels)>0) levels++;
            glTexStorage2D(GL_TEXTURE_2D,levels,ten?GL_RGB10_A2:GL_RGBA8,w,h);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGBA,ten?GL_UNSIGNED_INT_2_10_10_10_REV:GL_UNSIGNED_BYTE,d);
            if(mips) glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,mips?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            if(!tile) glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        });
    };
    image(0,"siroco_lejos_luz",8192,576,true,false,false); image(1,"siroco_lejos",8192,576,false,false,false);
    image(2,"siroco_cerca_luz",2048,1024,true,true,false); image(3,"siroco_cerca",2048,1024,false,true,false);
    image(4,"siroco_arena",1024,1024,false,true,true);
    file("siroco_horizonte",8192*2,[&](const uint8_t *d,size_t) {
        std::vector<float> h(8192);
        for(int i=0;i<8192;i++) h[i]=float(d[i*2]|d[i*2+1]<<8)/65535.f;
        glBindTexture(GL_TEXTURE_2D,s.tex[5]);
        glTexStorage2D(GL_TEXTURE_2D,1,GL_R16F,8192,1);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,8192,1,GL_RED,GL_FLOAT,h.data());
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    });
    glBindTexture(GL_TEXTURE_2D,0);
    glGenVertexArrays(3,s.vao); glGenBuffers(4,s.vbo);
    // Tramos con la caja que los contiene (ver AuroraMesh::visible)
    auto box=[](AuroraMesh::Part &p,const float *v) { for(int k=0;k<3;k++) { p.lo[k]=std::min(p.lo[k],v[k]-.02f); p.hi[k]=std::max(p.hi[k],v[k]+.02f); } };
    auto fresh=[](uint32_t at) { return AuroraMesh::Part{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},at,0}; };
    constexpr int A=320,W=A+1,R=152;   // (como en terreno.c y en el shader)
    file("siroco.alt",size_t(W)*R*4,[&](const uint8_t *d,size_t n) {
        std::vector<float> h(W*R); memcpy(h.data(),d,n);
        std::vector<uint16_t> ix; ix.reserve(A*(R-1)*6);
        for(int r=0;r<R-1;r+=12) for(int c=0;c<A;c+=20) {
            auto p=fresh(uint32_t(ix.size()));
            for(int j=r;j<std::min(r+12,R-1);j++) for(int i=c;i<c+20;i++) {
                const int a=j*W+i;
                for(int k:{a,a+1,a+W,a+W,a+1,a+W+1}) {
                    ix.push_back(uint16_t(k));
                    const int row=k/W; const float t=float(k%W)/A*2*float(M_PI)-float(M_PI), q=row?.3f*powf(260.f/.3f,float(row)/(R-1)):0.f;
                    const float v[3]={q*sinf(t),h[k],q*cosf(t)}; box(p,v);
                }
            }
            p.n=uint32_t(ix.size())-p.at; s.landParts.push_back(p);
        }
        glBindVertexArray(s.vao[0]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[0]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(n),h.data(),GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0,1,GL_FLOAT,GL_FALSE,4,nullptr);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(ix.size()*2),ix.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
    });
    file("siroco.rocas",0,[&](const uint8_t *d,size_t n) {
        uint32_t c[2]; memcpy(c,d,8);
        if(c[0]>65535 || c[1]>600000 || n!=8+size_t(c[0])*20+size_t(c[1])*2) { all=false; return; }
        const uint8_t *v=d+8; std::vector<uint16_t> ix(c[1]); memcpy(ix.data(),v+size_t(c[0])*20,ix.size()*2);
        for(uint32_t at=0;at<c[1];at+=384) {
            auto p=fresh(at); p.n=std::min(384u,c[1]-at);
            for(uint32_t i=0;i<p.n;i++) { if(ix[at+i]>=c[0]) { all=false; return; } float q[3]; memcpy(q,v+size_t(ix[at+i])*20,12); box(p,q); }
            s.rockParts.push_back(p);
        }
        glBindVertexArray(s.vao[1]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[2]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(c[0])*20,v,GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,20,nullptr);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1,4,GL_UNSIGNED_BYTE,GL_TRUE,20,(void*)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2,4,GL_UNSIGNED_BYTE,GL_TRUE,20,(void*)16);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[3]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(ix.size()*2),ix.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
    });
    glBindBuffer(GL_ARRAY_BUFFER,0);
    if(!all) return false;
    s.sky=sky; s.failed=false;
    return true;
}
static bool renderSiroco(App &app,const XrView &view,int eye) {
    if(!loadSiroco(app)) return false;
    auto &s=app.siroco;
    float proj[16],cam[16],vp[16];
    projMatrix(view.fov,proj); viewMatrix(view.pose,cam);
    proj[10]=-(400.f+.05f)/(400.f-.05f); proj[14]=-2*400.f*.05f/(400.f-.05f);   // (el terreno llega a 260 m: el fondo de siempre está a 100)
    mul4(proj,cam,vp);
    const float fx=app.fwd[0],fz=app.fwd[2],by=app.stageSpace?0.f:-1.6f;
    const auto &p=view.pose.position;
    const float x=p.x-app.anc[0],z=p.z-app.anc[2];
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    drawUnseen(app,view,eye); drawDeskHole(app,vp);
    for(int i=0;i<6;i++) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,s.tex[i]); }
    s.sun.update(std::clamp(s.clock.value,0.f,1440.f));
    GLfloat cut[4]={0,0,0,-1};
    auto common=[&](GLuint q) {
        glUseProgram(q);
        s.sun.set(q);
        glUniform1f(glGetUniformLocation(q,"phase"),float(app.waterTime*(2.*M_PI/96000.)));
        glUniform1i(glGetUniformLocation(q,"linearOutput"),app.srgb);
        landscapeAperture(app,glGetUniformLocation(q,"aperture"));
    };
    common(s.sky); glGetUniformfv(s.sky,glGetUniformLocation(s.sky,"aperture"),cut);
    const int k=cut[3]>-.9999f;
    const float turn[16]={-fz,0,fx,0, 0,1,0,0, fx,0,fz,0, app.anc[0],by,app.anc[2],1};
    float mvp[16]; mul4(vp,turn,mvp);
    auto mesh=[&](GLuint q,GLuint vao,const std::vector<AuroraMesh::Part> &parts) {
        common(q);
        glUniformMatrix4fv(glGetUniformLocation(q,"vp"),1,GL_FALSE,vp);
        glUniform3f(glGetUniformLocation(q,"base"),app.anc[0],by,app.anc[2]);
        glUniform2f(glGetUniformLocation(q,"front"),fx,fz);
        glUniform3f(glGetUniformLocation(q,"eye"),-fz*x+fx*z,p.y-by,fx*x+fz*z);
        glUniform3fv(glGetUniformLocation(q,"spill"),1,app.spill);
        glBindVertexArray(vao);
        AuroraMesh::visible(parts,mvp,parts.back().at+parts.back().n,[](uint32_t at,uint32_t n) {
            glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_SHORT,(void*)(size_t(at)*2));
        });
    };
    // De lo más cercano a lo más lejano: lo tapado no se dibuja. El cielo y lo lejano llenan los huecos.
    mesh(s.rock[k],s.vao[1],s.rockParts);
    mesh(s.land[k],s.vao[0],s.landParts);
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3) { const float rx=m[i],rz=m[i+2]; m[i]=-fz*rx+fx*rz; m[i+2]=fx*rx+fz*rz; }
    glUseProgram(s.sky);
    glUniformMatrix3fv(glGetUniformLocation(s.sky,"basis"),1,GL_FALSE,m);
    glUniform4f(glGetUniformLocation(s.sky,"tangents"),tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    glBindVertexArray(s.vao[2]); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    glDepthFunc(GL_LESS); glDepthMask(GL_TRUE); glDisable(GL_DEPTH_TEST);
    for(int i=5;i>=0;i--) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,0); }
    if(cull) glEnable(GL_CULL_FACE);
    return true;
}
