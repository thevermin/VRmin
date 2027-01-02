#pragma once
#include "nieve.h"
// Cada copo es un cristal de seis puntas que gira y se da vuelta mientras cae; de lejos, un punto. Al tocar el agua deja un
// anillo que se abre y se apaga. Su lugar sale de una cuenta con la hora del agua, igual para los dos
// ojos y sin nada guardado: caen en tres cajas alrededor tuyo que se repiten (20, 60 y 160 m, cada una donde termina la
// anterior), quietos respecto del lago al moverte: nieva en todo el paisaje. Los de las cajas grandes también son más
// grandes: a esa distancia, cada uno hace de varios. El bote los tapa (ya escribió su profundidad). Ninguno a menos de 2 m: con los ojos dibujados por turno
// (calm_room.h), uno muy cerca se vería doble.
static void renderSnow(App &app,const XrView &view) {
    constexpr int FLAKES=3600;   // (1200 en cada caja)
    const float amount=snowAt(app.clock.value);
    if(amount<=0.f || g_quietMotion.load()) return;   // (con «Reducir movimiento» quedarían colgados en el aire)
    static GLuint prog=0; static bool failed=false;
    static GLint uVp,uLens,uPixel,uEye,uTime,uAmount,uLight,uAperture,uLinear;
    if(failed) return;
    if(!prog) {
        const char *vs=R"(#version 300 es
uniform highp mat4 vp;
uniform highp vec3 eye;
uniform vec2 lens,pixel;
uniform highp float time;
uniform float amount;
out vec2 at;
out highp vec3 way;
out float seen;
flat out vec4 shape;   // dónde salen las dos ramas y cuánto miden; cuánto se ve el dibujo; su borde, en partes del copo
flat out float ring;   // 0: un copo; más: el anillo en el agua, cuán abierto
highp float hash(highp float n) { return fract(sin(n*12.9898+4.1)*43758.5453); }
void main() {
    highp float n=float(gl_InstanceID);
    int box=gl_InstanceID/1200;
    float grow=box==0 ? 1. : box==1 ? 3. : 8.;
    float side=20.*grow,tall=box==0 ? 7. : box==1 ? 15. : 38.,water=-.22,under=.6;   // (under: lo que «baja» después de tocar el agua, mientras dura el anillo)
    vec4 k=vec4(hash(n),hash(n+1000.),hash(n+2000.),hash(n+3000.));
    // Vueltas enteras en los 96 s del reloj del agua: al volver a cero no hay salto.
    float turns=box==0 ? 5.+floor(k.w*4.) : box==1 ? 3.+floor(k.w*2.) : 1.+floor(k.w*2.);
    highp float y=mod(k.y*tall-(tall+under)*turns*time,tall+under)-under, age=max(-y,0.)/under;
    highp float t=time-age*under/((tall+under)*turns);   // (el anillo queda donde cayó el copo)
    highp vec3 p=vec3(k.x*side+(box==0 ? side*t : 0.),water+max(y,.004),k.z*side);
    highp vec2 sway=6.2831853*(t*vec2(14.+floor(k.x*9.),9.+floor(k.y*6.))+k.zw);
    p.xz+=sin(sway)*(.10+.16*k.y);
    p.xz=eye.xz+mod(p.xz-eye.xz,side)-.5*side;
    way=p-eye;
    float far=length(way),flat_=length(way.xz);
    vec4 reach=box==0 ? vec4(2.,3.,7.5,10.) : box==1 ? vec4(6.5,9.5,23.,30.) : vec4(20.,28.,60.,80.);   // (donde aparece y donde se va)
    seen=smoothstep(reach.x,reach.y,far)*(1.-smoothstep(reach.z,reach.w,flat_))*(1.-smoothstep(tall*.77,tall*.96,p.y));
    seen*=clamp((amount*(box==0 ? .65 : 1.)-mod(n,1200.)/1200.)*12.,0.,1.);   // (cerca, menos)
    gl_Position=vp*vec4(p,1.);
    at=vec2(gl_VertexID&1,gl_VertexID>>1)*2.-1.;
    float dot_=pixel.y*gl_Position.w/lens.y;   // (medio píxel, en metros, a esa distancia)
    ring=age;
    if(age>0.) {
        float wide=.03+.17*sqrt(age);
        gl_Position=vp*vec4(p+vec3(at.x,0.,at.y)*wide,1.);
        seen*=.45*(1.-age)*(1.-age);
        shape=vec4(0.,0.,0.,clamp(3.*dot_*far/(1.8*wide),.06,.6));
    } else {
        // Un copo lejano nunca es más chico que un punto: se vuelve más tenue en vez de titilar. Pocos son grandes
        float big=hash(n+4000.); big*=big;
        float size=(.008+.026*big*big)*(box==0 ? 1. : .8*grow),least=1.3*dot_,shown=max(size,least);
        // Gira sobre sí mismo y se da vuelta: de canto se afina, y de frente brilla un instante
        highp float spin=6.2831853*(k.x+time*(floor(k.z*17.)-8.)),turn=6.2831853*(k.z+time*(10.+floor(k.y*14.)));
        float drawn=smoothstep(3.,7.,shown/dot_),face=mix(1.,.30+.70*abs(cos(turn)),drawn);
        seen*=min(1.,size/shown*1.3)*(1.+.5*drawn*pow(abs(cos(turn)),12.));
        vec2 q=at*vec2(1.,face); float s=sin(spin),c=cos(spin);
        gl_Position.xy+=vec2(c*q.x-s*q.y,s*q.x+c*q.y)*shown*1.5*lens;
        shape=vec4(.34+.16*k.x,.24+.16*k.y,drawn,1.4*dot_/shown/1.5);
    }
    if(seen<=.01) gl_Position=vec4(2.,2.,2.,1.);
})";
        const char *fs=R"(#version 300 es
precision mediump float;
in vec2 at;
in highp vec3 way;
in float seen;
flat in vec4 shape;
flat in float ring;
uniform vec3 light;
uniform highp vec4 aperture;
uniform bool linearOutput;
out vec4 color;
void main() {
    if(dot(normalize(way),aperture.xyz)<aperture.w) discard;
    float r=dot(at,at),a=smoothstep(1.,.15,r);
    if(ring>0.) a=smoothstep(shape.w,0.,abs(sqrt(r)-.72));
    else if(shape.z>0.) {   // una de las seis puntas (las otras son su reflejo): el brazo, dos ramas y el centro
        vec2 p=abs(at);
        if(p.y>p.x*.5773503) p=vec2(.5*p.x+.8660254*p.y,abs(.8660254*p.x-.5*p.y));
        float e=shape.w,b=.045;
        float arm=max(p.y-b*(1.3-p.x),p.x-.94);
        vec2 f=vec2(p.x-shape.x,p.x-shape.x-.27);
        vec2 side=max(abs(f*.8660254-p.y*.5)-b*.8,vec2(p.y*1.1547)-shape.y*vec2(1.,.68));
        float heart=abs(p.x-.17)-b;
        float line=min(min(arm,heart),min(side.x,side.y));
        a=mix(a,min(1.,smoothstep(e,-e*.4,line)+.22*(1.-r)*(1.-r)*step(r,1.)),shape.z);
    }
    color=vec4(linearOutput ? light*light : light,min(.95*a*seen,1.));
})";
        GLuint v=compileShader(GL_VERTEX_SHADER,vs),f=compileShader(GL_FRAGMENT_SHADER,fs);
        prog=glCreateProgram(); glAttachShader(prog,v); glAttachShader(prog,f); glLinkProgram(prog); glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(prog,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(prog); prog=0; failed=true; LOGE("Nieve: no se pudo enlazar el programa"); return; }
        const auto u=[&](const char *name) { return glGetUniformLocation(prog,name); };
        uVp=u("vp"); uLens=u("lens"); uPixel=u("pixel"); uEye=u("eye"); uTime=u("time"); uAmount=u("amount");
        uLight=u("light"); uAperture=u("aperture"); uLinear=u("linearOutput");
    }
    float proj[16],cam[16],vp[16],mvp[16];
    projMatrix(view.fov,proj); viewMatrix(view.pose,cam); mul4(proj,cam,vp);
    const auto &p=view.pose.position;
    const float x=p.x-app.anc[0],z=p.z-app.anc[2],by=app.stageSpace?0.f:-1.6f;
    const float turn[16]={-app.fwd[2],0,app.fwd[0],0, 0,1,0,0, app.fwd[0],0,app.fwd[2],0, app.anc[0],by,app.anc[2],1};   // (como renderPlace)
    mul4(vp,turn,mvp);
    GLint port[4]; glGetIntegerv(GL_VIEWPORT,port);
    glUseProgram(prog);
    glUniformMatrix4fv(uVp,1,GL_FALSE,mvp);
    glUniform2f(uLens,proj[0],proj[5]);
    glUniform2f(uPixel,1.f/std::max(1,port[2]),1.f/std::max(1,port[3]));
    glUniform3f(uEye,-app.fwd[2]*x+app.fwd[0]*z,p.y-by,app.fwd[0]*x+app.fwd[2]*z);
    glUniform1f(uTime,float(app.waterTime/96000.));
    glUniform1f(uAmount,amount);
    const float d=app.daylight;
    glUniform3f(uLight,.50f+.47f*d,.60f+.38f*d,.76f+.23f*d);   // (de noche, la luz fría de la luna y la aurora)
    landscapeAperture(app,uAperture);
    glUniform1i(uLinear,app.srgb);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_FALSE);
    glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ZERO,GL_ONE);
    glBindVertexArray(app.vao); glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,FLAKES); glBindVertexArray(0);
    glDisable(GL_BLEND); glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE); glDisable(GL_DEPTH_TEST);
    if(cull) glEnable(GL_CULL_FACE);
}
