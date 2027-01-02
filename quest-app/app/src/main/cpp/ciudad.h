#pragma once
#include "ciudad_glsl.h"
// La Ciudad: una terraza a 210 m sobre la avenida, a cualquier hora. tools/ciudad/ la arma con cajas, saca las caras que desde
// la terraza no se ven nunca y hornea, para cada punto, a qué horas le da el sol, cuánto cielo ve y qué carteles lo alumbran.
// Las ventanas, las pantallas, los autos y el koi se calculan al dibujar. Lo mojado refleja un cubo con la ciudad misma.
constexpr int CITY_MIRROR=384,CITY_CARS=360,CITY_MODELS=5,CITY_KOI=(40*14+6*60)*6,CITY_TUBES=6;   // (el cubo de los reflejos; y los de CIUDAD_KOI_VS y CIUDAD_TUBES)
static bool loadCiudad(App &app) {
    auto &s=app.ciudad;
    if(s.count) return true;
    if(s.failed) return false;
    s.failed=true;
    static const char *units[]={"sunMap","neonMap","signMap","grainMap","envMap","mirror0","mirror1","materiaMap"};
    bool all=s.sun.build(CIUDAD_LIGHT);
    auto program=[&](const char *vs,const char *fs,const char *extra) {
        // (las fachadas y la terraza se calculan con 16 bits, como la roca de la Cueva; lo que necesita más lo pide)
        const std::string head="#version 300 es\n", precision=fs==CIUDAD_FS || fs==CIUDAD_AUTO_FS?"mediump":"highp", v=head+(vs==CIUDAD_TUBE_VS?CIUDAD_TUBES:"")+vs,
            f=head+extra+"precision "+precision+" float;\nprecision mediump sampler2DArray;\n"+SceneLight::uniforms(CIUDAD_LIGHT,precision.c_str())+CIUDAD_TUBES+SOFT_LOOK+CIUDAD_COMMON+SCREEN_ECHO+fs;
        GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,f.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(p); all=false; LOGE("Ciudad: no se pudo enlazar un programa"); return GLuint(0); }
        glUseProgram(p);
        for(int i=0;i<8;i++) glUniform1i(glGetUniformLocation(p,units[i]),i);
        return p;
    };
    s.sky=program(CIUDAD_SKY_VS,CIUDAD_SKY_FS,"");
    for(int cut=0;cut<2;cut++) {   // (con la perilla a medias se recorta)
        s.city[cut]=program(CIUDAD_VS,CIUDAD_FS,cut?"#define CUT\n":"");
        s.here[cut]=program(CIUDAD_VS,CIUDAD_FS,cut?"#define CUT\n#define NEAR_PASS\n":"#define NEAR_PASS\n");
        s.rail[cut]=program(CIUDAD_VS,CIUDAD_FS,cut?"#define CUT\n#define RAIL_PASS\n":"#define RAIL_PASS\n");
        s.autos[cut]=program(CIUDAD_AUTO_VS,CIUDAD_AUTO_FS,cut?"#define CUT\n":"");
        s.car[cut]=program(CIUDAD_CAR_VS,CIUDAD_CAR_FS,cut?"#define CUT\n":"");
        s.tube[cut]=program(CIUDAD_TUBE_VS,CIUDAD_TUBE_FS,cut?"#define CUT\n":"");
        s.koi[cut]=program(CIUDAD_KOI_VS,CIUDAD_KOI_FS,cut?"#define CUT\n":"");
    }
    if(!all) return false;
    auto file=[&](const char *name,size_t want,auto use) {
        const SpaceFile file(app,name); const uint8_t *d=file.data; const size_t n=file.size;
        if(d && (want?n==want:n>32)) use(d,n); else { all=false; LOGE("Ciudad: falta %s",name); }
    };
    uint32_t c[8]{};   // puntos, índices de lo sólido y del vidrio, el alto del mapa de luz, y cuántos de los sólidos son de la terraza
    glGenVertexArrays(4,s.vao); glGenBuffers(5,s.vbo);
    file("ciudad.malla",0,[&](const uint8_t *d,size_t n) {
        memcpy(c,d,32);
        if(c[0]>1000000 || c[1]>3000000 || c[2]>100000 || c[1]%3 || c[2]%3 || c[3]>4096 || c[4]>c[1] || c[4]%3 || n!=32+size_t(c[0])*32+(size_t(c[1])+c[2])*4) { all=false; return; }
        const uint8_t *v=d+32; std::vector<uint32_t> ix(size_t(c[1])+c[2]); memcpy(ix.data(),v+size_t(c[0])*32,ix.size()*4);
        for(uint32_t i:ix) if(i>=c[0]) { all=false; return; }
        const auto place=[&](uint32_t i,float *p) { memcpy(p,v+size_t(i)*32,12); };
        AuroraMesh::nearFirst(ix.data(),c[4],place); AuroraMesh::nearFirst(ix.data()+c[4],c[1]-c[4],place);   // (la terraza, y lo demás)
        for(uint32_t at=0,len;at<c[1];at+=len) {   // (tramos con su caja: ver AuroraMesh::visible)
            len=std::min(384u,(at<c[4]?c[4]:c[1])-at);
            AuroraMesh::Part p{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},at,len};
            for(uint32_t i=0;i<p.n;i++) { float q[3]; memcpy(q,v+size_t(ix[at+i])*32,12); for(int k=0;k<3;k++) { p.lo[k]=std::min(p.lo[k],q[k]-.05f); p.hi[k]=std::max(p.hi[k],q[k]+.05f); } }
            s.parts[at>=c[4]].push_back(p);
        }
        glBindVertexArray(s.vao[0]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[0]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(c[0])*32,v,GL_STATIC_DRAW);
        for(int k=0;k<5;k++) glEnableVertexAttribArray(k);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,32,nullptr);
        glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,32,(void*)size_t(12));
        glVertexAttribPointer(2,2,GL_UNSIGNED_SHORT,GL_TRUE,32,(void*)size_t(20));
        glVertexAttribPointer(3,4,GL_UNSIGNED_BYTE,GL_TRUE,32,(void*)size_t(24));
        glVertexAttribPointer(4,4,GL_UNSIGNED_BYTE,GL_TRUE,32,(void*)size_t(28));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(ix.size()*4),ix.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
    });
    file("ciudad_autos",0,[&](const uint8_t *d,size_t n) {   // puntos, índices, y dónde termina cada modelo
        uint32_t h[8]; memcpy(h,d,32);
        if(h[0]>65535 || h[1]>200000 || n!=32+size_t(h[0])*12+size_t(h[1])*2) { all=false; return; }
        for(int i=0;i<CITY_MODELS;i++) { s.model[i]=h[2+i]; if(s.model[i]>h[1] || (i && s.model[i]<s.model[i-1])) { all=false; return; } }
        for(size_t i=0;i<h[1];i++) { uint16_t k; memcpy(&k,d+32+size_t(h[0])*12+i*2,2); if(k>=h[0]) { all=false; return; } }
        glBindVertexArray(s.vao[2]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[2]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(h[0])*12,d+32,GL_STATIC_DRAW);
        glVertexAttribPointer(0,3,GL_SHORT,GL_TRUE,12,nullptr); glVertexAttribPointer(1,1,GL_UNSIGNED_SHORT,GL_FALSE,12,(void*)size_t(6)); glVertexAttribPointer(2,3,GL_BYTE,GL_TRUE,12,(void*)size_t(8));
        for(int k=0;k<3;k++) glEnableVertexAttribArray(k);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[3]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(h[1])*2,d+32+size_t(h[0])*12,GL_STATIC_DRAW);
        for(int v=2;v<4;v++) { glBindVertexArray(s.vao[v]); for(int k=3;k<5;k++) { glEnableVertexAttribArray(k); glVertexAttribDivisor(k,1); } }
        glBindVertexArray(0);
    });
    if(!all) return false;
    glGenTextures(7,s.tex);
    auto image=[&](int slot,const char *name,int w,int h,int bytes,GLenum inner,GLenum format,GLenum type,bool tile) {
        file(name,size_t(w)*h*bytes,[&](const uint8_t *d,size_t) {
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.tex[slot]);
            int levels=1; if(tile) while((std::max(w,h)>>levels)>0) levels++;
            glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            glTexStorage2D(GL_TEXTURE_2D,levels,inner,w,h);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,format,type,d);
            glPixelStorei(GL_UNPACK_ALIGNMENT,4);
            if(tile) glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,tile?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            if(!tile) for(GLenum wrap:{GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D,wrap,GL_CLAMP_TO_EDGE);
        });
    };
    image(0,"ciudad_sol",4096,int(c[3]),4,GL_RGB10_A2,GL_RGBA,GL_UNSIGNED_INT_2_10_10_10_REV,false);
    image(1,"ciudad_neon",4096,int(c[3]),4,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,false);
    image(2,"ciudad_carteles",1024,1024,2,GL_RG8,GL_RG,GL_UNSIGNED_BYTE,true);
    image(3,"siroco_arena",1024,1024,4,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,true);   // (las mismas nubes que Siroco)
    glBindTexture(GL_TEXTURE_2D,0);
    file("ciudad_materia",astcBytes(5),[&](const uint8_t *d,size_t) {   // (cinco materiales: relieve, aspereza y tono)
        astcTexture(s.tex[6],5,d); glBindTexture(GL_TEXTURE_2D_ARRAY,s.tex[6]);
        glTexParameterf(GL_TEXTURE_2D_ARRAY,0x84FE,2.f);   // (nítido también de costado: anisotropía 2)
        glBindTexture(GL_TEXTURE_2D_ARRAY,0);
    });
    if(!all) return false;
    // El cubo de los reflejos, y uno negro para dibujarlo (no puede leerse a sí mismo)
    for(int i=0;i<2;i++) {
        const int size=i?1:CITY_MIRROR; int levels=1; while(size>>levels) levels++;
        glBindTexture(GL_TEXTURE_CUBE_MAP,s.tex[4+i]);
        glTexStorage2D(GL_TEXTURE_CUBE_MAP,levels,GL_RGBA8,size,size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        const uint32_t black=0; if(i) for(int f=0;f<6;f++) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+f,0,0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,&black);
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP,0);
    glGenRenderbuffers(1,&s.depth); glBindRenderbuffer(GL_RENDERBUFFER,s.depth); glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,CITY_MIRROR,CITY_MIRROR); glBindRenderbuffer(GL_RENDERBUFFER,0);
    glGenFramebuffers(1,&s.fbo);
    s.solid=c[1]; s.count=c[1]+c[2]; s.failed=false;
    return true;
}
// El tránsito, una vez por cuadro: ocho carriles por la avenida, a cuatro alturas, y cuatro que cruzan. Todo vuelve a empezar
// cada 96 s sin saltos. tools/ciudad/vista.py hace la misma cuenta.
static float trafficHash(uint32_t x) { x=x*374761393u+668265263u; x=(x^(x>>13))*1274126177u; x^=x>>15; x*=2246822519u; return ((x^(x>>16))&0xffffffu)/16777216.f; }
static void traffic(App &app,const float *eye) {
    auto &s=app.ciudad;
    struct Car { float place[4],look[4]; };
    float close[4]={1e9f,1e9f,1e9f,1e9f}; int found[4]={-1,-1,-1,-1}; float where[4][3]{};
    static std::vector<Car> near_[CITY_MODELS],flat; for(auto &v:near_) v.clear(); flat.clear();
    const float t=float(app.waterTime/96000.);
    for(int id=0;id<CITY_CARS;id++) {
        const int lane=id%12; const float n=float(id/12)/30.f,h=trafficHash(id*4),tone=trafficHash(id*4+1),kind=trafficHash(id*4+2),dir=lane%2?-1.f:1.f;
        if(h>.86f) continue;   // (el tránsito no es parejo)
        Car c{}; float *p=c.place; const auto turn=[&](float a) { return a-floorf(a); };
        int model=kind<.34f?0:kind<.58f?1:kind<.74f?2:kind<.92f?3:4;
        if(lane<8) {
            static const float X[4]={6,11,7,14},Y[4]={-92,-46,19,58}; const int level=lane/2;
            if(level==2 && model==4) model=1;   // (por arriba tuyo no pasan colectivos)
            p[0]=dir*X[level]+(tone-.5f)*3; p[1]=Y[level]+(h-.5f)*7+3*sinf(t*6.2831853f*3+h*20); p[2]=turn(n+h*.022f+dir*t*(level<2?2:1))*2600-120; p[3]=dir>0?0:1;
        } else {
            const int level=(lane-8)/2; p[0]=turn(n+h*.02f+dir*t*2)*1900-950; p[1]=(level?44.f:-22.f)+(h-.5f)*4+2*sinf(t*6.2831853f*2+h*20); p[2]=(level?307.f:111.f)+dir*4; p[3]=dir>0?2:3;
        }
        c.look[0]=tone; c.look[1]=h/.86f; c.look[3]=model==3?2.f:0.f;
        const float d[3]={p[0]-eye[0],p[1]-eye[1],p[2]-eye[2]};
        const float apart=d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
        if(apart<110.f*110.f) if(const int k=int(std::max_element(close,close+4)-close);apart<close[k]) { close[k]=apart; found[k]=id; std::copy_n(p,3,where[k]); }
        if(apart>260.f*260.f) { flat.push_back(c); continue; }
        near_[model].push_back(c);
        for(int k=1;k<3;k++) { Car g=c; g.look[2]=float(k); g.look[3]=model==4?1.f:0.f; flat.push_back(g); }   // (el resplandor de los faros y de las luces de atrás)
    }
    for(auto &h:s.heard) {   // (cada uno conserva su lugar mientras siga cerca: si no, el sonido saltaría de un auto a otro)
        const int k=int(std::find(found,found+4,h.id)-found);
        if(h.id<0 || k==4) h.id=-1; else { std::copy_n(where[k],3,h.at); found[k]=-1; }
    }
    for(int k=0;k<4;k++) if(found[k]>=0) for(auto &h:s.heard) if(h.id<0) { h.id=found[k]; std::copy_n(where[k],3,h.at); break; }
    std::vector<Car> &all=near_[0]; s.many[0]=int(near_[0].size());
    for(int i=1;i<CITY_MODELS;i++) { s.many[i]=int(near_[i].size()); all.insert(all.end(),near_[i].begin(),near_[i].end()); }
    s.flat=int(flat.size()); s.firstFlat=int(all.size()); all.insert(all.end(),flat.begin(),flat.end());
    glBindBuffer(GL_ARRAY_BUFFER,s.vbo[4]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(all.size()*sizeof(Car)),all.data(),GL_STREAM_DRAW); glBindBuffer(GL_ARRAY_BUFFER,0);
}
static void trafficFrom(App &app,int first) {   // (desde qué auto leer: GLES no tiene «base instance»)
    glBindBuffer(GL_ARRAY_BUFFER,app.ciudad.vbo[4]);
    for(int k=0;k<2;k++) glVertexAttribPointer(3+k,4,GL_FLOAT,GL_FALSE,32,(void*)(size_t(first)*32+k*16));
    glBindBuffer(GL_ARRAY_BUFFER,0);
}
// Lo mismo para cada ojo y para cada cara del cubo de los reflejos (mirror): la ciudad de cerca a lejos, el cielo en los
// huecos, y encima el koi, los autos y el vidrio de la baranda
static void drawCiudad(App &app,const float *vp,const float *basis,const float *tangents,const float *eye,const float *base,float fx,float fz,bool mirror) {
    auto &s=app.ciudad;
    for(int i=0;i<4;i++) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,s.tex[i]); }
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_CUBE_MAP,s.tex[mirror?5:4]);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D_ARRAY,s.tex[6]);
    GLfloat cut[4]={0,0,0,-1};
    auto common=[&](GLuint q) {
        glUseProgram(q);
        s.sun.set(q);
        glUniform1f(glGetUniformLocation(q,"phase"),float(app.waterTime*(2.*M_PI/96000.)));
        glUniform1i(glGetUniformLocation(q,"linearOutput"),app.srgb && !mirror); glUniform1i(glGetUniformLocation(q,"envPass"),mirror);
        glUniformMatrix4fv(glGetUniformLocation(q,"vp"),1,GL_FALSE,vp);
        glUniform3fv(glGetUniformLocation(q,"base"),1,base); glUniform2f(glGetUniformLocation(q,"front"),fx,fz);
        glUniform3fv(glGetUniformLocation(q,"eye"),1,eye);
        glUniform3fv(glGetUniformLocation(q,"spill"),1,app.spill);
        const GLint at=glGetUniformLocation(q,"aperture");
        if(mirror) glUniform4f(at,0,0,0,-1); else landscapeAperture(app,at);
        if(mirror) { const float none[8]{}; glUniform4fv(glGetUniformLocation(q,"centers[0]"),2,none); } else screenEcho(app,q,5);
    };
    common(s.sky); glGetUniformfv(s.sky,glGetUniformLocation(s.sky,"aperture"),cut);
    const int k=cut[3]>-.9999f;
    glBindVertexArray(s.vao[0]);
    const float turn[16]={-fz,0,fx,0, 0,1,0,0, fx,0,fz,0, base[0],base[1],base[2],1}; float mvp[16]; mul4(vp,turn,mvp);
    for(int i=0;i<2;i++) { common(i?s.city[k]:s.here[k]); AuroraMesh::visible(s.parts[i],mvp,s.solid,[](uint32_t at,uint32_t n) { glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_INT,(void*)(size_t(at)*4)); }); }   // (la terraza, y después la ciudad que no tapa)
    if(s.firstFlat) {
        common(s.autos[k]); glBindVertexArray(s.vao[2]);
        for(int i=0,first=0;i<CITY_MODELS;first+=s.many[i++]) if(s.many[i]) {
            const uint32_t from=i?s.model[i-1]:0; trafficFrom(app,first);
            glDrawElementsInstanced(GL_TRIANGLES,GLsizei(s.model[i]-from),GL_UNSIGNED_SHORT,(void*)(size_t(from)*2),s.many[i]);
        }
    }
    glUseProgram(s.sky);
    glUniformMatrix3fv(glGetUniformLocation(s.sky,"basis"),1,GL_FALSE,basis);
    glUniform4fv(glGetUniformLocation(s.sky,"tangents"),1,tangents);
    glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    glBindVertexArray(s.vao[1]); glDrawArrays(GL_TRIANGLES,0,3);
    glDepthFunc(GL_LESS); glEnable(GL_BLEND);   // (la transparencia final de la imagen no cambia)
    common(s.koi[k]); glBlendFuncSeparate(GL_ONE,GL_SRC_ALPHA,GL_ZERO,GL_ONE); glDrawArrays(GL_TRIANGLES,0,CITY_KOI);
    common(s.car[k]); 
    if(s.flat) { glBindVertexArray(s.vao[3]); trafficFrom(app,s.firstFlat); glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,s.flat); }
    if(!mirror) {
        common(s.rail[k]); glBindVertexArray(s.vao[0]); glDrawElements(GL_TRIANGLES,GLsizei(s.count-s.solid),GL_UNSIGNED_INT,(void*)(size_t(s.solid)*4));
        common(s.tube[k]); glBindVertexArray(s.vao[1]); glBlendFuncSeparate(GL_ONE,GL_ONE,GL_ZERO,GL_ONE); glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,CITY_TUBES);
    }
    glDisable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA); glBindVertexArray(0); glDepthMask(GL_TRUE);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D_ARRAY,0);
    for(int i=6;i>=0;i--) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(i==4?GL_TEXTURE_CUBE_MAP:GL_TEXTURE_2D,0); }
}
static void ciudadDepth(float *proj) {   // (de 10 cm a 4 km: la avenida es larga)
    constexpr float n=.1f,f=4000.f; proj[10]=-(f+n)/(f-n); proj[14]=-2*f*n/(f-n);
}
/// Dibuja una cara de un cubo de reflejos, parado en eye (en metros del lugar): draw(vp,basis,tangents)
template<class D> static void cubeFace(GLuint fbo,GLuint cube,GLuint depth,int size,int face,const float *eye,void (*range)(float *),D draw) {
    // Cada cara: hacia dónde crecen sus columnas y sus filas, y hacia dónde mira (las de OpenGL)
    static const float faces[6][9]={{0,0,-1, 0,-1,0, 1,0,0},{0,0,1, 0,-1,0, -1,0,0},{1,0,0, 0,0,1, 0,1,0},{1,0,0, 0,0,-1, 0,-1,0},{1,0,0, 0,-1,0, 0,0,1},{-1,0,0, 0,-1,0, 0,0,-1}};
    const float *r=faces[face],*u=r+3,*f=r+6, tangents[4]={-1,1,-1,1};
    float proj[16]{}; proj[0]=proj[5]=1; proj[11]=-1; range(proj);
    float cam[16]={r[0],u[0],-f[0],0, r[1],u[1],-f[1],0, -r[2],-u[2],f[2],0, 0,0,0,1};   // (el mundo tiene la z al revés que la terraza)
    for(int i=0;i<3;i++) { const float *a=i==0?r:i==1?u:f; const float d=a[0]*eye[0]+a[1]*eye[1]+a[2]*eye[2]; cam[12+i]=i==2?d:-d; }
    const float basis[9]={r[0],r[1],r[2],u[0],u[1],u[2],-f[0],-f[1],-f[2]};
    float vp[16]; mul4(proj,cam,vp);
    GLint before=0,port[4]; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&before); glGetIntegerv(GL_VIEWPORT,port);
    const bool cull=glIsEnabled(GL_CULL_FACE),scissor=glIsEnabled(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_CUBE_MAP_POSITIVE_X+face,cube,0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,depth);
    glViewport(0,0,size,size);
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    draw(vp,basis,tangents);
    const GLenum gone=GL_DEPTH_ATTACHMENT; glInvalidateFramebuffer(GL_FRAMEBUFFER,1,&gone);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER,GLuint(before)); glViewport(port[0],port[1],port[2],port[3]);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_CUBE_MAP,cube); glGenerateMipmap(GL_TEXTURE_CUBE_MAP); glBindTexture(GL_TEXTURE_CUBE_MAP,0);
    if(cull) glEnable(GL_CULL_FACE);
    if(scissor) glEnable(GL_SCISSOR_TEST);
}
// Antes de los ojos, una vez por cuadro: rehace de a una las caras del cubo de los reflejos. Al llegar y al cambiar la hora,
// una por cuadro. Después, en los cuadros en que se dibuja un solo ojo (idle: la placa tiene lugar), o si pasaron 20 sin ninguno:
// antes caía en uno de cada tres, encima del dibujo entero, y ese cuadro no llegaba.
static void updateCiudad(App &app,bool idle) {
    auto &s=app.ciudad;
    if(!loadCiudad(app)) return;
    const float now=std::clamp(s.clock.value,0.f,1440.f);
    { const float x=app.headPos[0]-app.anc[0],z=app.headPos[2]-app.anc[2],at[3]={-app.fwd[2]*x+app.fwd[0]*z,1.6f,app.fwd[0]*x+app.fwd[2]*z}; traffic(app,at); }
    if(now!=s.mirrored) { s.mirrored=now; s.stale=6; }
    int face;
    if(s.stale>0) { face=s.next; s.next=(s.next+1)%6; s.stale--; }
    else {
        if(++s.wait<(idle?12:20)) return;
        s.wait=0;
        if(++s.tick%3) face=4; else { face=s.next; s.next=(s.next+1)%6; }
    }
    s.sun.update(now);
    const float eye[3]={0,1.2f,1.f},base[3]{};
    cubeFace(s.fbo,s.tex[4],s.depth,CITY_MIRROR,face,eye,ciudadDepth,[&](const float *vp,const float *basis,const float *tangents) { drawCiudad(app,vp,basis,tangents,eye,base,0,-1,true); });
}
static bool renderCiudad(App &app,const XrView &view,int eye) {
    if(!loadCiudad(app)) return false;
    float proj[16],cam[16],vp[16];
    projMatrix(view.fov,proj); ciudadDepth(proj); viewMatrix(view.pose,cam); mul4(proj,cam,vp);
    const float fx=app.fwd[0],fz=app.fwd[2],by=app.stageSpace?0.f:-1.6f;
    const auto &p=view.pose.position;
    const float x=p.x-app.anc[0],z=p.z-app.anc[2];
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    drawUnseen(app,view,eye); drawDeskHole(app,vp);
    app.ciudad.sun.update(std::clamp(app.ciudad.clock.value,0.f,1440.f));
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3) { const float rx=m[i],rz=m[i+2]; m[i]=-fz*rx+fx*rz; m[i+2]=fx*rx+fz*rz; }
    const float tangents[4]={tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp)};
    const float at[3]={-fz*x+fx*z,p.y-by,fx*x+fz*z},base[3]={app.anc[0],by,app.anc[2]};
    drawCiudad(app,vp,m,tangents,at,base,fx,fz,false);
    glDisable(GL_DEPTH_TEST);
    if(cull) glEnable(GL_CULL_FACE);
    return true;
}
