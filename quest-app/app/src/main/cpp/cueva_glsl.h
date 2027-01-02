#pragma once
// Los shaders de la Cueva (cueva.h los usa en el visor; tools/cueva/vista.py, en la compu). Metros; +z hacia la boca.
static const char *CUEVA_LIGHT = R"(
uniform float minute;
flat out vec3 S,M,sunC,moonC,zenith,skyline,glow,up,lampC;
flat out vec4 sky;      // recorrido del sol, recorrido de la luna, cuánto es de noche, cuánto es ocaso
flat out vec4 giS,giM;  // cuánto pesa cada una de las cuatro horas en que se midió el rebote de la luz
vec3 along(float s) {   // el mismo recorrido con el que se hornearon las sombras (cueva.c, valle.c)
    float t=s*3.14159265,c=-cos(t),k=sin(t);
    return vec3(-.295520*c+.448503*k,.882948*k,.955336*c+.138738*k);
}
vec4 near4(float s) {   // (.12 .46 .74 .90)
    vec4 w=vec4(1.-smoothstep(.12,.46,s),smoothstep(.12,.46,s)*(1.-smoothstep(.46,.74,s)),smoothstep(.46,.74,s)*(1.-smoothstep(.74,.90,s)),smoothstep(.74,.90,s));
    return w*smoothstep(-.02,.06,s)*(1.-smoothstep(.98,1.04,s));
}
void lights() {
    float s=(minute-330.)/820., m=(minute<690.?minute+750.:minute-690.)/820.;
    S=along(clamp(s,-.42,1.42)); M=along(clamp(m,-.1,1.1));
    float h=S.y, day=smoothstep(-.12,.14,h), high=smoothstep(.05,.50,h), low=exp(-pow(max(h,0.)*4.6,1.4))*smoothstep(-.18,.01,h);
    sunC=mix(vec3(3.5,1.32,.38),vec3(2.05,1.86,1.58),smoothstep(.0,.38,h))*smoothstep(-.012,.055,h);
    zenith=mix(vec3(.0065,.0125,.036),mix(vec3(.10,.15,.29),vec3(.055,.155,.40),high),day);
    skyline=mix(vec3(.024,.038,.075),mix(vec3(.56,.30,.19),vec3(.38,.50,.62),high),day)+vec3(.17,.045,.015)*low;
    glow=mix(vec3(1.45,.56,.17),vec3(.85,.80,.68),high)*smoothstep(-.18,.05,h);
    float night=1.-smoothstep(-.17,-.02,h);
    moonC=vec3(.115,.165,.260)*smoothstep(-.01,.12,M.y)*night;
    up=mix(zenith,skyline,.32)*1.25+moonC*.10;
    lampC=vec3(2.5,1.08,.31)*(1.-smoothstep(.09,.26,h));   // (de día, apagado; se prende cuando baja el sol)
    sky=vec4(.05+.9*s,.05+.9*m,night,low); giS=near4(s); giM=near4(m);
}
)";
static const char *CUEVA_COMMON = R"(
uniform highp float phase;
uniform bool linearOutput;
uniform vec4 aperture;
uniform mediump sampler2D grainMap;   // nubes y niebla en B, grano en A (la misma de Siroco)
out vec4 color;
vec3 air(vec3 d) {
    float y=max(d.y,0.), k=dot(d,S), g=max(0.,1.-k);
    vec3 c=mix(zenith,skyline,exp(-y*4.4));
    c+=glow*(.55*exp(-g*26.)+.20*exp(-g*4.2))*(.35+.65*exp(-y*3.))+glow*vec3(1.,.93,.80)*.9*exp(-g*230.);
    c+=vec3(.16,.07,.12)*sky.w*smoothstep(.2,-.9,k)*exp(-pow((y-.16)*8.,2.));
    return c+moonC*(.35*exp(-(1.-dot(d,M))*32.)+.10*exp(-y*5.));
}
float seen(float s,vec2 span) { return smoothstep(span.x-.006,span.x+.006,s)*(1.-smoothstep(span.y-.006,span.y+.006,s)); }
void finish(vec3 c,float a) {
    c*=mix(1.,1.45,sky.z);
    c=c*(2.51*c+.03)/(c*(2.43*c+.59)+.14);
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,a);
}
)";
// El valle, el lago y el cielo en una dirección cualquiera: la vista por la boca, y también lo que refleja la pileta
// La pantalla de la Mac y una ventana más, en espejo exacto (las mismas copias que refleja el lago de Aurora)
static const char *SCREEN_ECHO = R"(
uniform highp vec4 centers[2];
uniform highp vec2 sizes[2];
uniform highp vec3 echoRight[2],echoUp[2];
uniform mediump sampler2D mirror0,mirror1;
vec4 echoOf(int i,mediump sampler2D screen,highp vec3 p,highp vec3 r,float soft) {
    if(centers[i].w<=0.) return vec4(0.);
    highp vec3 n=cross(echoRight[i],echoUp[i]); highp float den=dot(n,r); if(abs(den)<.03) return vec4(0.);
    highp float t=dot(n,centers[i].xyz-p)/den; if(t<=0.) return vec4(0.);
    highp vec3 q=p+t*r-centers[i].xyz; highp vec2 uv=.5+vec2(dot(q,echoRight[i]),dot(q,echoUp[i]))/max(sizes[i],vec2(.01));
    vec2 e=smoothstep(-soft,soft+.01,min(uv,1.-uv)); float k=e.x*e.y*centers[i].w; if(k<=0.) return vec4(0.);
    vec3 c=vec3(0.); uv=clamp(uv,.002,.998);
    for(int j=0;j<4;j++) c+=textureLod(screen,clamp(uv+soft*.45*vec2(j<2?-1.:1.,j%2==0?-1.:1.),.002,.998),0.).rgb*.25;
    return vec4(c*c*1.25,k);
}
vec3 screens(vec3 c,highp vec3 p,highp vec3 r,float soft) {
    vec4 a=echoOf(1,mirror1,p,r,soft), b=echoOf(0,mirror0,p,r,soft);
    return mix(mix(c,a.rgb,a.a),b.rgb,b.a);
}
)";
static const char *CUEVA_VALLEY = R"(
uniform highp sampler2D farLight,farShape,horizon;
uniform mediump sampler2D farColor;
float hash(vec2 p) { vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
float rowOf(float y) { return y<-.36?.07*(y+.80)/.44:y<-.14?.07+.12*(y+.36)/.22:y<0.?.19+.34*(y+.14)/.14:y<.34?.53+.36*y/.34:.89+.11*(y-.34)/.28; }
float yOf(float v) { return v<.07?-.80+.44*v/.07:v<.19?-.36+.22*(v-.07)/.12:v<.53?-.14+.14*(v-.19)/.34:v<.89?.34*(v-.53)/.36:.34+.28*(v-.89)/.11; }
float edgeOf(float az) { return yOf(textureLod(horizon,vec2(az/2.9321531+.5,.5),0.).r); }
vec3 stars(vec3 d,float footprint) {
    vec3 a=abs(d); vec2 s=a.y>max(a.x,a.z)?d.xz/a.y:a.x>a.z?vec2(d.y/a.x,d.z/a.x+3.):vec2(d.y/a.z,d.x/a.z+7.);
    vec3 c=vec3(0.); s*=95.; vec2 id=floor(s); float k=hash(id);
    if(k>.78) {
        vec2 pt=fract(s)-.2-.6*vec2(hash(id+5.),hash(id+11.)); float r=min(.2,sqrt(.0030+1.7*footprint*footprint)), b=(k-.78)*4.5;
        c=mix(vec3(1.,.82,.62),vec3(.66,.80,1.),hash(id+23.))*(.32+5.2*b*b*b*b)*(1.-smoothstep(0.,r,length(pt)))*(.0062/(r*r));
    }
    vec3 axis=normalize(vec3(.46,.66,-.58)); float band=dot(d,axis),w=exp(-band*band*17.);
    vec2 q=vec2(dot(d,normalize(cross(axis,vec3(0,1,0)))),band*1.6);
    float n=textureLod(grainMap,q*.55+.1,1.).b, dark=textureLod(grainMap,q*vec2(1.1,1.7)+.4,1.).b;
    return c+vec3(.095,.098,.130)*w*n*n*3.6*(1.-.85*smoothstep(.42,.72,dark)*exp(-band*band*90.));
}
vec3 heaven(vec3 d,float pix) {
    vec3 c=air(d); float y=max(d.y,0.);
    if(sky.z>0. && y>.01) c+=stars(d,pix*95.)*sky.z*smoothstep(.01,.20,y)*(1.-.55*clamp(moonC.b*4.,0.,1.));
    vec2 q=mat2(.92,-.39,.39,.92)*(d.xz/(y+.22));
    float a=textureLod(grainMap,q*vec2(.085,.16)+vec2(phase*.159155,.21),0.).b, b=textureLod(grainMap,q*vec2(.21,.37)+vec2(phase*.159155,.63),0.).b;
    float n=a*.72+b*.36, cloud=smoothstep(.60,.92,n)*smoothstep(.02,.14,y)*(1.-.35*smoothstep(.5,.95,y));
    // (la panza de la nube, más oscura; el borde hacia el sol, encendido)
    vec3 tint=mix(skyline*1.05,vec3(1.18,1.14,1.08),smoothstep(.05,.40,S.y))*(1.-sky.z)*(1.-.42*smoothstep(.78,1.02,n))+up*.55;
    tint+=glow*(.60*exp(-(1.-dot(d,S))*3.2)+.16*sky.w)*(1.-.5*smoothstep(.75,1.,n));
    c=mix(c,tint,cloud*(.86-(.60-1.6*min(moonC.b,.2))*sky.z));
    vec3 o=d-S; float r=length(o), R=.018+.012*sky.w;
    if(S.y>-.09) c=mix(c,mix(vec3(9.,7.8,6.),vec3(3.2,1.5,.42),sky.w),(1.-smoothstep(R-pix,R+pix,r))*(1.-.6*cloud));
    if(sky.z>0. && M.y>-.05) {
        vec3 m=d-M; float r2=length(m), RM=.028;
        if(r2<RM*1.3) {
            vec3 X=normalize(cross(vec3(0,1,0),M)), Y=cross(M,X); vec2 p=vec2(dot(m,X),dot(m,Y))/RM;
            float z=sqrt(max(0.,1.-dot(p,p))), day=smoothstep(-.06,.16,dot(vec3(p,z),normalize(vec3(.60,-.25,.62))));
            c+=vec3(1.05,1.,.93)*day*(1.15-.75*textureLod(grainMap,p*.13+.35,1.).b)*(1.-smoothstep(RM-pix,RM+pix,r2))*sky.z*(1.-.7*cloud);
        }
    }
    return c;
}
vec3 haze(vec3 c,vec3 d,float dist,float low) {   // el aire del valle: azul de lejos; al amanecer y de noche, bruma sobre el agua
    float top=max(d.y*dist+62.,0.)/520., depth=dist/(15500.-5500.*sky.w)*(top>.01?(1.-exp(-top))/top:1.);
    depth*=1.+1.25*suave;
    vec3 a=air(normalize(vec3(d.x,max(d.y*.35,.02),d.z))); a=mix(a,a*vec3(.80,.95,1.16),.6*(1.-sky.w));
    float f=1.-exp(-depth-low), to=max(dot(d,S),0.);
    a=mix(a,a*.80+sunC*vec3(1.,.86,.66)*(.035+.22*to*to*to),suave); f*=1.-.12*suave;   // (el aire toma la luz del sol)
    return mix(c,a,f);
}
const vec4 FALLS_AT=vec4(880.,950.,1090.,1310.);
const vec4 FALLS[4]=vec4[4](vec4(.4520,-.0721,.0640,.0125),vec4(.4562,.0645,.0954,.0079),vec4(.4604,.0935,.1259,.0069),vec4(.4554,.1275,.1661,.0057));
// Tierra firme en la dirección d. water: 1 donde hay lago
vec3 land(vec3 d,float az,float y,out float water,out float dist,out vec3 span) {
    vec2 st=vec2(az/2.9321531+.5,rowOf(y)); vec4 g=textureLod(farShape,st,0.); span=textureLod(farLight,st,0.).rgb;
    water=smoothstep(.42,.52,g.a); dist=60.*pow(400.,g.b);
    vec2 nn=g.rg*2.-1.; vec3 n=vec3(nn.x,sqrt(max(.02,1.-dot(nn,nn))),nn.y), k=textureLod(farColor,st,0.).rgb;
    k*=k;
    float sun=max(0.,dot(n,S))*seen(sky.x,span.xy), moon=max(0.,dot(n,M))*seen(sky.y,span.xy), hemi=.5+.5*n.y;
    vec3 sum=sunC*sun+moonC*moon*1.6+(up*mix(.6,1.,hemi)+(skyline*.16+sunC*.05)*(1.-.7*hemi))*span.z*1.05;
    sum+=glow*.06*sky.w*span.z*max(0.,.45+.55*dot(n,vec3(S.x,.15,S.z)));
    k=mix(k,dot(k,vec3(.3,.5,.2))*vec3(.92,1.02,1.22),sky.z*.6);
    vec3 c=k*sum;
    // la orilla: el agua sube y baja y rompe en espuma. La distancia sale del plano del agua (la guardada va de a saltos de 2 %)
    // y la textura se lee del tamaño del píxel: si no, la espuma quedaba en puntitos cuadrados
    if(water>0. && g.a>.60) {
        float D=63.6/max(-y,.004), lod=clamp(log2(D*D*.0000115*34.),0.,5.); vec2 p=vec2(sin(az),cos(az))*D;
        float a=textureLod(grainMap,p*.012+vec2(phase*.159155*2.,0.),max(lod-1.5,0.)).b, b=textureLod(grainMap,p*.034-vec2(0.,phase*.159155*3.),lod).b;
        float near_=smoothstep(.60,.98,g.a), swell=.5+.5*sin(phase*38.+a*9.+p.x*.02), line=1.-smoothstep(.0,.30,abs(near_-(.55+.35*swell)-(b-.5)*.55));
        float foam=clamp(line*.75*smoothstep(.30,.62,b+.25*near_)+smoothstep(.80,1.05,near_+(b-.5)*.7)*.8,0.,1.);
        c=mix(c,vec3(.80,.88,.90)*(sunC*seen(sky.x,span.xy)*.34+moonC*.6+up*.9+skyline*.12),foam*.72); water*=1.-foam*.72;
    }
    if(g.a>.15 && g.a<.36) {   // el río entre los saltos: brilla y corre
        float a=textureLod(grainMap,vec2(az*160.,y*46.-phase*.159155*26.),0.).b; c*=.72+.62*a;
    }
    if(abs(az-.4563)<.082) for(int i=0;i<4;i++) {   // las cascadas: hilos de agua que caen, y la nube de abajo
        vec4 f=FALLS[i]; float x=(az-f.x)/f.w, t=(f.z-y)/(f.z-f.y);
        if(abs(x)<6. && t>-.1 && t<1.25 && dist>FALLS_AT[i]*.94) {
            float wide=.70+.60*t, a=textureLod(grainMap,vec2(x*.055+float(i)*.3,sqrt(max(t,0.))*.55+.4*t-phase*.159155*9.)*vec2(1.,-1.),0.).b, b=textureLod(grainMap,vec2(x*.17+.4,t*.7-phase*.159155*14.)*vec2(1.,-1.),0.).b;
            float body=smoothstep(1.,.35,abs(x)/wide+.55*(.5-a))*smoothstep(-.01,.02,t)*(1.-smoothstep(.96,1.02,t))*(.55+.75*b);
            float mist=exp(-x*x*.10-pow((t-1.)*5.,2.))*(.35+.55*a);
            vec3 foam=vec3(.86,.92,.96)*(sunC*seen(sky.x,span.xy)*.42+moonC*.7+up*.95+skyline*.12);
            c=mix(c,foam,clamp(body,0.,1.)*.92); c=mix(c,foam*.85,clamp(mist,0.,1.)*.62);
        }
    }
    return c;
}
float mistAt(float az,float y,float dist) {
    float n=textureLod(grainMap,vec2(az*1.3+phase*.159155,y*4.+.3),0.).b, m=textureLod(grainMap,vec2(az*3.1-phase*.159155,y*9.),0.).b;
    float when=.10+.55*sky.w+.35*sky.z; float over=exp(-pow(max(0.,y*dist+62.)/34.,2.));
    return when*over*smoothstep(500.,2600.,dist)*smoothstep(.30,.85,n*.7+m*.35)*1.6;
}
vec3 vista(vec3 d,float pix) {
    float az=atan(d.x,d.z); if(abs(az)>1.45) return heaven(d,pix);
    float edge=edgeOf(az), solid=smoothstep(-.75*pix,.75*pix,edge-d.y);
    vec3 c=vec3(0.); if(solid<1.) c=heaven(d,pix);
    if(solid<=0.) return c;
    float y=max(min(d.y,edge-.0004),-.795), water,dist; vec3 span, k=land(d,az,y,water,dist,span);
    if(water>0.) {
        dist=mix(dist,63.6/max(.0035,-y),water); vec2 p=vec2(sin(az),cos(az))*dist;
        // olas chicas: se aplanan a lo lejos, y hay franjas de viento
        vec4 a=textureLod(grainMap,p*.011+vec2(phase*.159155*2.,0.),0.), b=textureLod(grainMap,p.yx*.0043-vec2(0.,phase*.159155),0.), e=textureLod(grainMap,p*.047+vec2(-phase*.159155*3.,phase*.159155*2.),0.);
        float gust=smoothstep(.35,.75,textureLod(grainMap,p*vec2(.0009,.0021)+.4,0.).b), amp=(.010+.030*gust)/(1.+dist*.0011);
        vec3 n=normalize(vec3((a.b-b.b)*amp+(e.b-.5)*amp*1.2,1.,(b.b-.45)*amp+(e.a-.5)*amp*.8));
        vec3 r=reflect(d,n); r.y=max(r.y,.004);
        // lo que se refleja está a su propia distancia: una pasada para estimarla
        vec3 q=normalize(d*dist+r*900.); float qa=atan(q.x,q.z), qe=edgeOf(qa);
        float far_=60.*pow(400.,textureLod(farShape,vec2(qa/2.9321531+.5,rowOf(clamp(q.y,.0,qe-.001))),0.).b);
        q=normalize(d*dist+r*clamp(far_-dist,60.,9000.)); qa=atan(q.x,q.z); qe=edgeOf(qa);
        vec3 mir; if(q.y<qe && abs(qa)<1.45) { float w2,d2; vec3 s2; mir=land(q,qa,max(q.y,.0005),w2,d2,s2); mir=haze(mir,q,d2,0.); if(w2>.5) mir=air(r); } else mir=heaven(r,.004);
        float f=.025+.975*pow(1.-max(0.,dot(-d,n)),5.), on=seen(sky.x,span.xy);
        vec3 deep=vec3(.010,.115,.120)*(sunC*(.10+.55*max(0.,S.y))*on+up*1.1+skyline*.12)+vec3(.004,.020,.026)*moonC*3.;
        vec3 w=mix(deep,mir,clamp(f*1.05,0.,1.));
        w+=sunC*on*(pow(max(0.,dot(r,S)),420.)*5.+pow(max(0.,dot(r,S)),60.)*.22)+moonC*seen(sky.y,span.xy)*(pow(max(0.,dot(r,M)),320.)*9.+pow(max(0.,dot(r,M)),40.)*.35);
        k=mix(k,w,water);
    }
    return mix(c,haze(k,d,dist,mistAt(az,y,dist)),solid);
}
)";
static const char *CUEVA_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
static const char *CUEVA_SKY_FS = R"(
in highp vec3 ray;
void main() {
    vec3 d=normalize(ray);
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    finish(vista(d,max(length(dFdx(d)),length(dFdy(d)))),1.);
})";
static const char *CUEVA_ROCK_VS = R"(
layout(location=0) in vec4 at;     // el lugar, dentro de la caja de la gruta; y cuánto lo mueve la brisa
layout(location=1) in vec4 face;   // normal; de qué es (0 roca, 1 bronce, 2 vidrio, 3 hoja, 4 agua)
layout(location=2) in vec4 when;   // los dos ratos del día en que le da el sol: por el hueco del techo y por la boca
layout(location=3) in vec4 bounce; // el rebote del sol, a cuatro horas
layout(location=4) in vec4 more;   // cielo, farol, (la brisa), tono
layout(location=5) in vec4 skin;   // calcita, musgo, humedad, si está bajo el agua
uniform mat4 vp;
uniform vec3 base,eye;
uniform vec2 front;
uniform highp float phase;
uniform highp vec4 box;
out highp vec3 pos;
out mediump vec4 normal,span,light,cover;
void main() {
    pos=box.xyz+at.xyz*box.w;
    if(at.w>0.) { vec3 p=pos; float w=at.w*at.w; pos.x+=w*(.050*sin(phase*22.+p.x*2.1+p.z)+.022*sin(phase*47.+p.y*3.)); pos.z+=w*.045*sin(phase*17.+p.x*1.3); }
    normal=vec4(face.xyz*2.-1.,floor(face.w*255./40.+.5)); span=when; cover=vec4(skin.xyz,more.w); normal.w+=skin.w*.25;
    vec4 g=bounce*bounce*.5; float l=min(more.y,.985);
    light=vec4(more.x*more.x,dot(g,giS),dot(g,giM),l/(1.-l));
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CUEVA_ROCK_FS = R"(
in highp vec3 pos;
in mediump vec4 normal,span,light,cover;
uniform highp vec3 eye;
uniform vec3 spill;
uniform mediump sampler3D beamMap;
uniform mediump sampler2D rockMap;
const vec3 LAMP=vec3(-1.950,.452,2.500);
float hash3(highp vec3 p) { p=fract(p*vec3(.1031,.1030,.0973)); p+=dot(p,p.yxz+33.33); return fract((p.x+p.y)*p.z); }
void main() {
    highp vec3 gx=dFdx(pos), gy=dFdy(pos); highp float foot=.25*log2(dot(gx,gx)*dot(gy,gy)+1e-20)+10.+1.3*suave;   // (cuánto mide el píxel en la roca: qué copia de la textura leer)
    highp vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist, n=normalize(normal.xyz); float kind=floor(normal.w+.3), under=smoothstep(.10,.18,normal.w)*step(normal.w,.3);
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float flick=.94+.06*sin(phase*190.)*sin(phase*77.+1.), sunOn=max(seen(sky.x,span.xy),seen(sky.x,span.zw)), moonOn=max(seen(sky.y,span.xy),seen(sky.y,span.zw));
    // (adentro el ojo se acostumbra: lo del fondo se aclara más que lo de la boca)
    float deep=light.x/(light.x+.055); vec3 amb=((up*1.55+(skyline+sunC*.15)*vec3(1.12,1.,.82)*.85)*(light.x+.030*deep)*smoothstep(.0,.035,light.x)+sunC*light.y*1.25+moonC*light.z*2.6)*mix(1.,.72,sky.z)+vec3(.0006,.0009,.0016), lamp=lampC*flick*light.w, c;
#ifdef PROPS
    if(kind>.5 && kind<2.5) {   // el farol: hierro negro; el vidrio deja ver la llama, que está adentro de verdad
        highp vec3 o=LAMP-eye, D=v/length(v); vec3 r=reflect(d,n); highp float t=dot(o,D); highp vec3 q=o-D*t; highp vec2 f=vec2(length(q.xz),q.y+.004);
        f.x/=.55+.75*smoothstep(.030,-.026,f.y); float flame=exp(-dot(f,f)/.00016), halo=exp(-length(q)/.034);
        c=vec3(.012,.011,.010)*(amb*2.+sunC*sunOn*max(0.,dot(n,S))+moonC*moonOn*.4)+pow(1.-max(0.,-dot(d,n)),4.)*(amb*.10)+sunC*sunOn*pow(max(0.,dot(r,S)),30.)*.12;
        if(kind>1.5) {   // el vidrio: de día refleja el cielo; de noche, la llama
            vec3 day_=amb*2.2+sunC*sunOn*.25+lampC*.25;
            c=vec3(.030,.028,.026)*day_+air(normalize(vec3(r.x,abs(r.y)+.02,r.z)))*(.05+.5*pow(1.-max(0.,-dot(d,n)),4.))*min(1.,light.x*3.);
            c+=lampC*flick*(vec3(2.6,3.2,3.6)*flame+vec3(.62,.50,.34)*halo);
        } else c+=lampC*vec3(.018,.014,.010)*(.3+.7*smoothstep(.06,-.02,abs(pos.y-LAMP.y)-.08));   // (el borde de los hierros, apenas encendido)
    } else if(kind>2.5) {        // hojas: la luz las atraviesa
        if(dot(n,d)>0.) n=-n;
        vec3 leaf=mix(vec3(.040,.072,.022),vec3(.150,.215,.055),cover.w); float s=dot(n,S), m=dot(n,M);
        c=leaf*(amb*1.35+lamp*.55+sunC*sunOn*(max(s,0.)+.75*max(-s,0.)*vec3(1.1,1.25,.45))+moonC*moonOn*(abs(m)*1.4))+sunC*sunOn*.04*pow(max(0.,dot(reflect(d,n),S)),12.);
    }
#else
    {
        // la piedra: dos tamaños de detalle, por los dos lados que más miran
        vec3 w=pow(abs(n),vec3(6.)); w/=w.x+w.y+w.z; w=max(w-.16,0.); w/=w.x+w.y+w.z; vec3 k=vec3(0.); float hgt=0., stain=0.;
        for(int s=0;s<2;s++) {
            if(s==1 && dist>3.2) { hgt/=.55; stain*=2.; break; }   // (a esa distancia el grano fino no se ve)
            highp float q=s==0?.31:1.35; float a=s==0?1.:.75, lod=foot+(s==0?-1.69:.43);
            highp vec2 X=pos.zy*q, Y=pos.xz*q, Z=pos.xy*q; vec4 t; if(s==1) w=step(max(w.x,max(w.y,w.z)),w);   // (el grano fino, solo del lado que más mira)
            if(w.x>0.) { t=textureLod(rockMap,X,lod); k+=vec3(0.,t.g-.5,t.r-.5)*w.x*a; hgt+=t.b*w.x*(s==0?.55:.45); stain+=t.a*w.x*.5; }
            if(w.y>0.) { t=textureLod(rockMap,Y,lod); k+=vec3(t.r-.5,0.,t.g-.5)*w.y*a; hgt+=t.b*w.y*(s==0?.55:.45); stain+=t.a*w.y*.5; }
            if(w.z>0.) { t=textureLod(rockMap,Z,lod); k+=vec3(t.r-.5,t.g-.5,0.)*w.z*a; hgt+=t.b*w.z*(s==0?.55:.45); stain+=t.a*w.z*.5; }
        }
        float calc=cover.x, moss=smoothstep(.30,.62,cover.y+(.5-hgt)*.55+(stain-.5)*.35), wet=cover.z*(1.-moss*.6);
        n=normalize(n+k*mix(1.9,.55,calc)*(1.-.35*moss));
        float ao=mix(smoothstep(-.10,.60,hgt),1.,.42);
        vec3 stone=mix(vec3(.160,.130,.100),vec3(.335,.282,.215),clamp(cover.w*.60+hgt*.38+.02+(stain-.5)*.35,0.,1.));
        stone=mix(stone,vec3(.29,.195,.120),smoothstep(.55,1.05,stain+cover.w*.25)*.40);            // óxido
        stone=mix(stone,mix(vec3(.40,.315,.215),vec3(.60,.53,.415),clamp(hgt+.2*stain,0.,1.)),calc*.80);
        stone*=1.-.42*wet*(1.-.5*calc);
        stone=mix(stone,mix(vec3(.034,.050,.014),vec3(.120,.155,.038),clamp(hgt*1.1+(stain-.5)*.5,0.,1.)),moss);
        // bajo el agua, turquesa; al mediodía, con las líneas de luz del rayo que entra por el techo
        float sun=max(0.,dot(n,S))*sunOn;
        if(under>0.) {
            highp vec2 q=pos.xz*.42; float a=textureLod(grainMap,q+vec2(phase*.159155*2.,0.),0.).b-textureLod(grainMap,q*1.13-vec2(phase*.159155*2.,.3),0.).b;
            float depth=clamp((-.115-pos.y)*1.7,0.,1.); stone=mix(stone,stone*vec3(.34,.98,.95)+vec3(.0,.045,.045),under*(.35+.65*depth)); sun*=1.+under*3.2*pow(max(0.,1.-abs(a)*7.),3.); wet=0.;
        }
        c=stone*((amb*ao)+sunC*sun+moonC*max(0.,dot(n,M))*moonOn*1.6+lamp*mix(.6,1.,ao)+spill*.45*exp(-dist*.20)*max(0.,.35-dot(d,n)));
        // la humedad brilla con la luz de la boca
        vec3 r=reflect(d,n); float f=.03+.97*pow(1.-max(0.,-dot(d,n)),5.);
        float mouth=smoothstep(.15,.75,r.z)*smoothstep(-.35,.05,r.y)*smoothstep(.75,.30,r.y);
        if(wet>.02) {   // (la roca seca no hace la cuenta)
            c+=wet*(.35+.65*f)*(mix(zenith,skyline,1./(1.+max(r.y,.03)*4.5))*mouth*.30*min(1.,light.x*4.)+sunC*sunOn*pow(max(0.,dot(r,S)),40.)*.9);
            if(lampC.r*light.w>.004) c+=wet*lampC*.22*pow(max(0.,dot(r,normalize(LAMP-pos))),36.)*min(light.w*6.,1.);
        }
        if(wet>.25 && n.y>.3) { vec4 e=echoOf(0,mirror0,pos,r,.10); c+=e.rgb*e.a*(wet-.25)*(.10+.75*f); }
        // de noche, las luciérnagas de cueva: puntos fríos en el techo
        float dark=sky.z*smoothstep(.0,-.45,normal.y)*smoothstep(1.7,2.6,pos.y);
        if(dark>0.) {
            float pix=dist*.0011;
            for(int s=0;s<2;s++) {
                float e=s==0?.150:.085; highp vec3 q=pos/e+float(s)*17., id=floor(q); float h=hash3(id), group=textureLod(grainMap,pos.xz*.09+.2,1.).b;
                if(h>.93-.55*smoothstep(.40,.72,group)) {
                    vec3 o=(fract(q)-.25-.5*vec3(hash3(id+3.),hash3(id+7.),hash3(id+13.)))*e; float R=max(.0045,pix), l=length(o-n*dot(o,n));
                    c+=vec3(.16,.80,1.)*dark*(.45+.9*hash3(id+19.))*(.82+.18*sin(phase*float(8+int(h*90.))+h*40.))*(1.5*(1.-smoothstep(R*.4,R,l))*(.0045/R)+.035*exp(-l*42.));
                }
            }
            c+=stone*vec3(.016,.080,.10)*dark*.55;
        }
    }
#endif
    if(lampC.r>.0) { highp vec3 o=LAMP-eye, D=v/length(v); highp float t=clamp(dot(o,D),0.,length(v)); highp vec3 q=o-D*t; c+=lampC*flick*.0016/(dot(q,q)+.010); }
    // rayos de luz en la humedad
    vec2 beam=dist*textureLod(beamMap,(pos-vec3(-8.5,-1.,-8.))/vec3(17.,8.6,17.5),0.).rg;
    float k=dot(d,S), haze_=0.; if(beam.x+beam.y>.004) haze_=textureLod(grainMap,vec2(pos.x+pos.z*.7,pos.y)*.045+vec2(phase*.159155,.0),1.).b;
    c=c*exp(-dist*.010)+sunC*beam.x*mix(.0035+.016*pow(max(0.,k),6.),.115,smoothstep(.70,.86,S.y))*(.35+1.2*haze_)+moonC*beam.y*(.012+.045*pow(max(0.,dot(d,M)),6.))*(.5+.9*haze_);
    finish(c,1.);
})";
// Cuánto del camino entre tus ojos y cada lugar de la gruta está cruzado por el sol o la luna: una grilla chica que se rehace
// solo cuando te movés o cambia la hora (cueva.h). Antes se sumaba en cada punto de la malla, en cada cuadro y para cada ojo.
static const char *CUEVA_BEAM_VS = R"(
void main() { gl_Position=vec4(vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2))*2.-1.,0.,1.); })";
static const char *CUEVA_BEAM_FS = R"(
uniform highp vec4 sky;
uniform vec3 eye;
uniform float slice;
uniform mediump sampler3D airMap;
out vec4 color;
void main() {
    vec3 p=vec3(gl_FragCoord.xy/vec2(48.,24.),(slice+.5)/48.), e=(eye-vec3(-8.5,-1.,-8.))/vec3(17.,8.6,17.5); vec2 sum=vec2(0.);
    for(int i=0;i<16;i++) {
        vec4 q=textureLod(airMap,mix(e,p,(float(i)+.5)/16.),0.);
        sum+=vec2(max(smoothstep(q.x-.01,q.x+.01,sky.x)*(1.-smoothstep(q.y-.01,q.y+.01,sky.x)),smoothstep(q.z-.01,q.z+.01,sky.x)*(1.-smoothstep(q.w-.01,q.w+.01,sky.x))),
                  max(smoothstep(q.x-.01,q.x+.01,sky.y)*(1.-smoothstep(q.y-.01,q.y+.01,sky.y)),smoothstep(q.z-.01,q.z+.01,sky.y)*(1.-smoothstep(q.w-.01,q.w+.01,sky.y))));
    }
    color=vec4(sum/16.,0.,1.);
})";
// La pileta: refleja la boca (con el valle de verdad) y la gruta, y deja ver el fondo
static const char *CUEVA_POOL_FS = R"(
in highp vec3 pos;
in mediump vec4 normal,span,light,cover;
uniform highp vec3 eye;
uniform mediump sampler2D mirror;   // la gruta vista desde el agua: aire libre, cielo, farol, sol de la tarde
void main() {
    vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    vec2 slope=vec2(0.); float t=phase*.159155;
    slope+=(texture(grainMap,pos.xz*.35+vec2(t*2.,0.)).bb-texture(grainMap,pos.xz*.35+vec2(t*2.,.02)).bb)*vec2(.10,-.10);
    for(int i=0;i<3;i++) {   // las gotas que caen de las estalactitas, cada una a su ritmo
        vec2 c=i==0?vec2(2.05,2.35):i==1?vec2(3.05,2.95):vec2(3.45,4.65); float age=fract(t*float(13+i*4)+float(i)*.37)*(96./float(13+i*4));
        vec2 o=pos.xz-c; float r=length(o)+1e-4, w=r-age*.42; slope+=o/r*.16*sin(w*46.)*exp(-w*w*90.)*exp(-age*1.15)/(1.+r*2.);
    }
    vec3 n=normalize(vec3(-slope.x,1.,-slope.y)), r=reflect(d,n); r.y=abs(r.y)+.002; r=normalize(r);
    vec3 q=normalize(vec3(pos.x-2.6,0.,pos.z-2.7)+r*4.2); vec4 m=texture(mirror,vec2(atan(q.x,q.z)/6.283185307+.5,q.y));
    vec3 inside=vec3(.33,.28,.22)*(up*m.g*m.g*2.9+sunC*m.a*m.a*.5*(giS.z+giS.w)*1.9+lampC*min(m.b/(1.001-m.b),3.)+vec3(.004,.02,.026)*sky.z);
    vec3 c=mix(inside,m.r>.01?vista(r,.003):vec3(0.),smoothstep(.30,.70,m.r));
    c=screens(c,pos,r,.006+.05*length(slope));
    float f=.045+.955*pow(1.-max(0.,dot(-d,n)),5.), sunOn=max(seen(sky.x,span.xy),seen(sky.x,span.zw));
    vec3 body=vec3(.004,.030,.030)*(up*light.x*2.6+sunC*(light.y+.35*sunOn));
    finish(c*f+body,1.);
    // (lo de atrás se ve por lo que no se refleja)
    color=vec4(color.rgb,1.-f*.92);
})";
