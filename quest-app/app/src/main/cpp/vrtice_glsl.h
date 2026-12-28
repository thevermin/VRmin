#pragma once
// Los shaders de los lugares en 3D de VRtice (tools/vrtice_vista.py los usa tal cual para probar sin el visor)
static const char *VRTICE_VS = R"(uniform mat4 vp;
layout(location=0) in vec3 at;
layout(location=1) in vec2 uv;
layout(location=2) in vec2 kind;   // el corte entre lo de adelante y lo de atrás; qué lado es
out highp vec2 q;
flat out vec2 side;
void main(){
    gl_Position=vp*vec4(at,1.);
    if(kind.y>2.5/255.)gl_Position.z=gl_Position.w*.99999;   // (los puentes van detrás de todo)
    q=uv; side=kind*255.;
})";
static const char *VRTICE_FS = R"(precision highp float;
uniform highp sampler2D scan;
uniform bool linearOutput;
in highp vec2 q;
flat in vec2 side;
out vec4 color;
void main(){
    vec4 c=texture(scan,q);
#ifdef CUT
    float near=c.a*255.-side.x;
    if(side.y<1.5?near<0.:near>0.)discard;
#endif
    color=vec4(linearOutput?pow(c.rgb,vec3(2.2)):c.rgb,1.);
})";
// Lo que no vio nadie: el color que hay en esa dirección desde el centro, detrás de todo
static const char *VRTICE_BACK_VS = R"(uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main(){
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
static const char *VRTICE_BACK_FS = R"(precision highp float;
uniform highp sampler2D scan;
uniform bool linearOutput;
in highp vec3 ray;
out vec4 color;
void main(){
    vec3 d=normalize(ray);
    vec2 q=vec2(.5+atan(d.x,d.z)*.159154943,clamp(.5+asin(clamp(d.y,-1.,1.))*.318309886,.0005,.9995)*.5);
    vec3 c=textureLod(scan,q,0.).rgb;
    color=vec4(linearOutput?pow(c,vec3(2.2)):c,1.);
})";
