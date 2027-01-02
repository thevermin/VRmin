#pragma once
// Los shaders de Órbita (orbita.h los usa en el visor; tools/orbita/vista.py, en la compu). Metros; +z hacia la ventana.
static const char *ORBITA_COMMON = R"(
uniform highp float phase;   // una vuelta cada 12 minutos
uniform float cabin;         // las luces de la cabina, de 0 a 1
uniform bool linearOutput,envPass;
uniform vec4 aperture;
uniform mediump samplerCube envMap;
uniform mediump sampler2D planetMap,skyMap,moonMap,ringMap;
out vec4 color;
// Lo mismo que tools/orbita/horno.h: de dónde viene el sol y dónde está el planeta
const highp vec3 SUN=vec3(-.8305085,.5446390,-.1167206), PLAN=vec3(.2887729,.1564345,.9445484), AXIS=vec3(.2855,.8142,-.5056), HUB=vec3(0.,0.,-.65);
const highp float PR=.4226;
const vec3 SUNC=vec3(2.6,2.35,2.05);
highp float hash(highp vec2 p) { highp vec3 q=fract(p.xyx*vec3(.1031,.1030,.0973)); q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z); }
highp vec2 sphere(highp vec3 n) { return vec2(atan(n.x,n.z)*.159154943+.5,asin(clamp(n.y,-1.,1.))*.318309886+.5); }
vec3 stars(highp vec3 d,highp float footprint) {
    highp vec3 a=abs(d); highp vec2 s=a.y>max(a.x,a.z)?d.xz/a.y:a.x>a.z?vec2(d.y/a.x,d.z/a.x+3.):vec2(d.y/a.z,d.x/a.z+7.);
    vec3 c=vec3(0.); s*=105.; highp vec2 id=floor(s); highp float k=hash(id); if(k<.62) return c;
    highp vec2 pt=fract(s)-.2-.6*vec2(hash(id+5.),hash(id+11.)); highp float r=min(.2,sqrt(.0026+1.7*footprint*footprint)), b=(k-.62)*2.63;
    return mix(vec3(1.,.74,.50),vec3(.62,.78,1.),hash(id+23.))*(.22+7.*b*b*b*b*b*b)*(1.-smoothstep(0.,r,length(pt)))*(.0062/(r*r));
}
vec4 ringAt(highp float r,float lod) { vec4 t=textureLod(ringMap,vec2((r-1.24)/1.03,.5),lod); t.a*=step(1.24,r)*step(r,2.27); t.rgb*=t.rgb; return t; }
vec3 space(highp vec3 d,highp float pix) {
    vec3 c=textureLod(skyMap,sphere(d),0.).rgb; c*=c*.62; c+=stars(d,pix*105.);
    // el sol, con su resplandor en el vidrio
    highp float g=1.-dot(d,SUN); if(g<.5) { c+=vec3(1.,.88,.72)*(60.*(1.-smoothstep(.00005,.00010,g))+1.6*exp(-g*900.)+.22*exp(-g*60.)+.02*exp(-g*9.)); }
    // dos lunas
    for(int i=0;i<2;i++) {
        highp float R=i==0?.052:.0125, a=phase*(i==0?1.:2.)+(i==0?0.:2.4); highp vec3 m=i==0?normalize(vec3(-.50+.10*sin(a),.42+.03*cos(a),1.)):normalize(vec3(.06+.34*sin(a),.02+.10*cos(a),1.)), o=d-m; highp float l=length(o)/R;
        if(l<1.03) {
            highp vec3 X=normalize(cross(vec3(0,1,0),m)), Y=cross(m,X), n=normalize(o/R-m*sqrt(max(0.,1.-min(l,1.)*min(l,1.)))); highp vec2 uv=sphere(vec3(dot(n,X),dot(n,Y),-dot(n,m)))+vec2(.32,0.);
            vec4 t=textureLod(moonMap,uv,i==0?0.:2.2); highp vec3 e=normalize(cross(vec3(0,1,0),n)), u=cross(n,e); highp vec3 q=normalize(n-e*(t.r-.5)*-1.5*.8-u*(t.g-.5)*-1.5*.8);
            float s=smoothstep(-.02,.10,dot(n,SUN))*max(0.,dot(q,SUN)); vec3 lit=(i==0?vec3(.50,.475,.44):vec3(.70,.74,.80))*(.35+1.3*t.b)*(s*1.25+vec3(.05,.036,.024)*max(0.,dot(n,PLAN)));
            c=mix(c,lit,smoothstep(1.+pix/R*.7,1.-pix/R*.7,l));
        }
    }
    // el planeta: su nube, la sombra de los anillos y el aire del borde
    highp float k=dot(d,PLAN); highp vec3 near_=d*k-PLAN; highp float b=length(near_)/PR, hit=1e3; float w=pix/PR*.7;
    if(k>0. && b<1.12) {
        highp float z=sqrt(max(0.,1.-b*b)); if(b<1.) hit=k-PR*z; highp vec3 n=normalize(near_/PR-d*z);
        highp vec3 X=normalize(cross(AXIS,vec3(0.,0.,1.))), Z=cross(X,AXIS); highp vec3 q=vec3(dot(n,X),dot(n,AXIS),dot(n,Z)); highp vec2 uv=sphere(q); uv.x+=phase*.159154943*2.;
        float slant=max(z,.10), lod=max(0.,log2(pix*k/PR/.00153/slant)*.75-.25); vec4 t=textureLod(planetMap,uv,lod); t.rgb*=t.rgb;
        highp float s=dot(n,SUN), day=smoothstep(-.10,.22,s)*(.25+.75*max(0.,s));
        highp float up=-dot(n,AXIS)/dot(SUN,AXIS); if(up>0.) day*=1.-.86*ringAt(length(n+SUN*up),3.5).a*smoothstep(0.,.05,up);
        float relief=1.+(t.a-.5)*1.1*smoothstep(.75,.0,abs(s-.05));                      // (en el borde de la noche las nubes altas agarran luz)
        vec3 p=t.rgb*day*relief*1.45*(.40+.60*pow(slant,.42)); p*=mix(vec3(1.),vec3(1.12,.80,.56),smoothstep(.34,.02,s));
        p+=t.rgb*vec3(.012,.011,.013)*(.5+.5*dot(n,AXIS));
        p+=vec3(.62,.50,.40)*pow(1.-slant,3.5)*smoothstep(-.12,.35,s)*.42;
        c=mix(c,p,smoothstep(1.+w,1.-w,b)); float out_=max(0.,b-1.); c+=vec3(.55,.42,.33)*exp(-out_*95.)*smoothstep(-.15,.4,dot(near_/PR,SUN))*step(1.,b)*.55;
    }
    highp float den=dot(d,AXIS), rt=dot(PLAN,AXIS)/(abs(den)<1e-4?1e-4:den);
    if(rt>0. && rt<hit) {
        highp vec3 q=(d*rt-PLAN)/PR; highp float r=length(q);
        if(r>1.24 && r<2.27) {
            vec4 t=ringAt(r,max(0.,log2(pix*rt/abs(den)/PR/.000251)-.6)); highp float s=dot(q,SUN); float shade=s<0.?smoothstep(.985,1.03,length(q-SUN*s)):1.;
            float toward=max(0.,dot(d,-SUN)); vec3 l=t.rgb*(shade*(.98+.55*toward*toward*toward)+.035)*vec3(.78,.68,.56); c=mix(c,l,t.a*.96);
        }
    }
    return c;
}
vec3 env(highp vec3 r,float lod) { vec3 e=textureLod(envMap,r,lod).rgb; e*=e; return e/(1.004-e); }
// Qué parte de la cabina se ve desde p para el lado de r: contra la pared, el techo o el piso; por la ventana sale derecho hacia afuera
highp vec3 cabinWay(highp vec3 p,highp vec3 r) {
    highp vec2 o=p.xz-HUB.xz; highp float a=dot(r.xz,r.xz)+1e-5, b=dot(o,r.xz), t=(-b+sqrt(max(0.,b*b+a*max(.01,10.4-dot(o,o)))))/a; t=min(t,r.y>0.?(3.65-p.y)/r.y:p.y/max(-r.y,1e-3)); highp vec3 h=p+r*max(t,0.);
    float open_=smoothstep(.40,.60,h.y)*step(h.y,3.6)*smoothstep(-.42,-.30,normalize(h.xz-HUB.xz+1e-4).y);
    return normalize(mix(h-vec3(0.,1.4,.2),r,open_));
}
// El reflejo de la cabina en los vidrios. Cada paño es plano, como un espejo: lo reflejado queda del otro lado, tan lejos como lo
// de verdad. (Seguía la curva de la cúpula, que es cóncava, y la imagen se formaba delante del vidrio, casi en la cara)
vec3 glass(vec3 c,highp vec3 eye,highp vec3 d) {
    if(envPass) return c;
    highp vec2 o=eye.xz-HUB.xz; highp float a=dot(d.xz,d.xz)+1e-5, b=dot(o,d.xz), t=(-b+sqrt(max(0.,b*b+a*(10.4-dot(o,o)))))/a, w=.43441492, k=floor(atan(o.x+d.x*t,o.y+d.z*t)/w+.5)*w;   // (nueve paños de 24,9°)
    float up=eye.y+d.y*t>3.1?1.:0.; highp vec3 n=-normalize(vec3(sin(k),up,cos(k))), q=vec3(sin(k)*3.17,3.1,cos(k)*3.17)+vec3(HUB.x,0.,HUB.z); highp float s=dot(q-eye,n)/min(dot(d,n),-1e-3);
    highp vec3 r=reflect(d,n); float f=.035+.965*pow(1.-clamp(-dot(d,n),0.,1.),5.);
    return c*(1.-f)+min(env(cabinWay(eye+d*s,r),1.2),1.5)*f*.85;   // (con tope: el aro de luz del techo saldría en cada paño)
}
vec3 reflectance(vec3 f0,float rough,float nv) {
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04); float a=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y; vec2 ab=vec2(-1.04,1.04)*a+r.zw; return f0*ab.x+ab.y;
}
float lobe(highp vec3 n,highp vec3 d,highp vec3 l,highp float rough) { highp float a=rough*rough; a*=a; highp float h=max(0.,dot(n,normalize(l-d))), q=h*h*(a-1.)+1.; return min(a/(12.57*q*q),30.); }
void finish(vec3 c) {
    if(envPass) { color=vec4(sqrt(c/(1.+c)),1.); return; }
    c*=1.75;
    c=vec3(dot(c,vec3(.59719,.35458,.04823)),dot(c,vec3(.07600,.90834,.01566)),dot(c,vec3(.02840,.13383,.83777)));
    c=(c*(c+.0245786)-.000090537)/(c*(.983729*c+.4329510)+.238081);
    c=vec3(dot(c,vec3(1.60475,-.53108,-.07367)),dot(c,vec3(-.10208,1.10813,-.00605)),dot(c,vec3(-.00327,-.07276,1.07602)));
    c=soften(sqrt(clamp(c,0.,1.)));
    c+=(fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))))-.5)/200.;
    c=clamp(c,0.,1.);
    color=vec4(linearOutput?c*c:c,1.);
}
)";
static const char *ORBITA_SKY_VS = R"(
uniform mat3 basis;
uniform vec4 tangents;
out highp vec3 ray;
void main() {
    vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    ray=basis*vec3(mix(tangents.xz,tangents.yw,p),-1.);
    gl_Position=vec4(p*2.-1.,1.,1.);
})";
static const char *ORBITA_SKY_FS = R"(
in highp vec3 ray;
uniform highp vec3 eye;
void main() {
    highp vec3 d=normalize(ray);
    if(dot(d,aperture.xyz)<aperture.w) { color=vec4(0.); return; }
    finish(glass(space(d,max(length(dFdx(d)),length(dFdy(d)))),eye,d));
})";
static const char *ORBITA_VS = R"(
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
out mediump vec3 normal,tangent;
flat out highp vec2 kind;
flat out mediump vec4 paint;
void main() {
    pos=at; cell=uv; light=lm; normal=face.xyz; tangent=along.xyz; kind=floor(vec2(face.w,along.w)*127.+.5); paint=vec4(tint.rgb*tint.rgb,tint.a*31.875);
    vec2 xz=vec2(-front.y,front.x)*at.x+front*at.z;
    gl_Position=vp*vec4(base+vec3(xz.x,at.y,xz.y),1.);
})";
static const char *ORBITA_FS = R"(
in highp vec3 pos;
in highp vec2 cell,light;
in mediump vec3 normal,tangent;
flat in highp vec2 kind;
flat in mediump vec4 paint;
uniform highp vec3 eye;
uniform vec3 spill;
uniform mediump sampler2D sunMap,cabinMap;
uniform mediump sampler2DArray materiaMap;
// Las pantallas de la consola: un mapa de la órbita y las curvas de los sistemas
vec3 readout(highp vec2 q,float which) {
    highp float t=phase*114.59; vec3 A=vec3(1.,.55,.18); float e=0.; highp float w=.0022;
    if(which<.5) {
        highp vec2 p=q-vec2(.40,.20); highp float r=length(p), a=atan(p.y,p.x); e+=smoothstep(.052,.050,r)*(.35+.25*step(.5,fract(p.y*60.)));
        for(int i=0;i<3;i++) { highp float R=.085+.045*float(i); e+=smoothstep(w,0.,abs(length(p*vec2(1.,1.25))-R))*.55; highp float b=t*(.10-.02*float(i))+float(i)*2.; e+=1.6*smoothstep(.006,.003,length(p-R*vec2(cos(b),sin(b)*.8))); }
        e+=smoothstep(w,0.,abs(fract(q.x*12.5)-.5)/12.5-.0395)*.0; highp vec2 g=abs(fract(q/.0315)-.5)*.0315; e+=.07*smoothstep(.0012,0.,min(g.x,g.y));
        highp vec2 l=vec2(q.x-.022,q.y-.05)/vec2(.0085,.022); if(l.x>0. && l.x<19. && l.y>0. && l.y<13.) e+=step(hash(floor(l*vec2(1.,1.))),.62)*step(l.x,6.+12.*hash(vec2(floor(l.y),3.)))*step(.25,fract(l.x))*step(fract(l.y),.42)*.55;
    } else {
        for(int i=0;i<4;i++) { highp float y=.045+.085*float(i), v=q.y-y; if(v<0. || v>.075) continue; highp float x=q.x*float(3+i*2)*4.+t*(.3+.12*float(i)), f=.036+.017*sin(x)+.009*sin(x*2.7+1.)+.004*sin(x*9.); if(q.x>.02 && q.x<.43) { e+=smoothstep(w*1.4,0.,abs(v-f))*1.1+.14*step(v,f)*(v/.075); e+=.10*smoothstep(.0012,0.,abs(v)); } }
        highp vec2 l=vec2(q.x-.45,q.y-.045)/vec2(.0085,.0285); if(l.x>0. && l.x<18. && l.y>0. && l.y<12.) { float bar=hash(vec2(floor(l.y),7.)); bar=clamp(bar+.12*sin(t*.4+floor(l.y)*2.),.1,1.); e+=step(l.x,18.*bar)*step(fract(l.y),.35)*.75+step(l.x,18.)*step(fract(l.y),.35)*.10; }
    }
    float edge=smoothstep(0.,.004,min(min(q.x,.63-q.x),min(q.y,.386-q.y))); return A*(e*2.1+.035)*edge+vec3(.9,.9,.85)*pow(max(0.,e-.9),2.)*.7*edge;
}
void main() {
    highp vec3 v=pos-eye; highp float dist=length(v); highp vec3 d=v/dist;
#ifdef CUT
    if(dot(d,aperture.xyz)<aperture.w) discard;
#endif
    float mat=kind.x, code=kind.y; vec3 t=paint.rgb;
    vec4 A=textureLod(sunMap,light,0.), B=textureLod(cabinMap,light,0.); vec3 ext=A.rgb*A.rgb, cab=B.rgb*B.rgb; ext/=1.004-ext; cab/=1.004-cab; cab*=cabin*1.9; float sunv=A.a, ao=B.a;
#ifdef FAR
    bool far_=true;
#else
    bool far_=false;
#endif
    if(mat>5.5 && mat<7.5) {   // luces y pantallas
        vec3 c=mat<6.5?t*(1.2+paint.a*.05)*mix(.02,1.,far_?1.:cabin):readout(cell,code)*(.25+.75*cabin)+env(reflect(d,normalize(normal)),2.)*.05; finish(far_?glass(c,eye,d):c); return;
    }
    vec3 n=normalize(normal); if(dot(n,d)>0.) n=-n;
    vec3 T=normalize(tangent), Bt=cross(n,T); highp vec2 px=vec2(length(dFdx(cell)),length(dFdy(cell))); float w=max(px.x,px.y);
    if(mat>7.5 && mat<8.5) {   // hojas: la luz también las atraviesa
        vec3 c=t*((ext+cab)*1.5+SUNC*sunv*(.25+.5*abs(dot(n,SUN))))*(.55+.9*cell.y/max(cell.y+.06,.1)); finish(c+env(reflect(d,n),5.)*.03*ao); return;
    }
    float layer=mat<.5?0.:mat<1.5?1.:mat<2.5?2.:mat<3.5?3.:mat<4.5?4.:mat<5.5?5.:0., scale=layer==2.?1.5:layer==3.?1.35:layer==4.?(far_?.45:1.1):layer==5.?.3:far_?.22:.75;
    highp vec2 q=mat>2.5 && mat<3.5?pos.xz:cell; vec4 m=texture(materiaMap,vec3(q*scale,layer),1.7*suave); vec2 slope=(m.rg-.5)*(layer==4.?1.7:layer==3.?1.1:.55);
    float rough=m.b, metal=mat>.5 && mat<1.5 || layer==4.?1.:0., gap=1.; vec3 albedo=t*m.a*1.62;
    if(mat>8.5) { rough=.35+.5*m.b; }
    if(layer==3.) {   // el piso: gajos y anillos, con la junta y un filete claro
        highp vec2 p=pos.xz-HUB.xz; highp float r=length(p), a=atan(p.x,p.y); float ringN=r<.95?6.:r<1.80?12.:24.; highp float s=abs(fract(a*.159154943*ringN+.5)-.5)/ringN*6.2831853*r, u=min(min(abs(r-.95),abs(r-1.80)),abs(r-.30)); if(r<.30) s=1.; if(pos.z<-3.1) { s=1.; u=1.; }
        highp float j=min(s,u); gap=smoothstep(.0022,.0040+w*1.2,j); slope+=.0; albedo*=.32+.68*gap; albedo*=.88+.24*hash(vec2(floor(a*.159154943*ringN+.5),ringN+floor(r)));
        float inlay=smoothstep(.007+w,.007-w*.3,abs(r-1.80)); albedo=mix(albedo,vec3(.36,.33,.29),inlay); rough=mix(rough*.88,.26,inlay); metal=max(metal,inlay);
    } else if(layer==0. && code>1.5) {   // chapas atornilladas
        highp vec2 S=code<2.5?vec2(.80,9.):code<3.5?vec2(.62,9.):code<4.5?vec2(.52,9.):code<7.5?vec2(.56,.36):code<8.5?vec2(.66,9.):code<9.5?vec2(9.,.295):code<10.5?vec2(1.35,.92):code<11.5?vec2(9.,.16):vec2(1.10,.94);
        highp vec2 g=cell/S+(code>8.5 && code<9.5?vec2(0.,.02):vec2(0.)), id=floor(g), e=(.5-abs(fract(g)-.5))*S; highp float j=min(S.x>8.?1.:e.x,S.y>8.?1.:e.y), wide=far_?.012:.0022;
        gap=smoothstep(wide*.6,wide+w*1.2,j); float lip=smoothstep(wide*3.5+w,wide,j)*gap; vec2 side=sign(fract(g)-.5)*vec2(e.x<e.y || S.y>8.?1.:0.,e.x<e.y || S.y>8.?0.:1.); slope+=side*lip*.35; albedo*=.30+.70*gap; albedo*=.90+.20*hash(id+code*3.);
        if(S.x<8. && S.y<8.) {
            highp vec2 o=e-(far_?.07:.030); float R=far_?.020:.0055, sc=smoothstep(R+w,R-w,length(o)); albedo=mix(albedo,vec3(.20),sc*.7); rough=mix(rough,.35,sc);
            highp float h=hash(id+7.); highp vec2 l=(fract(g)*S-vec2(.05,.045))/(far_?vec2(.30,.09):vec2(.085,.030));   // una etiqueta, en algunas
            if(h>.66 && min(l.x,l.y)>0. && max(l.x,l.y)<1.) { float on=l.x<.22?step(.5,fract((l.x+l.y*.35)*9.)):step(hash(floor(vec2(l.x*17.,l.y*3.))+id),.70)*step(.30,fract(l.y*3.)); albedo=l.x<.22?mix(vec3(.60,.27,.03),vec3(.02),on):mix(albedo,vec3(.05),on*.8*smoothstep(.02,.004,w)); }
        }
    } else if(layer==5.) {   // celdas con sus pistas de plata
        highp vec2 g=abs(fract(cell/vec2(.40,.46))-.5)*vec2(.40,.46); float a=smoothstep(.19+w,.19-w,g.x)*smoothstep(.22+w,.22-w,g.y), track=smoothstep(.006+w,.006-w,abs(g.x-.09)); albedo=mix(vec3(.30,.29,.27),albedo*(1.+.5*hash(floor(cell/vec2(.40,.46)))),a); albedo+=track*a*.16; rough=.24;
    }
    highp vec3 n2=normalize(n+(T*slope.x+Bt*slope.y)*(1.-smoothstep(.002,.012,w)*.7)); rough=clamp(rough+.2*length(fwidth(n2)),.05,1.); float nv=max(dot(n2,-d),.03); highp vec3 r=reflect(d,n2);
    float relief=clamp(1.+dot(n2-n,vec3(0.,.8,.5)),.6,1.5); vec3 lit=(ext+cab)*relief+SUNC*sunv*max(0.,dot(n2,SUN)); vec3 F=reflectance(mix(vec3(.04),albedo,metal),rough,nv)*mix(1.,gap,.6), e;
#ifdef FAR
    e=vec3(.55,.42,.28)*smoothstep(.6,1.,dot(r,PLAN))*1.3*(1.-rough*.6)+vec3(.006);
    vec3 c=albedo*(1.-metal)*lit+F*(e*ao+ext*.7+SUNC*sunv*lobe(n2,d,SUN,max(rough,.12))*max(0.,dot(n2,SUN))*1.6)+albedo*lit*metal*.35;
    finish(glass(c,eye,d));
#else
    e=env(cabinWay(pos,r),rough*6.-.3);   // (el reflejo, desde donde está cada punto)
    e*=mix(1.,ao,.75);
    vec3 c=albedo*(1.-metal)*(lit+spill*(layer==3.?.6:.45)*exp(-dist*.35))+F*(e+SUNC*sunv*lobe(n2,d,SUN,rough)*max(0.,dot(n2,SUN))*1.6);
    if(metal>.5) c+=albedo*lit*.45;
    finish(c);
#endif
})";
