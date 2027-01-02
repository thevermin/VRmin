#pragma once
// Los shaders del Tren (tren.h los usa en el visor; tools/tren/vista.py, en la compu). Metros; el tren va hacia +x y el ventanal está en +z.
// La luz del momento, una vez al cambiar la hora (scene_light.h), como la del Estudio
static const char *TREN_LIGHT = R"(
uniform float minute;
flat out vec3 sunWay,sunGlow,warm,zenith,skyline,air,leafSky,leafSun,skyIn;
flat out vec4 now;   // cuánto llueve, cuánto es de noche, cuán abiertos están los ojos, faroles y ventanas prendidos
flat out vec4 sky;   // cuánta niebla, cuánto está nublado, la luna, cuán bajo está el sol
float span(float h,float a,float b,float c,float d) { return smoothstep(a,b,h)*(1.-smoothstep(c,d,h)); }
vec3 path(float s,float from,float to,float top) { float a=radians(mix(from,to,s)), e=radians(top)*sin(3.14159265*s); return vec3(sin(a)*cos(e),sin(e),cos(a)*cos(e)); }
void lights() {
    float h=minute/60., late=h<4.?h+24.:h, s=(h-6.5)/13., m=(late<14.?late+24.:late)/11.-19./11.;
    // Llueve a media tarde, y un rato después de la medianoche. Se nubla un poco antes, y abre para el atardecer y para la luna
    float rain=span(h,13.9,14.5,16.2,16.9)+span(late,24.6,25.1,26.3,26.9), cloud=span(h,12.7,13.9,16.7,17.9)+span(late,23.6,24.5,26.8,27.9);
    float up=sin(3.14159265*s), high=smoothstep(.05,.60,up), day=smoothstep(-.12,.35,up), low=exp(-pow(max(up,0.)*2.9,1.5))*smoothstep(-.24,.03,up), night=1.-smoothstep(-.42,-.12,up), moon=smoothstep(.6,1.,night)*(1.-cloud);
    vec3 S=path(s,-115.,30.,57.), M=path(clamp(m,0.,1.),48.,-62.,47.); sunWay=normalize(night>.5?M:S);
    // despejado: día, sol bajo, penumbra y noche. Nublado: día, anochecer y noche
    vec3 Z=mix(vec3(.13,.19,.37),mix(vec3(.23,.31,.54),vec3(.13,.32,.78),high),day), H=mix(vec3(.55,.42,.38),mix(vec3(1.28,.74,.40),vec3(.66,.90,1.16),high),day);
    Z=mix(Z,vec3(.0022,.0036,.0105),night); H=mix(H,vec3(.0075,.0120,.0250),night);
    vec3 Zc=mix(mix(vec3(.22,.285,.40),vec3(.66,.72,.79),day),vec3(.0068,.0088,.0145),night), Hc=mix(mix(vec3(.42,.455,.50),vec3(1.02,1.06,1.08),day),vec3(.0155,.0195,.0280),night);
    zenith=mix(Z,Zc,cloud); skyline=mix(H,Hc,cloud);
    warm=mix(vec3(1.5,.62,.22),vec3(1.30,1.16,.95),high)*smoothstep(-.20,.03,up)*(1.-night)*(1.-cloud)+vec3(.042,.060,.098)*moon;
    air=mix(mix(H*vec3(.80,.84,.88),vec3(.56,.70,.90),high*day),Hc*vec3(.715,.76,.81),cloud);
    leafSky=mix(mix(mix(vec3(.80,.80,.95),vec3(1.15,1.30,1.45),day),vec3(.032,.044,.076),night),mix(mix(vec3(1.),vec3(2.2),day),vec3(.034,.042,.060),night),cloud);
    leafSun=mix(vec3(4.0,1.95,.68),vec3(3.7,3.35,2.65),high)*smoothstep(-.02,.16,up)*(1.-cloud)+vec3(.032,.046,.076)*moon;
    skyIn=mix(mix(mix(vec3(1.05,.92,.86),mix(vec3(1.55,1.12,.76),vec3(2.7,2.45,2.10),high),day),vec3(.072,.088,.118),night),mix(mix(vec3(1.),vec3(2.5,2.42,2.30),day),vec3(.060,.070,.088),night),cloud);
    sunGlow=mix(vec3(4.6,2.1,.72),vec3(6.6,5.7,4.4),high)*smoothstep(.0,.13,up)*(1.-cloud)+vec3(.115,.160,.245)*moon;
    now=vec4(rain,night,mix(mix(1.,.74,day),1.18,night),max(1.-smoothstep(-.02,.22,up),0.));
    sky=vec4(mix(mix(.62,mix(.44,.22,high),day),1.,cloud),cloud,moon,low);
}
)";
static const char *TREN_COMMON = R"(
uniform highp float phase;   // una vuelta cada 12 minutos
uniform float cabin;         // las lámparas, de 0 a 1
uniform bool linearOutput,envPass;
uniform vec4 aperture;
uniform mediump samplerCube envMap;
out vec4 color;
vec3 open_(vec3 e) { e*=e; return e/(1.004-e); }
// La forma del coche (tools/tren/tren.c): medio largo, medio ancho, el medio a lo ancho y lo que mide cada módulo; y el techo inclinado
// (hacia dónde mira, sin el signo del lado, y a qué distancia)
const highp vec4 CAR=vec4(4.95,1.65,.10,1.98); const highp vec3 TILT=vec3(.5702136,.8214964,2.6831), MID=vec3(0.,1.35,.10);
uniform highp float trip;    // una vuelta al recorrido (15360 m) cada 12 minutos; se frena con «Movimiento»
uniform mediump float fast;          // 1 a toda marcha, 0 parado
highp float hash(highp vec2 p) { highp vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
vec3 env(highp vec3 r,float lod) { vec3 e=textureLod(envMap,r,lod).rgb; e*=e; return e/(1.004-e); }
// Un reflejo que sale de p hacia r pega en las paredes del coche: de ahí se lee (y no como si estuvieras en el medio)
highp vec3 boxed(highp vec3 p,highp vec3 r) {
    highp vec3 a=mix(vec3(-1e-4),vec3(1e-4),step(0.,r))+r, t=(mix(vec3(-CAR.x,0.,CAR.z-CAR.y),vec3(CAR.x,2.7,CAR.z+CAR.y),step(0.,r))-p)/a;
    return p+r*max(0.,min(t.x,min(t.y,t.z)))-MID;
}
vec3 reflectance(vec3 f0,float rough,float nv) {
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04); float a=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y; vec2 ab=vec2(-1.04,1.04)*a+r.zw; return f0*ab.x+ab.y;
}
float lobe(highp vec3 n,highp vec3 d,highp vec3 l,highp float rough) { highp float a=rough*rough; a*=a; highp float h=max(0.,dot(n,normalize(l-d))), q=h*h*(a-1.)+1.; return min(a/(12.57*q*q),30.); }
void finish(vec3 c) {
    if(envPass) { color=vec4(sqrt(c/(1.+c)),1.); return; }
    c*=1.75*now.z;
    c=vec3(dot(c,vec3(.59719,.35458,.04823)),dot(c,vec3(.07600,.90834,.01566)),dot(c,vec3(.02840,.13383,.83777)));
    c=(c*(c+.0245786)-.000090537)/(c*(.983729*c+.4329510)+.238081);
    c=vec3(dot(c,vec3(1.60475,-.53108,-.07367)),dot(c,vec3(-.10208,1.10813,-.00605)),dot(c,vec3(-.00327,-.07276,1.07602)));
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,1.);
}
)";
static const char *TREN_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
// Los vidrios: el paisaje que pasa, y el agua que lo deforma
static const char *TREN_SKY_FS = R"(
in highp vec3 ray;
uniform highp vec3 eye;
uniform mediump sampler2D nearMap,treeMap,farMap,backMap,groundMap,dropMap;
uniform float fall;
const highp float GROUND=-2.2;
// Una tira: u, por dónde va (en vueltas); y, a qué altura (0 a 1, de arriba para abajo); half_, cuál de sus dos versiones
vec4 strip(mediump sampler2D map,highp float u,float y,float half_,float lod) {
    lod=max(lod,0.); float edge=exp2(lod-10.); return textureLod(map,vec2(u,half_*.5+clamp(y*.5,edge,.5-edge)),lod)*step(0.,y);
}
vec3 heaven(highp vec3 d) {
    float up=max(d.y,0.), k=pow(clamp((d.y+.02)/.80,0.,1.),.62), s=dot(d,sunWay); vec3 halo=warm*(.40*exp((s-1.)*7.)+.55*exp((s-1.)*60.)), c=mix(skyline,zenith,k)+halo;
    highp vec2 q=d.xz/(up+.17)*.105; float n=textureLod(groundMap,q+vec2(trip,phase)*.159154943*vec2(3.,1.),1.).a-.47, far_=smoothstep(.03,.30,up);
    float puff=smoothstep(.02,.22,n)*far_;
    c=mix(c,mix(zenith*.35+skyline*.62,skyline*.9+warm*(.18+.55*sky.w),smoothstep(-.02,.22,n))+halo*.8,puff*.62*(1.-sky.y)); c*=1.+n*1.5*(.3+k)*sky.y;
    if(s>.997) { highp float disc=degrees(acos(clamp(s,-1.,1.))); c+=sky.z>0.?vec3(1.5,1.55,1.6)*smoothstep(1.15,1.0,disc)*sky.z:vec3(40.,30.,18.)*smoothstep(.62,.45,disc)*(warm.r>.2?1.:0.)*(1.-sky.y); }
    if(sky.z>0.) {   // las estrellas
        highp vec2 g=d.xz/(abs(d.y)+.35)*70., id=floor(g), o=vec2(hash(id),hash(id+37.))*.7+.15; c+=vec3(.75,.85,1.)*(1.-smoothstep(.02,.10,length(fract(g)-o)))*pow(hash(id+91.),14.)*1.3*sky.z*(1.-puff)*far_;
    }
    return c;
}
// La cordillera y las lomas, sobre el cielo. x, y: por dónde corta a las lomas; echo: es el reflejo en el lago (el cielo, sin nubes)
vec3 beyond(highp vec3 d,highp float x,highp float y,float glow_,float px,float soft,bool echo) {
    highp float side=d.z<0.?-1.:1., lap=trip*.159154943; vec3 g=warm*glow_, c=vec3(0.); float open=1.;
    if(y<110.) { vec4 t=strip(backMap,x/1024.+lap*15.,(120.-y)/128.,1.,log2(px*480./abs(d.z)*4.)+soft); c=open_(t.rgb)+g*.42*sky.x*t.a; open=1.-t.a; if(open<.01) return c; }
    if(d.y<.36) { highp vec2 a=vec2(atan(d.x,abs(d.z)),asin(clamp(d.y,-1.,1.)))*57.29578; vec4 t=strip(backMap,a.x/180.+.5+lap+(side<0.?.5:0.),(21.-a.y)/22.5,0.,log2(px*57.3*22.75)+soft);
        c+=(open_(t.rgb)+g*.62*sky.x*t.a)*open; open*=1.-t.a; if(open<.01) return c; }
    return c+(echo?mix(skyline,zenith,pow(clamp((d.y+.02)/.80,0.,1.),.62))+warm*.40*exp((dot(d,sunWay)-1.)*7.):heaven(d))*open;
}
// Lo de afuera, de adelante para atrás: matorral y postes a 16 m, tres filas de árboles a 46, 66 y 90, el pueblo a 170 y las lomas a 480. Cada
// tira pasa a la velocidad que le toca por su distancia, y entre medio está el suelo. (Por encima de cada una ni se la busca)
vec3 outside(highp vec3 d,float px,float blur) {
    highp float side=d.z<0.?-1.:1., az=max(abs(d.z),.02), lap=trip*.159154943, run=eye.x+(side<0.?1536.:0.), e=side*eye.z, slope=d.x/az, up=d.y/az, ground=d.y<-1e-3?e+(eye.y-GROUND)/-up:1e5, l,u,y,id;
    px=max(px,blur*.0012); float s=dot(d,sunWay), glow_=.42*exp((s-1.)*6.), open=1.; vec3 c=vec3(0.), g=warm*glow_; float k=inversesqrt(sqrt(az)), fine=log2(px/az*k);   // (de costado, las tiras se ven más apretadas)
    l=16.-e; y=eye.y+up*l;
    if(ground>16. && y<5.) {
        u=(run+slope*l)/64.+lap*240.; vec4 t=strip(nearMap,u,(5.4-y)/8.,step(.5,hash(vec2(mod(floor(u),240.),1.))),fine+log2(l*64.)+blur*.5+1.5*suave);
        c=open_(t.rgb)+g*.03*sky.x*t.a; open=1.-t.a; if(open<.01) return c;
    }
    l=46.-e; y=eye.y+up*l;
    u=(run+slope*l)/96.+lap*160.; id=mod(floor(u),160.);   // (frente al lago no hay: se ve el agua)
    if(ground>46. && y<9. && abs(mod(id,40.)-5.)>4.5) {
        vec4 t=strip(treeMap,u,(9.2-y)/12.,step(.62,hash(vec2(id,2.))),fine+log2(l*42.67)+blur*.5+1.5*suave);
        c+=(open_(t.rgb)+g*.10*sky.x*t.a)*open; open*=1.-t.a; if(open<.01) return c;
    }
    l=66.-e; y=eye.y+up*l; u=(run+slope*l)/128.+lap*120.; id=mod(floor(u),120.);   // (los mismos árboles, más grandes: asoman por atrás)
    if(ground>66. && y<12.7 && mod(id,30.)>8.5) {
        vec4 t=strip(treeMap,u,(13.-y)/16.,step(.55,hash(vec2(id,5.))),fine+log2(l*32.)+blur*.5+1.5*suave);
        c+=(mix(open_(t.rgb),(air+g)*t.a,.05*sky.x)+g*.12*sky.x*t.a)*open; open*=1.-t.a; if(open<.01) return c;
    }
    l=90.-e; y=eye.y+up*l; u=(run+slope*l)/120.+lap*128.; id=mod(floor(u),128.);   // (los mismos árboles, un poco más grandes)
    if(ground>90. && y<11.8 && mod(id,32.)>8.5) {
        vec4 t=strip(treeMap,u,(12.05-y)/15.,step(.72,hash(vec2(id,7.))),fine+log2(l*34.13)+blur*.5+1.5*suave);
        c+=(mix(open_(t.rgb),(air+g)*t.a,.09*sky.x)+g*.14*sky.x*t.a)*open; open*=1.-t.a; if(open<.01) return c;
    }
    l=170.-e; y=eye.y+up*l; u=(run+slope*l)/256.+lap*60.; id=mod(floor(u),60.);
    if(ground>170. && y<27. && mod(id,15.)>3.5) {
        vec4 t=strip(farMap,u,(28.-y)/32.,step(.45,hash(vec2(id,3.))),fine+log2(l*16.)+blur*.5+1.5*suave);
        c+=(open_(t.rgb)+g*.22*sky.x*t.a)*open; open*=1.-t.a; if(open<.01) return c;
    }
    if(ground<480.) {   // el campo, o el lago
        highp float t=ground-e, dist=t/az, X=run+slope*t; float lod=log2(px*dist*inversesqrt(max(-d.y,.004))*42.67)+1.5*suave; highp vec2 at=vec2(X/24.+lap*640.,ground*side/24.);
        float big=textureLod(groundMap,vec2(X/192.+lap*80.,ground*side/192.),lod-3.).a; highp float w=mod(X+lap*15360.,3840.), shore=42.+(big-.5)*24.+420.*(1.-smoothstep(0.,300.,min(w,1024.-w)));
        float haze=(1.-exp(-dist/mix(620.,330.,suave)))*sky.x, wet=w<1024.?smoothstep(shore-.8,shore+1.2,ground):0.; vec3 land=vec3(0.);
        if(wet<1.) {
            vec4 m=textureLod(groundMap,at,lod); land=m.rgb*m.rgb*mix(vec3(1.05,.90,.62),vec3(.80,1.05,.85),smoothstep(.35,.62,big)); land=mix(vec3(.15,.135,.12)*(.6+.8*m.a),land,smoothstep(3.2,4.4,ground+m.a)); if(w<1024.) land=mix(land,vec3(.24,.21,.16),smoothstep(shore-4.,shore-.8,ground));
            land*=leafSky+leafSun*.62; land=mix(land,air+g,haze);
        }
        if(wet>0.) {
            float rip=textureLod(groundMap,vec2(X/42.+lap*(15360./42.)+phase*.159154943*90.,ground/9.),max(lod-1.,0.)).a-.5; highp vec3 r=normalize(vec3(d.x,abs(d.y)+.004+abs(rip)*.05,d.z)); highp float q=480.-ground;
            vec3 m=beyond(r,run+slope*(ground+q-e),GROUND+r.y/az*q,glow_,px,1.6+2.*abs(rip),true); float f=.03+.97*pow(1.-clamp(r.y,0.,1.),5.); m=mix(vec3(.012,.026,.030)*leafSky,m,f*.94); m+=sunGlow*pow(max(0.,dot(normalize(r+vec3(rip*.05,rip*.10,0.)),sunWay)),420.)*1.6; land=mix(land,mix(m,air+g,haze*.45),wet);
        }
        return c+land*open;
    }
    l=480.-e; return c+beyond(d,run+slope*l,eye.y+up*l,glow_,px,blur,false)*open;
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
    // por qué vidrio sale esta mirada: una ventana o el techo inclinado
    highp float s=d.z<0.?-1.:1., a=(CAR.y-s*(eye.z-CAR.z))/max(s*d.z,1e-4), k=dot(vec2(d.y,s*d.z),TILT.yx), b=k>1e-4?(TILT.z-dot(vec2(eye.y,s*(eye.z-CAR.z)),TILT.yx))/k:1e4;
    { highp float o=dot(vec2(d.y,-s*d.z),TILT.yx), q=o>1e-4?(TILT.z-dot(vec2(eye.y,-s*(eye.z-CAR.z)),TILT.yx))/o:1e4; if(q<min(a,b)) { b=q; s=-s; } }   // (sentado contra el ventanal, el techo de arriba queda del otro lado)
    highp float t=min(a,b);
    highp vec3 h=eye+d*t, N=a<b?vec3(0.,0.,-s):vec3(0.,-TILT.y,-s*TILT.x), X=vec3(1.,0.,0.), Y=a<b?vec3(0.,1.,0.):vec3(0.,TILT.x,-s*TILT.y);
    highp float px=max(length(dFdx(d)),length(dFdy(d)));
    if(abs(h.x)>CAR.x || (a>=b && s*(h.z-CAR.z)<.94)) { finish(vec3(.030,.014,.008)*(skyIn+cabin)); return; }   // (una rendija entre dos tablas: no se ve para afuera)
    if(envPass) { finish(outside(d,px,1.5)); return; }
    float f=.04+.96*pow(1.-clamp(-dot(d,N),0.,1.),5.); vec3 in_=f>.055 || now.y>.02 || cabin*sky.y>.5?env(boxed(h,reflect(d,N)),1.3):skyIn*.02;   // (de día y de frente, el reflejo no se nota: no se lo busca)
    if(now.x<=0.) { finish(outside(d,px,0.)*(1.-f)+in_*f*.9); return; }   // seco: el vidrio está limpio
    // con el tren andando, el viento lleva las gotas para atrás, casi de costado
    highp float way=mix(0.,1.13,fast), cs=cos(way), sn=sin(way), pane=floor(h.x/CAR.w+.5), xl=h.x-pane*CAR.w; highp vec2 q=vec2(xl,dot(h,Y)); q=vec2(cs*q.x-sn*q.y,sn*q.x+cs*q.y)+vec2(pane*3.17+s*7.,.9*fast);
    vec4 w=water(q,px*t); w.xy=vec2(cs*w.x+sn*w.y,cs*w.y-sn*w.x);
    float wet=max(w.z,w.w); highp vec3 d2=normalize(d-(X*w.x+Y*w.y)*.95);
    vec3 c=outside(d2,px,mix(1.25*now.x,w.z*1.1,wet)); c=mix(c,air*1.1,.07*now.x*(1.-wet));
    c=c*(1.-f)+in_*f*.9; if(w.z>.01) c+=env(boxed(h,reflect(d,normalize(N-(X*w.x+Y*w.y)*.8))),2.)*w.z*(.10+.22*now.y);
    finish(c);
})";
// Pone la hora en las tiras, de a media por cuadro y solo cuando cambia (updateTren)
static const char *TREN_STRIP_VS = R"(
out highp vec2 at;
void main() { vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2)); at=p; gl_Position=vec4(p*2.-1.,0.,1.); })";
static const char *TREN_STRIP_FS = R"(
in highp vec2 at;
uniform int layer_;
uniform mediump float fast;
uniform highp sampler2D plateMap,shineMap;
vec4 plate(vec2 p) { vec4 t=textureLod(plateMap,p,0.); vec3 c=t.rgb*t.rgb; return vec4(c/(1.004-c),t.a); }
void main() {
    vec4 t;
    if(layer_<2 && fast>.02) {   // lo que se mueve en un cuadro: de cerca, el ojo ve las cosas corridas
        float reach=fast*(layer_==0?.30/64.:.16/96.); t=vec4(0.); for(int i=0;i<7;i++) t+=plate(at+vec2((float(i)/6.-.5)*reach,0.)); t/=7.;
    } else t=plate(at);
    float top=step(at.y,.5), y=fract(at.y*2.), e=layer_==2?textureLod(shineMap,at,0.).r:layer_==3?textureLod(shineMap,at,0.).g:0.; e*=e; e=e/(1.004-e)*now.w;
    vec3 c=t.rgb/max(t.a,.02); float lum=dot(c,vec3(.3,.6,.1)), lit=smoothstep(.02,.17,lum); const vec3 HUE=vec3(1.,.56,.22);
    vec3 o=c*(leafSky+leafSun*lit*.62+leafSun*smoothstep(.03,.20,lum)*.12+HUE*min(e,1.2)*16.);
    if(layer_==3 && top>.5) o=c*(leafSky*.8+leafSun*(.10+.80*smoothstep(.02,.40,lum)));   // la nieve toma el color del sol
    float fog=layer_==0?.02:layer_==1?.07:layer_==2?.20:top>.5?mix(.42,.80,smoothstep(.30,.95,y)):mix(.34,.62,smoothstep(.55,1.,y)); fog=mix(fog,1.-(1.-fog)*(1.-fog)*.95,suave)*sky.x;   // (con la imagen suave, más aire)
    o=mix(o,air+warm*.06,fog)*t.a+HUE*e; color=vec4(sqrt(o/(1.+o)),t.a);
})";
static const char *TREN_SUN_VS = R"(
layout(location=0) in vec3 at;
void main() { gl_Position=vec4(sunSpace(at)*2.-1.,1.); })";
static const char *TREN_SUN_FS = R"(void main() { })";
// Lo mismo para la sombra y para quien la lee: el coche entero visto desde el sol
static const char *TREN_SUN = R"(
highp vec3 sunSpace(highp vec3 p) { highp vec3 X=normalize(cross(vec3(0.,1.,0.),sunWay)), Y=cross(sunWay,X); p-=vec3(0.,1.35,.1); return vec3(dot(p,X)/5.4,dot(p,Y)/5.0,-dot(p,sunWay)/6.)*.5+.5; }
)";
static const char *TREN_VS = R"(
layout(location=0) in vec3 at;
layout(location=1) in vec2 uv;
layout(location=2) in vec2 lm;
layout(location=3) in vec4 face;    // normal; material
layout(location=4) in vec4 along;   // tangente; qué detalle lleva
layout(location=5) in vec4 tint;    // color; brillo
uniform mat4 vp;
uniform vec3 base;
uniform vec2 front;
uniform highp float phase;
uniform mediump float fast;
out highp vec3 pos;
out highp vec2 cell,light;
out highp vec3 sunAt;
out mediump vec3 normal,tangent;
flat out highp vec2 kind;
flat out mediump vec4 paint;
void main() {
    pos=at; sunAt=sunSpace(at); cell=uv; light=lm; normal=face.xyz; tangent=along.xyz; kind=floor(vec2(face.w,along.w)*127.+.5); paint=vec4(tint.rgb*tint.rgb,tint.a*31.875);
    if(kind.x==2. && kind.y==3.) pos.x+=(.0045*sin(phase*320.+at.x*2.3)+.0020*sin(phase*710.+at.x*5.+at.y*4.))*fast*max(0.,2.03-at.y);   // (las cortinas acompañan la marcha)
    vec2 xz=vec2(-front.y,front.x)*pos.x+front*at.z;
    gl_Position=vp*vec4(base+vec3(xz.x,at.y,xz.y),1.);
})";
static const char *TREN_FS = R"(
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
// ¿El rayo que viene del sol pasa por un vidrio? (sin esto se colaba un hilo de luz por cada unión de las paredes)
bool glazed(highp vec3 p) {
    highp vec3 a=sunWay; highp float s=a.z<0.?-1.:1., w=(CAR.y-s*(p.z-CAR.z))/max(s*a.z,1e-4), k=dot(vec2(a.y,s*a.z),TILT.yx), u=k>1e-3?(TILT.z-dot(vec2(p.y,s*(p.z-CAR.z)),TILT.yx))/k:1e4, o=dot(vec2(a.y,-s*a.z),TILT.yx), j=o>1e-3?(TILT.z-dot(vec2(p.y,-s*(p.z-CAR.z)),TILT.yx))/o:1e4; if(j<min(w,u)) { u=j; s=-s; } highp vec3 q=p+a*min(w,u); highp float x=abs(fract(q.x/CAR.w+.5)-.5)*CAR.w;
    return x<.90 && abs(q.x)<CAR.x && (w<u?q.y>.72 && q.y<2.03:s*(q.z-CAR.z)>.95);
}
void main() {
    highp vec3 v=pos-eye; highp float dist=length(v); highp vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float mat=kind.x, code=kind.y; vec3 t=paint.rgb;
    vec4 A=textureLod(skyLight,light,0.), B=textureLod(lampLight,light,0.); vec3 ext=A.rgb*A.rgb, lamp=B.rgb*B.rgb; ext/=1.004-ext; lamp/=1.004-lamp; lamp*=(.03+.97*cabin)*7.5;   // (apagadas, queda la luz de paso)
    ext*=skyIn*mix(1.3,2.2,smoothstep(1.,2.,skyIn.r)); float ao=B.a;
    vec3 n=normalize(normal);
    float sun=0.;   // el sol (o la luna) que entra; lo que pasa afuera lo tapa de a ratos, muy de a poco
    if(sunGlow.g>.004 && dot(n,sunWay)*(dot(n,d)>0.?-1.:1.)>0. && glazed(pos)) { sun=texture(sunMap,vec3(sunAt.xy,sunAt.z-.0022)); if(sun>0.) { highp float t=trip*.159154943*60.; sun*=mix(1.,smoothstep(.10,.75,value(vec2(mod(t+sunAt.x*.35,60.),3.))),.25); } }
    if(mat>5.5 && mat<6.5) {   // lo que brilla: las pantallas de tela muestran la trama
        float shade_=paint.a<7.?.80+.20*texture(materiaMap,vec3(cell*3.,2.),1.7*suave).a+.35*pow(max(0.,dot(n,-d)),2.):1.; finish(mix(t*(ext+.02)*.6,t*(paint.a<7.?vec3(1.15,.86,.60)*1.05*shade_:vec3(min(paint.a,9.)*.42)),cabin)); return;
    }
    if(dot(n,d)>0.) n=-n;
    if(mat>7.5 && mat<8.5) {   // hojas: la luz también las atraviesa
        vec3 c=t*(ext+lamp+sunGlow*sun*.55)*1.75*(.6+.5*smoothstep(.0,.05,cell.y))*(.82+.18*smoothstep(.0,.0016,abs(cell.x-.5*0.))); vec3 r=env(boxed(pos,reflect(d,n)),4.); finish(c+r*(.03+.25*pow(1.-max(0.,-dot(n,d)),5.))*ao); return;
    }
    vec3 T=normalize(tangent), Bt=cross(n,T); highp vec2 px=vec2(length(dFdx(cell)),length(dFdy(cell))); float w=max(px.x,px.y), gap=1., tone=1., deep=.55, metal=mat>.5 && mat<1.5?1.:0., layer=0., scale=.7; highp vec2 q=cell; vec2 edge=vec2(0.); bool turn=false;
    highp float own=fract(dot(t,vec3(91.7,57.3,31.9))*7.);   // (cada pieza, un pedazo distinto de la textura)
    if(metal>.5) { layer=1.; scale=1.5; }
    else if(mat<.5) deep=.7;
    else if(mat<2.5) { layer=code>1.5?6.:2.; scale=code>1.5?1.6:2.2; deep=code>1.5?.7:.8; }   // tela; terciopelo
    else if(mat<3.5) {   // madera
        layer=3.; scale=.85; deep=.5;
        if(code<1.5) { turn=code>.5; q+=vec2(own*7.,own*13.); }
        else if(code<20.5) {   // el piso: tablas largas
            highp float b=pos.x/.118, id=floor(b), h=hash(vec2(id,3.)), l=pos.z/1.55+h*7., il=floor(l); highp vec2 e=vec2(abs(fract(b)-.5)*-.118+.059,abs(fract(l)-.5)*-1.55+.775); float j=min(e.x,e.y); gap=smoothstep(.0006,.0018+w,j); h=hash(vec2(id*3.+1.,il)); tone=.78+.44*h; q=vec2(pos.z+h*9.,pos.x+h*5.); edge.x=sign(fract(b)-.5)*smoothstep(.005+w,.001,e.x)*.25;
        }
    }
    else if(mat<4.5) { layer=4.; scale=2.6; deep=.75; }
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
        if(code>1.5) {   // el camino del pasillo: guardas a los costados y rombos en el medio
            float j=.68-abs(pos.z-CAR.z)+(texture(materiaMap,vec3(q*3.,5.)).a-.6)*.008, wv=w+.0015; vec3 dark=vec3(.070,.035,.026), gold=vec3(.44,.28,.10);
            t=mix(t,dark,smoothstep(.050+wv,.050-wv,j)); t=mix(t,gold,smoothstep(wv,-wv,abs(j-.068)-.007)); t=mix(t,gold,smoothstep(wv,-wv,abs(j-.150)-.004)*.8);
            highp float l=abs(fract(pos.x/.12)-.5)*.12; t=mix(t,gold,smoothstep(wv,-wv,abs(abs(j-.109)+l*.6-.026)-.005)*step(.074,j)*step(j,.146)*.85);
            if(j>.165) { highp vec2 g=abs(fract(vec2(pos.x/.44,(pos.z-CAR.z)/.33+.5))-.5)*vec2(.44,.33); float r=g.x*.75+g.y; t=mix(t,dark,smoothstep(wv,-wv,abs(r-.118)-.006)*.8); t=mix(t,gold,smoothstep(wv,-wv,abs(r-.045)-.005)*.75); t=mix(t,dark,smoothstep(wv,-wv,r-.020)*.8); }
        }
    }
    else if(mat<12.5) { deep=.12; }
    else if(mat<14.5) { deep=.2; }
    else {   // láminas enmarcadas
        deep=.1; { highp vec2 p=cell; float m=min(min(p.x,1.-p.x),min(p.y,1.-p.y)); if(m>.13) { p=(p-.13)/.74; vec3 s=mix(vec3(.62,.40,.20),vec3(.62,.55,.42),p.y);
            if(code<.5) { s=mix(s,vec3(.60,.20,.06),smoothstep(.115,.108,length((p-vec2(.62,.66))*vec2(1.,1.3)))); for(int i=0;i<4;i++) { float f=float(i), y=.56-.13*f+.10*value(vec2(p.x*(3.+f)+f*7.,f))+.03*value(vec2(p.x*14.,f+4.)); s=mix(s,mix(vec3(.38,.36,.33),vec3(.055,.075,.085),f/3.),smoothstep(.004,-.004,p.y-y)); } }
            else if(code<1.5) { s=vec3(.60,.54,.43); for(int i=0;i<7;i++) { float f=float(i), sd=mod(f,2.)*2.-1.; highp vec2 e=p-vec2(.5+sd*.15,.26+f*.085); e=vec2(e.x*.82+e.y*sd*-.57,e.x*sd*.57+e.y*.82); s=mix(s,mix(vec3(.10,.15,.075),vec3(.30,.13,.04),f/7.),smoothstep(1.,.93,length(e/vec2(.145,.048)))); } s=mix(s,vec3(.12,.10,.06),smoothstep(.007,.004,abs(p.x-.5))*step(p.y,.86)*step(.06,p.y)); }
            else { s=vec3(.58,.52,.41); s=mix(s,vec3(.42,.13,.045),smoothstep(.252,.247,length((p-vec2(.40,.60))*vec2(1.,1.2)))); s=mix(s,vec3(.075,.085,.095),smoothstep(.004,-.004,p.y-.30-.10*sin(p.x*5.+.6))*.95); s=mix(s,vec3(.52,.34,.09),smoothstep(.004,-.004,abs(p.y-.36-.10*sin(p.x*5.+.6))-.012)); }
            t=s; } }
    }
    vec4 m=texture(materiaMap,vec3((turn?q.yx:q)*scale,layer),1.7*suave); vec2 slope=(m.rg-.5)*2.*deep*(1.-.35*suave); if(turn) slope=slope.yx;
    float rough=m.b; if(mat>11.5 && mat<12.5) rough=.16+.12*m.b; else if(mat>14.5) rough=.30; else if(mat>9.5 && mat<10.5) rough=code<6.5?.50:.85; else if(mat>13.5 && mat<14.5) rough=.55; else if(mat>2.5 && mat<3.5 && code<1.5) rough=m.b*.62; else if(mat>2.5 && mat<3.5 && code>19.5 && code<20.5) rough=m.b*.72;
    vec3 albedo=t*tone*m.a*1.62*(.35+.65*gap); slope+=edge; slope*=1.-smoothstep(.002,.012,w)*.7;
    highp vec3 n2=normalize(n+T*slope.x+Bt*slope.y); rough=clamp(rough+.2*length(fwidth(n2)),.06,1.); float nv=max(dot(n2,-d),.03); highp vec3 r=reflect(d,n2);
    // de dónde viene la mayor parte de la luz: con eso se notan la veta, las costuras y los ladrillos
    vec3 way=textureLod(wayMap,light,0.).rgb*2.-1.; float sharp=clamp(length(way),.02,1.); way/=sharp; vec3 lit=ext+lamp, beam=sunGlow*sun*max(0.,dot(n2,sunWay)); float relief=clamp(1.+dot(n2-n,way)*sharp/max(.30,dot(n,way)),.25,2.2);
    vec3 F=reflectance(mix(vec3(.04),albedo,metal),rough,nv)*mix(1.,gap,.6), e=env(boxed(pos,r),rough*6.-.3)*mix(1.,ao,.8);
    vec3 c=albedo*(1.-metal*.75)*(lit*relief+beam+spill*(mat>10.5 && mat<11.5?.6:.45)*exp(-dist*.35))+F*(e+lit*lobe(n2,d,way,max(rough,mix(.95,.30,sharp)))*sharp*2.2+(sun>0.?beam*lobe(n2,d,sunWay,max(rough,.12))*2.5:vec3(0.)));
    if(mat>1.5 && mat<2.5 && code>1.5) { float k=1.-nv; c+=albedo*(lit+beam*.6)*k*k*1.5; }   // (el terciopelo se aclara de costado)
    finish(c);
})";
