#pragma once
#include "nieve.h"
// Cada copo es un punto redondo que siempre mira al ojo. Su lugar sale de una cuenta con la hora del agua, igual para los dos
// ojos y sin nada guardado: caen en una caja de 20 m alrededor tuyo que se repite, quietos respecto del lago al moverte. El
// bote los tapa (ya escribió su profundidad) y en el agua se apagan. Ninguno a menos de 2 m: con los ojos dibujados por turno
// (calm_room.h), uno muy cerca se vería doble.
static void renderSnow(App &app,const XrView &view) {
    constexpr int FLAKES=1600;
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
highp float hash(highp float n) { return fract(sin(n*12.9898+4.1)*43758.5453); }
void main() {
    const float side=20.,tall=7.,water=-.22;
    highp float n=float(gl_InstanceID);
    vec4 k=vec4(hash(n),hash(n+1000.),hash(n+2000.),hash(n+3000.));
    // Vueltas enteras en los 96 s del reloj del agua: al volver a cero no hay salto.
    float turns=5.+floor(k.w*4.);
    highp vec3 p=vec3(k.x*side+side*time,k.y*tall-tall*turns*time,k.z*side);
    highp vec2 sway=6.2831853*(time*vec2(14.+floor(k.x*9.),9.+floor(k.y*6.))+k.zw);
    p.xz+=sin(sway)*(.08+.12*k.y);
    p.xz=eye.xz+mod(p.xz-eye.xz,side)-.5*side;
    p.y=water+mod(p.y,tall);
    way=p-eye;
    float far=length(way),flat_=length(way.xz);
    seen=smoothstep(2.,3.,far)*(1.-smoothstep(7.5,10.,flat_))*smoothstep(water,water+.25,p.y)*(1.-smoothstep(5.4,6.7,p.y));
    seen*=clamp((amount-n/1600.)*12.,0.,1.);
    gl_Position=vp*vec4(p,1.);
    // Un copo lejano nunca es más chico que un punto: se vuelve más tenue en vez de titilar.
    float size=.007+.008*k.w*k.w,least=1.3*pixel.y*gl_Position.w/lens.y,shown=max(size,least);
    seen*=size/shown;
    at=vec2(gl_VertexID&1,gl_VertexID>>1)*2.-1.;
    gl_Position.xy+=at*shown*1.5*lens;
    if(seen<=.01) gl_Position=vec4(2.,2.,2.,1.);
})";
        const char *fs=R"(#version 300 es
precision mediump float;
in vec2 at;
in highp vec3 way;
in float seen;
uniform vec3 light;
uniform highp vec4 aperture;
uniform bool linearOutput;
out vec4 color;
void main() {
    if(dot(normalize(way),aperture.xyz)<aperture.w) discard;
    float a=seen*smoothstep(1.,.15,dot(at,at));
    color=vec4(linearOutput ? light*light : light,.9*a);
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
