#pragma once
#include "vrtice_scene.h"
#include "vrtice_glsl.h"
#include <memory>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace vrtice {
struct Session {
    Scan scan;
    Pair frame;
    std::atomic<bool> active{false},busy{false};
    std::atomic<int> reason{0};
    double next=0,until=0,delay=0;
    XrVector3f origin{};   // (el cuello, al empezar: girar la cabeza no lo mueve)
    uint32_t last=0;
    // La guía: desde qué lugar se saca ahora, qué puntos ya están, cuál estás mirando y desde cuándo estás quieto
    int place=0;
    std::vector<char> done=std::vector<char>(aims(0).size(),0);
    int count=0,aim=-1;
    float steady=0,look[3]{};
    float away[3]{};   // (cuánto te falta moverte: derecha, arriba, adelante. En cero, ya estás)
    double lookAt=0,since=0;
    bool started=false,finished=false;
    float heading=0;
    // Las fotos van a un archivo: son hasta 420 MB
    std::vector<Photo> shots;
    int fd=-1,front=-1;
    bool check=false;   // (al continuar, primero otra foto del frente: si el juego se movió, las dos tandas no encajan)
    ~Session(){ if(fd>=0)close(fd); }
};
static std::shared_ptr<Session> current;
static std::atomic<bool> enabled{false};
static std::mutex uploadLock;
static std::vector<uint32_t> pending;
static Scene ready;
static int pendingId=-1;
static std::string folder;
static std::atomic<int> building{0},total{1};
static std::atomic<int> queued{-1};
static std::mutex gate;
static void pause(int why){
    auto s=std::atomic_load(&current);
    if(s && s->active.exchange(false))s->reason=why;
    enabled=false;
}
static View camera(const EyeSnap &eye){
    View v{};
    const float x[]={1,0,0},y[]={0,1,0},z[]={0,0,-1};
    rotate(eye.pose.orientation,x,v.right);
    rotate(eye.pose.orientation,y,v.up);
    rotate(eye.pose.orientation,z,v.forward);
    v.l=tanf(eye.fov.angleLeft); v.r=tanf(eye.fov.angleRight);
    v.b=tanf(eye.fov.angleDown); v.t=tanf(eye.fov.angleUp);
    return v;
}
// Render-thread only. The scratch framebuffer never sees passthrough, UI or hands.
static std::shared_ptr<Session> begin(App &app,bool eligible){
    if(!enabled.load())return {};
    std::unique_lock<std::mutex> lock(gate,std::try_to_lock);
    if(!lock.owns_lock())return {};
    auto s=std::atomic_load(&current);
    if(!s || !s->active || s->busy || g_gameMenu)return {};
    if(!eligible){pause(3);return {};}
    double t=nowMs();
    if(!s->until){
        s->next=t+s->delay;
        s->until=s->next+900000;
    }
    if(t>s->until || s->finished){pause(1);return {};}
    if(!app.vrtMatched || !app.shown.id || app.shown.id==s->last || t-app.shown.at>350)return {};
    s->last=app.shown.id;
    for(int i=0;i<2;i++){
        s->frame.eye[i]=camera(app.shown.eye[i]);
        if(!s->frame.eye[i].valid())return {};
    }
    const float *f=s->frame.eye[0].forward;
    // Se saca la foto con la cabeza quieta y mirando un punto: en movimiento salía corrida y borrosa
    const float turned=acosf(std::clamp(f[0]*s->look[0]+f[1]*s->look[1]+f[2]*s->look[2],-1.f,1.f));
    const double dt=std::clamp(t-s->lookAt,1.,100.);
    std::copy_n(f,3,s->look); s->lookAt=t;
    if(!s->started)s->heading=atan2f(f[0],-f[2]);
    const float hs=sinf(s->heading),hc=cosf(s->heading);
    const auto &l=app.shown.eye[0].pose.position,&r=app.shown.eye[1].pose.position; const float *up=s->frame.eye[0].up;
    const XrVector3f neck{(l.x+r.x)/2-f[0]*.09f-up[0]*.07f,(l.y+r.y)/2-f[1]*.09f-up[1]*.07f,(l.z+r.z)/2-f[2]*.09f-up[2]*.07f};
    bool there=true;
    if(s->started){
        const auto &p=STATIONS[s->place]; const auto &o=s->origin;
        const float g[3]={o.x+hc*p.x+hs*p.z-neck.x,o.y-neck.y,o.z+hs*p.x-hc*p.z-neck.z};
        there=dot3(g,g)<(s->away[0]||s->away[1]||s->away[2]?.05f*.05f:.10f*.10f);
        const float n=std::max(.1f,hypotf(f[0],f[2])),fx=f[0]/n,fz=f[2]/n;   // (para el cartel, según hacia dónde mirás ahora)
        s->away[0]=there?0:-g[0]*fz+g[2]*fx; s->away[1]=there?0:g[1]; s->away[2]=there?0:g[0]*fx+g[2]*fz;
    }
    s->aim=-1;
    float closest=.982f;   // (a menos de 11°)
    if(there)for(size_t i=0;i<s->done.size();i++)if(s->check?!i:!s->done[i]){
        auto d=direction(aims(s->place)[i],s->heading);
        const float k=d[0]*f[0]+d[1]*f[1]+d[2]*f[2];
        if(k>closest){closest=k;s->aim=int(i);}
    }
    const bool still=turned/dt<.0004f;   // (menos de 23° por segundo)
    if(t<s->next || s->aim<0 || !still){s->since=t;s->steady=0;return {};}
    s->steady=float(std::min(1.,(t-s->since)/350.));
    if(s->steady<1)return {};
    if(!s->started){
        struct statvfs disk{};
        if(statvfs(folder.c_str(),&disk) || uint64_t(disk.f_bavail)*disk.f_frsize<700ull<<20){pause(7);return {};}
        const std::string path=folder+"/vrtice.fotos";
        s->fd=open(path.c_str(),O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC,0600); unlink(path.c_str());   // (sin nombre: se borra solo al cerrarlo)
        if(s->fd<0){pause(7);return {};}
        s->origin=neck;s->started=true;
    }
    s->since=t; s->steady=0;
    s->busy=true;
    return s;
}
// Los puntos que faltan, sobre el video del juego y después de copiarlo: se ven, pero nunca salen en la captura.
static void drawGuide(App &app,const EyeSnap &eye){
    auto s=std::atomic_load(&current);
    if(!s || !s->active || g_gameMenu)return;
    static GLuint prog=0; static GLint uAt=-1,uSize=-1,uKind=-1,uTurn=-1,uFill=-1,uLin=-1; static bool failed=false;
    if(failed)return;
    if(!prog){
        const char *vs="#version 300 es\nuniform vec2 at,size;out vec2 q;void main(){q=vec2(float((gl_VertexID&1)*2-1),float((gl_VertexID>>1)*2-1));gl_Position=vec4(at+q*size,0.,1.);}";
        const char *fs="#version 300 es\nprecision highp float;in vec2 q;uniform int kind;uniform float turn,fill;uniform bool lin;out vec4 color;\n"
            "void main(){float d=length(q),w=fwidth(d)*1.2;vec3 amber=vec3(1.,.70,.28);float a=0.,shade=0.;\n"
            " if(kind==0){a=1.-smoothstep(.34-w,.34,d);a=max(a*.9,smoothstep(.60-w,.60,d)*(1.-smoothstep(.70-w,.70,d)));shade=(1.-smoothstep(.70,.98,d))*.35;}\n"          // un punto que falta
            " else if(kind==1){float ring=smoothstep(.76-w,.76,d)*(1.-smoothstep(.94-w,.94,d));float arc=fract(atan(q.x,q.y)/6.2831853+1.);\n"
            "  a=ring*(arc<fill?1.:.30);shade=ring*.3;if(arc>=fill)amber=vec3(1.);}\n"                                                                                     // adonde mirás, y cuánto falta
            " else{float c=cos(turn),s=sin(turn);vec2 p=vec2(c*q.x+s*q.y,-s*q.x+c*q.y);float e=.55-p.x-abs(p.y)*1.1;a=smoothstep(0.,w,e)*(1.-smoothstep(.30,.30+w,e))*step(abs(p.y),.8);}\n" // hacia dónde girar
            " a*=.95;color=vec4(lin?pow(amber,vec3(2.2)):amber,1.)*a;color.a=max(a,shade);}";
        GLuint v=compileShader(GL_VERTEX_SHADER,vs),f=compileShader(GL_FRAGMENT_SHADER,fs);
        prog=glCreateProgram(); glAttachShader(prog,v); glAttachShader(prog,f); glLinkProgram(prog); glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(prog,GL_LINK_STATUS,&ok);
        if(!ok){failed=true;return;}
        uAt=glGetUniformLocation(prog,"at");uSize=glGetUniformLocation(prog,"size");uKind=glGetUniformLocation(prog,"kind");
        uTurn=glGetUniformLocation(prog,"turn");uFill=glGetUniformLocation(prog,"fill");uLin=glGetUniformLocation(prog,"lin");
    }
    const View v=camera(eye);
    if(!v.valid() || !s->lookAt)return;
    glBindVertexArray(0);
    glUseProgram(prog); glUniform1i(uLin,app.srgb);
    glEnable(GL_BLEND); glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    auto put=[&](float x,float y,float r,int kind,float turn=0,float fill=0){
        glUniform2f(uAt,(x-v.l)/(v.r-v.l)*2-1,(y-v.b)/(v.t-v.b)*2-1);
        glUniform2f(uSize,r/(v.r-v.l)*2,r/(v.t-v.b)*2);
        glUniform1i(uKind,kind);glUniform1f(uTurn,turn);glUniform1f(uFill,fill);
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    };
    const float *go=s->away;
    if(go[0]||go[1]||go[2]){   // (primero, llevar la cabeza a su lugar: el cartel dice para dónde y cuánto)
        const float n=hypotf(go[0],go[1]); put(0,0,.075f,1,0,0);
        if(n>.04f)put(go[0]/n*.24f,go[1]/n*.24f,.10f,2,atan2f(go[1],go[0]));
        glDisable(GL_BLEND); return;
    }
    float nearest=-2,ax=0,ay=0;
    bool any=false;
    const auto &list=aims(s->place);   // (el hilo que guarda la foto puede estar pasando al lugar siguiente)
    for(size_t i=0;i<std::min(list.size(),s->done.size());i++)if(s->check?!i:!s->done[i]){
        auto d=direction(list[i],s->heading);
        auto dot=[&](const float *p){return p[0]*d[0]+p[1]*d[1]+p[2]*d[2];};
        const float z=dot(v.forward),x=dot(v.right),y=dot(v.up);
        if(z>nearest){nearest=z;ax=x;ay=y;}
        if(z<.35f)continue;
        put(x/z,y/z,.052f,0);
        if(z>.85f)any=true;
    }
    put(0,0,.075f,1,0,s->steady);
    const float l=hypotf(ax,ay);
    if(!any && l>1e-3f)put(ax/l*.24f,ay/l*.24f,.07f,2,atan2f(ay,ax));   // (la flecha, hacia el punto más cercano)
    glDisable(GL_BLEND);
}
static bool copyEye(App &app,Session &s,int eye,GLuint source,int w,int h){
    auto &g=app.vrt;
    if(!g.fbo){
        glGenFramebuffers(1,&g.fbo);
        glGenRenderbuffers(1,&g.rb);
        glBindRenderbuffer(GL_RENDERBUFFER,g.rb);
        glRenderbufferStorage(GL_RENDERBUFFER,app.srgb?GL_SRGB8_ALPHA8:GL_RGBA8,S,S);
        glBindRenderbuffer(GL_RENDERBUFFER,0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,g.fbo);
        glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,g.rb);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,g.fbo);
    bool ok=glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
    if(ok){
        glBindFramebuffer(GL_READ_FRAMEBUFFER,source);
        glBlitFramebuffer(0,0,w,h,0,0,S,S,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,g.fbo);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        glReadPixels(0,0,S,S,GL_RGBA,GL_UNSIGNED_BYTE,s.frame.pixels[eye].data());
        ok=glGetError()==GL_NO_ERROR;
    }
    glBindFramebuffer(GL_FRAMEBUFFER,source);
    return ok;
}
static void complete(App &app,const std::shared_ptr<Session>& s){
    const int aim=s->aim,place=s->place; const bool check=s->check; s->aim=-1;
    const EyeSnap eyes[2]={app.shown.eye[0],app.shown.eye[1]};
    std::thread([=]{
        std::vector<uint8_t> bytes(Photo::BYTES*2);
        Photo shot[2];
        for(int e=0;e<2;e++){
            const auto &p=eyes[e].pose.position;
            shot[e]={s->frame.eye[e],{p.x,p.y,p.z},place,&bytes[Photo::BYTES*e],nullptr};
            pack(s->frame.pixels[e].data(),&bytes[Photo::BYTES*e]);
        }
        const auto at=[](size_t i){return off_t(i*Photo::BYTES);};
        if(check && s->front>=0){
            std::vector<uint8_t> old(size_t(S)*S); Photo was=s->shots[s->front]; was.y=old.data();
            const bool same=pread(s->fd,old.data(),old.size(),at(s->front))==ssize_t(old.size()) && alike(was,shot[0])>.45f;
            if(!same){pause(6);s->busy=false;return;}
        }
        s->check=false;
        if(aim>=0 && !s->done[aim]){
            const size_t n=s->shots.size();
            if(pwrite(s->fd,bytes.data(),bytes.size(),at(n))!=ssize_t(bytes.size())){pause(7);s->busy=false;return;}
            if(!aim)s->front=int(n);
            for(auto &p:shot){p.y=nullptr;s->shots.push_back(p);}
            if(!place)s->scan.add(s->frame);
            s->done[aim]=1;
            if(++s->count>=int(s->done.size())){
                if(place+1<PLACES){s->place=place+1;s->done.assign(aims(place+1).size(),0);s->count=0;}
                else s->finished=true;
            }
        }
        s->busy=false;
    }).detach();
}
// Arma el lugar en 3D con las fotos (uno o dos minutos) y lo agrega al archivo, después del encabezado que escribió Java
static bool store(Session &s,const char *path){
    const size_t n=s.shots.size(),size=n*Photo::BYTES;
    if(!n)return false;
    auto *map=static_cast<uint8_t*>(mmap(nullptr,size,PROT_READ,MAP_SHARED,s.fd,0));
    if(map==MAP_FAILED)return false;
    Builder b; b.photos=s.shots; b.heading=s.heading; b.progress=&building; b.threads=4;
    for(size_t i=0;i<n;i++){b.photos[i].y=map+i*Photo::BYTES;b.photos[i].uv=b.photos[i].y+size_t(S)*S;}
    int places=0; for(int p=0;p<PLACES;p++)for(auto &q:b.photos)if(q.place==p){places++;break;}
    building=0; total=places*40;
    Scene out; std::thread([&]{setpriority(PRIO_PROCESS,0,10);out=b.build();}).join();   // (con menos prioridad que el juego; los hilos que abre la heredan)
    munmap(map,size);
    FILE *f=fopen(path,"ab"); if(!f)return false;
    const uint32_t head[6]={uint32_t(out.verts.size()),uint32_t(out.index.size()),uint32_t(out.parts[0].size()),uint32_t(out.parts[1].size()),uint32_t(out.parts[2].size()),Scene::TEX};
    bool ok=fwrite(head,4,6,f)==6;
    for(auto &p:out.parts)ok=ok && fwrite(p.data(),sizeof(Range),p.size(),f)==p.size();
    ok=ok && fwrite(out.verts.data(),sizeof(Vert),out.verts.size(),f)==out.verts.size() && fwrite(out.index.data(),4,out.index.size(),f)==out.index.size()
        && fwrite(out.tex.data(),4,out.tex.size(),f)==out.tex.size() && !fflush(f) && !fsync(fileno(f));
    return !fclose(f) && ok;
}
static bool fetch(const char *path,long from,Scene &s){
    FILE *f=fopen(path,"rb"); if(!f)return false;
    struct stat st{}; uint32_t h[6];
    bool ok=!fstat(fileno(f),&st) && !fseek(f,from,SEEK_SET) && fread(h,4,6,f)==6 && h[5]==Scene::TEX
        && uint64_t(st.st_size)==uint64_t(from)+24+(uint64_t(h[2])+h[3]+h[4])*sizeof(Range)+uint64_t(h[0])*sizeof(Vert)+uint64_t(h[1])*4+uint64_t(Scene::TEX)*Scene::TEX*4;
    if(ok){
        for(int g=0;g<3;g++){s.parts[g].resize(h[2+g]);ok=ok && fread(s.parts[g].data(),sizeof(Range),h[2+g],f)==h[2+g];}
        s.verts.resize(h[0]);s.index.resize(h[1]);s.tex.resize(size_t(Scene::TEX)*Scene::TEX);
        ok=ok && fread(s.verts.data(),sizeof(Vert),h[0],f)==h[0] && fread(s.index.data(),4,h[1],f)==h[1] && fread(s.tex.data(),4,s.tex.size(),f)==s.tex.size();
        for(uint32_t i:s.index)ok&=i<h[0];
        for(auto &g:s.parts)for(auto &p:g)ok&=p.at<=h[1] && p.n<=h[1]-p.at;
    }
    fclose(f); return ok;
}
static void forget(App &app){
    auto &g=app.vrt;
    if(g.tex)glDeleteTextures(1,&g.tex);
    if(g.vao){glDeleteVertexArrays(1,&g.vao);glDeleteBuffers(2,g.vbo);}
    g.tex=g.vao=g.vbo[0]=g.vbo[1]=0; g.id=-1; g.solid=false; for(auto &p:g.parts)p.clear();
}
static void upload(App &app,const Scene &s){
    auto &g=app.vrt;
    glGenTextures(1,&g.tex); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,g.tex);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,Scene::TEX,Scene::TEX);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,Scene::TEX,Scene::TEX,GL_RGBA,GL_UNSIGNED_BYTE,s.tex.data());
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1,&g.vao); glGenBuffers(2,g.vbo); glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER,g.vbo[0]); glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(s.verts.size()*sizeof(Vert)),s.verts.data(),GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(Vert),nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1,2,GL_UNSIGNED_SHORT,GL_TRUE,sizeof(Vert),(void*)12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2,2,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(Vert),(void*)16);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,g.vbo[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER,GLsizeiptr(s.index.size()*4),s.index.data(),GL_STATIC_DRAW);
    glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER,0);
    for(int i=0;i<3;i++)for(auto &p:s.parts[i])g.parts[i].push_back({{p.lo[0],p.lo[1],p.lo[2]},{p.hi[0],p.hi[1],p.hi[2]},p.at,p.n});
    g.solid=true;
}
static GLuint link(const std::string &vs,const std::string &fs){
    GLuint v=compileShader(GL_VERTEX_SHADER,vs.c_str()),f=compileShader(GL_FRAGMENT_SHADER,fs.c_str()),p=glCreateProgram();
    glAttachShader(p,v); glAttachShader(p,f); glLinkProgram(p); glDeleteShader(v); glDeleteShader(f);
    GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok){glDeleteProgram(p);LOGE("VRtice: no se pudo enlazar un programa");p=0;}
    return p;
}
// Un lugar en 3D: la cabeza se mueve de verdad adentro, hasta 45 cm del centro (más lejos ya no hay fotos)
static bool drawScene(App &app,const XrView &view,int eye){
    auto &g=app.vrt;
    static GLuint prog[3]{}; static bool failed=false;
    if(failed)return false;
    if(!prog[0]){
        const std::string head="#version 300 es\n";
        prog[0]=link(head+VRTICE_VS,head+VRTICE_FS); prog[1]=link(head+VRTICE_VS,head+"#define CUT\n"+VRTICE_FS); prog[2]=link(head+VRTICE_BACK_VS,head+VRTICE_BACK_FS);
        if(!prog[0] || !prog[1] || !prog[2]){failed=true;return false;}
    }
    const float fx=app.fwd[0],fz=app.fwd[2];
    float o[3]={app.headPos[0]-app.anc[0]-g.base[0],app.headPos[1]-g.base[1],app.headPos[2]-app.anc[2]-g.base[2]};
    if(fabsf(o[1])>.4f){g.base[1]=app.headPos[1];o[1]=0;}   // (te paraste o te sentaste)
    const float l=sqrtf(dot3(o,o)),back=l>.45f?1-(.45f+.15f*tanhf((l-.45f)/.15f))/l:0;
    const float at[3]={app.anc[0]+g.base[0]+o[0]*back,g.base[1]+o[1]*back,app.anc[2]+g.base[2]+o[2]*back};
    float proj[16],cam[16],vp[16],mvp[16];
    projMatrix(view.fov,proj); viewMatrix(view.pose,cam);
    proj[10]=-(400.f+.05f)/(400.f-.05f); proj[14]=-2*400.f*.05f/(400.f-.05f);   // (lo más lejano está a 300 m)
    mul4(proj,cam,vp);
    const float turn[16]={-fz,0,fx,0, 0,1,0,0, fx,0,fz,0, at[0],at[1],at[2],1};
    mul4(vp,turn,mvp);
    glDisable(GL_BLEND); glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    drawUnseen(app,view,eye); drawDeskHole(app,vp);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,g.tex); glBindVertexArray(g.vao);
    for(int i=0;i<3;i++){   // lo entero, los bordes recortados y los puentes
        if(g.parts[i].empty())continue;
        const GLuint q=prog[i==1]; glUseProgram(q);
        glUniformMatrix4fv(glGetUniformLocation(q,"vp"),1,GL_FALSE,mvp); glUniform1i(glGetUniformLocation(q,"linearOutput"),app.srgb);
        AuroraMesh::visible(g.parts[i],mvp,~0u,[](uint32_t from,uint32_t n){glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_INT,(void*)(size_t(from)*4));});
    }
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3){const float x=m[i],z=m[i+2];m[i]=-fz*x+fx*z;m[i+2]=fx*x+fz*z;}
    glUseProgram(prog[2]);
    glUniformMatrix3fv(glGetUniformLocation(prog[2],"basis"),1,GL_FALSE,m); glUniform1i(glGetUniformLocation(prog[2],"linearOutput"),app.srgb);
    glUniform4f(glGetUniformLocation(prog[2],"tangents"),tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    glDepthFunc(GL_EQUAL); glDepthMask(GL_FALSE); glDrawArrays(GL_TRIANGLES,0,3);
    glDepthFunc(GL_LESS); glDepthMask(GL_TRUE); glDisable(GL_DEPTH_TEST);
    glBindVertexArray(0); glBindTexture(GL_TEXTURE_2D,0);
    if(cull)glEnable(GL_CULL_FACE);
    return true;
}
static bool draw(App &app,const XrView &view,int eye,int id){
    auto &g=app.vrt;
    if(queued==id){
        std::lock_guard<std::mutex> lock(uploadLock);
        const auto here=[&]{g.base[0]=app.headPos[0]-app.anc[0];g.base[1]=app.headPos[1];g.base[2]=app.headPos[2]-app.anc[2];};
        if(pendingId==id && !ready.tex.empty()){
            forget(app); upload(app,ready); here();
            ready=Scene{}; g.id=id; pendingId=-1; queued=-1;
        }else if(pendingId==id && (pending.size()==2*N || pending.size()==N/2)){
            forget(app); glGenTextures(1,&g.tex);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D,g.tex);
            g.relief=pending.size()==2*N;   // (los de antes: la mitad de tamaño y sin distancias)
            const int k=g.relief?1:2;
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,W/k,2*H/k,0,GL_RGBA,GL_UNSIGNED_BYTE,pending.data());
            here();
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            g.id=id;
            std::vector<uint32_t>().swap(pending);
            pendingId=-1; queued=-1;
        }
    }
    if(g.id!=id || !g.tex)return false;
    if(g.solid)return drawScene(app,view,eye);
    // Los guardados antes de que VRtice armara el lugar en 3D: una panorámica por ojo
    if(!g.program){
        const char *vs=R"(#version 300 es
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main(){
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,0.,1.);
})";
        const char *fs=R"(#version 300 es
precision highp float;
in highp vec3 ray;
uniform highp sampler2D scan;
uniform int eye;
uniform bool linearOutput,relief;
uniform vec3 offset;   // cuánto te corriste del lugar de la captura
out vec4 color;
vec4 look(vec3 d){
    float u=.5+atan(d.x,d.z)*.159154943;
    float v=clamp(.5+asin(clamp(d.y,-1.,1.))*.318309886,.0005,.9995);
    return texture(scan,vec2(u,(float(eye)+v)*.5));
}
void main(){
    vec3 d=normalize(ray);
    vec4 c=look(d);
    if(relief){
        // Dónde corta este rayo la forma del lugar: al moverte, lo cercano se corre más que lo lejano
        if(dot(offset,offset)>1e-6){
            float along=dot(offset,d),side=dot(offset,offset)-along*along;
            vec3 p=d;
            for(int i=0;i<5;i++){
                float dist=min(60.,.5*254./max(1.,c.a*255.-1.));
                float t=sqrt(max(.01,dist*dist-side))-along;
                p=normalize(offset+d*t);
                c=look(p);
            }
        }
    }else c.rgb+=(1.-c.a)*vec3(.055,.048,.041);
    color=vec4(linearOutput?pow(c.rgb,vec3(2.2)):c.rgb,1.);
})";
        GLuint v=compileShader(GL_VERTEX_SHADER,vs),f=compileShader(GL_FRAGMENT_SHADER,fs);
        g.program=glCreateProgram();
        glAttachShader(g.program,v); glAttachShader(g.program,f); glLinkProgram(g.program);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(g.program,GL_LINK_STATUS,&ok);
        if(!ok){glDeleteProgram(g.program);g.program=0;return false;}
        g.basis=glGetUniformLocation(g.program,"basis");
        g.tan=glGetUniformLocation(g.program,"tangents");
        g.eye=glGetUniformLocation(g.program,"eye");
        g.linear=glGetUniformLocation(g.program,"linearOutput");
        g.offset=glGetUniformLocation(g.program,"offset");
        g.hasRelief=glGetUniformLocation(g.program,"relief");
    }
    float m[9]; quatToMat(view.pose.orientation,m);
    for(int i=0;i<9;i+=3){
        float x=m[i],z=m[i+2];
        m[i]=-app.fwd[2]*x+app.fwd[0]*z;
        m[i+2]=app.fwd[0]*x+app.fwd[2]*z;
    }
    glDisable(GL_BLEND);glDisable(GL_DEPTH_TEST);
    glUseProgram(g.program);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,g.tex);
    glUniformMatrix3fv(g.basis,1,GL_FALSE,m);
    glUniform4f(g.tan,tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    {
        float o[]={app.headPos[0]-app.anc[0]-g.base[0],app.headPos[1]-g.base[1],app.headPos[2]-app.anc[2]-g.base[2]};
        if(fabsf(o[1])>.4f){g.base[1]=app.headPos[1];o[1]=0;}   // (te paraste o te sentaste)
        const float l=sqrtf(dot3(o,o)),k=l>1e-4f?.3f*tanhf(l/.3f)/l:0;   // (hasta 30 cm: más lejos se vería lo que nadie capturó)
        glUniform3f(g.offset,(-app.fwd[2]*o[0]+app.fwd[0]*o[2])*k,o[1]*k,(app.fwd[0]*o[0]+app.fwd[2]*o[2])*k);
        glUniform1i(g.hasRelief,g.relief);
    }
    glUniform1i(g.eye,eye);glUniform1i(g.linear,app.srgb);
    glBindVertexArray(0);glDrawArrays(GL_TRIANGLES,0,3);glBindTexture(GL_TEXTURE_2D,0);
    return true;
}
}

// 0 status, 1 start/continue, 2 pause, 3 discard, 4 delayed start. All UI calls are serialized.
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VRtice_control(JNIEnv*,jclass,jint op){
    using namespace vrtice;
    std::lock_guard<std::mutex> lock(gate);
    if(op==3){
        pause(0);
        std::atomic_store(&current,std::shared_ptr<Session>());
        return -1;
    }
    if(op==2)pause(0);
    auto s=std::atomic_load(&current);
    if(op==1 || op==4){
        if(!s){
            s=std::make_shared<Session>();
            std::atomic_store(&current,s);
        }
        if(!s->busy && !s->active){
            s->until=0;s->delay=op==4?8000:0;s->reason=0;s->check=s->front>=0;
            s->active=true;enabled=true;
        }
    }
    if(!s)return -1;
    if(s->busy)return -2;
    auto &a=s->scan;
    int row=int(std::max_element(a.gaps.begin(),a.gaps.end())-a.gaps.begin());
    return a.coverage+1000*int(s->shots.size()/2)+100000*row+1000000*s->reason.load();
}
// Para el cartel: bit 0 capturando · 1–7 hechos · 8–14 en total · 15–20 segundos para empezar · 21 mirando un punto (−1: nada)
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VRtice_guide(JNIEnv*,jclass){
    using namespace vrtice;
    std::lock_guard<std::mutex> lock(gate);
    auto s=std::atomic_load(&current);
    if(!s)return -1;
    const int wait=s->active && s->until?std::clamp(int(ceil((s->next-nowMs())/1000)),0,60):0;
    return (s->active?1:0)|s->count<<1|int(s->done.size())<<8|wait<<15|(s->aim>=0?1:0)<<21;
}
extern "C" JNIEXPORT jintArray JNICALL
Java_org_questvrbridge_client_VRtice_preview(JNIEnv *env,jclass){
    using namespace vrtice;
    std::lock_guard<std::mutex> lock(gate);
    auto s=std::atomic_load(&current);
    if(!s || s->busy || s->active || !s->scan.pairs)return nullptr;
    std::vector<jint> pixels(256*128);
    auto &map=s->scan.map;
    for(int i=0;i<256*128;i++){
        int j=((127-i/256)*(H/128)+H/256)*W+(i%256)*(W/256)+W/512;
        unsigned c=map[j];
        pixels[i]=c && map[N+j] ? 0xff000000|((c&255)<<16)|(c&65280)|((c>>16)&255):0xff302922;
    }
    auto a=env->NewIntArray(pixels.size());
    if(a)env->SetIntArrayRegion(a,0,pixels.size(),pixels.data());
    return a;
}
// Para el cartel: bits 0–2, el lugar (0: el del comienzo) · 3–5, para dónde moverse (1 derecha, 2 izquierda, 3 adelante,
// 4 atrás, 5 arriba, 6 abajo; 0: ya estás) · desde el 6, cuántos centímetros
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VRtice_place(JNIEnv*,jclass){
    using namespace vrtice;
    std::lock_guard<std::mutex> lock(gate);
    auto s=std::atomic_load(&current);
    if(!s)return 0;
    int k=0; for(int i=1;i<3;i++)if(fabsf(s->away[i])>fabsf(s->away[k]))k=i;
    const float v=s->away[k]; const int dir=v==0?0:(k==0?1:k==1?5:3)+(v<0);
    return s->place|dir<<3|int(fabsf(v)*100+.5f)<<6;
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VRtice_folder(JNIEnv *env,jclass,jstring path){
    const char *p=env->GetStringUTFChars(path,nullptr);
    std::lock_guard<std::mutex> lock(vrtice::gate); vrtice::folder=p;
    env->ReleaseStringUTFChars(path,p);
}
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VRtice_progress(JNIEnv*,jclass){ return std::min(99,100*vrtice::building/std::max(1,vrtice::total.load())); }
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VRtice_build(JNIEnv *env,jclass,jstring path){
    using namespace vrtice;
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> lock(gate);   // (se suelta enseguida: armarlo tarda, y el menú sigue preguntando)
        s=std::atomic_load(&current);
        if(!s || s->active || s->busy.exchange(true))return false;
    }
    const char *p=env->GetStringUTFChars(path,nullptr);
    const bool ok=store(*s,p);
    env->ReleaseStringUTFChars(path,p);
    s->busy=false;
    return ok;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VRtice_open(JNIEnv *env,jclass,jint id,jstring path,jlong from){
    using namespace vrtice;
    const char *p=env->GetStringUTFChars(path,nullptr);
    Scene s; const bool ok=fetch(p,long(from),s);
    env->ReleaseStringUTFChars(path,p);
    if(!ok)return false;
    std::lock_guard<std::mutex> lock(uploadLock);
    std::vector<uint32_t>().swap(pending);
    ready=std::move(s); pendingId=id; queued=id;
    return true;
}
// Las panorámicas de las versiones anteriores
extern "C" JNIEXPORT jboolean JNICALL
Java_org_questvrbridge_client_VRtice_transfer(JNIEnv *env,jclass,jint id,jobject bytes){
    using namespace vrtice;
    const jlong size=env->GetDirectBufferCapacity(bytes);
    if(id<25 || id>27 || (size!=8LL*N && size!=2LL*N))return false;   // (2N: las primeras)
    auto *buf=static_cast<uint32_t*>(env->GetDirectBufferAddress(bytes));
    if(!buf)return false;
    std::lock_guard<std::mutex> lock(uploadLock);
    ready=Scene{};
    pending.assign(buf,buf+size/4);
    pendingId=id;queued=id;
    return true;
}
