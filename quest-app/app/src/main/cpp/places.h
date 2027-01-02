#pragma once
#include "aurora_mesh.h"
// El bote y los islotes de Aurora: una malla fija, un dibujo por ojo.
static bool loadPlace(App &app) {
    auto &m=app.place;
    if(m.id>=0) return m.total>0;
    m.id=0;
    m.total=0;
    AAsset *asset=AAssetManager_open(app.android->activity->assetManager,"panos/aurora_boat.mesh",AASSET_MODE_BUFFER);
    if(!asset) return false;
    const auto *bytes=static_cast<const unsigned char *>(AAsset_getBuffer(asset));
    const auto size=AAsset_getLength(asset);
    uint32_t count[2]={};
    if(bytes && size>=8) memcpy(count,bytes,8);
    if(!count[1] || count[1]>100000 || count[0]>count[1] || count[0]%3 || count[1]%3 ||
       size!=8+16*count[1]) { AAsset_close(asset); return false; }
    if(!m.vao) { glGenVertexArrays(1,&m.vao); glGenBuffers(1,&m.vbo); }
    glBindVertexArray(m.vao);
    glBindBuffer(GL_ARRAY_BUFFER,m.vbo);
    m.indexedBoat=false;
    m.parts=AuroraMesh::split(bytes+8,count[1]);
    AuroraMesh mesh;
    if(mesh.build(bytes+8,count[1])) {
        glGenBuffers(1,&m.boatIndices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,m.boatIndices);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,mesh.indices.size()*2,mesh.indices.data(),GL_STATIC_DRAW);
        glBufferData(GL_ARRAY_BUFFER,mesh.vertices.size()*16,mesh.vertices.data(),GL_STATIC_DRAW);
        m.indexedBoat=true;
    }
    if(!m.indexedBoat) glBufferData(GL_ARRAY_BUFFER,size-8,bytes+8,GL_STATIC_DRAW);
    AAsset_close(asset);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,16,nullptr);
    glVertexAttribPointer(1,4,GL_UNSIGNED_BYTE,GL_TRUE,16,(void*)12);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER,0);
    AAsset *map=AAssetManager_open(app.android->activity->assetManager,"panos/aurora.rg8",AASSET_MODE_BUFFER);
    if(!map) return false;
    const void *samples=AAsset_getBuffer(map);
    if(!samples || AAsset_getLength(map)!=1024*1024*2) { AAsset_close(map); return false; }
    if(!m.surface) glGenTextures(1,&m.surface);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,m.surface);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RG8,1024,1024,0,GL_RG,GL_UNSIGNED_BYTE,samples);
    AAsset_close(map);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
    glBindTexture(GL_TEXTURE_2D,0);
    if(!m.prog) {
        const char *vs=R"(#version 300 es
layout(location=0) in vec3 local;
layout(location=1) in vec4 paint;
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
uniform float phase;
out vec3 pos;
out vec4 tint;
out highp vec2 canopyUV;
void main(){
    pos=local; tint=paint; canopyUV=paint.rg;
    if(paint.a>13.5/255.) {
        float wave=sin(local.z*2.4+local.x*1.8+phase*8.);
        pos.x+=.052*wave*min(1.,-local.y-.22);
        pos.y+=.055*sin(local.x*3.+wave+phase*5.)*min(1.,-local.y-.22);
    }
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
        const char *fs=R"(#version 300 es
precision highp float;
in vec3 pos;
in vec4 tint;
in highp vec2 canopyUV;
uniform highp sampler2D surfaceMap;
uniform float phase;
uniform vec3 spill, localEye;
uniform vec4 aperture;
uniform float daylight;
uniform bool linearOutput;
out vec4 color;
void main(){
    vec3 c=tint.rgb;
    int mat=int(tint.a*255.+.5);
    vec3 normal=abs(normalize(cross(dFdx(pos),dFdy(pos))));
    vec2 uv=normal.y>.7?pos.zx:normal.x>.7?pos.zy:pos.xy;
    vec3 viewDir=normalize(localEye-pos);
    if(dot(-viewDir,aperture.xyz)<aperture.w) discard;
    float day=smoothstep(0.,1.,daylight);
    float dusk=4.*day*(1.-day);
    if(mat==11 || mat==15){
        vec2 st=canopyUV;
        if(mat==15) st.x+=.007*sin(pos.y*26.+phase*14.+pos.x*4.);
        float leaf=texture(surfaceMap,st).g;
        if(leaf<.235) discard;
        c=mix(vec3(.052,.108,.101),vec3(.23,.37,.28),leaf)*(.60+.61*tint.b);
    }
    if(mat==10 || mat==14){
        vec2 stone=pos.xy+pos.z*vec2(.42,.81);
        c*=.46+texture(surfaceMap,stone*.27).r+.26*texture(surfaceMap,stone.yx*.83).r;
        c*=.6+.4*smoothstep(.02,.47,abs(pos.y+.22));
    }
    if(mat==7 || mat==13){
        vec2 grainUV=normal.y>.7 ? (abs(pos.z)>.72 && pos.y>.27?pos.xz:pos.zx) :
            normal.x>.7 ? pos.zy:pos.xy;
        c*=clamp(.36+texture(surfaceMap,grainUV*vec2(.52,1.12)).r*1.43,.56,1.38);
        float oar=abs(abs(pos.x)-.52);
        if(pos.y>.32 && pos.y<.351) c*=.46+.54*smoothstep(.01,.082,oar);
        if(pos.y>.41 && pos.y<.43) c*=.31+.69*smoothstep(.065,.13,length(pos.xz-vec2(0.,1.64)));
        if(pos.y<.04) c*=.59+.35*smoothstep(.13,.36,abs(abs(pos.z)-.91));
    }
    vec3 light=mix(vec3(.23,.29,.42),vec3(1.,.98,.94),day)+dusk*vec3(.17,.032,-.016);
    vec3 lamp=pos-vec3(0.,.54,1.60);
    float dist2=dot(lamp,lamp);
    if(mat==9) c=mix(vec3(1.,.72,.30),vec3(.64,.54,.40),day);
    else {
        c*=light;
        if(mat<10 || mat==12 || mat==13){
            c+=vec3(.56,.24,.057)*(1.-day)/(.82+dist2*23.);
            c+=spill*.12;
            if(mat==8) c+=vec3(.25,.20,.11)*pow(1.-abs(dot(normal,abs(viewDir))),3.);
        } else {
            vec3 haze=mix(vec3(.045,.085,.132),vec3(.36,.50,.56),day);
            c=mix(c,haze,.16);
            if(mat==14 || mat==15){
                float k=sin(pos.y*91.+pos.x*4.+phase*15.);
                c=mix(c,mix(vec3(.014,.046,.068),vec3(.061,.21,.25),day),.39+.15*k);
            }
        }
    }
    c=clamp(c,0.,1.);
    c=soften(c);
    color=vec4(linearOutput?pow(c,vec3(2.2)):c,1.);
})";
        GLuint v=compileShader(GL_VERTEX_SHADER,vs),f=compileShader(GL_FRAGMENT_SHADER,withSoft(fs,"out vec4 color;").c_str());
        m.prog=glCreateProgram();
        glAttachShader(m.prog,v); glAttachShader(m.prog,f); glLinkProgram(m.prog);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(m.prog,GL_LINK_STATUS,&ok);
        if(!ok) { glDeleteProgram(m.prog); m.prog=0; return false; }
        m.daylight=glGetUniformLocation(m.prog,"daylight");
        m.eye=glGetUniformLocation(m.prog,"localEye");
        m.aperture=glGetUniformLocation(m.prog,"aperture");
        m.grain=glGetUniformLocation(m.prog,"surfaceMap");
        m.spill=glGetUniformLocation(m.prog,"spill");
        m.vp=glGetUniformLocation(m.prog,"vp"); m.base=glGetUniformLocation(m.prog,"base");
        m.front=glGetUniformLocation(m.prog,"front"); m.phase=glGetUniformLocation(m.prog,"phase");
        m.linear=glGetUniformLocation(m.prog,"linearOutput");
    }
    m.baseCount=count[0]; m.total=count[1];
    return true;
}
static bool renderPlace(App &app,const XrView &view,int eye) {
    if(!loadPlace(app)) return false;
    auto &m=app.place;
    float proj[16],cam[16],vp[16];
    projMatrix(view.fov,proj); viewMatrix(view.pose,cam); mul4(proj,cam,vp);
    glUseProgram(m.prog);
    const auto &p=view.pose.position;
    const float x=p.x-app.anc[0],z=p.z-app.anc[2],by=app.stageSpace?0.f:-1.6f;
    glUniform3f(m.eye,-app.fwd[2]*x+app.fwd[0]*z,p.y-by,app.fwd[0]*x+app.fwd[2]*z);
    glUniform1f(m.daylight,app.daylight);
    landscapeAperture(app,m.aperture);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,m.surface); glUniform1i(m.grain,0);
    glUniform3fv(m.spill,1,app.spill);
    glUniformMatrix4fv(m.vp,1,GL_FALSE,vp);
    glUniform3f(m.base,app.anc[0],by,app.anc[2]);
    glUniform2f(m.front,app.fwd[0],app.fwd[2]);
    glUniform1f(m.phase,float(app.waterTime*(2.*M_PI/96000.)));
    glUniform1i(m.linear,app.srgb);
    glDepthMask(GL_TRUE); glClearDepthf(1); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    const bool cull=glIsEnabled(GL_CULL_FACE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    drawUnseen(app,view,eye); drawDeskHole(app,vp); glUseProgram(m.prog);
    glBindVertexArray(m.vao);
    const bool basic=g_saver.load();
    {   // solo las partes que entran en la vista de este ojo
        const float turn[16]={-app.fwd[2],0,app.fwd[0],0, 0,1,0,0, app.fwd[0],0,app.fwd[2],0, app.anc[0],by,app.anc[2],1};
        float mvp[16]; mul4(vp,turn,mvp);
        AuroraMesh::visible(m.parts,mvp,basic?m.baseCount:m.total,[&](uint32_t at,uint32_t n) {
            if(m.indexedBoat) glDrawElements(GL_TRIANGLES,GLsizei(n),GL_UNSIGNED_SHORT,(void*)(size_t(at)*2));
            else glDrawArrays(GL_TRIANGLES,GLint(at),GLsizei(n));
        });
    }
    glBindVertexArray(0); glBindTexture(GL_TEXTURE_2D,0); glDisable(GL_DEPTH_TEST);
    if(cull) glEnable(GL_CULL_FACE);
    return true;
}
