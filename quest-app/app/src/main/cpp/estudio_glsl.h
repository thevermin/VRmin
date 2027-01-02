#pragma once
// Los shaders del Estudio con lluvia (estudio.h los usa en el visor; tools/estudio/vista.py, en la compu). Metros; +z hacia el ventanal.
// La luz del momento, una vez al cambiar la hora (scene_light.h). Los colores son los que se ven: el ojo ya se acostumbró.
static const char *ESTUDIO_LIGHT = R"(
uniform float minute;
flat out vec3 sunWay,sunGlow,warm,zenith,skyline,air,leafSky,leafSun,skyIn;
flat out vec4 now;   // cuánto llueve, cuánto es de noche, cuán abiertos están los ojos, faroles y ventanas prendidos
flat out vec4 sky;   // cuánta niebla, cuánto está nublado, la luna, cuán bajo está el sol
float span(float h,float a,float b,float c,float d) { return smoothstep(a,b,h)*(1.-smoothstep(c,d,h)); }
vec3 path(float s,float from,float to,float top) { float a=radians(mix(from,to,s)), e=radians(top)*sin(3.14159265*s); return vec3(sin(a)*cos(e),sin(e),cos(a)*cos(e)); }
void lights() {
    float h=minute/60., late=h<4.?h+24.:h, s=(h-6.5)/13., m=(late<14.?late+24.:late)/11.-19./11.;
    // Llueve dos veces por día: al mediodía y a la noche. Se nubla un rato antes, y tarda en abrir
    float rain=max(span(h,9.4,10.1,12.7,13.4),span(late,19.1,19.7,23.2,23.8)), cloud=max(span(h,8.3,9.5,13.3,14.6),span(late,18.7,19.5,23.7,24.8));
    float up=sin(3.14159265*s), high=smoothstep(.05,.60,up), day=smoothstep(-.12,.35,up), low=exp(-pow(max(up,0.)*2.9,1.5))*smoothstep(-.24,.03,up), night=1.-smoothstep(-.42,-.12,up), moon=smoothstep(.6,1.,night)*(1.-cloud);
    vec3 S=path(s,-115.,30.,57.), M=path(clamp(m,0.,1.),48.,-62.,47.); sunWay=normalize(night>.5?M:S);
    // despejado: día, sol bajo, penumbra y noche. Nublado: día, anochecer y noche
    vec3 Z=mix(vec3(.13,.19,.37),mix(vec3(.23,.31,.54),vec3(.13,.32,.78),high),day), H=mix(vec3(.55,.42,.38),mix(vec3(1.28,.74,.40),vec3(.66,.90,1.16),high),day);
    Z=mix(Z,vec3(.0060,.0095,.026),night); H=mix(H,vec3(.022,.034,.066),night);
    vec3 Zc=mix(mix(vec3(.22,.285,.40),vec3(.66,.72,.79),day),vec3(.014,.018,.028),night), Hc=mix(mix(vec3(.42,.455,.50),vec3(1.02,1.06,1.08),day),vec3(.036,.044,.060),night);
    zenith=mix(Z,Zc,cloud); skyline=mix(H,Hc,cloud);
    warm=mix(vec3(1.5,.62,.22),vec3(1.30,1.16,.95),high)*smoothstep(-.20,.03,up)*(1.-night)*(1.-cloud)+vec3(.10,.14,.22)*moon;
    air=mix(mix(H*vec3(.80,.84,.88),vec3(.56,.70,.90),high*day),Hc*vec3(.715,.76,.81),cloud);
    leafSky=mix(mix(mix(vec3(.80,.80,.95),vec3(1.15,1.30,1.45),day),vec3(.085,.110,.175),night),mix(mix(vec3(1.),vec3(2.2),day),vec3(.075,.090,.120),night),cloud);
    leafSun=mix(vec3(4.0,1.95,.68),vec3(3.7,3.35,2.65),high)*smoothstep(-.02,.16,up)*(1.-cloud)+vec3(.075,.105,.165)*moon;
    skyIn=mix(mix(mix(vec3(1.05,.92,.86),mix(vec3(1.55,1.12,.76),vec3(2.7,2.45,2.10),high),day),vec3(.15,.18,.225),night),mix(mix(vec3(1.),vec3(2.5,2.42,2.30),day),vec3(.13,.145,.17),night),cloud);
    sunGlow=mix(vec3(4.6,2.1,.72),vec3(6.6,5.7,4.4),high)*smoothstep(.0,.13,up)*(1.-cloud)+vec3(.17,.23,.34)*moon;
    now=vec4(rain,night,mix(mix(1.,.74,day),1.18,night),max(1.-smoothstep(-.02,.22,up),0.));
    sky=vec4(mix(mix(.62,mix(.44,.22,high),day),1.,cloud),cloud,moon,low);
}
)";
static const char *ESTUDIO_COMMON = R"(
uniform highp float phase;   // una vuelta cada 12 minutos (la lluvia da un número entero de vueltas en ese tiempo)
uniform float cabin;         // las lámparas, de 0 a 1
uniform bool linearOutput,envPass;
uniform vec4 aperture;
uniform mediump samplerCube envMap;
out vec4 color;
vec3 open_(vec3 e) { e*=e; return e/(1.004-e); }
// La forma del cuarto (tools/estudio/estudio.c): medio ancho, ventanal, pared de atrás, y el techo a dos aguas
const highp vec3 ROOM=vec3(2.60,2.40,-3.20), ROOF=vec3(.6191607,.7852770,3.2196359), MID=vec3(0.,1.35,0.);
highp float hash(highp vec2 p) { highp vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
vec3 env(highp vec3 r,float lod) { vec3 e=textureLod(envMap,r,lod).rgb; e*=e; return e/(1.004-e); }
// Un reflejo que sale de p hacia r pega en las paredes del cuarto: de ahí se lee (y no como si estuvieras en el medio)
highp vec3 boxed(highp vec3 p,highp vec3 r) {
    highp vec3 a=mix(vec3(-1e-4),vec3(1e-4),step(0.,r))+r, t=(mix(vec3(-ROOM.x,0.,ROOM.z),vec3(ROOM.x,3.1,ROOM.y),step(0.,r))-p)/a;
    return p+r*max(0.,min(t.x,min(t.y,t.z)))-MID;
}
vec3 reflectance(vec3 f0,float rough,float nv) {
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04); float a=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y; vec2 ab=vec2(-1.04,1.04)*a+r.zw; return f0*ab.x+ab.y;
}
float lobe(highp vec3 n,highp vec3 d,highp vec3 l,highp float rough) { highp float a=rough*rough; a*=a; highp float h=max(0.,dot(n,normalize(l-d))), q=h*h*(a-1.)+1.; return min(a/(12.57*q*q),30.); }
void finish(vec3 c) {
    if(envPass) { color=vec4(sqrt(c/(1.+c)),1.); return; }
    c*=1.75*now.z*(1.+(1.-cabin)*now.y*1.1);   // (a oscuras, los ojos se abren más)
    c=vec3(dot(c,vec3(.59719,.35458,.04823)),dot(c,vec3(.07600,.90834,.01566)),dot(c,vec3(.02840,.13383,.83777)));
    c=(c*(c+.0245786)-.000090537)/(c*(.983729*c+.4329510)+.238081);
    c=vec3(dot(c,vec3(1.60475,-.53108,-.07367)),dot(c,vec3(-.10208,1.10813,-.00605)),dot(c,vec3(-.00327,-.07276,1.07602)));
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,1.);
}
)";
static const char *ESTUDIO_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
// Los vidrios: qué hay afuera, y el agua que lo deforma
static const char *ESTUDIO_SKY_FS = R"(
in highp vec3 ray;
uniform highp vec3 eye;
uniform mediump sampler2D garden0,garden1,garden2,garden3,dropMap;
uniform float fall;   // 0 con el movimiento reducido: si no, quedarían hilos quietos en el aire
vec4 plate(mediump sampler2D map,highp vec3 d,highp float z,highp float wide,highp float low,float lod,float sway) {
    highp vec2 p=eye.xy+d.xy*((z-eye.z)/d.z); p.x+=sway*sin(phase*180.+p.x*.35)*smoothstep(low,low+wide*.4,p.y);
    highp float y=(p.y-low)/(wide*.5); vec4 t=textureLod(map,vec2(p.x/wide+.5,1.-y),lod); t*=smoothstep(1.,.97,y); return t;
}
// El jardín en capas (cada una con su distancia de verdad), y la lluvia que cae entre medio. De adelante para atrás: donde una
// tapa del todo, lo de más atrás no se busca
vec3 outside(highp vec3 d,float lod) {
    lod+=1.4*suave;
    vec3 c=vec3(0.); float open=1.;
    if(d.z>=.12) {
        vec4 t=plate(garden3,d,6.5,22.,-2.1,lod*1.2,.022); c=open_(t.rgb); open=1.-t.a; if(open<.01) return c;
        if(fall*now.x>0.) for(int i=0;i<2;i++) {   // hilos de lluvia, a dos distancias
            highp float z=i==0?9.:4.6; highp vec2 p=eye.xy+d.xy*((z-eye.z)/d.z); p.x+=p.y*.06; p.x/=i==0?.075:.052; highp float id=floor(p.x), h=hash(vec2(id,float(i)*7.+3.)), y=p.y/(i==0?1.9:1.5)+phase*.159154943*(i==0?2700.:3240.)+h*13., k=hash(vec2(mod(floor(y),90.),id));
            y=fract(y); c+=skyline*.17*open*step(1.-.55*now.x,k)*smoothstep(0.,.05,y)*smoothstep(.36,.10,y)*smoothstep(.5,.15,abs(fract(p.x)-.5))*max(0.,1.-lod*.4);
        }
        t=plate(garden2,d,15.,48.,-6.,lod,.03); c+=open_(t.rgb)*open; open*=1.-t.a; if(open<.01) return c;
        t=plate(garden1,d,34.,110.,-11.5,lod*.8,.03); c+=open_(t.rgb)*open; open*=1.-t.a; if(open<.01) return c;
    }
    highp vec2 a=vec2(atan(d.x,d.z),asin(clamp(d.y,-1.,1.)))*57.29578;
    return c+open_(textureLod(garden0,vec2(a.x/160.+.5,(52.-a.y)/80.),lod*.6).rgb)*open;
}
// El agua sobre el vidrio. xy: hacia dónde se inclina; z: si hay una gota; w: vidrio que una gota acaba de limpiar
vec4 water(highp vec2 q,highp float px) {
    highp float turn=phase*.159154943; vec4 w=vec4(0.);
    for(int i=0;i<2;i++) {   // las que corren: se frenan, juntan agua y siguen; atrás dejan un camino
        highp float wide=i==0?.105:.068, x=q.x/wide+float(i)*.37, id=floor(x), h=hash(vec2(id,float(i)+.5)), k=hash(vec2(id,float(i)+9.5)); if(h>now.x) continue;
        highp float u=fract(turn*floor(mix(22.,58.,h))+k)*7., s=floor(u)+smoothstep(.25,1.,fract(u)), head=3.9-s*.62, r=mix(.0042,.0082,k)*(i==0?1.:.78), dy=q.y-head;
        highp float at=((x-id)-.5)*wide-(.17*sin(q.y*6.+h*6.3)+.07*sin(q.y*17.+k*6.3))*wide, long_=.55+.6*h;
        if(dy>-r*1.3 && dy<long_) {
            highp vec2 e=vec2(at,dy<0.?dy:dy*.62)/r; highp float l=length(e); float in_=1.-smoothstep(1.-px/r,1.+px/r,l);
            float age=dy/long_, path=dy>0.?smoothstep(r*.75+px,r*.35,abs(at))*(1.-age*age):0.;
            w.w=max(w.w,dy>0.?smoothstep(r*1.5+px,r*.6,abs(at))*(1.-age*age*age):0.); w.xy+=vec2(at/r,.0)*.20*path*(1.-in_);
            highp float cy=dy/.021, ci=floor(cy), c2=hash(vec2(ci+floor(u)*17.,id)); highp vec2 b=vec2(at-(c2-.5)*r*.6,(fract(cy)-.5)*.021)/(r*(.22+.38*c2)*(1.-.5*age)); float bl=length(b), bead=dy>r?(1.-smoothstep(.8-px/r,1.+px/r*2.,bl))*step(.35,c2)*step(age,.96):0.;
            w.xy=mix(w.xy,e*min(1.,l)*.95,in_); w.xy=mix(w.xy,b*.8,bead); w.z=max(w.z,max(in_,bead));
        }
    }
    vec4 b=textureLod(dropMap,vec2(q.x,-q.y)/.64,max(0.,log2(px*1600.)-.35)); float life=fract(b.b+turn*9.); life=smoothstep(0.,.10,life)*smoothstep(1.,.86,life)*smoothstep(0.,.25,now.x*1.25-b.b)*(1.-w.w)*(1.-w.z)*smoothstep(.35,.65,b.a+life*.3);
    w.xy+=(b.rg*2.-1.)*vec2(-1.,1.)*life*1.05; w.z=max(w.z,life*b.a); return w;
}
void main() {
    highp vec3 d=normalize(ray);
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    // por qué vidrio sale esta mirada: el ventanal o uno de los dos del techo
    highp float side=d.x*ROOF.x>-d.y*ROOF.y && d.x>0. ? 1. : -1.; highp float a=d.z>1e-4?(ROOM.y-eye.z)/d.z:1e4, r1=dot(vec2(ROOF.x,ROOF.y),d.xy), r2=dot(vec2(-ROOF.x,ROOF.y),d.xy);
    highp float b1=r1>1e-4?(ROOF.z-dot(vec2(ROOF.x,ROOF.y),eye.xy))/r1:1e4, b2=r2>1e-4?(ROOF.z-dot(vec2(-ROOF.x,ROOF.y),eye.xy))/r2:1e4, b=min(b1,b2), t=min(a,b); side=b1<b2?1.:-1.;
    highp vec3 h=eye+d*t, N=a<b?vec3(0.,0.,-1.):vec3(-side*ROOF.x,-ROOF.y,0.), X=a<b?vec3(1.,0.,0.):vec3(0.,0.,1.), Y=a<b?vec3(0.,1.,0.):vec3(-side*ROOF.y,ROOF.x,0.);
    if(a>=b && (h.z<-1.99 || h.z>-.91)) { finish(vec3(.030,.018,.010)*(skyIn+cabin)); return; }   // (una rendija entre dos tablas: no se ve para afuera)
    if(envPass) { finish(outside(d,1.5)); return; }
    highp vec2 q=vec2(dot(h,X),dot(h,Y)); highp float px=t*max(length(dFdx(d)),length(dFdy(d)));
    float f=.04+.96*pow(1.-clamp(-dot(d,N),0.,1.),5.); vec3 in_=env(boxed(h,reflect(d,N)),1.3);
    if(now.x<=0.) { finish(outside(d,0.)*(1.-f)+in_*f*.9); return; }   // seco: el vidrio está limpio, y no hay nada más que mirar
    vec4 w=water(q,px);
    float wet=max(w.z,w.w); highp vec3 d2=normalize(d-(X*w.x+Y*w.y)*.95);
    vec3 c=outside(d2,mix(1.25*now.x,w.z*1.1,wet)); c=mix(c,air*1.1,.07*now.x*(1.-wet));   // (el vidrio empañado; donde pasó una gota, limpio)
    c=c*(1.-f)+in_*f*.9; if(w.z>.01) c+=env(boxed(h,reflect(d,normalize(N-(X*w.x+Y*w.y)*.8))),2.)*w.z*.10;
    finish(c);
})";
// Pone la hora en cada capa del jardín, de a una por cuadro y solo cuando cambia (updateEstudio). Así verlo cuesta lo mismo a toda hora
static const char *ESTUDIO_GARDEN_VS = R"(
out highp vec2 at;
void main() { vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2)); at=p; gl_Position=vec4(p*2.-1.,0.,1.); })";
static const char *ESTUDIO_GARDEN_FS = R"(
in highp vec2 at;
uniform int layer_;
uniform highp sampler2D plateMap,shineMap;
highp float speck(highp vec2 p) { highp vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
void main() {
    vec4 t=textureLod(plateMap,at,0.); vec3 e3=textureLod(shineMap,at,0.).rgb; float e=layer_==0?e3.r:layer_==1?e3.g:layer_==2?e3.b:0.; e*=e; e=e/(1.004-e)*now.w;
    const vec3 HUE=vec3(1.,.56,.22);
    if(layer_==0) {   // el fondo, en ángulos: ±80° a lo ancho, de −28° a 52° de alto
        highp vec2 a=vec2((at.x-.5)*160.,52.-80.*at.y), r=radians(a); highp vec3 d=vec3(sin(r.x)*cos(r.y),sin(r.y),cos(r.x)*cos(r.y));
        float top=1.-smoothstep(42.,51.,a.y), side=1.-smoothstep(62.,79.,abs(a.x)), k=pow(clamp((a.y+2.)/46.,0.,1.),.7), s=dot(d,sunWay), n=t.g-.47;
        vec3 halo=warm*(.40*exp((s-1.)*7.)+.55*exp((s-1.)*60.))*side, c=mix(skyline,zenith,k)+halo*top;
        float puff=smoothstep(.02,.20,n+.09*sin(a.x*.13+a.y*.09))*(.35+.65*smoothstep(0.,14.,a.y))*top;   // nubes sueltas, encendidas del lado del sol
        c=mix(c,mix(zenith*.35+skyline*.62,skyline*.9+warm*(.18+.55*sky.w),smoothstep(-.02,.22,n))+halo*.8,puff*.62*(1.-sky.y));
        c*=1.+n*1.5*(.3+k)*sky.y;
        // la luna, y las estrellas
        float away=1.-sky.y; highp float disc=degrees(acos(clamp(s,-1.,1.)));
        c+=(sky.z>.0?vec3(1.5,1.55,1.6)*smoothstep(1.15,1.0,disc)*sky.z:vec3(40.,30.,18.)*smoothstep(.62,.45,disc)*(warm.r>.2?1.:0.)*away)*side*top;
        highp vec2 g=at*vec2(2048.,1024.)/8., id=floor(g), o=vec2(speck(id),speck(id+37.))*.7+.15; float mag=speck(id+91.); c+=vec3(.75,.85,1.)*(1.-smoothstep(.02,.085,length(fract(g)-o)))*pow(mag,14.)*1.1*sky.z*top*(1.-puff);
        // las sierras: cuanto más lejos, más del color del aire
        vec3 hills=mix(vec3(.040,.065,.062)*(leafSky+leafSun*.7),air+halo*.45,t.r*mix(.80,1.,sky.y)); c=mix(c,hills,t.a)+HUE*e;
        color=vec4(sqrt(c/(1.+c)),1.); return;
    }
    vec3 c=t.rgb*t.rgb; c=c/(1.004-c)/max(t.a,.02);
    highp float wide=layer_==1?110.:layer_==2?48.:22., z=layer_==1?34.:layer_==2?15.:6.5, y=(1.-at.y)*wide*.5; vec3 d=normalize(vec3((at.x-.5)*wide,y-(layer_==1?12.9:layer_==2?7.4:3.5),z));
    float s=dot(d,sunWay), lum=dot(c,vec3(.3,.6,.1)), lit=smoothstep(.02,.17,lum), fog=(layer_==1?.42:layer_==2?.15:.05); fog+=(1.-fog)*.35*exp(-max(0.,y-1.5)*(5.625/(wide*.5))); fog=mix(min(1.,fog),1.-(1.-min(1.,fog))*sqrt(1.-min(1.,fog))*.95,.6*suave)*sky.x;
    // la luz del cielo, el sol en las hojas de arriba, y el que las atraviesa cuando está atrás
    vec3 o=c*(leafSky+leafSun*lit*(.35+.45*smoothstep(1.,-.6,s))+leafSun*smoothstep(.03,.20,lum)*exp((s-1.)*5.)*.55+HUE*min(e,1.2)*16.);
    o=mix(o,air+warm*.42*exp((s-1.)*6.),fog)*t.a+HUE*e;
    color=vec4(sqrt(o/(1.+o)),t.a);
})";
static const char *ESTUDIO_SUN_VS = R"(
layout(location=0) in vec3 at;
void main() { gl_Position=vec4(sunSpace(at)*2.-1.,1.); })";
static const char *ESTUDIO_SUN_FS = R"(void main() { })";
// Lo mismo para la sombra y para quien la lee: el cuarto entero visto desde el sol
static const char *ESTUDIO_SUN = R"(
highp vec3 sunSpace(highp vec3 p) { highp vec3 X=normalize(cross(vec3(0.,1.,0.),sunWay)), Y=cross(sunWay,X); p-=vec3(0.,1.7,-.4); return vec3(dot(p,X)/4.3,dot(p,Y)/4.3,-dot(p,sunWay)/5.)*.5+.5; }
)";
static const char *ESTUDIO_VS = R"(
layout(location=0) in vec3 at;
layout(location=1) in vec2 uv;
layout(location=2) in vec2 lm;
layout(location=3) in vec4 face;    // normal; material
layout(location=4) in vec4 along;   // tangente; qué detalle lleva
layout(location=5) in vec4 tint;    // color; brillo
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
out highp vec3 pos;
out highp vec2 cell,light;
out highp vec3 sunAt;
out mediump vec3 normal,tangent;
flat out highp vec2 kind;
flat out mediump vec4 paint;
void main() {
    pos=at; sunAt=sunSpace(at); cell=uv; light=lm; normal=face.xyz; tangent=along.xyz; kind=floor(vec2(face.w,along.w)*127.+.5); paint=vec4(tint.rgb*tint.rgb,tint.a*31.875);
    vec2 xz=vec2(-front.y,front.x)*at.x+front*at.z;
    gl_Position=vp*vec4(base+vec3(xz.x,at.y,xz.y),1.);
})";
static const char *ESTUDIO_FS = R"(
in highp vec3 pos;
in highp vec2 cell,light;
in highp vec3 sunAt;
uniform mediump sampler2DShadow sunMap;
in mediump vec3 normal,tangent;
flat in highp vec2 kind;
flat in mediump vec4 paint;
uniform highp vec3 eye;
uniform vec3 spill;
uniform mediump sampler2D skyLight,lampLight,wayMap;
uniform mediump sampler2DArray materiaMap;
highp float value(highp vec2 p) { highp vec2 i=floor(p), f=fract(p); f*=f*(3.-2.*f); return mix(mix(hash(i),hash(i+vec2(1.,0.)),f.x),mix(hash(i+vec2(0.,1.)),hash(i+1.),f.x),f.y); }
// El fuego de la salamandra: llamas que suben, brasas y dos leños (q en metros, el vidrio mide 0,37)
vec3 fire(highp vec2 q) {
    highp float t=phase*114.59; highp vec2 p=vec2(q.x-.185,q.y-.05); highp float sway=.020*sin(t*1.7+q.y*14.)+.012*sin(t*2.9+q.y*25.);
    float n=value(vec2(q.x*26.+sway*30.,q.y*13.-t*2.1))*.6+value(vec2(q.x*55.,q.y*26.-t*3.7))*.4, tall=.17+.07*value(vec2(q.x*13.,t*.9))+.04*sin(t*.63), body=(1.-abs(p.x+sway)/.135)*1.25-p.y/tall;
    float f=smoothstep(.05,.75,body+n*.75-.35); vec3 c=mix(vec3(.9,.16,.02),vec3(1.7,.80,.24),smoothstep(.35,1.,f*(.5+n*.7)))*f*2.6;
    highp float l1=length(vec2((q.x-.155)*.16,q.y-.052+(q.x-.16)*.10)), l2=length(vec2((q.x-.225)*.16,q.y-.088-(q.x-.20)*.22)); float log_=max(smoothstep(.034,.028,l1),smoothstep(.030,.024,l2));
    float ember=pow(value(q*vec2(70.,110.)+vec2(0.,t*.05)),3.)*(.75+.25*sin(t*1.3+q.x*40.)); c=mix(c,vec3(1.5,.32,.05)*ember*1.6+vec3(.016,.010,.008),log_); c+=vec3(1.2,.25,.04)*smoothstep(.045,.0,q.y)*(.25+ember*1.4); return c;
}
// ¿El rayo que viene del sol pasa por un vidrio? (sin esto se colaba un hilo de luz por cada unión de las paredes)
bool glazed(highp vec3 p) {
    highp vec3 a=sunWay; highp float side=a.x<0.?-1.:1., f=a.z>1e-3?(ROOM.y-p.z)/a.z:1e4, k=side*a.x*ROOF.x+a.y*ROOF.y, u=k>1e-3?(ROOF.z-(side*p.x*ROOF.x+p.y*ROOF.y))/k:1e4, w=(side*ROOM.x-p.x)/a.x; highp vec3 q=p+a*min(f,u);
    return w>min(f,u) && (f<u?q.y>.57:q.z>-1.96 && q.z<-.94);
}
void main() {
    highp vec3 v=pos-eye; highp float dist=length(v); highp vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float mat=kind.x, code=kind.y; vec3 t=paint.rgb;
    vec4 A=textureLod(skyLight,light,0.), B=textureLod(lampLight,light,0.); vec3 ext=A.rgb*A.rgb, lamp=B.rgb*B.rgb; ext/=1.004-ext; lamp/=1.004-lamp; lamp*=cabin*4.6; if(cabin<.99) { highp vec3 g=vec3(1.05,.42,-2.45)-pos; highp float q=dot(g,g); lamp+=vec3(1.,.40,.11)*(1.-cabin)*.55*max(0.,dot(normal,g)*inversesqrt(q)*.8+.2)*smoothstep(-2.62,-2.3,pos.z)/(.35+q); }   // sin las lámparas, el fuego alumbra
    ext*=skyIn*mix(2.2,1.3,cabin*(1.-smoothstep(1.,2.,skyIn.r))); float ao=B.a;
    vec3 n=normalize(normal);
    float sun=0.;   // el sol (o la luna) que entra, con la sombra de los árboles
    if(sunGlow.g>.004 && dot(n,sunWay)*(dot(n,d)>0.?-1.:1.)>0. && glazed(pos)) { sun=texture(sunMap,vec3(sunAt.xy,sunAt.z-.0022)); if(sun>0.) { highp float t=phase*180.; highp vec2 q=sunAt.xy*vec2(30.,24.)+vec2(.35*sin(t),.2*sin(t*1.7)); sun*=mix(1.,smoothstep(.22,.62,value(q)*.65+value(q*2.7)*.35),.35+.5*sky.w); } }
    if(mat>5.5 && mat<6.5) {   // lo que brilla: las pantallas de tela muestran la trama
        float shade_=paint.a<7.?.80+.20*texture(materiaMap,vec3(cell*3.,2.),1.7*suave).a+.35*pow(max(0.,dot(n,-d)),2.):1.; finish(mix(t*(ext+.02)*.6,t*(paint.a<7.?vec3(1.15,.86,.60)*1.05*shade_:vec3(min(paint.a,9.)*.42)),cabin)); return;
    }
    if(mat>6.5 && mat<7.5) { finish(fire(cell)*mix(.30,1.,cabin)+env(boxed(pos,reflect(d,n)),2.)*.05); return; }
    if(dot(n,d)>0.) n=-n;
    if(mat>7.5 && mat<8.5) {   // hojas: la luz también las atraviesa
        vec3 c=t*(ext+lamp+sunGlow*sun*.55)*1.75*(.6+.5*smoothstep(.0,.05,cell.y))*(.82+.18*smoothstep(.0,.0016,abs(cell.x-.5*0.))); vec3 r=env(boxed(pos,reflect(d,n)),4.); finish(c+r*(.03+.25*pow(1.-max(0.,-dot(n,d)),5.))*ao); return;
    }
    vec3 T=normalize(tangent), Bt=cross(n,T); highp vec2 px=vec2(length(dFdx(cell)),length(dFdy(cell))); float w=max(px.x,px.y), gap=1., tone=1., deep=.55, metal=mat>.5 && mat<1.5?1.:0., layer=0., scale=.7; highp vec2 q=cell; vec2 edge=vec2(0.); bool turn=false;
    highp float own=fract(dot(t,vec3(91.7,57.3,31.9))*7.);   // (cada pieza, un pedazo distinto de la textura)
    if(metal>.5) { layer=1.; scale=1.5; }
    else if(mat<.5) deep=.7;
    else if(mat<2.5) { layer=code>.5?0.:2.; scale=code>.5?.7:2.2; deep=code>.5?.35:.8; }
    else if(mat<3.5) {   // madera
        layer=3.; scale=.85; deep=.5;
        if(code<1.5) { turn=code>.5; q+=vec2(own*7.,own*13.); }
        else if(code<20.5) {   // el piso: tablas largas
            highp float b=pos.x/.118, id=floor(b), h=hash(vec2(id,3.)), l=pos.z/1.55+h*7., il=floor(l); highp vec2 e=vec2(abs(fract(b)-.5)*-.118+.059,abs(fract(l)-.5)*-1.55+.775); float j=min(e.x,e.y); gap=smoothstep(.0006,.0018+w,j); h=hash(vec2(id*3.+1.,il)); tone=.78+.44*h; q=vec2(pos.z+h*9.,pos.x+h*5.); edge.x=sign(fract(b)-.5)*smoothstep(.005+w,.001,e.x)*.25;
        } else if(code<23.5) {   // friso, techo y puerta: tablas angostas con su canaleta
            highp float x=code>21.5 && code<22.5?cell.y:cell.x, wd=code<21.5?.092:code<22.5?.128:.110, b=x/wd, id=floor(b), h=hash(vec2(id,code+floor(own*50.))), e=(.5-abs(fract(b)-.5))*wd; gap=smoothstep(.0012,.0034+w,e); tone=.84+.32*h; float s=sign(fract(b)-.5)*smoothstep(.009+w,.002,e)*.55;
            if(code>21.5 && code<22.5) { q=vec2(cell.x+h*9.+pos.z*0.,cell.y+h*5.); edge.y=s; } else { turn=true; q=cell+vec2(h*5.,h*9.); edge.x=s; }
        } else { highp float r=cell.y*170.; tone=.80+.25*sin(r+sin(cell.x*9.)*.8)*(1.-smoothstep(.002,.006,w)); }
    }
    else if(mat<4.5) { layer=4.; scale=2.6; deep=.75; }
    else if(mat<9.5) {   // ladrillos, trabados
        layer=6.; scale=1.1; highp vec2 S=vec2(.235,.074), g=pos.xy*vec2(-1.,1.)/S; g.x+=.5*mod(floor(g.y),2.); highp vec2 id=floor(g); highp vec2 e=(.5-abs(fract(g)-.5))*S; float h=hash(id), wob=(texture(materiaMap,vec3(pos.xy*1.7,6.)).a-.58)*.012, j=min(e.x,e.y)+wob; gap=smoothstep(.0045,.0075+w*.7,j);
        tone=.62+.75*h; t=mix(t,t*vec3(.72,.95,1.25),step(.78,hash(id+9.))); t=mix(vec3(.30,.275,.245),t*tone,gap); tone=1.; gap=.72+.28*gap; edge=sign(fract(g)-.5)*vec2(e.x<e.y?1.:0.,e.x<e.y?0.:1.)*smoothstep(.013+w,.005,j)*.55; q=pos.xy*vec2(-1.,1.)+id*.37; deep=.9;
    }
    else if(mat<10.5) {   // libros
        layer=4.; scale=3.2; deep=.25;
        if(code<5.5) {   // el lomo: nervios, filetes y un título de mentira
            float wd=paint.a/400., x=cell.x/wd, far_=1.-smoothstep(.0016,.0045,w); highp float y=cell.y; vec3 gold=vec3(.62,.42,.14), ink=dot(t,vec3(.33))>.25?vec3(.05,.04,.035):gold; float g=0.;
            if(code<1.5) { float r=min(abs(y-.035),min(abs(y-.075),abs(y-.150))); g=smoothstep(.0012+w*.6,.0006,r); edge.y=-sign(fract(y*20.)-.5)*0.; }
            else if(code<2.5) { float b=step(.060,y)*step(y,.112); t=mix(t,vec3(.055,.03,.022),b*.85); g=smoothstep(.0010+w*.6,.0004,min(abs(y-.060),abs(y-.112))); if(b>.5) ink=gold; }
            else if(code<3.5) { float r=abs(fract(y/.042)-.5)*.042; edge.y=sign(fract(y/.042)-.5)*smoothstep(.006,.002,r)*.7; g=smoothstep(.0009+w*.6,.0003,abs(r-.0062)); }
            else if(code<4.5) t=mix(t,vec3(.62,.57,.47),step(.052,y)*step(y,.150)*.85);
            if(code>3.5 && code<4.5) ink=vec3(.05,.04,.035);
            highp float a=y-(code<2.5 && code>1.5?.064:.082), len_=code<2.5 && code>1.5?.044:.062; if(a>0. && a<len_ && wd>.017) { float rows=wd>.030?2.:1., ry=(x-.5)*rows*1.6+rows*.5, row=floor(ry), fr=fract(ry); if(row>=0. && row<rows) g=max(g,step(.22,fr)*step(fr,.74)*step(.30,hash(vec2(floor(a/.0032),row+floor(own*90.))))*step(a,len_*(.6+.4*hash(vec2(row,own*30.))))*.9); }
            t=mix(t,ink,g*far_); t*=.72+.28*smoothstep(0.,.16,min(x,1.-x)); if(dot(ink-gold,ink-gold)<.01) metal=g*far_*.8;
        } else if(code<6.5) { }
        else { layer=0.; deep=.1; highp float l=code<8.5?(px.x>px.y*0.?cell.y:cell.x):0.;
            if(code<8.5) tone=.80+.20*sin(cell.y*2600.)*(1.-smoothstep(.0006,.0018,w));
            else if(code<10.5) {   // un cuaderno escrito, o un dibujo
                float ink=0.; if(code<9.5) { highp float r=cell.y/.0098, x=cell.x; ink=step(.014,x)*step(x,.135)*step(1.6,r)*step(r,19.)*step(.30,fract(r))*step(fract(r),.66)*step(.24,hash(vec2(floor(x/.0036),floor(r)+floor(own*40.))))*.75; }
                else { highp vec2 p=cell-vec2(.105,.15); highp float h_=.018*sin(p.x*70.)+.030*sin(p.x*31.+1.); ink=max(smoothstep(.0014+w,.0004,abs(p.y-h_)),smoothstep(.0012+w,.0004,abs(p.y+.030-h_*.5)))*step(abs(p.x),.08)+smoothstep(.0014+w,.0004,abs(length(p-vec2(.03,.06))-.018)); }
                t=mix(t,vec3(.07,.075,.10),ink*(1.-smoothstep(.0012,.005,w))*.85+ink*.25*smoothstep(.0012,.005,w)); }
        }
    }
    else if(mat<11.5) {   // alfombra de lana, con su guarda
        layer=5.; scale=3.; deep=.9; q=pos.xz;
        if(code>.5) { highp vec2 S=vec2(2.84,2.10), c=cell-S*.5, e=S*.5-abs(c); float j=min(e.x,e.y)+(texture(materiaMap,vec3(q*3.,5.)).a-.6)*.010, wv=w+.0015; vec3 dark=vec3(.115,.095,.080), rust=vec3(.30,.095,.035);
            float b1=smoothstep(.055-wv,.055+wv,j)*smoothstep(.085+wv,.085-wv,j), b2=smoothstep(.105-wv,.105+wv,j)*smoothstep(.225+wv,.225-wv,j), b3=smoothstep(.245-wv,.245+wv,j)*smoothstep(.260+wv,.260-wv,j);
            highp float l=e.x<e.y?c.y:c.x; float z=abs(fract(l/.12)-.5)*.12, zig=smoothstep(wv,-wv,abs((j-.165)-(z-.03)*1.25)-.011); t=mix(t,dark,b1); t=mix(t,rust,b2); t=mix(t,vec3(.40,.33,.23),b2*zig); t=mix(t,dark,b3);
            if(j>.30) { highp vec2 g=abs(fract(c/vec2(.56,.375))-.5)*vec2(.56,.375); float r=g.x*.86+g.y; t=mix(t,dark,smoothstep(wv,-wv,abs(r-.150)-.0055)*.75); t=mix(t,rust,smoothstep(wv,-wv,r-.042)*.8); }
        }
    }
    else if(mat<12.5) { deep=.12; }
    else if(mat<13.5) { layer=6.; scale=.8; }
    else if(mat<14.5) { deep=.2; if(code>.5) { highp float r=length(pos.xz-vec2(2.34,-2.06)); tone=.7+.3*sin(r*2400.)*(1.-smoothstep(.0005,.0015,w)); } }
    else {   // láminas enmarcadas, y un globo
        deep=.1; if(code>2.5) { float land=smoothstep(.50,.53,value(vec2(cell.x*22.,cell.y*26.))*.65+value(cell*60.)*.35); t=mix(vec3(.13,.20,.21),vec3(.46,.36,.20),land); }
        else { highp vec2 p=cell; float m=min(min(p.x,1.-p.x),min(p.y,1.-p.y)); if(m>.13) { p=(p-.13)/.74; vec3 s=mix(vec3(.62,.40,.20),vec3(.62,.55,.42),p.y);
            if(code<.5) { s=mix(s,vec3(.60,.20,.06),smoothstep(.115,.108,length((p-vec2(.62,.66))*vec2(1.,1.3)))); for(int i=0;i<4;i++) { float f=float(i), y=.56-.13*f+.10*value(vec2(p.x*(3.+f)+f*7.,f))+.03*value(vec2(p.x*14.,f+4.)); s=mix(s,mix(vec3(.38,.36,.33),vec3(.055,.075,.085),f/3.),smoothstep(.004,-.004,p.y-y)); } }
            else if(code<1.5) { s=vec3(.60,.54,.43); for(int i=0;i<7;i++) { float f=float(i), sd=mod(f,2.)*2.-1.; highp vec2 e=p-vec2(.5+sd*.15,.26+f*.085); e=vec2(e.x*.82+e.y*sd*-.57,e.x*sd*.57+e.y*.82); s=mix(s,mix(vec3(.10,.15,.075),vec3(.30,.13,.04),f/7.),smoothstep(1.,.93,length(e/vec2(.145,.048)))); } s=mix(s,vec3(.12,.10,.06),smoothstep(.007,.004,abs(p.x-.5))*step(p.y,.86)*step(.06,p.y)); }
            else { s=vec3(.58,.52,.41); s=mix(s,vec3(.42,.13,.045),smoothstep(.252,.247,length((p-vec2(.40,.60))*vec2(1.,1.2)))); s=mix(s,vec3(.075,.085,.095),smoothstep(.004,-.004,p.y-.30-.10*sin(p.x*5.+.6))*.95); s=mix(s,vec3(.52,.34,.09),smoothstep(.004,-.004,abs(p.y-.36-.10*sin(p.x*5.+.6))-.012)); }
            t=s; } }
    }
    vec4 m=texture(materiaMap,vec3((turn?q.yx:q)*scale,layer),1.7*suave); vec2 slope=(m.rg-.5)*2.*deep*(1.-.35*suave); if(turn) slope=slope.yx;
    float rough=m.b; if(mat>11.5 && mat<12.5) rough=.16+.12*m.b; else if(mat>14.5) rough=.30; else if(mat>9.5 && mat<10.5) rough=code<6.5?.50:.85; else if(mat>13.5 && mat<14.5) rough=code>.5?.25:.55; else if(mat>1.5 && mat<2.5 && code>.5) rough=.34; else if(mat>2.5 && mat<3.5 && code>19.5 && code<20.5) rough=m.b*.72;
    vec3 albedo=t*tone*m.a*1.62*(.35+.65*gap); slope+=edge; slope*=1.-smoothstep(.002,.012,w)*.7;
    highp vec3 n2=normalize(n+T*slope.x+Bt*slope.y); rough=clamp(rough+.2*length(fwidth(n2)),.06,1.); float nv=max(dot(n2,-d),.03); highp vec3 r=reflect(d,n2);
    // de dónde viene la mayor parte de la luz: con eso se notan la veta, las costuras y los ladrillos
    vec3 way=textureLod(wayMap,light,0.).rgb*2.-1.; float sharp=clamp(length(way),.02,1.); way/=sharp; vec3 lit=ext+lamp, beam=sunGlow*sun*max(0.,dot(n2,sunWay)); float relief=clamp(1.+dot(n2-n,way)*sharp/max(.30,dot(n,way)),.25,2.2);
    vec3 F=reflectance(mix(vec3(.04),albedo,metal),rough,nv)*mix(1.,gap,.6), e=env(boxed(pos,r),rough*6.-.3)*mix(1.,ao,.8);
    vec3 c=albedo*(1.-metal*.75)*(lit*relief+beam+spill*(mat>10.5 && mat<11.5?.6:.45)*exp(-dist*.35))+F*(e+lit*lobe(n2,d,way,max(rough,mix(.95,.30,sharp)))*sharp*2.2+(sun>0.?beam*lobe(n2,d,sunWay,max(rough,.12))*2.5:vec3(0.)));
    finish(c);
})";
