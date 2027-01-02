#pragma once
// Los shaders de la Ciudad (ciudad.h los usa en el visor; tools/ciudad/vista.py, en la compu). Metros; +z hacia la avenida.
static const char *CIUDAD_LIGHT = R"(
uniform float minute;
flat out vec3 S,M,sunC,moonC,zenith,skyline,glow,up,smog;
flat out vec4 sky;    // recorrido del sol, recorrido de la luna, cuánto es de noche, cuánto es ocaso
flat out vec4 city;   // cuánto se notan los neones, cuántas ventanas hay prendidas
vec3 along(float s) {   // el mismo recorrido con el que se hornearon las sombras (horno.h)
    float t=s*3.14159265,c=-cos(t),k=sin(t);
    return vec3(.0998334*c+.5272718*k,.848048*k,.9950042*c-.0529036*k);
}
void lights() {
    float s=(minute-330.)/820., m=(minute<690.?minute+750.:minute-690.)/820.;
    S=along(clamp(s,-.42,1.42)); M=along(clamp(m,-.1,1.1));
    float h=S.y, day=smoothstep(-.14,.16,h), high=smoothstep(.05,.55,h), low=exp(-pow(max(h,0.)*4.2,1.4))*smoothstep(-.20,.02,h), night=1.-smoothstep(-.18,-.02,h);
    sunC=mix(vec3(3.6,1.18,.34),vec3(2.75,2.35,1.86),smoothstep(.0,.40,h))*smoothstep(-.012,.055,h);
    zenith=mix(vec3(.0040,.0052,.0170),mix(vec3(.11,.10,.25),vec3(.090,.190,.40),high),day);
    skyline=mix(vec3(.050,.024,.066),mix(vec3(.62,.24,.17),vec3(.42,.52,.65),high),day)+vec3(.20,.04,.05)*low;
    glow=mix(vec3(1.55,.50,.20),vec3(.90,.82,.68),high)*smoothstep(-.18,.05,h);
    moonC=vec3(.085,.110,.190)*smoothstep(-.01,.12,M.y)*night;
    float on=1.-smoothstep(-.06,.34,h)*.86;
    // la calina de abajo, encendida por la calle y los carteles
    smog=mix(vec3(.150,.045,.110),mix(vec3(.50,.23,.20),vec3(.36,.44,.54),high),day);
    up=mix(zenith,skyline,.36)*1.2+moonC*.12;
    sky=vec4(.05+.9*s,.05+.9*m,night,low); 
    float mm=minute<690.?minute+1440.:minute, late=smoothstep(1400.,1500.,mm)*(1.-smoothstep(1730.,1800.,mm));   // (de madrugada se apagan ventanas)
    city=vec4(on,mix(.30,.08,smoothstep(-.05,.30,h))*(1.-.38*late),0.,0.);
}
)";
static const char *CIUDAD_TUBES = R"(
// Las tiras de luz de la terraza, como tubos: su reflejo es el punto del tubo que pasa más cerca del rayo reflejado
const highp vec4 TUBE_A[6]=vec4[6](vec4(-5.5,3.02,-.99,.028),vec4(3.17,.09,.7,.030),vec4(-3.89,.065,3.0,.024),vec4(-5.3,1.045,5.05,.010),vec4(-4.95,1.36,2.22,.17),vec4(3.65,2.52,-3.14,.16));
const highp vec3 TUBE_B[6]=vec3[6](vec3(5.5,3.02,-.99),vec3(3.17,.09,3.5),vec3(-3.89,.065,4.5),vec3(5.3,1.045,5.05),vec3(-4.95,2.80,2.22),vec3(5.25,2.52,-3.14));
const vec3 TUBE_C[6]=vec3[6](vec3(2.2,.72,.06),vec3(2.4,.78,.07),vec3(1.3,.05,.45),vec3(.03,.6,1.),vec3(1.5,.05,.5),vec3(1.5,.5,.05));
)";
static const char *CIUDAD_COMMON = R"(
uniform highp float phase;
uniform bool linearOutput,envPass;
uniform vec4 aperture;
uniform mediump sampler2D grainMap;   // nubes y calina en B, grano en A (la misma de Siroco)
uniform mediump samplerCube envMap;
out vec4 color;
float hash(highp vec2 p) { highp vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
vec3 air(highp vec3 d) {
    highp float k=dot(d,S), g=max(0.,1.-k); float y=max(d.y,0.);
    vec3 c=mix(zenith,skyline,exp(-y*3.4));
    c+=glow*(.60*exp(-g*24.)+.26*exp(-g*3.8))*(.35+.65*exp(-y*2.6))+glow*vec3(1.,.90,.75)*.9*exp(-g*230.);
    c+=vec3(.22,.06,.16)*sky.w*smoothstep(.3,-.9,k)*exp(-pow((y-.18)*6.,2.));
    return c+moonC*(.40*exp(-(1.-dot(d,M))*30.)+.10*exp(-y*4.));
}
float seen(float s,vec2 span) { return smoothstep(span.x-.007,span.x+.007,s)*(1.-smoothstep(span.y-.007,span.y+.007,s)); }
// La calina: espesa en la calle, fina a tu altura; de lejos se come los edificios y se tiñe con lo que tiene abajo
vec3 haze(vec3 c,highp vec3 d,highp float dist,float high) {
    highp float dy=d.y*dist, k=dy/85.; float mean=.098*(abs(k)>.01?(1.-exp(-k))/k:1.);
    float depth=dist*(mean/185.+1./6200.)*mix(1.,1.45,sky.z)*(1.+.6*suave), f=1.-exp(-depth);
    float low=clamp(-dy/210.,0.,1.); highp vec2 at=d.xz*dist;
    float hueAt=textureLod(grainMap,at.yx*.00052+.3,2.).b;
    vec3 neon=mix(vec3(.42,.075,.235),mix(vec3(.045,.215,.36),vec3(.46,.185,.055),smoothstep(.45,.75,hueAt)),smoothstep(.28,.55,hueAt));
    float y=max(d.y*.4,.015), k_=dot(d,S); vec3 a=mix(mix(zenith,skyline,1./(1.+y*4.5))+glow*(.46*exp((k_-1.)*7.)),smog,.42+.4*low);   // (como air, sin lo que en la calina no se nota)
    a=mix(a,neon*(.50+1.35*low)*(.55+.9*hueAt),city.x*sky.z*(.40+.45*low));
    return mix(c,a,f*high);
}
vec3 env(mediump samplerCube m,highp vec3 r,float lod) { vec3 e=textureLod(m,r,lod).rgb; e*=e; return e/(1.004-e); }
// El resplandor de lo brillante: lo mismo que se ve para ese lado, desenfocado (las copias chicas del cubo). Sin otra pasada
vec3 bloom(highp vec3 d) { return envPass?vec3(0.):env(envMap,d,3.5)*.175; }
vec3 tubes(highp vec3 p,highp vec3 r,highp float rough) {
    vec3 sum=vec3(0.); highp float spread=rough*rough*.85+.0035;
    for(int i=0;i<6;i++) {
        highp vec3 w=TUBE_A[i].xyz-p, ba=TUBE_B[i]-TUBE_A[i].xyz, bp=ba-r*dot(ba,r), wp=w-r*dot(w,r);
        highp vec3 c=w+ba*clamp(-dot(wp,bp)/max(dot(bp,bp),1e-6),0.,1.); highp float along=dot(c,r); if(along<.02) continue;
        highp float wide=TUBE_A[i].w+along*spread; highp vec3 off=c-r*along; sum+=TUBE_C[i]*(TUBE_A[i].w/wide)*exp(-dot(off,off)/(wide*wide));
    }
    return sum*city.x*1.6;
}
// Cuánto refleja una superficie según su aspereza y el ángulo (Karis)
vec3 reflectance(vec3 f0,float rough,float nv) {
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04); float a=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y; vec2 ab=vec2(-1.04,1.04)*a+r.zw; return f0*ab.x+ab.y;
}
float lobe(highp vec3 n,highp vec3 d,highp vec3 l,highp float rough) { highp float a=rough*rough; a*=a; highp float h=max(0.,dot(n,normalize(l-d))), q=h*h*(a-1.)+1.; return min(a/(12.57*q*q),30.); }   // (brillo del sol, GGX)
void finish(vec3 c,float a) {
    if(envPass) { color=vec4(sqrt(c/(1.+c)),1.); return; }
    // Curva de cine (ACES completa): lo muy brillante se va al blanco sin cambiar de color
    c*=mix(1.95,2.15,sky.z);
    c=vec3(dot(c,vec3(.59719,.35458,.04823)),dot(c,vec3(.07600,.90834,.01566)),dot(c,vec3(.02840,.13383,.83777)));
    c=(c*(c+.0245786)-.000090537)/(c*(.983729*c+.4329510)+.238081);
    c=vec3(dot(c,vec3(1.60475,-.53108,-.07367)),dot(c,vec3(-.10208,1.10813,-.00605)),dot(c,vec3(-.00327,-.07276,1.07602)));
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,a);
}
)";
static const char *CIUDAD_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
static const char *CIUDAD_SKY_FS = R"(
in highp vec3 ray;
vec3 stars(vec3 d,float footprint) {
    vec3 a=abs(d); vec2 s=a.y>max(a.x,a.z)?d.xz/a.y:a.x>a.z?vec2(d.y/a.x,d.z/a.x+3.):vec2(d.y/a.z,d.x/a.z+7.);
    s*=80.; vec2 id=floor(s); float k=hash(id); if(k<.86) return vec3(0.);
    vec2 pt=fract(s)-.2-.6*vec2(hash(id+5.),hash(id+11.)); float r=min(.2,sqrt(.0030+1.7*footprint*footprint)), b=(k-.86)*7.;
    return mix(vec3(1.,.82,.62),vec3(.66,.80,1.),hash(id+23.))*(.25+3.4*b*b*b)*(1.-smoothstep(0.,r,length(pt)))*(.0062/(r*r));
}
void main() {
    vec3 d=normalize(ray);
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    float pix=max(length(dFdx(d)),length(dFdy(d))), y=max(d.y,0.); vec3 c=air(d);
    if(sky.z>0. && y>.05) c+=stars(d,pix*80.)*sky.z*smoothstep(.10,.55,y);
    // nubes bajas, con la panza encendida por la ciudad
    vec2 q=mat2(.80,.60,-.60,.80)*(d.xz/(y+.20));
    float a=textureLod(grainMap,q*vec2(.075,.12)+vec2(phase*.159155,.2),0.).b, b=textureLod(grainMap,q*vec2(.20,.31)+vec2(phase*.159155*2.,.6),0.).b, n=a*.70+b*.38;
    float cloud=smoothstep(.50,.90,n)*smoothstep(.0,.10,y);
    vec3 tint=mix(skyline*1.1,vec3(.98,.95,.92),smoothstep(.05,.45,S.y))*(1.-sky.z)*(1.-.45*smoothstep(.70,1.,n))+up*.5;
    tint+=glow*(.62*exp(-(1.-dot(d,S))*2.8)+.20*sky.w)*(1.-.5*smoothstep(.7,1.,n));
    tint+=sky.z*mix(vec3(.070,.024,.058),vec3(.020,.014,.036),smoothstep(.05,.6,y))*(1.1-.5*smoothstep(.65,1.,n))*1.25+moonC*exp(-(1.-dot(d,M))*9.)*1.3;
    c=mix(c,tint,cloud*.86);
    vec3 o=d-S; float r=length(o), R=.020+.020*sky.w;
    if(S.y>-.09) c=mix(c,mix(vec3(8.,7.,5.6),vec3(3.4,1.05,.34)+vec3(.4,.5,.15)*clamp(o.y/R,-1.,1.),sky.w),(1.-smoothstep(R-pix,R+pix,r))*(1.-.55*cloud));
    if(sky.z>0. && M.y>-.05) {
        vec3 m=d-M; float r2=length(m), RM=.046;
        if(r2<RM*1.2) {
            vec3 X=normalize(cross(vec3(0,1,0),M)), Y=cross(M,X); vec2 p=vec2(dot(m,X),dot(m,Y))/RM; float z=sqrt(max(0.,1.-dot(p,p)));
            c+=vec3(1.05,.92,.80)*smoothstep(-.06,.16,dot(vec3(p,z),normalize(vec3(.55,.25,.70))))*(1.10-.80*textureLod(grainMap,p*.13+.35,1.).b)*(1.-smoothstep(RM-pix,RM+pix,r2))*sky.z*(1.-.75*cloud);
        }
    }
    // más allá de lo construido, tres filas de torres en la calina
    float az=atan(d.x,d.z); vec3 dist_=vec3(3400.,4700.,6800.);
    if(d.y<.16 && d.y>-.12) for(int i=2;i>=0;i--) {
        float D=i==0?dist_.x:i==1?dist_.y:dist_.z, u=az*D/92.+float(i)*37., id=floor(u), h1=hash(vec2(id,float(i)*7.)), f=fract(u), wide=.18+.30*hash(vec2(id,3.));
        float H=(60.+430.*h1*h1*(.55+.45*hash(vec2(floor(u/9.),float(i)))))-211.; float edge=H/D, in_=smoothstep(wide+.02,wide-.02,abs(f-.5))*smoothstep(pix,-pix,d.y-edge);
        in_=max(in_,smoothstep(pix,-pix,d.y-(-150./D)));
        if(in_>0.) {
            vec2 w=vec2(f*22.,(d.y*D+211.)/4.); float lit=step(.72,hash(floor(w)+id*3.))*(1.-smoothstep(.25,.9,pix*D/4.)) + .26*smoothstep(.25,.9,pix*D/4.);
            vec3 t=vec3(.018,.016,.026)+up*.10+vec3(1.,.66,.36)*lit*city.y*.62*city.x; c=mix(c,haze(t,d,D,1.),in_);
        }
    }
    if(d.y<0.) c=mix(c,haze(smog*.4,d,211./max(-d.y,.02),1.),smoothstep(0.,-.03,d.y));
    finish(c+bloom(d),1.);
})";
static const char *CIUDAD_VS = R"(
layout(location=0) in vec3 at;
layout(location=1) in vec2 uv;
layout(location=2) in vec2 lm;
layout(location=3) in vec4 what;    // clase, semilla, para dónde mira, cartel
layout(location=4) in vec4 tint;    // color; brillo
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
uniform highp float phase;
out highp vec3 pos;
out highp vec2 cell;
out highp vec2 light;
flat out highp vec4 kind;
flat out vec4 paint;
flat out vec3 normal;
flat out vec2 size;   // (la esquina de más: el tamaño de la cara)
void main() {
    pos=at; cell=uv; size=uv; light=lm; kind=floor(what*255.+.5); paint=vec4(tint.rgb,tint.a*5.1);
    float a=floor(kind.z*.5), s=mod(kind.z,2.)*2.-1.; normal=a<.5?vec3(s,0.,0.):a<1.5?vec3(0.,s,0.):vec3(0.,0.,s);
    if(kind.x>14.5 && kind.x<15.5) { normal=normalize(vec3((kind.z-64.)/60.,.7,(kind.w-64.)/60.)); pos+=vec3(sin(phase*19.+kind.y),0.,sin(phase*13.+kind.y*.7))*uv.x*uv.x*.035; }
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CIUDAD_FS = R"(
in highp vec3 pos;
in highp vec2 cell;
in highp vec2 light;
flat in highp vec4 kind;
flat in vec4 paint;
flat in vec3 normal;
flat in highp vec2 size;
uniform highp vec3 eye;
uniform vec3 spill;
uniform highp sampler2D sunMap;
uniform mediump sampler2D neonMap,signMap;
uniform mediump sampler2DArray materiaMap;
// Una ventana con el borde suave; de lejos, cuando ya no se distinguen, su promedio
float pane(vec2 f,vec4 r,vec2 w,float cover) { vec2 a=clamp((f-r.xy)/w+.5,0.,1.)*clamp((r.zw-f)/w+.5,0.,1.); return mix(a.x*a.y,cover,smoothstep(.30,.95,max(w.x,w.y))); }
vec3 lampColor(float h) { return h<.55?vec3(1.,.67,.36):h<.80?vec3(1.,.86,.68):h<.92?vec3(.62,.82,1.):h<.965?vec3(1.,.30,.62):vec3(.25,.85,1.); }
void main() {
    highp vec3 v=pos-eye; highp float dist=length(v); highp vec3 d=v/dist; vec3 n=normal;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
#ifdef RAIL_PASS
    float k=kind.x, seed=kind.y; vec3 t=paint.rgb; highp vec3 r=reflect(d,n);
    if(k>15.5) {   // el resplandor de un cartel
        vec2 half_=kind.zw/255., q=max(abs(cell)-half_,0.)/(1.-half_); float g=max(0.,1.-length(q)); g*=g*(.25+.75*g)*mix(.45,1.,smoothstep(0.,.08,length(q)));
        float blink=k<16.5 && seed>228. && kind.z!=kind.w?step(.25,fract(phase*(9.+floor(seed*.05))))*.8+.2*step(.5,fract(phase*61.)):1.;
        finish(t*g*blink*city.x*city.x*paint.a*.055*exp(-dist/1400.),1.); return;
    }
    // el vidrio de la baranda: casi no se ve, salvo por lo que refleja y las gotas
    float f=.035+.965*pow(1.-abs(dot(d,n)),5.); highp vec2 g=pos.y*vec2(0.,1.)+vec2(pos.x+pos.z,0.); float drop=textureLod(grainMap,g*1.7,0.).a, wet=smoothstep(.70,.80,drop);
    vec3 e=env(envMap,r+vec3(0.,wet*.35*(drop-.6),0.),1.); finish(e*(f+.10*wet)+vec3(.0012,.0016,.0020)*(up+sunC*.3),1.); color.a=1.-f*.8-.10*wet-.03; return;
#else
    highp vec2 dx=dFdx(cell), dy=dFdy(cell), w=max(abs(dx)+abs(dy),vec2(1e-4)); highp vec3 px3=dFdx(pos), py3=dFdy(pos); float foot=.25*log2(dot(px3,px3)*dot(py3,py3)+1e-20)+10.2;   // (cuánto mide el píxel: qué copia de cada textura leer)
    float k=kind.x, seed=kind.y; vec3 span=textureLod(sunMap,light,0.).rgb, neon=textureLod(neonMap,light,0.).rgb; neon*=neon; neon/=1.004-neon;
    highp vec3 r=reflect(d,n); vec3 c; float face=max(0.,-dot(d,n)), sun=max(0.,dot(n,S))*seen(sky.x,span.xy), moon=max(0.,dot(n,M))*seen(sky.y,span.xy);
    vec3 lit=sunC*sun+moonC*moon*1.6+up*span.z*1.25+(skyline*.12+sunC*.045)*(.4+.6*span.z)+neon*city.x*1.9, t=paint.rgb;
#ifndef NEAR_PASS
    if(k<2.5 && abs(n.y)>.5) k=3.;   // (techos y zócalos, sin ventanas)
    if(k<2.5) {   // fachadas
        highp vec2 id=floor(cell), f=fract(cell); float h=hash(id+seed*vec2(1.7,3.1)), floor_=hash(vec2(id.y,seed*5.)), far=smoothstep(.22,.62,max(w.x,w.y));
        vec4 R=k<.5?vec4(.035,.10,.965,.97):k<1.5?vec4(.20,.24,.80,.80):vec4(.07,.22,.93,.80); float cover=k<.5?.80:k<1.5?.34:.50, open=pane(f,R,w,cover);
        float busy=city.y*(k<.5?1.25:1.)*(.45+1.15*fract(seed*.391))*(.45+1.1*hash(vec2(seed,floor(id.y/7.)))), dim_=fract(h*37.), on=step(1.-busy,h)*(.10+.90*dim_*dim_); if(floor_>.94) on=max(on,.40); if(fract(seed*.73)<.5 && id.x==floor(3.+6.*fract(seed*.17))) on=max(on,.30*step(.12,h));   // (la caja de la escalera, siempre prendida)
        float grain=textureLod(grainMap,pos.xz*.021+pos.y*vec2(.013,.031),foot-5.5).b, streak=.45; if(dist<500.) streak=textureLod(grainMap,vec2((pos.x+pos.z)*.11,pos.y*.006),1.).b;
        // adentro: luz de techo, y un fondo que se corre al mover la cabeza
        float room=.75; if(far<1.) {
        vec2 in_=vec2(dot(d,vec3(n.z,0.,-n.x)),d.y)/max(face,.12)*.55; float col_=floor((f.x+in_.x*.6)*3.), kindOf=fract(h*57.); room=.34+.52*smoothstep(.10,.95,f.y)+.9*smoothstep(.07,.0,abs(f.y-.84+in_.y*.25))*step(.25,fract((f.x+in_.x*.8)*2.5));
        room*=1.-.62*step(f.y,.22+.42*hash(vec2(col_,h*91.)))*step(.45,hash(vec2(col_,h*17.)));                       // muebles y gente, a contraluz
        if(kindOf<.30) room=mix(room,.62+.20*step(.4,fract(f.y*17.)),smoothstep(.0,.03,f.y-1.+.95*fract(h*83.)));     // persianas a medio bajar
        else if(kindOf<.42) room=.78+.22*sin(f.x*40.+h*60.)*step(.1,f.x);                                           // cortinas
        room*=.80+.35*hash(vec2(h*31.,2.)); }
        vec3 shine=mix(lampColor(fract(h*13.)),fract(seed*.217+.4)<.22?vec3(.72,.90,1.10):fract(seed*.217+.4)<.66?vec3(1.20,.62,.24):vec3(1.12,.80,.46),.62)*mix(on*room,busy*.38,far)*1.05;
        vec3 wall=mix(vec3(.050,.050,.060),vec3(.30,.285,.275),t.r*(k<.5?.25:.75))*mix(vec3(1.),t*1.3,.35)*(.62+.55*grain)*(.75+.4*streak);
        if(dist<300.) {   // de cerca, el material y el filo del marco
            highp vec2 q=vec2(pos.x+pos.z,pos.y)*.30; vec4 m=textureLod(materiaMap,vec3(q,k<.5?1.:0.),foot-1.74+1.6*suave); float close=1.-smoothstep(120.,300.,dist);
            vec2 e=(abs(f-.5*(R.xy+R.zw))-.5*(R.zw-R.xy))/vec2(1.,1.); float rim=smoothstep(.05,.0,max(e.x,e.y));
            wall*=mix(1.,(.45+1.05*m.a)*(1.+(m.g-.5)*1.4),close)*(1.+close*.55*rim*(1.-far)*(f.y<R.y?1.:-.7));
        }
        if(k>1.5) wall*=mix(.72+.5*step(f.y,.20),1.,far);   // (los balcones)
        float fres=.06+.94*pow(1.-face,5.); if(k<.5) fres=.16+.84*fres;
        vec3 tilt=vec3(0.), mirror_; if(far<1.) tilt=(vec3(hash(id+9.),hash(id+21.),hash(id+33.))-.5)*.045*(1.-far);   // (cada paño apenas torcido: la ciudad se quiebra de uno a otro)
        if(envPass) mirror_=air(vec3(r.x,abs(r.y),r.z)); else mirror_=env(envMap,normalize(r+tilt),1.+2.*far);
        mirror_*=.45+.55*span.z;
        vec3 deepIn=min(1.,smoothstep(0.,.13,R.w-f.y)*.55+.45+far)*min(1.,smoothstep(0.,.06,f.x-R.x)*.3+.7+far)*vec3(1.), glass=vec3(.012,.014,.020)*(1.+2.*lit)+mirror_*fres*(1.-.5*on*(1.-far))+shine*deepIn*city.x*.95+neon*city.x*fres*1.1;
        c=mix(wall*lit,glass,open);
    } else if(k<4.5) {  // estructura
        float g=textureLod(grainMap,vec2(pos.x+pos.z,pos.y+pos.x)*.05,foot-4.3).b; c=mix(vec3(.030,.031,.036),vec3(.17,.165,.165),t.r)*(.6+.75*g)*lit+air(vec3(r.x,abs(r.y),r.z))*pow(1.-face,4.)*.10*span.z;
    } else if(k<5.5) {  // carteles
        highp vec2 q=kind.w<7.5?vec2((kind.w+cell.x)*.125,.5+cell.y*.5):vec2((mod(kind.w,2.)+cell.x)*.5,.5-(floor((kind.w-8.)*.5)+1.-cell.y)*.125);
        vec2 s=textureGrad(signMap,q,kind.w<7.5?dx*vec2(.125,.5):dx*vec2(.5,.125),kind.w<7.5?dy*vec2(.125,.5):dy*vec2(.5,.125)).rg;
        float blink=seed>228.?step(.25,fract(phase*(9.+floor(seed*.05))))*.8+.2*step(.5,fract(phase*61.)):1., amp=city.x*paint.a*blink; if(abs(n.x)+abs(n.y)>.5 && kind.w>7.5) s=vec2(0.,.4);
        if(envPass && dist<9.) amp=0.;   // (los de la terraza se reflejan aparte: tubes)
        c=vec3(.010,.010,.014)*(1.+lit*2.)+amp*(t*s.g*.62+mix(t,vec3(1.),.52*s.r)*s.r*1.55);
    } else if(k<6.5) {  // pantallas
        highp vec2 q=cell, p; float m=kind.w; highp float T=phase*.159155; vec3 e; float a=textureLod(grainMap,q*vec2(.35,.22)+vec2(T*3.,seed*.01),1.).b, b=textureLod(grainMap,q.yx*.5-vec2(T*2.,T*5.),1.).b;
        if(m<.5) { p=q*vec2(14.,1.); float H=.15+.75*hash(vec2(floor(p.x),floor(T*96.*5.)))*(.6+.4*sin(floor(p.x)*.7+T*96.*2.)); e=mix(t,vec3(1.,.8,.3),q.y)*step(q.y,H)*step(.15,fract(p.x))*step(.25,fract(q.y*22.)); }
        else if(m<1.5) { float l=length((q-.5)*vec2(1.,1.3)); e=mix(t,t.gbr,smoothstep(0.,.6,l))*pow(.5+.5*sin(l*42.-T*96.*4.),3.)*(1.-l); }
        else if(m<2.5) { vec2 g=vec2(fract(q.x*.5+T*8.)*1.,q.y); e=mix(t*.10,t*1.5,textureLod(signMap,vec2(g.x,.375+.125*clamp((g.y-.3)*2.5,0.,1.)),0.).r*step(.3,q.y)*step(q.y,.7)); }
        else if(m<3.5) e=mix(t,t.brg,a)*pow(a*1.25,2.5)+mix(vec3(1.,.4,.1),t,b)*smoothstep(.55,.95,b);
        else if(m<4.5) { p=floor(q*vec2(26.,40.)); float s=hash(vec2(p.x,3.)), fall=fract(p.y/40.+T*96.*(.12+.0)*floor(1.+s*3.)/1.+s*7.); e=t*pow(fall,5.)*step(.35,hash(p+floor(T*96.*4.)))*1.6; }
        else e=mix(t*.06,vec3(1.,.52,.10)*1.7,textureLod(signMap,vec2(q.x*.5,.375+.125*clamp((q.y-.25)*2.,0.,1.)),0.).r*step(.25,q.y)*step(q.y,.75))+t*.5*smoothstep(.02,.0,abs(q.y-.16-.05*sin(q.x*9.+T*96.*2.)));
        c=vec3(.008)+e*city.x*paint.a*1.15+lit*.02;
    } else if(k<7.5) {  // la calle: ríos de faros
        highp vec2 q=pos.xz; bool ave=abs(q.x)<24.; highp float x=ave?q.x:mod(q.y-5.,98.)-8.5, z=ave?q.y:q.x, lane=floor(x/4.), dir=lane<0.?-1.:1.; highp float s=(z+dir*phase*.159155*2646.)/27., id=floor(s), f=fract(s)-.5; float h=hash(vec2(id,lane*7.+(ave?0.:floor((q.y-5.)/98.)*13.)));
        float spot=step(.42,h)*exp(-pow(f*27./3.2,2.))*exp(-pow((fract(x/4.)-.5)*4./1.1,2.)), on=ave?1.:step(abs(x),8.5);
        c=vec3(.020,.021,.025)*(lit*.6+smog*.4)+on*city.x*(vec3(1.,.50,.18)*.10+(dir>0.?vec3(1.,.10,.05):vec3(1.,.86,.66))*spot*2.6);
    } else if(k<8.5) { c=mix(t*t,vec3(1.),dist<9.?.16:.06)*paint.a*city.x*(dist<9.?1.5:.62)+t*.03; if(envPass && dist<9.) c=vec3(0.); }
    else c=t*paint.a*(.12+.88*smoothstep(.55,.75,sin(phase*96.*.159155*3.+seed)))*1.4*max(city.x,.5);
#else
    if(k<11.5) {   // la terraza: cada cosa con su relieve, su aspereza y su metal
        vec3 T=abs(n.x)>.5?vec3(0.,0.,1.):vec3(1.,0.,0.), B=abs(n.y)>.5?vec3(0.,0.,1.):vec3(0.,1.,0.); float layer=kind.w; bool turned=layer==2. && abs(n.y)>.5 && seed!=12.;
        highp vec2 q=vec2(dot(pos,T),dot(pos,B)), qx=vec2(dot(px3,T),dot(px3,B)), qy=vec2(dot(py3,T),dot(py3,B)); if(turned) { q=q.yx; qx=qx.yx; qy=qy.yx; vec3 o=T; T=B; B=o; }
        float scale=layer==4.?1.4:layer==3.?.62:.67; highp vec2 shift=vec2(fract(seed*.37),fract(seed*.61)), tile=layer==3.?floor(q/1.1+vec2(0.,.5)):vec2(0.); if(layer==3.) shift=vec2(hash(tile),hash(tile+7.));
        vec4 m=textureLod(materiaMap,vec3(q*scale+shift,layer),foot+(layer==4.?.49:-.6)+1.6*suave); vec2 slope=(m.rg-.5)*(layer==4.?.9:layer==1.?.9:1.5);
        float rough=m.b, metal=0., water=0., fan=1., gap=1.; vec3 albedo=t*m.a*1.45;
        if(k<9.5) {     // el piso: baldosas de piedra con su junta, y charcos que copian la ciudad
            highp vec2 g=abs(fract(q/1.1+vec2(0.,.5))-.5)*1.1, wl=max(abs(qx)+abs(qy),vec2(.002)); highp float ex=.55-g.x, ey=.55-g.y; vec2 side=sign(fract(q/1.1+vec2(0.,.5))-.5);
            gap=smoothstep(.004,.007+wl.x*1.3,ex)*smoothstep(.004,.007+wl.y*1.3,ey);
            vec4 a=textureLod(grainMap,q*.13+.21,foot-2.94), b=textureLod(grainMap,q*.71,foot-.49);
            water=smoothstep(.44,.58,a.b*.80+b.b*.22-.06*(1.-gap)-(m.a-.55)*.05); float damp=smoothstep(.34,.52,a.b*.80+b.b*.22);
            vec2 lip=vec2(smoothstep(.022+wl.x,.004,ex)*side.x,smoothstep(.022+wl.y,.004,ey)*side.y)*.55;
            vec2 drip=vec2(0.); for(int i=0;i<3;i++) { vec2 at_=i==0?vec2(-1.7,2.9):i==1?vec2(1.35,4.2):vec2(-.6,-1.0); highp float turn=float(17+i*6), age=fract(phase*.159155*turn+float(i)*.37)*96./turn; highp vec2 o=q-at_; highp float l=length(o)+1e-4; if(l>1.3) continue; highp float x=l-age*.38; drip+=(1.-l/1.3)*o/l*.10*sin(x*52.)*exp(-x*x*110.)*exp(-age*1.2)/(1.+l*2.5); }
            slope=mix(slope*.8*(1.-.7*damp)+lip,drip+(b.rg-.5)*.004,min(1.,water*1.6)); albedo=vec3(.150,.147,.146)*(.35+1.2*m.a)*(.86+.28*hash(tile+3.))*mix(1.,.50,damp)*mix(1.,.6,water)*(.30+.70*gap);
            rough=mix(mix(m.b*1.05,.24+.30*m.b,damp),.035,water);
        } else if(k<10.5) { if(layer==0.) { highp vec2 form=abs(fract(q/vec2(1.2,.9))-.5); gap=1.-.45*smoothstep(.4915,.497,max(form.x,form.y)); albedo*=gap*.92; } else albedo*=.95; }
        else {
            metal=layer==1.?clamp(paint.a,0.,1.):0.; if(metal>.5) { albedo=vec3(.30,.29,.28)*(.7+.6*m.a); rough=.22+.55*m.b; } else if(layer==2.) { albedo=seed==21.?vec3(.27,.125,.050)*(.25+1.45*m.a):vec3(.19,.095,.042)*(.25+1.45*m.a); rough*=.95; }
            if((seed==30. || seed==31.) && abs(n.y)<.5) {   // (los equipos de aire: una rejilla con el ventilador girando)
                highp vec2 g=cell-vec2(n.x!=0.?.60:.28,seed==30.?.62:.50); highp float R=length(g), rad=n.x!=0.?.40:.23;
                highp float px=max(length(qx),length(qy));
                if(n.x!=0.) {
                    // el hueco tiene 14 cm: las aspas, el eje y el aro se corren al mover la cabeza, y la reja queda adelante
                    highp vec2 back=g+vec2(d.z,d.y)/max(abs(d.x),.2)*.09, deepest=g+vec2(d.z,d.y)/max(abs(d.x),.2)*.14; highp float r1=length(back), a1=atan(back.y,back.x)+phase*float(seed==30.?96*2:96*3);
                    float blade=fract(a1*5./6.2831853+r1*.9), on_=smoothstep(.0,.05,blade)*smoothstep(.74,.68,blade)*smoothstep(rad-.02,rad-.03,r1);
                    vec3 inside=vec3(.030,.031,.034)*(.4+.6*smoothstep(rad,.0,length(deepest)));                         // el fondo
                    inside=mix(inside,vec3(.20,.205,.215)*(.35+.9*blade),on_);                                          // las aspas, inclinadas: más luz en un canto
                    inside=mix(inside,vec3(.10)+.10*smoothstep(.03,.0,abs(r1-.045)),smoothstep(.082,.078,r1));          // el eje
                    inside=mix(vec3(.17,.172,.18),inside,smoothstep(rad+px,rad-px,r1));                                 // la pared del hueco
                    highp float w_=max(.0022,px*.8), wires=max(smoothstep(w_+px,w_-px*.2,abs(mod(R,.030)-.015)),smoothstep(w_+px,w_-px*.2,abs(sin(atan(g.y,g.x)*4.))*R*.25)); wires=max(wires,smoothstep(.052+px,.052-px,R));
                    float hole=smoothstep(rad+px,rad-px,R); albedo=mix(albedo,mix(inside,vec3(.055,.056,.060)*(1.+wires),wires*.92),hole); rough=mix(rough,.5,hole); m.b=rough; gap*=mix(1.,.55+.45*wires,hole);
                    highp float ring=R-rad-.016; slope+=normalize(g+1e-5)*(smoothstep(.016,.0,abs(ring))*sign(-ring)*.9);      // el aro embutido
                    // chapa: la unión de los paneles, los tornillos y la etiqueta
                    highp vec2 e=min(cell,size-cell), corner=e-vec2(.045); highp float seam=min(abs(e.x-.022),abs(e.y-.022)); if(min(e.x,e.y)>.018) albedo*=1.-.6*smoothstep(.0022+px,.0008,seam);
                    highp float screw=length(corner); albedo=mix(albedo,vec3(.34),smoothstep(.0095+px,.0095-px,screw)); if(screw<.009) albedo*=.35+.65*smoothstep(.0012,.0030,abs(corner.x+corner.y));
                    highp vec2 tag=(cell-vec2(.13,.10))/vec2(.085,.030); if(max(abs(tag.x),abs(tag.y))<1.) { float bars=step(.5,fract(tag.x*3.+tag.y*.7)); albedo=tag.x<-.2?mix(vec3(.62,.30,.02),vec3(.02),bars):vec3(.50)*(.35+.65*step(.35,abs(fract(tag.y*2.5)-.5)*2.)); metal=0.; }
                    fan=1.;
                } else {   // los costados: la batería de aletas finas
                    highp vec2 e=min(cell,size-cell); float in_=smoothstep(.05,.055,min(e.x,e.y)), fin=fract(cell.x/.016); float sharp_=clamp(1.-px/.010,0.,1.);
                    albedo*=1.-in_*(.55+.35*(smoothstep(.35,.5,abs(fin-.5))*2.-1.)*sharp_); slope.x+=in_*sharp_*(fin-.5)*1.6; fan=1.;
                }
            }
        }
        if(k>9.5) {     // los cantos no son filosos: ahí la luz se engancha
            highp vec2 ext=size, at_=min(cell,ext-cell), side=sign(cell-ext*.5); if(turned) { at_=at_.yx; side=side.yx; } if(layer==4.) albedo*=1.-.55*smoothstep(.010,.004,abs(min(at_.x,at_.y)-.018));   // (la costura)
            highp float wide=layer==4.?.085:.012, pix=max(length(qx),length(qy)); vec2 lip=1.-smoothstep(vec2(0.),vec2(max(wide,pix*1.6)),at_); slope+=side*lip*(layer==4.?1.1:.75)*min(1.,wide/pix*1.2);
        }
        highp vec3 n2=normalize(n+T*slope.x+B*slope.y); rough=clamp(rough+.25*length(fwidth(n2))*(1.-water),.03,1.); float nv=max(dot(n2,-d),.02); highp vec3 rr=reflect(d,n2); if(k<9.5) rr.y=max(rr.y,.004);
        // la luz horneada no sabe del relieve: lo que mira al cielo o a la avenida recibe un poco más
        float relief=clamp(1.+dot(n2-n,vec3(0.,.9,.6)),.5,1.6);
        float on=seen(sky.x,span.xy), onM=seen(sky.y,span.xy); vec3 soft=(up*span.z*1.25+(skyline*.12+sunC*.045)*(.4+.6*span.z)+neon*city.x*1.9)*relief, hard=sunC*max(0.,dot(n2,S))*on+moonC*max(0.,dot(n2,M))*onM*1.6;
        float open_=min(1.,.22+span.z*1.5+dot(neon,vec3(1.1)));      // (en los rincones tampoco llega el reflejo)
        vec3 e=env(envMap,rr,rough*6.2-.2); if(k<9.5) e=screens(e,pos,rr,mix(.16,.012,water)); e*=mix(open_,1.,water);
        vec3 F=reflectance(mix(vec3(.04),albedo,metal),rough,nv)*mix(1.,gap,.7)*(1.+.7*water);
        c=albedo*(1.-metal)*(soft+hard+spill*(k<9.5?.6:.5)*exp(-dist*.2))+F*(e+tubes(pos,rr,rough)*(envPass?0.:1.)+(sunC*on*lobe(n2,d,S,rough)*max(0.,dot(n2,S))*1.6+moonC*onM*lobe(n2,d,M,rough)*max(0.,dot(n2,M))*.9));
        c*=fan;
    } else if(k<13.5) { // el salón de atrás, con profundidad de verdad
        highp vec3 p=vec3(pos.x,pos.y-.05,0.), q=vec3(d.x,d.y,max(.05,-d.z)); highp vec3 lo=vec3(-3.4,0.,0.), hi=vec3(3.4,2.7,5.2); highp vec3 e=(mix(lo,hi,step(0.,q))-p)/q; highp float s=min(e.x,min(e.y,e.z)); highp vec3 h=p+q*s;
        vec3 wall=vec3(.20,.13,.08); float bar=0.;
        if(s==e.z) { vec2 g=vec2(h.x*1.15,h.y*2.2); wall=vec3(.16,.09,.05)*(.6+.4*step(.08,fract(g.y))); float bottle=step(.5,hash(floor(vec2(h.x*9.,g.y))))*step(fract(g.y),.62)*step(.25,fract(h.x*9.))*step(.9,h.y)*step(h.y,2.2); wall+=mix(vec3(1.,.45,.10),vec3(.15,.75,1.),hash(floor(vec2(h.x*9.,g.y))+3.))*bottle*.75; bar=.35*smoothstep(.10,.0,abs(fract(g.y)-.05)); }
        else if(s==e.y && q.y>0.) { vec2 g=abs(fract(h.xz/vec2(1.7,1.6))-.5); wall=vec3(.12,.09,.07); bar=2.4*smoothstep(.12,.06,length(g)); }
        else if(s==e.y) wall=vec3(.11,.055,.028)*(.8+.4*step(.5,fract(h.x*2.5)));
        highp vec3 lo2=vec3(-2.3,0.,3.5), hi2=vec3(2.3,1.08,4.1), t0=(lo2-p)/q, t1=(hi2-p)/q, a0=min(t0,t1), a1=max(t0,t1); highp float n0=max(a0.x,max(a0.y,a0.z)), n1=min(a1.x,min(a1.y,a1.z));
        if(n0<n1 && n0>0.) { h=p+q*n0; bar=.0; wall=n0==a0.y?vec3(.30,.20,.12)+.25*smoothstep(.3,.0,abs(fract(h.x*.43)-.5)*2.):vec3(.075,.036,.018)*(.7+.3*step(.06,fract(h.x*1.6)))+vec3(1.,.42,.08)*.55*smoothstep(.10,.0,abs(h.y-.93)); }
        vec3 in_=(wall*(.8+.6*exp(-abs(h.y-2.4)))+vec3(1.,.70,.40)*bar)*vec3(1.,.74,.48)*mix(.45,1.,city.x)*1.05;
        float f=.04+.96*pow(1.-face,5.); c=in_*(1.-f)+env(envMap,r,.6)*f+neon*.01;
    } else {              // hojas
        neon=t*t/(1.004-t*t); float ao=.35+.65*cell.x; c=mix(vec3(.022,.050,.018),vec3(.090,.150,.045),fract(seed*.37))*ao*((up*1.5+sunC*(.25+.5*abs(dot(n,S))))*light.x*1.3+neon*city.x*4.2+moonC*light.x)+neon*city.x*.05*pow(1.-abs(dot(d,n)),2.);
    }
    finish(c,1.); return;   // (a cinco metros no hay calima)
#endif
    finish(haze(c,d,dist,1.)+bloom(d),1.);
#endif
})";

// Los autos voladores. Dónde está cada uno lo calcula traffic (ciudad.h). Hasta 260 m son modelos 3D (autos.py); más lejos, una
// silueta con faros. A los de cerca se les suma el resplandor de los faros.
static const char *CIUDAD_AUTO_VS = R"(
layout(location=0) in vec3 at;
layout(location=1) in float what;    // material
layout(location=2) in vec3 face;
layout(location=3) in vec4 place;    // lugar; hacia dónde va (0 +z, 1 −z, 2 +x, 3 −x)
layout(location=4) in vec4 look;     // color, semilla
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
uniform highp float phase;
out highp vec3 pos;
out highp vec3 here;     // el punto, visto desde el auto
out mediump vec3 normal;
flat out mediump vec3 paint;  // material, color, semilla
void main() {
    float a=place.w<.5?0.:place.w<1.5?3.14159265:place.w<2.5?1.57079633:-1.57079633, c=cos(a), s=sin(a); vec3 p=at*32.767;
    float roll=.035*sin(phase*float(5+int(look.y*7.))+look.y*30.); p.xy=mat2(cos(roll),sin(roll),-sin(roll),cos(roll))*p.xy;
    here=at*32.767; pos=place.xyz+vec3(c*p.x+s*p.z,p.y,-s*p.x+c*p.z); normal=vec3(c*face.x+s*face.z,face.y,-s*face.x+c*face.z); paint=vec3(floor(what+.5),look.x,look.y+look.w);   // (los taxis traen 2 de más: son amarillos)
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CIUDAD_AUTO_FS = R"(
in highp vec3 pos;
in highp vec3 here;
in mediump vec3 normal;
flat in mediump vec3 paint;
uniform highp vec3 eye;
void main() {
    highp vec3 v=pos-eye; highp float dist=length(v); highp vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    vec3 n=normalize(normal); if(dot(n,d)>0.) n=-n;
    float k=paint.x, h=paint.y, on=max(city.x,.35), f=pow(1.-max(0.,-dot(n,d)),5.); highp vec3 r=reflect(d,n);
    vec3 trim=h<.34?vec3(1.,.12,.5):h<.67?vec3(.08,.7,1.):vec3(1.,.5,.08), body=paint.z<.18?vec3(.42,.41,.40):paint.z<.40?vec3(.035,.037,.042):paint.z<.58?vec3(.20,.030,.022):paint.z<.76?vec3(.025,.070,.13):vec3(.16,.165,.175);
    // la calle ilumina desde abajo; el cielo, desde arriba
    vec3 lit=up*(1.1+.7*n.y)+sunC*max(0.,dot(n,S))+moonC*max(0.,dot(n,M))*1.6+vec3(.62,.24,.36)*city.x*(1.-.9*n.y)+trim*on*(1.6-1.4*n.y)*exp(-3.2*length(vec2(abs(here.x)-.98,abs(here.z)-1.4))), e=envPass?air(vec3(r.x,abs(r.y),r.z)):env(envMap,r,k<.5?2.2:.8), c;
    if(k<.5) { float seam=smoothstep(.010,.018,abs(here.z-.15))*smoothstep(.010,.018,abs(here.z+1.05)); if(paint.z>=2.) body=vec3(.55,.30,.02); c=body*lit*(.35+.65*seam)+e*(.05+.75*f); }
    else if(k<1.5) c=vec3(.006,.007,.009)*lit+e*(.10+.90*f)+vec3(1.,.55,.25)*.02*on;
    else if(k<2.5) { float ribs=smoothstep(.02,.05,abs(fract(here.z*1.6)-.5))*smoothstep(.01,.04,abs(abs(here.x)-.42)); c=vec3(.055,.056,.062)*(.35+.65*ribs)*lit+e*.03; }   // (la panza: chapones con sus uniones)
    else if(k<3.5) c=vec3(1.,.90,.74)*7.*on; else if(k<4.5) c=vec3(1.,.045,.025)*4.*on;
    else if(k<5.5) c=trim*2.6*on; else if(k<6.5) { float q=.5+.5*sin(atan(fract(here.z*1.7)-.5,fract(here.x*1.7)-.5)*6.+phase*96.*4.); c=mix(trim,vec3(1.),.10+.10*q)*1.35*on; }
    else { float w=step(.12,fract(here.z*.9)); c=mix(vec3(.012),mix(vec3(1.,.72,.40),trim,.25)*.85*(.55+.45*step(.3,fract(sin(floor(here.z*.9)*7.3+paint.z*40.)*43.7))),w)*on; }
    finish(haze(c,d,dist,1.)+bloom(d),1.);
})";
static const char *CIUDAD_CAR_VS = R"(
layout(location=3) in vec4 place;
layout(location=4) in vec4 look;     // color, semilla, qué es (0 silueta entera, 1 el resplandor de adelante, 2 el de atrás)
uniform mat4 vp;
uniform vec3 base,eye;
uniform vec2 front;
out highp vec2 q;
flat out vec4 car;   // de costado o de frente, si viene, color, semilla
out highp vec3 pos;
void main() {
    vec2 c=vec2(gl_VertexID%2,gl_VertexID/2)*2.-1.; vec3 p=place.xyz, dir=place.w<.5?vec3(0.,0.,1.):place.w<1.5?vec3(0.,0.,-1.):place.w<2.5?vec3(1.,0.,0.):vec3(-1.,0.,0.);
    if(look.z<.5) {
        bool across=place.w>1.5; vec3 side=across?vec3(dir.x,0.,0.):vec3(1.,0.,0.); vec2 size=across?vec2(7.5,3.2):vec2(4.6,3.2);
        float grow=max(1.,length(p-eye)*.0016); q=c*size; pos=p+side*q.x*grow+vec3(0.,q.y*grow,0.); car=vec4(across?1.:0.,place.w>.5?1.:0.,look.xy);
    } else {
        float s=look.z<1.5?1.:-1.; p+=dir*s*(look.w>.5?5.5:2.45); vec3 to=normalize(eye-p), side=normalize(cross(vec3(0.,1.,0.),to)), top=cross(to,side);
        float facing=max(0.,dot(to,dir)*s); q=c; pos=p+(side*c.x+top*c.y)*(s>0.?3.4:2.0)*(.35+.65*facing)+to*.6; car=vec4(2.,s,facing*facing,0.);
    }
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CIUDAD_CAR_FS = R"(
in highp vec2 q;
flat in vec4 car;
in highp vec3 pos;
uniform highp vec3 eye;
float blob(vec2 p,vec2 r) { p/=r; return exp(-dot(p,p)); }
float body(vec2 p,vec2 b,float r) { vec2 d=abs(p)-b+r; return length(max(d,0.))+min(max(d.x,d.y),0.)-r; }
void main() {
    vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float on=max(city.x,.35), a, pix=max(.02,length(fwidth(q))); vec3 c=vec3(0.), t=car.z<.34?vec3(1.,.12,.5):car.z<.67?vec3(.08,.7,1.):vec3(1.,.5,.08);
    if(car.x>1.5) { float g=max(0.,1.-length(q)); a=0.; c=(car.y>0.?vec3(1.,.86,.66)*.85:vec3(1.,.05,.03)*.55)*on*car.z*(g*g*.22+g*g*g*g*g*g*1.3); }
    else if(car.x>.5) {
        float hull=min(body(q-vec2(0.,-.10),vec2(2.5,.42),.32),body(q-vec2(-.25,.38),vec2(1.25,.42),.36)); a=smoothstep(pix,-pix,hull);
        c=vec3(.020,.022,.028)*(1.+up*6.)*a; c+=t*.55*on*smoothstep(pix,-pix,body(q-vec2(-.2,.42),vec2(1.0,.24),.22));
        c+=on*(vec3(1.,.88,.70)*(blob(q-vec2(2.5,-.02),vec2(.22,.12))*4.+blob(q-vec2(3.3,-.10),vec2(1.5,.26))*.55)+vec3(1.,.06,.04)*(blob(q-vec2(-2.5,.02),vec2(.16,.12))*4.+blob(q-vec2(-3.0,.0),vec2(1.,.3))*.35)+t*(blob(q-vec2(0.,-.75),vec2(2.4,.22))*1.1+blob(q-vec2(0.,-1.1),vec2(2.8,.7))*.22));
    } else {
        float hull=min(body(q-vec2(0.,-.08),vec2(1.05,.40),.3),body(q-vec2(0.,.36),vec2(.72,.36),.3)); a=smoothstep(pix,-pix,hull); vec2 p=vec2(abs(q.x)-.80,q.y);
        vec3 lamp=car.y>.5?vec3(1.,.90,.74):vec3(1.,.055,.035); float k=car.y>.5?1.25:.9;
        c=vec3(.020,.022,.028)*(1.+up*6.)*a+on*(lamp*k*(blob(p,vec2(.20,.13))*5.+blob(p,vec2(1.0,.55))*.42+blob(q,vec2(2.6,1.4))*.08)+t*blob(q-vec2(0.,-.72),vec2(1.1,.2))*.9);
    }
    float fog=exp(-dist/1500.); finish(c*fog,1.); color=vec4(color.rgb*smoothstep(0.,.03,max(a,max(color.r,max(color.g,color.b)))),1.-a*fog);
})";
// El halo de cada tira de luz: una cinta que siempre mira al ojo
static const char *CIUDAD_TUBE_VS = R"(
uniform mat4 vp;
uniform vec3 base,eye;
uniform vec2 front;
out highp vec3 pos;
out vec2 q;
flat out vec2 half_;
flat out vec3 tone;
void main() {
    vec4 A=TUBE_A[gl_InstanceID]; vec3 a=A.xyz, b=TUBE_B[gl_InstanceID], mid=(a+b)*.5; float L=max(length(b-a),.01), w=A.w>.1?.75:A.w>.02?.42:.22;
    vec3 axis=(b-a)/L, view=normalize(eye-mid), side=normalize(cross(axis,view)); vec2 c=vec2(gl_VertexID%2,gl_VertexID/2)*2.-1.;
    vec3 near_=a+(b-a)*clamp(dot(eye-a,axis)/L,0.,1.); side=normalize(cross(axis,eye-near_)); half_=vec2(L*.5,w); q=vec2(c.x*(L*.5+w),c.y*w); tone=TUBE_C[gl_InstanceID];
    pos=mid+axis*q.x+side*q.y+normalize(eye-near_)*.05;
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CIUDAD_TUBE_FS = R"(
in highp vec3 pos;
in vec2 q;
flat in vec2 half_;
flat in vec3 tone;
uniform highp vec3 eye;
void main() {
    vec3 d=normalize(pos-eye);
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float l=length(vec2(max(0.,abs(q.x)-half_.x),q.y))/half_.y, g=max(0.,1.-l); finish(tone*city.x*g*g*(.012+.05*g*g*g),1.);
})";
// El koi: un holograma que nada entre las torres. Todo sale del número de vértice: el cuerpo es un tubo, y seis aletas.
static const char *CIUDAD_KOI_VS = R"(
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
uniform highp float phase;
out highp vec3 pos;
out vec3 bump;
out vec2 q;
flat out float part;
const float U=40.,W=14.;
vec3 path(float a) { return vec3(88.+58.*sin(a),6.+10.*sin(a*2.+.6),168.+62.*cos(a)); }
// el eje del cuerpo, que ondula: s de la nariz (0) a la cola (1)
vec3 spine(float s,out vec3 f,out vec3 r) {
    float a=phase*2.-s*.62, e=.01; vec3 p=path(a); f=normalize(path(a+e)-p); r=normalize(cross(vec3(0,1,0),f));
    float w=.6+4.6*s*s; return p+r*w*sin(phase*46.-s*7.);
}
vec3 skinAt(float s,float t,out vec3 n) {
    vec3 f,r,p=spine(s,f,r), u=cross(f,r); float girth=5.4*pow(max(sin(3.14159*pow(min(s*1.02+.012,1.),.62)),0.),.72)*(1.-.35*s)+.22; float c=cos(t),k=sin(t);
    n=normalize(r*c/.74+u*k); return p+r*c*girth*.74+u*k*girth;
}
void main() {
    int cells=int(U*W), quad=gl_VertexID/6, k=gl_VertexID%6; ivec2 c=ivec2(k==1||k==3||k==5?1:0,k==2||k==4||k==5?1:0);   // (0 1 2, 3 4 5)
    if(k==3) c=ivec2(1,0); if(k==4) c=ivec2(0,1); if(k==5) c=ivec2(1,1); if(k==0) c=ivec2(0,0);
    vec3 p,n;
    if(quad<cells) { part=0.; vec2 g=vec2(float(quad%int(U)+c.x)/U,float(quad/int(U)+c.y)/W); q=g; p=skinAt(g.x,g.y*6.2831853,n); }
    else {
        int i=(quad-cells)/60, m=(quad-cells)%60; vec2 g=vec2(float(m%10+c.x)/10.,float(m/10+c.y)/6.); q=g; part=float(i)+1.; vec3 f,r,o; float s,flow=sin(phase*46.-g.y*3.4-float(i))*g.y;
        if(i<2) { s=.24+.10*g.x; float side=i==0?1.:-1.; o=spine(s,f,r); vec3 u=cross(f,r); p=o+r*side*(3.2+9.5*g.y)-u*(2.2+3.2*g.y-flow*1.4)-f*(g.y*g.y*8.+g.x*(3.+4.*g.y)); n=u; }
        else if(i<4) { s=.58+.07*g.x; float side=i==2?1.:-1.; o=spine(s,f,r); vec3 u=cross(f,r); p=o+r*side*(1.8+4.6*g.y)-u*(2.4+2.*g.y-flow*.8)-f*(g.y*4.5+g.x*1.5); n=u; }
        else if(i==4) { s=.26+.40*g.x; o=spine(s,f,r); vec3 u=cross(f,r); p=o+u*(4.4-3.*g.x+g.y*(6.5-4.2*g.x))-f*g.y*5.+r*flow*1.6; n=r; }
        else { s=.985; o=spine(s,f,r); vec3 u=cross(f,r); float y=g.x*2.-1.; p=o-f*g.y*(9.+9.*y*y)+u*y*(.8+9.5*g.y)+r*flow*4.; n=r; }
        n=normalize(n+f*.25*sin(g.x*30.));
    }
    pos=p; bump=n;
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*pos.z;
    gl_Position=vp*vec4(base+vec3(xz.x,pos.y,xz.y),1.);
})";
static const char *CIUDAD_KOI_FS = R"(
in highp vec3 pos;
in vec3 bump;
in vec2 q;
flat in float part;
uniform highp vec3 eye;
void main() {
    vec3 v=pos-eye; float dist=length(v); vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float rim=pow(1.-abs(dot(d,normalize(bump))),1.6), T=phase*.159155*96., line=.62+.38*smoothstep(.2,.6,abs(fract(pos.y*1.35-T*.8)-.5)*2.), tear=step(.988,hash(vec2(floor(pos.y*.5),floor(T*7.))));
    vec3 c;
    if(part<.5) {
        vec2 s=vec2(q.x*46.,q.y*30.); s.x+=.5*mod(floor(s.y),2.); vec2 f=fract(s)-.5; float scale=smoothstep(.32,.50,length(f*vec2(1.,1.1)+vec2(.18,0.)))*smoothstep(.10,.2,q.x);
        float spot=smoothstep(.50,.62,textureLod(grainMap,vec2(q.x*.62+.13,abs(q.y-.25)*.9),1.).b); c=mix(vec3(.16,.60,1.),vec3(1.,.20,.02),spot)*(.20+1.10*rim+.34*scale);
        float eye_=length(vec2((q.x-.075)*9.,(abs(fract(q.y+.25)-.5)-.36)*7.)); c+=vec3(1.,.9,.6)*smoothstep(.16,.12,eye_)*1.6-c*smoothstep(.10,.06,eye_)*.9;
    } else { float ray_=.5+.5*sin(q.x*(part>5.5?74.:46.)); c=mix(vec3(1.,.40,.09),vec3(.20,.68,.95),q.y*.75)*(.10+.42*ray_*(1.-q.y*.55)+.5*smoothstep(.93,1.,q.y)); }
    c*=line*(1.+tear*1.5)*mix(.80,2.1,sky.z)*exp(-dist/900.); float back=part<.5 && dot(d,bump)>0.?1.:0.;   // (del cuerpo, el lado de atrás apenas se nota)
    finish(c*(1.-.85*back),1.); color.a=back>.5?1.:part<.5?.34:.80;
})";
