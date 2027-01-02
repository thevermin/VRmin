#pragma once
// Los shaders de Siroco (siroco.h los usa en el visor; tools/siroco/vista.py, en la compu). Metros; +z al frente.
// La luz se calcula una vez para toda la imagen (scene_light.h) y los demás shaders la reciben como uniform.
static const char *SIROCO_LIGHT = R"(
uniform float minute;
flat out vec3 S,M,sunC,moonC,zenith,skyline,glow,up;
flat out vec4 sky;   // recorrido del sol, recorrido de la luna, cuánto es de noche, cuánto es ocaso
vec3 along(float s) {   // el mismo recorrido con el que se hornearon las sombras (terreno.c)
    float t=s*3.14159265; vec2 e=vec2(-cos(t),sin(t)*.469472); float a=.314567,b=.949235;
    return vec3(e.x*a+e.y*b,sin(t)*.882948,e.x*b-e.y*a);
}
void lights() {
    float s=(minute-330.)/820., m=(minute<690.?minute+750.:minute-690.)/820.;
    S=along(clamp(s,-.42,1.42)); M=along(clamp(m,-.1,1.1));
    float h=S.y, day=smoothstep(-.10,.16,h), high=smoothstep(.08,.62,h), low=exp(-pow(max(h,0.)*5.2,1.4))*smoothstep(-.16,.01,h);
    sunC=mix(vec3(3.7,1.18,.26),vec3(1.72,1.48,1.17),smoothstep(.0,.42,h))*smoothstep(-.012,.055,h);
    zenith=mix(vec3(.0075,.0125,.034),mix(vec3(.115,.135,.225),vec3(.062,.145,.30),high),day);
    skyline=mix(vec3(.026,.034,.066),mix(vec3(.60,.235,.095),vec3(.47,.43,.36),high),day);
    skyline+=vec3(.16,.035,.02)*low;
    glow=mix(vec3(1.5,.50,.12),vec3(1.05,.86,.60),high)*smoothstep(-.17,.05,h);
    float night=1.-smoothstep(-.17,-.02,h);
    moonC=vec3(.105,.150,.235)*smoothstep(-.01,.12,M.y)*night;
    up=mix(zenith,skyline,.24)*mix(1.25,1.25,day)+moonC*.10;
    sky=vec4(.05+.9*s,.05+.9*m,night,low);
}
)";
static const char *SIROCO_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
static const char *SIROCO_GROUND_VS = R"(
layout(location=0) in float height;
uniform mat4 vp;
uniform vec3 base,eye;
uniform vec2 front;
out highp vec3 pos;
out highp vec2 polar;
void main() {
    // (la malla son solo alturas: el ángulo y el radio salen del número de vértice, como en terreno.c)
    int i=gl_VertexID%321, j=gl_VertexID/321;
    float a=float(i%320)/320.*6.283185307-3.14159265, v=float(j)/151., r=j==0?0.:.3*pow(866.666667,v);
    pos=vec3(r*sin(a),height,r*cos(a));
    polar=vec2(float(i)/320.,v);
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *SIROCO_COMMON = R"(
precision highp float;
uniform highp float phase;
uniform bool linearOutput;
uniform vec4 aperture;
uniform mediump sampler2D grainMap;   // ondas de la arena (inclinación en RG), nubes y polvo en B, grano en A
out vec4 color;
// El aire: del cielo alto al horizonte, con el resplandor del sol en el polvo
vec3 air(vec3 d) {
    float y=max(d.y,0.), k=dot(d,S);
    float g=max(0.,1.-k);
    vec3 c=mix(zenith,skyline,exp(-y*4.6));
    float near=exp(-g*26.), wide=exp(-g*4.2);
    c+=glow*(.62*near+.24*wide)*(.35+.65*exp(-y*3.));
    c+=glow*vec3(1.,.93,.80)*.9*exp(-g*230.);
    // la franja rosada de enfrente, cuando el sol está bajo
    c+=vec3(.16,.065,.10)*sky.w*smoothstep(.2,-.9,k)*exp(-pow((y-.16)*8.,2.));
    c+=moonC*(.35*exp(-(1.-dot(d,M))*32.)+.10*exp(-y*5.));
    return c;
}
float seen(float s,vec2 span) {   // de qué hora a qué hora le da el sol a este punto
    return smoothstep(span.x-.006,span.x+.006,s)*(1.-smoothstep(span.y-.006,span.y+.006,s));   // (borde suave, como el de un sol con calima)
}
vec3 lit(vec3 albedo,vec3 n,vec3 span) {
    float sun=max(0.,dot(n,S))*seen(sky.x,span.xy), moon=max(0.,dot(n,M))*seen(sky.y,span.xy);
    float hemi=.5+.5*n.y;
    vec3 ground=skyline*.24+sunC*.055;
    vec3 sum=sunC*sun+moonC*moon*1.5+(up*mix(.62,1.,hemi)+ground*(1.-.72*hemi))*span.z;
    // el resplandor bajo que atraviesa el polvo
    sum+=glow*.05*sky.w*span.z*max(0.,.45+.55*dot(n,vec3(S.x,.15,S.z)));
    albedo=mix(albedo,dot(albedo,vec3(.3,.5,.2))*vec3(.92,1.02,1.22),sky.z*.62);   // (de noche casi no se ven los colores)
    return albedo*sum;
}
// Calima: más densa abajo; las cimas quedan limpias
vec3 haze(vec3 c,vec3 d,float dist,float drift) {
    float top=max(d.y*dist,0.)/260.;
    float depth=dist/(6900.-2100.*sky.w)*(top>.01?(1.-exp(-top))/top:1.);
    float f=1.-exp(-depth*(1.+drift)*(1.+.45*suave));
    vec3 flat_=normalize(vec3(d.x,max(d.y*.35,.012),d.z));
    return mix(c,air(flat_),f);
}
void finish(vec3 c) {
    c*=mix(1.,1.35,sky.z);
    c=c*(2.51*c+.03)/(c*(2.43*c+.59)+.14);
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;   // (sin escalones en el cielo)
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,1.);
}
)";
static const char *SIROCO_SKY_FS = R"(
in highp vec3 ray;
uniform highp sampler2D farLight,farShape,horizon;
float hash(vec2 p) { vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
vec3 stars(vec3 d,float footprint) {
    vec3 a=abs(d); vec2 s=a.y>max(a.x,a.z)?d.xz/a.y:a.x>a.z?vec2(d.y/a.x,d.z/a.x+3.):vec2(d.y/a.z,d.x/a.z+7.);
    vec3 c=vec3(0.);
    s*=95.; vec2 id=floor(s); float k=hash(id);
    if(k>.80) {
        vec2 pt=fract(s)-.2-.6*vec2(hash(id+5.),hash(id+11.));
        float r=min(.2,sqrt(.0030+1.7*footprint*footprint)), b=(k-.80)*5.;   // (nunca más chica que un píxel y pico: si no, al mover la cabeza salta de uno a otro)
        c=mix(vec3(1.,.82,.62),vec3(.66,.80,1.),hash(id+23.))*(.32+5.2*b*b*b*b)*(1.-smoothstep(0.,r,length(pt)))*(.0062/(r*r));
    }
    // la Vía Láctea, de lado a lado
    vec3 axis=normalize(vec3(.62,.42,-.66)); float band=dot(d,axis);
    float w=exp(-band*band*17.);
    vec2 q=vec2(dot(d,normalize(cross(axis,vec3(0,1,0)))),band*1.6);
    float n=textureLod(grainMap,q*.55+.1,1.).b, dark=textureLod(grainMap,q*vec2(1.1,1.7)+.4,1.).b;
    c+=vec3(.105,.092,.118)*w*n*n*3.6*(1.-.85*smoothstep(.42,.72,dark)*exp(-band*band*90.));
    return c;
}
void main() {
    vec3 d=normalize(ray);
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    float u=atan(d.x,d.z)/6.283185307+.5, pix=max(length(dFdx(d)),length(dFdy(d)));
    float edge=textureLod(horizon,vec2(u,.5),0.).r; edge=edge<.08?-.30+2.25*edge:edge<.51?-.12+.30232558*(edge-.08):.01+.59183673*(edge-.51);
    float land=smoothstep(-.75*pix,.75*pix,edge-d.y);
    vec3 c=vec3(0.);
    if(land<1.) {
        c=air(d);
        float y=max(d.y,0.);
        if(sky.z>0. && y>.01) c+=stars(d,pix*95.)*sky.z*smoothstep(.01,.20,y)*(1.-.55*clamp(moonC.b*4.,0.,1.));
        // velos altos de polvo y cirros, encendidos por el sol
        vec2 q=d.xz/(y+.16);
        vec2 q2=mat2(.86,.51,-.51,.86)*q; float veil=textureLod(grainMap,q2*vec2(.052,.215)+vec2(phase*.0795775*2.,.61),0.).b;
        float wisp=textureLod(grainMap,q2*vec2(.118,.83)+vec2(phase*.159155*2.,.13),0.).b;
        float cloud=smoothstep(.60,1.06,veil*.80+wisp*.32)*smoothstep(.015,.17,y)*(1.-.6*smoothstep(.5,.95,y));
        vec3 tint=mix(skyline*1.15,vec3(1.,.97,.93)*.80,smoothstep(.1,.5,S.y))*(1.-sky.z)+up*.6;
        tint+=glow*(.55*exp(-(1.-dot(d,S))*3.2)+.10*sky.w);
        c=mix(c,tint,cloud*(.50-(.38-1.5*min(moonC.b,.2))*sky.z));
        // el sol: más grande y achatado cerca del horizonte
        vec3 o=d-S; o.y*=1.+.18*sky.w; float r=length(o), R=.019+.020*sky.w;
        float disc=1.-smoothstep(R-pix,R+pix,r);
        if(S.y>-.09) c=mix(c,mix(vec3(9.,7.6,5.6),vec3(2.1,.86,.17)+vec3(.5,.42,.13)*clamp(o.y/R,-1.,1.),sky.w),disc*step(-.09,S.y));
        // rayos en el polvo
        if(sky.w>.02 && S.y>-.08) {
            vec2 k=vec2(dot(d,vec3(S.z,0.,-S.x)),d.y-S.y); float l=length(k)+1e-4; k/=l;
            float ray_=textureLod(grainMap,k*.17+vec2(0.,phase*.0159155*10.),2.).b;
            c+=glow*sky.w*.30*step(0.,dot(d,S))*smoothstep(.36,.74,ray_)*exp(-l*2.7)*smoothstep(R,R*3.,l);
        }
        // la luna
        if(sky.z>0. && M.y>-.05) {
            vec3 m=d-M; float r2=length(m), RM=.030;
            if(r2<RM*1.3) {
                vec3 X=normalize(cross(vec3(0,1,0),M)), Y=cross(M,X); vec2 p=vec2(dot(m,X),dot(m,Y))/RM;
                float z=sqrt(max(0.,1.-dot(p,p))), day=smoothstep(-.06,.16,dot(vec3(p,z),normalize(vec3(.72,-.30,.48))));
                float mare=textureLod(grainMap,p*.13+.35,1.).b;
                float disk=(1.-smoothstep(RM-pix,RM+pix,r2))*sky.z; c+=vec3(1.05,1.,.93)*day*(1.15-.75*mare)*disk;
            }
        }
    }
    if(land>0.) {
        float low=min(d.y,edge-.0004); vec2 st=vec2(u,low<-.12?(low+.30)*.44444444:low<.01?.08+(low+.12)*3.3076923:.51+(low-.01)*1.6896552);
        vec4 span=textureLod(farLight,st,0.), g=textureLod(farShape,st,0.);
        vec2 nn=g.rg*2.-1.; vec3 n=vec3(nn.x,sqrt(max(.02,1.-dot(nn,nn))),nn.y);
        float dist=240.*pow(125.,g.a), rock=smoothstep(.42,.62,g.b);
        float band=clamp((g.b-.42)/.56,0.,1.);
        vec3 sand=vec3(.60,.285,.120)*(.80+.80*g.b), stone=mix(vec3(.25,.098,.058),vec3(.56,.285,.165),band);
        vec3 c2=lit(mix(sand,stone,rock),n,span.rgb);
        float gust=textureLod(grainMap,vec2(u*9.+phase*.159155,d.y*5.+.2),1.).b;
        c2=haze(c2,d,dist,(gust-.45)*1.3*smoothstep(300.,1800.,dist)*(1.-smoothstep(4000.,9000.,dist)));
        c=mix(c,c2,land);
    }
    finish(c);
})";
static const char *SIROCO_ROCK_VS = R"(
layout(location=0) in vec3 at;
layout(location=1) in vec4 face;   // normal y tono
layout(location=2) in vec4 bake;   // desde y hasta qué hora le da el sol, cielo que ve, material (0 roca, 1 bronce, 2 vidrio)
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
out highp vec3 pos;
out mediump vec4 normal,span;
void main() {
    pos=at; normal=vec4(face.xyz*2.-1.,face.w); span=vec4(bake.xyz,bake.w*3.);
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *SIROCO_ROCK_FS = R"(
in highp vec3 pos;
in mediump vec4 normal,span;
uniform vec3 eye,spill;
void main() {
    vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist, n=normalize(normal.xyz);
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    vec3 c;
    if(span.w>.5) {    // el farol: hierro negro; el vidrio deja ver la llama, que está adentro de verdad (como el de la Cueva)
        vec3 o=vec3(-1.18,.105,1.72)-eye, r=reflect(d,n); vec3 q=o-d*dot(o,d); float on=max(sky.z,1.-smoothstep(.06,.22,S.y)), flick=.94+.06*sin(phase*190.)*sin(phase*77.+1.), sun=seen(sky.x,span.xy);
        c=vec3(.012,.011,.010)*(up*span.z*3.+sunC*sun*max(0.,dot(n,S))*1.4)+air(vec3(r.x,abs(r.y),r.z))*(.025+.20*pow(1.-max(0.,-dot(d,n)),4.))*span.z+sunC*sun*pow(max(0.,dot(r,S)),40.)*.25;
        if(span.w>1.5) {   // el vidrio: de día refleja el cielo; de noche, la llama
            vec3 day_=up*span.z*2.+sunC*sun*.35;
            c=vec3(.030,.028,.026)*day_+air(vec3(r.x,abs(r.y),r.z))*(.05+.5*pow(1.-max(0.,-dot(d,n)),4.))*span.z;
            vec2 f=vec2(length(q.xz),q.y+.004); f.x/=.55+.75*smoothstep(.040,-.034,f.y); float flame=exp(-dot(f,f)/.00030), halo=exp(-length(q)/.045);
            c+=vec3(2.5,1.08,.31)*flick*on*(vec3(2.6,3.2,3.6)*flame+vec3(.62,.50,.34)*halo); 
        } else c+=vec3(2.5,1.08,.31)*flick*on*vec3(.018,.014,.010)*(.3+.7*smoothstep(.09,-.02,abs(pos.y-.12)-.09));   // (el borde de los hierros, apenas encendido)
    } else {
        // detalle por píxel: el grano y las vetas inclinan la luz
        vec2 p=abs(n.y)>.6?pos.xz:abs(n.x)>abs(n.z)?pos.zy:pos.xy;
        vec4 a=texture(grainMap,p*.62), b=texture(grainMap,p*vec2(.35,.9)+.3);
        float e=b.b-texture(grainMap,p*vec2(.35,.9)+vec2(.31,.31)).b, k=a.b-texture(grainMap,p*.62+.012).b;
        n=normalize(n+vec3(e,k,-e)*1.5+(a.a-.5)*vec3(.10,.06,-.10));
        vec3 stone=mix(vec3(.29,.135,.082),vec3(.55,.30,.18),clamp(.12+normal.w*.72+.26*(b.b-.3)+.18*(a.a-.5),0.,1.));
        // polvo de arena en lo que mira hacia arriba
        stone=mix(stone,vec3(.62,.335,.165),smoothstep(.72,.97,n.y)*smoothstep(.42,.66,a.b)*.65);
        c=lit(stone,n,span.xyz)+spill*stone*.4*exp(-dist*.22);
    }
    if(span.w<.5) {   // la luz del farol
        vec3 l=vec3(-1.18,.12,1.72)-pos; float q=dot(l,l);
        c+=vec3(1.6,.62,.13)*sky.z*vec3(.60,.34,.2)*(.16+.84*max(0.,dot(n,l/sqrt(q+1e-4))))/(.35+q*3.2);
    }
    finish(haze(c,d,dist,0.));
})";
static const char *SIROCO_GROUND_FS = R"(
in highp vec3 pos;
in highp vec2 polar;
uniform vec3 eye;
uniform highp sampler2D nearLight,nearShape;
uniform vec3 spill;
void main() {
    vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    vec3 span=texture(nearLight,polar).rgb; vec4 g=texture(nearShape,polar);
    vec2 nn=g.rg*2.-1.; vec3 n=vec3(nn.x,sqrt(max(.02,1.-dot(nn,nn))),nn.y);
    float rock=smoothstep(.25,.7,g.b);
    // ondas del viento: dos tamaños, que se apagan antes de que el visor no llegue a mostrarlas
    float foot=.25*log2(dot(dFdx(pos),dFdx(pos))*dot(dFdy(pos),dFdy(pos))+1e-20);   // (cuánto mide el píxel en el suelo)
    vec2 w=mat2(.82,.572,-.572,.82)*pos.xz;
    vec4 a=texture(grainMap,w*vec2(.23,.23)), b=texture(grainMap,w.yx*vec2(.047,.039)+.37);
    float slope=1.-n.y, keep=(1.-rock)*(1.-smoothstep(.10,.17,slope)*.85);
    vec2 rip=(a.rg-.5)*keep*(.55+.9*b.b)*1.5;
    n=normalize(n+vec3(.82*rip.x+.572*rip.y,0.,-.572*rip.x+.82*rip.y));
    float grain=a.a-.5;
    vec3 sand=vec3(.60,.285,.120)*(.74+.42*g.a+.17*(b.b-.5)+.12*grain);
    vec3 stone=sand; if(rock>0.) stone=mix(vec3(.27,.112,.066),vec3(.60,.33,.20),g.a)*(.86+.42*(textureLod(grainMap,pos.xz*.41+pos.y*.6,foot+8.71).b-.35)+.20*grain);
    vec3 c=lit(mix(sand,stone,rock),n,span);
    // brillos de cuarzo hacia el sol, y arena corriendo a ras del suelo
    float toward=pow(max(0.,dot(d,normalize(vec3(S.x,.06,S.z)))),6.)*seen(sky.x,span.xy);
    c+=sunC*.055*toward*(1.-rock)*smoothstep(.35,.0,S.y)*(1.+6.*step(.93,a.a)*exp(-dist*.12));
    if(dist>2.) {
        float run=textureLod(grainMap,w*vec2(.020,.105)+vec2(-phase*1.273240,.013*sin(phase*3.)),foot+6.).b*textureLod(grainMap,w*vec2(.055,.21)+vec2(-phase*2.546479,.5),foot+7.).b;
        float veil=smoothstep(.20,.50,run)*smoothstep(2.,9.,dist)*(1.-rock*.6)*mix(1.,.25,smoothstep(-.28,-.62,pos.x/length(pos.xz)));   // (a la izquierda, pasando las rocas, casi no se nota)
        c=mix(c,(sunC*seen(sky.x,span.xy)*.20+up*.75+glow*.16*sky.w)*vec3(.80,.52,.33),veil*.34);
    }
    c+=spill*.10*mix(sand,stone,rock)*4.*exp(-dist*.22);
    vec3 l=vec3(-1.18,.12,1.72)-pos; float q=dot(l,l);
    if(q<60.) c+=vec3(1.6,.62,.13)*sky.z*sand*(.10+.90*max(0.,dot(n,l/sqrt(q+1e-4))))/(.35+q*3.2)*(1.-q/60.);
    { vec3 o=vec3(-1.18,.12,1.72)-eye; vec3 h=o-d*clamp(dot(o,d),0.,dist); c+=vec3(2.5,1.08,.31)*sky.z*.0016/(dot(h,h)+.010); }   // (el halo)
    finish(haze(c,d,dist,0.));
})";
