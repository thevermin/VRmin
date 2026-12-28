#pragma once
// El paisaje no se dibuja detrás de la pantalla de la Mac: es opaca y va en una capa aparte, así que ese trabajo no se veía
// nunca. Se marca su forma (un poco más chica) en la profundidad antes que el resto. Vale para la capa del cuadro anterior:
// si se está moviendo, apareciendo o cambiando de forma, no se marca nada.
// Lo mismo detrás del monitor y de las ventanas de la Mac (opaqueWindows, en main.cpp).
struct DeskHole { XrPosef pose{}; float w=0,h=0,radius=0; double at=-1e9; };
static DeskHole g_deskHole;
static void drawDeskHole(App &app,const float *vp) {
    static GLuint prog=0,vbo=0,vao=0; static GLint uVp=-1; static bool failed=false;
    const auto &d=g_deskHole;
    // (6 cm de margen: lo que puede correrse la vista en un cuadro, y las esquinas redondas)
    const float w=d.w-.12f,h=d.h-.12f;
    const bool screen=nowMs()-d.at<=40 && w>=.3f && h>=.2f;
    float wc[12],wa[12],wb[12];
    const int windows=opaqueWindows(false,wc,wa,wb,app);
    if(failed || (!screen && !windows)) return;
    if(!prog) {
        GLuint v=compileShader(GL_VERTEX_SHADER,"#version 300 es\nlayout(location=0) in vec3 p;uniform mat4 vp;void main(){gl_Position=vp*vec4(p,1.);gl_Position.z=-gl_Position.w;}");
        GLuint f=compileShader(GL_FRAGMENT_SHADER,"#version 300 es\nprecision mediump float;out vec4 c;void main(){c=vec4(0.,0.,0.,1.);}");
        prog=glCreateProgram(); glAttachShader(prog,v); glAttachShader(prog,f); glLinkProgram(prog); glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(prog,GL_LINK_STATUS,&ok);
        if(!ok) { failed=true; return; }
        uVp=glGetUniformLocation(prog,"vp");
        glGenVertexArrays(1,&vao); glGenBuffers(1,&vbo);
    }
    constexpr int N=24;
    float pts[(N+1)*6];
    const bool round=d.radius>.3f;
    if(screen) for(int i=0;i<=N;i++) {
        const float s=(float(i)/N-.5f)*w, a=round?s/d.radius:0.f;
        // (curva: el centro del cilindro está d.radius hacia vos)
        const float q[3]={round?d.radius*sinf(a):s,0,round?d.radius*(1.f-cosf(a)):0.f};
        for(int j=0;j<2;j++) {
            const float o[3]={q[0],j?h*.5f:-h*.5f,q[2]};
            float r[3]; rotate(d.pose.orientation,o,r);
            pts[i*6+j*3]=r[0]+d.pose.position.x; pts[i*6+j*3+1]=r[1]+d.pose.position.y; pts[i*6+j*3+2]=r[2]+d.pose.position.z;
        }
    }
    glUseProgram(prog); glUniformMatrix4fv(uVp,1,GL_FALSE,vp);
    glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER,vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
    if(screen) {
        glBufferData(GL_ARRAY_BUFFER,sizeof pts,pts,GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLE_STRIP,0,(N+1)*2);
    }
    for(int i=0;i<windows;i++) {
        float q[12];
        for(int j=0;j<4;j++) for(int k=0;k<3;k++) q[j*3+k]=wc[i*3+k]+(j&2?1:-1)*wa[i*3+k]+(j&1?1:-1)*wb[i*3+k];
        glBufferData(GL_ARRAY_BUFFER,sizeof q,q,GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    }
    glBindBuffer(GL_ARRAY_BUFFER,0); glBindVertexArray(0);
}
