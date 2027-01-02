#pragma once
// Los lugares horneados (Órbita, el Estudio con lluvia y el Tren): una malla con su luz ya calculada en dos mapas, el de afuera y el de las
// lámparas, que se prenden y se apagan. Lo que se ve por los vidrios se calcula al dibujar, y lo pulido refleja un cubo con el lugar mismo.
// Cada lugar trae sus shaders y sus texturas; todo lo demás está acá.
struct Lugar {
    int env; const char *name,*files,*common,*skyVs,*skyFs,*vs,*fs;
    bool outside;                    // (si tiene partes del otro lado del vidrio, que llevan otro shader)
    std::vector<const char*> units;  // las texturas, en orden; la 6 es el cubo de los reflejos y la 7, los materiales
    float mirror[3];                 // desde dónde se mira para armar ese cubo
    const char *light=nullptr,*shared="";   // si cambia con la hora: su luz (scene_light.h), y lo que usan los dos shaders
};
static std::atomic<bool> placeMoving[3]{{true},{true},{true}},placeLights[3]{{true},{true},{true}};   // (Órbita, el Estudio, el Tren)
static int bakedIndex(int env) { return env==TRAIN?2:env==STUDIO?1:0; }
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativePlaceOptions(JNIEnv*,jclass,jint env,jboolean motion,jboolean lights) {
    placeMoving[bakedIndex(env)]=motion;
    placeLights[bakedIndex(env)]=lights;
}
static Sala &salaAt(App &app,int env) { return env==TRAIN?app.train:env==STUDIO?app.studio:app.orbit; }
static bool baked(int env) { return env==ORBIT_ENV || env==STUDIO || env==TRAIN; }
constexpr int SALA_MIRROR=256;
struct SalaFiles {   // lo que usa cada lugar para cargar sus texturas
    App &app; Sala &s; const char *name; bool all=true;
    template<class U> void file(const char *path,size_t want,U use) {
        const SpaceFile f(app,path); const uint8_t *d=f.data; const size_t n=f.size;
        if(d && (want?n==want:n>32)) use(d,n); else { all=false; LOGE("%s: falta %s",name,path); }
    }
    void image(int slot,const char *path,int w,int h,int levels) { file(path,astcImageBytes(w,h,levels),[&](const uint8_t *d,size_t) { astcImage(s.tex[slot],w,h,levels,d); }); }
    void materials(const char *path,int layers) {
        file(path,astcBytes(layers),[&](const uint8_t *d,size_t) {
            astcTexture(s.tex[7],layers,d); glBindTexture(GL_TEXTURE_2D_ARRAY,s.tex[7]);
            glTexParameterf(GL_TEXTURE_2D_ARRAY,0x84FE,2.f);   // (anisotropía 2)
            glBindTexture(GL_TEXTURE_2D_ARRAY,0);
        });
    }
};
static bool loadSala(App &app,const Lugar &l,void (*textures)(SalaFiles &)) {
    Sala &s=salaAt(app,l.env);
    if(s.count) return true;
    if(s.failed) return false;
    s.failed=true;
    bool all=true;
    auto program=[&](const char *vs,const char *fs,const char *extra) {
        // (se calcula con 16 bits, como la Ciudad; lo que necesita más lo pide)
        const std::string head="#version 300 es\n",sun=l.light?SceneLight::uniforms(l.light):"",v=head+sun+l.shared+vs,f=head+extra+"precision mediump float;\nprecision mediump sampler2DArray;\nprecision mediump sampler2DShadow;\n"+sun+SOFT_LOOK+l.common+fs;
        GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,f.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(p); all=false; LOGE("%s: no se pudo enlazar un programa",l.name); return GLuint(0); }
        glUseProgram(p);
        for(size_t i=0;i<l.units.size();i++) glUniform1i(glGetUniformLocation(p,l.units[i]),GLint(i));
        return p;
    };
    if(l.light) all=s.sun.build(l.light);
    s.sky=program(l.skyVs,l.skyFs,"");
    for(int cut=0;cut<2;cut++) {   // (con la perilla a medias se recorta)
        s.room[0][cut]=program(l.vs,l.fs,cut?"#define CUT\n":"");
        if(l.outside) s.room[1][cut]=program(l.vs,l.fs,cut?"#define CUT\n#define FAR\n":"#define FAR\n");
    }
    if(!all) return false;
    SalaFiles from{app,s,l.name};
    uint32_t c[8]{};   // puntos, índices, y cuántos son de adentro (los demás, del otro lado del vidrio)
    glGenVertexArrays(2,s.vao); glGenBuffers(2,s.vbo);
    from.file((std::string(l.files)+".malla").c_str(),0,[&](const uint8_t *d,size_t n) {
        memcpy(c,d,32);
        if(c[0]>1000000 || c[1]>3000000 || c[1]%3 || c[2]>c[1] || c[2]%3 || n!=32+size_t(c[0])*36+size_t(c[1])*4) { all=false; return; }
        const uint8_t *v=d+32; std::vector<uint32_t> ix(c[1]); memcpy(ix.data(),v+size_t(c[0])*36,ix.size()*4);
        for(uint32_t i:ix) if(i>=c[0]) { all=false; return; }
        if(l.env!=ORBIT_ENV) AuroraMesh::nearFirst(ix.data(),c[1],[&](uint32_t i,float *p) { memcpy(p,v+size_t(i)*36,12); });   // (Órbita ya viene en buen orden)
        for(uint32_t at=0,len;at<c[1];at+=len) {   // (tramos con su caja: ver AuroraMesh::visible)
            len=std::min(768u,(at<c[2]?c[2]:c[1])-at);
            AuroraMesh::Part p{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},at,len};
            for(uint32_t i=0;i<p.n;i++) { float q[3]; memcpy(q,v+size_t(ix[at+i])*36,12); for(int k=0;k<3;k++) { p.lo[k]=std::min(p.lo[k],q[k]-.02f); p.hi[k]=std::max(p.hi[k],q[k]+.02f); } }
            s.parts[at>=c[2]].push_back(p);
        }
        glBindVertexArray(s.vao[0]);
        glBindBuffer(GL_ARRAY_BUFFER,s.vbo[0]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(c[0])*36,v,GL_STATIC_DRAW);
        for(int k=0;k<6;k++) glEnableVertexAttribArray(k);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,36,nullptr);
        glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,36,(void*)size_t(12));
        glVertexAttribPointer(2,2,GL_UNSIGNED_SHORT,GL_TRUE,36,(void*)size_t(20));
        glVertexAttribPointer(3,4,GL_BYTE,GL_TRUE,36,(void*)size_t(24));
        glVertexAttribPointer(4,4,GL_BYTE,GL_TRUE,36,(void*)size_t(28));
        glVertexAttribPointer(5,4,GL_UNSIGNED_BYTE,GL_TRUE,36,(void*)size_t(32));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,s.vbo[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(ix.size()*4),ix.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
    });
    if(!all || !from.all) return false;
    glGenTextures(13,s.tex); glActiveTexture(GL_TEXTURE0);
    textures(from);
    if(!from.all) return false;
    for(int i=0;i<2;i++) {   // (el cubo de los reflejos, y uno negro para dibujarlo: no puede leerse a sí mismo)
        const int size=i?1:SALA_MIRROR; int levels=1; while(size>>levels) levels++;
        glBindTexture(GL_TEXTURE_CUBE_MAP,s.tex[i?12:6]); glTexStorage2D(GL_TEXTURE_CUBE_MAP,levels,GL_RGBA8,size,size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        const uint32_t black=0; if(i) for(int f=0;f<6;f++) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+f,0,0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,&black);
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP,0);
    glGenRenderbuffers(1,&s.depth); glBindRenderbuffer(GL_RENDERBUFFER,s.depth); glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,SALA_MIRROR,SALA_MIRROR); glBindRenderbuffer(GL_RENDERBUFFER,0);
    glGenFramebuffers(1,&s.fbo);
    s.count=c[1]; s.failed=false;
    return true;
}
// Lo mismo para cada ojo y para cada cara del cubo (mirror): lo de adentro, lo de afuera, y el resto en los huecos
static void drawSala(App &app,const Lugar &l,const float *vp,const float *basis,const float *tangents,const float *eye,const float *base,float fx,float fz,bool mirror) {
    Sala &s=salaAt(app,l.env); const int units=int(l.units.size());
    for(int i=0;i<units;i++) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(i==6?GL_TEXTURE_CUBE_MAP:i==7?GL_TEXTURE_2D_ARRAY:GL_TEXTURE_2D,s.tex[i==6 && mirror?12:i]); }
    auto common=[&](GLuint q) {
        glUseProgram(q);
        if(l.light) s.sun.set(q);
        glUniform1f(glGetUniformLocation(q,"fall"),s.fall);
        glUniform1f(glGetUniformLocation(q,"trip"),float(s.road*(2.*M_PI/720000.))); glUniform1f(glGetUniformLocation(q,"fast"),s.speed);
        glUniform1f(glGetUniformLocation(q,"phase"),float(s.time*(2.*M_PI/720000.))); glUniform1f(glGetUniformLocation(q,"cabin"),s.glow);
        glUniform1i(glGetUniformLocation(q,"linearOutput"),app.srgb && !mirror); glUniform1i(glGetUniformLocation(q,"envPass"),mirror);
        glUniformMatrix4fv(glGetUniformLocation(q,"vp"),1,GL_FALSE,vp);
        glUniform3fv(glGetUniformLocation(q,"base"),1,base); glUniform2f(glGetUniformLocation(q,"front"),fx,fz);
        glUniform3fv(glGetUniformLocation(q,"eye"),1,eye); glUniform3fv(glGetUniformLocation(q,"spill"),1,app.spill);
        const GLint at=glGetUniformLocation(q,"aperture");
        if(mirror) glUniform4f(at,0,0,0,-1); else landscapeAperture(app,at);
    };
    GLfloat cut[4]={0,0,0,-1};
    common(s.sky); glGetUniformfv(s.sky,glGetUniformLocation(s.sky,"aperture"),cut);
    const int k=cut[3]>-.9999f;
    glBindVertexArray(s.vao[0]);
    const float turn[16]={-fz,0,fx,0, 0,1,0,0, fx,0,fz,0, base[0],base[1],base[2],1}; float mvp[16]; mul4(vp,turn,mvp);
    for(int i=0;i<(l.outside?2:1);i++) { common(s.room[i][k]); AuroraMesh::visible(s.parts[i],mvp,s.count,[](uint32_t at,uint32_t n) { glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_INT,(void*)(size_t(at)*4)); }); }
    glUseProgram(s.sky);
    glUniformMatrix3fv(glGetUniformLocation(s.sky,"basis"),1,GL_FALSE,basis);
    glUniform4fv(glGetUniformLocation(s.sky,"tangents"),1,tangents);
    glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE);
    glBindVertexArray(s.vao[1]); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
    for(int i=units-1;i>=0;i--) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(i==6?GL_TEXTURE_CUBE_MAP:i==7?GL_TEXTURE_2D_ARRAY:GL_TEXTURE_2D,0); }
}
static void salaDepth(float *proj) {   // (de 5 cm a 400 m)
    constexpr float n=.05f,f=400.f; proj[10]=-(f+n)/(f-n); proj[14]=-2*f*n/(f-n);
}
// Antes de los ojos, una vez por cuadro: una cara del cubo por vez al llegar, al tocar las luces y al cambiar la hora; después nada cambia
static void updateSala(App &app,const Lugar &l) {
    Sala &s=salaAt(app,l.env);
    if(!s.count) return;
    if(fabsf(s.glow-s.mirrored)>.04f) { s.mirrored=s.glow; s.stale=6; }
    if(s.stale<=0 || s.undone>0) return;
    const float base[3]{};
    cubeFace(s.fbo,s.tex[6],s.depth,SALA_MIRROR,--s.stale,l.mirror,salaDepth,[&](const float *vp,const float *basis,const float *tangents) { drawSala(app,l,vp,basis,tangents,l.mirror,base,0,-1,true); });
}
static void renderSala(App &app,const Lugar &l,const XrView &view,int eye) {
    float proj[16],cam[16],vp[16];
    projMatrix(view.fov,proj); salaDepth(proj); viewMatrix(view.pose,cam); mul4(proj,cam,vp);
    const float by=app.stageSpace?0.f:-1.6f; float ax,az,fx,fz; placeFrame(app,l.env,ax,az,fx,fz);
    const auto &p=view.pose.position;
    const float x=p.x-ax,z=p.z-az;
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    drawUnseen(app,view,eye); drawDeskHole(app,vp);
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3) { const float rx=m[i],rz=m[i+2]; m[i]=-fz*rx+fx*rz; m[i+2]=fx*rx+fz*rz; }
    const float tangents[4]={tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp)};
    const float at[3]={-fz*x+fx*z,p.y-by,fx*x+fz*z},base[3]={ax,by,az};
    drawSala(app,l,vp,m,tangents,at,base,fx,fz,false);
    glDisable(GL_DEPTH_TEST);
    if(cull) glEnable(GL_CULL_FACE);
}
constexpr int SUN_SHADOW=1024;
// Los paisajes por capas (el jardín del Estudio, las tiras del Tren) se guardan sin la luz del momento: se les pone aparte, cuando
// cambia la hora, y lo que se ve sale ya hecho. Y la sombra de los marcos: el lugar entero, visto desde el sol
static void sunShadow(GLuint t) {
    glBindTexture(GL_TEXTURE_2D,t); glTexStorage2D(GL_TEXTURE_2D,1,GL_DEPTH_COMPONENT16,SUN_SHADOW,SUN_SHADOW);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D,0);
}
static void dressPrograms(SalaFiles &f,const char *name,const char *light,const char *sun,const char *layerVs,const char *layerFs,const char *sunVs,const char *sunFs) {
    const std::string head="#version 300 es\nprecision highp float;\n"+SceneLight::uniforms(light)+sun;
    const char *src[2][2]={{layerVs,layerFs},{sunVs,sunFs}};
    for(int i=0;i<2;i++) {
        const std::string v=head+src[i][0],q=head+(i?"":SOFT_LOOK+std::string("out vec4 color;\n"))+src[i][1];
        const GLuint a=compileShader(GL_VERTEX_SHADER,v.c_str()),b=compileShader(GL_FRAGMENT_SHADER,q.c_str()),p=glCreateProgram();
        glAttachShader(p,a); glAttachShader(p,b); glLinkProgram(p); glDeleteShader(a); glDeleteShader(b);
        GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok); if(!ok) { f.all=false; LOGE("%s: no se pudo enlazar un programa",name); }
        f.s.dress[i]=p;
    }
}
struct DressState {   // deja el dibujo como estaba
    GLint before=0,port[4]; bool cull,scissor;
    explicit DressState(Sala &s) : cull(glIsEnabled(GL_CULL_FACE)),scissor(glIsEnabled(GL_SCISSOR_TEST)) {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&before); glGetIntegerv(GL_VIEWPORT,port);
        glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
        if(!s.dressFbo[0]) glGenFramebuffers(2,s.dressFbo);
    }
    ~DressState() {
        glBindFramebuffer(GL_FRAMEBUFFER,GLuint(before)); glViewport(port[0],port[1],port[2],port[3]);
        if(cull) glEnable(GL_CULL_FACE);
        if(scissor) glEnable(GL_SCISSOR_TEST);
    }
};
static void castSun(Sala &s) {
    glBindFramebuffer(GL_FRAMEBUFFER,s.dressFbo[1]); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,s.tex[10],0);
    const GLenum none=GL_NONE; glDrawBuffers(1,&none);
    glViewport(0,0,SUN_SHADOW,SUN_SHADOW); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glUseProgram(s.dress[1]); s.sun.set(s.dress[1]); glBindVertexArray(s.vao[0]); glDrawElements(GL_TRIANGLES,GLsizei(s.count),GL_UNSIGNED_INT,nullptr); glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}
// (con el programa y el destino ya puestos) La capa k, con lo que alumbra en ella
static void dressLayer(Sala &s,int k) {
    glUniform1i(glGetUniformLocation(s.dress[0],"layer_"),k); glUniform1i(glGetUniformLocation(s.dress[0],"plateMap"),0); glUniform1i(glGetUniformLocation(s.dress[0],"shineMap"),1);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,s.plain[4]); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.plain[k]);
    glBindVertexArray(s.vao[1]); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,0); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,0);
}
