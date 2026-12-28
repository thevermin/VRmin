#pragma once
// Las esquinas de cada ojo que los lentes nunca muestran. El visor dice cuáles son (XR_KHR_visibility_mask): se marcan en la
// profundidad antes que el paisaje, y ahí no se dibuja nada.
struct Unseen { std::vector<float> tri; GLuint vao=0,vbo=0; bool asked=false; };
static Unseen g_unseen[2];
static std::string g_unseenNote;   // (se mira al empezar, antes de conectarse a la Mac: el aviso espera)
static bool unseenAt(const std::vector<float> &t,float x,float y) {
    for(size_t i=0;i+5<t.size();i+=6) {
        const float a=(t[i+2]-t[i])*(y-t[i+1])-(t[i+3]-t[i+1])*(x-t[i]), b=(t[i+4]-t[i+2])*(y-t[i+3])-(t[i+5]-t[i+3])*(x-t[i+2]),
            c=(t[i]-t[i+4])*(y-t[i+5])-(t[i+1]-t[i+5])*(x-t[i+4]);
        if((a>=0 && b>=0 && c>=0) || (a<=0 && b<=0 && c<=0)) return true;
    }
    return false;
}
/// Cuánto de la vista es (en %): todo lo tapado, y lo que podría saltear un juego (con su campo recortado al 90 % y 5° de
/// margen, porque su imagen llega un poco después y al girar la cabeza se corre)
static void unseenShare(const std::vector<float> &t,const XrFovf &f,float &all,float &games) {
    const float l=tanf(f.angleLeft),r=tanf(f.angleRight),d=tanf(f.angleDown),u=tanf(f.angleUp);
    constexpr int N=48; int a=0,g=0,gn=0;
    for(int j=0;j<N;j++) for(int i=0;i<N;i++) {
        const float s=(i+.5f)/N, v=(j+.5f)/N, x=l+(r-l)*s, y=d+(u-d)*v;
        const bool in=unseenAt(t,x,y); a+=in;
        if(s<.05f || s>.95f || v<.05f || v>.95f) continue;
        gn++;
        g+=in && unseenAt(t,x-(x>0?.09f:-.09f),y) && unseenAt(t,x,y-(y>0?.09f:-.09f)) && unseenAt(t,x-(x>0?.06f:-.06f),y-(y>0?.06f:-.06f));
    }
    all=100.f*a/(N*N); games=100.f*g/gn;
}
static void loadUnseen(App &app,int eye,const XrFovf &fov) {
    auto &m=g_unseen[eye];
    m.asked=true; m.tri.clear();
    PFN_xrGetVisibilityMaskKHR get=nullptr;
    if(!app.hasMask) { g_unseenNote="Lentes: este visor no dice qué parte no se ve"; return; }
    if(XR_FAILED(xrGetInstanceProcAddr(app.instance,"xrGetVisibilityMaskKHR",(PFN_xrVoidFunction*)&get)) || !get) return;
    XrVisibilityMaskKHR k{XR_TYPE_VISIBILITY_MASK_KHR};
    auto ask=[&]{ return get(app.session,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,uint32_t(eye),XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR,&k); };
    if(XR_FAILED(ask()) || !k.vertexCountOutput || !k.indexCountOutput || k.indexCountOutput>30000) { g_unseenNote="Lentes: el visor no contestó qué parte no se ve"; return; }
    std::vector<XrVector2f> v(k.vertexCountOutput); std::vector<uint32_t> ix(k.indexCountOutput);
    k.vertexCapacityInput=uint32_t(v.size()); k.vertices=v.data(); k.indexCapacityInput=uint32_t(ix.size()); k.indices=ix.data();
    if(XR_FAILED(ask())) return;
    for(uint32_t i:ix) { if(i>=v.size()) { m.tri.clear(); return; } m.tri.push_back(v[i].x); m.tri.push_back(v[i].y); }
    m.tri.resize(m.tri.size()/6*6);
    float all=0,games=0; unseenShare(m.tri,fov,all,games);
    char note[160]; snprintf(note,sizeof note,"Lentes: el ojo %s no muestra el %.1f %% de la imagen (a un juego le serviría el %.1f %%)",eye?"derecho":"izquierdo",all,games);
    g_unseenNote=note;
    if(all>40.f || unseenAt(m.tri,0,0)) { g_unseenNote+=" · no tiene sentido, no se usa"; m.tri.clear(); return; }
    if(!m.vao) { glGenVertexArrays(1,&m.vao); glGenBuffers(1,&m.vbo); }
    glBindVertexArray(m.vao); glBindBuffer(GL_ARRAY_BUFFER,m.vbo);
    glBufferData(GL_ARRAY_BUFFER,m.tri.size()*4,m.tri.data(),GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,nullptr);
    glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER,0);
}
// (con la profundidad recién borrada y su prueba prendida)
static void drawUnseen(App &app,const XrView &view,int eye) {
    static GLuint prog=0; static GLint uTan=-1; static bool failed=false;
    auto &m=g_unseen[eye];
    if(!m.asked) loadUnseen(app,eye,view.fov);
    if(g_sock>=0 && !g_unseenNote.empty()) { sendLog("%s",g_unseenNote.c_str()); g_unseenNote.clear(); }
    if(m.tri.empty() || failed) return;
    if(!prog) {
        GLuint v=compileShader(GL_VERTEX_SHADER,"#version 300 es\nlayout(location=0) in vec2 p;uniform vec4 t;void main(){gl_Position=vec4((2.*p-t.xz-t.yw)/(t.yw-t.xz),-1.,1.);}");
        GLuint f=compileShader(GL_FRAGMENT_SHADER,"#version 300 es\nprecision mediump float;out vec4 c;void main(){c=vec4(0.,0.,0.,1.);}");
        prog=glCreateProgram(); glAttachShader(prog,v); glAttachShader(prog,f); glLinkProgram(prog); glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(prog,GL_LINK_STATUS,&ok);
        if(!ok) { failed=true; return; }
        uTan=glGetUniformLocation(prog,"t");
    }
    glUseProgram(prog);
    glUniform4f(uTan,tanf(view.fov.angleLeft),tanf(view.fov.angleRight),tanf(view.fov.angleDown),tanf(view.fov.angleUp));
    glBindVertexArray(m.vao); glDrawArrays(GL_TRIANGLES,0,GLsizei(m.tri.size()/2)); glBindVertexArray(0);
}
