// Ciudad: levanta la ciudad y la terraza con cajas, deja solo las caras que se ven desde la terraza, y hornea en cada una a qué
// horas le da el sol, cuánto cielo ve y qué luz de neón le llega (con su color). Metros; +z hacia la avenida, el piso en 0.
// Uso: ciudad CARPETA [borrador]
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265358979
#define THREADS 2
typedef float F;typedef struct{F x,y,z;} V;
static inline V v(F x,F y,F z){V r={x,y,z};return r;}
static inline V add(V a,V b){return v(a.x+b.x,a.y+b.y,a.z+b.z);}static inline V sub(V a,V b){return v(a.x-b.x,a.y-b.y,a.z-b.z);}static inline V mul(V a,F k){return v(a.x*k,a.y*k,a.z*k);}
static inline F dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}static inline F len(V a){return sqrtf(dot(a,a));}
static inline F cl(F x,F a,F b){return x<a?a:x>b?b:x;}static inline F ss(F a,F b,F x){x=cl((x-a)/(b-a),0,1);return x*x*(3-2*x);}static inline F mix(F a,F b,F t){return a+(b-a)*t;}
static inline F hash(int x,int y){uint32_t h=(uint32_t)x*374761393u+(uint32_t)y*668265263u;h=(h^(h>>13))*1274126177u;h^=h>>15;h*=2246822519u;return ((h^(h>>16))&0xffffff)/16777216.f;}
static F noise(F x,F y){F fx=floorf(x),fy=floorf(y);int i=fx,j=fy;x-=fx;y-=fy;x=x*x*(3-2*x);y=y*y*(3-2*y);return mix(mix(hash(i,j),hash(i+1,j),x),mix(hash(i,j+1),hash(i+1,j+1),x),y);}
#define Y0 -210.f   // la calle
enum{GLASS,WALL,FLATS,DARK,ROOF,SIGN,LED,STREET,STRIP,FLOOR,CONCRETE,METAL,RAIL,LOUNGE,BEACON,LEAF,HALO};
typedef struct{V lo,hi;V col;F em;uint8_t kind,seed,cell,hide;} Box;   // hide: caras que no hacen falta (bit por eje y lado)
static Box *box;static int nb,cb;
static Box *put(F x0,F x1,F y0,F y1,F z0,F z1,int kind,int seed,V col,F em){if(nb==cb){cb=cb?cb*2:1<<15;box=realloc(box,cb*sizeof(Box));}
    Box b={{fminf(x0,x1),fminf(y0,y1),fminf(z0,z1)},{fmaxf(x0,x1),fmaxf(y0,y1),fmaxf(z0,z1)},col,em,kind,seed,0,0};box[nb]=b;return box+nb++;}
static uint32_t rs=20261226;static F rnd(void){rs=rs*1664525u+1013904223u;return (rs>>8)/16777216.f;}static F in(F a,F b){return a+(b-a)*rnd();}
static const V PAL[8]={{1.f,.10f,.50f},{.06f,.72f,1.f},{1.f,.50f,.07f},{.52f,.18f,1.f},{1.f,.09f,.06f},{.10f,1.f,.66f},{1.f,.80f,.55f},{1.f,.28f,.75f}};
static V hue(void){F r=rnd();return PAL[r<.27f?0:r<.52f?1:r<.72f?2:r<.84f?3:r<.90f?4:r<.94f?5:r<.97f?6:7];}
static V G_(F g){return v(g,g,g);}
// Un cartel: 0–7 verticales, 8–15 apaisados (tools/ciudad/carteles.py)
static void sign(F x0,F x1,F y0,F y1,F z0,F z1,int cell,V c,F em){Box *b=put(x0,x1,y0,y1,z0,z1,SIGN,rnd()*255,c,em);b->cell=cell;}
static uint32_t l_(F x){return (uint32_t)(int)(x*8);}
static void roof(F x0,F x1,F z0,F z1,F y,F d,int s){
    put(x0,x1,y,y+1.3f,z0,z0+.5f,DARK,s,G_(.5f),0);put(x0,x1,y,y+1.3f,z1-.5f,z1,DARK,s,G_(.5f),0);put(x0,x0+.5f,y,y+1.3f,z0,z1,DARK,s,G_(.5f),0);put(x1-.5f,x1,y,y+1.3f,z0,z1,DARK,s,G_(.5f),0);
    int n=d<500?5+6*rnd():d<1000?3:1;F w=x1-x0,q=z1-z0;
    for(int i=0;i<n;i++){F a=in(.08f,.30f)*w,b=in(.08f,.30f)*q,h=in(1.8f,7),x=in(x0+2,x1-a-2),z=in(z0+2,z1-b-2);put(x,x+a,y,y+h,z,z+b,DARK,rnd()*255,G_(in(.3f,.8f)),0);
        if(d<700&&hash(l_(x0),l_(z0)+i)<.10f){uint32_t before=rs;F W=in(2.2f,3.6f),x=in(x0+3,x1-W-3),z=in(z0+3,z1-W-3);for(int k=0;k<4;k++)put(x+(k&1?W-.3f:0),x+(k&1?W:.3f),y,y+3,z+(k&2?W-.3f:0),z+(k&2?W:.3f),DARK,s,G_(.4f),0);put(x-.2f,x+W+.2f,y+3,y+6.4f,z-.2f,z+W+.2f,DARK,s,v(.75f,.62f,.5f),0);put(x,x+W,y+6.4f,y+7,z,z+W,DARK,s,G_(.4f),0);rs=before;}   // (un tanque de agua)
        if(d<420&&rnd()<.6f)for(int k=0;k<3;k++)put(x+a*(.1f+.3f*k),x+a*(.1f+.3f*k)+a*.2f,y+h,y+h+.9f,z+b*.2f,z+b*.8f,METAL,rnd()*255,G_(.6f),0);}
    if(rnd()<.62f){F x=in(x0+3,x1-3),z=in(z0+3,z1-3),h=in(12,46);put(x-.28f,x+.28f,y,y+h,z-.28f,z+.28f,DARK,s,G_(.4f),0);put(x-.12f,x+.12f,y+h,y+h*1.35f,z-.12f,z+.12f,DARK,s,G_(.4f),0);
        for(int k=1;k<4&&d<700;k++)put(x-1.6f,x+1.6f,y+h*k*.25f,y+h*k*.25f+.2f,z-.1f,z+.1f,DARK,s,G_(.4f),0);
        F r=d<500?.35f:d/1100;put(x-r,x+r,y+h*1.35f,y+h*1.35f+2*r,z-r,z+r,BEACON,rnd()*255,v(1,.06f,.03f),4);}
}
// Lo que le da relieve a una fachada cercana, en las dos caras que se ven: la que mira hacia la terraza y la de la avenida
static void relief(int kind,F a0,F a1,F c0,F c1,F y,F yt,int side,F d,int s,V tint){
    F X=side>0?a1:a0,o=side;int far=d>420;uint32_t before=rs;rs=s*7919u+l_(a0)*31u+17u;   // (con sus propios números al azar: la ciudad de alrededor no cambia)
    if(kind==GLASS){   // cornisas finas cada dos o tres pisos, y un piso técnico con rejas
        F st=3.6f*(far?4:2+(s&1));for(F q=y+st;q<yt-3;q+=st){put(a0-.1f,a1+.1f,q-.14f,q+.14f,c0-.42f,c0,DARK,s,G_(.55f),0);put(X,X+o*.42f,q-.14f,q+.14f,c0-.42f,c1,DARK,s,G_(.55f),0);}
        F m=mix(y,yt,.55f+.2f*rnd());if(yt-y>40){put(a0-.35f,a1+.35f,m,m+3.2f,c0-.35f,c1+.35f,DARK,s,G_(.30f),0);for(F q=m+.3f;q<m+3;q+=far?.9f:.45f){put(a0-.5f,a1+.5f,q,q+.12f,c0-.5f,c0-.35f,DARK,s,G_(.6f),0);put(X+o*.35f,X+o*.5f,q,q+.12f,c0,c1,DARK,s,G_(.6f),0);}}
    }else if(kind==FLATS){   // balcones: el piso y el frente de cada uno, por columnas
        F b=4.4f;int n=roundf((a1-a0)/b),m=roundf((c1-c0)/b);F bw=(a1-a0)/n,bz=(c1-c0)/m;int step=far?2:1;
        for(int k=0;k<n;k++)if(hash(s+k*7,3)<.45f)for(int f=1;Y0+3.6f*f<yt-4;f+=step){F q=Y0+3.6f*f;if(q<y+1)continue;F x=a0+k*bw;put(x+.2f,x+bw-.2f,q-.12f,q+.10f,c0-1.3f,c0,DARK,s,G_(.7f),0);put(x+.2f,x+bw-.2f,q+.10f,q+1.05f,c0-1.34f,c0-1.26f,DARK,s,G_(hash(s+k,f)<.3f?.9f:.35f),0);}
        for(int k=0;k<m;k++)if(hash(s+k*5,9)<.40f)for(int f=1;Y0+3.6f*f<yt-4;f+=step){F q=Y0+3.6f*f;if(q<y+1)continue;F z=c0+k*bz;put(X,X+o*1.3f,q-.12f,q+.10f,z+.2f,z+bz-.2f,DARK,s,G_(.7f),0);put(X+o*1.26f,X+o*1.34f,q+.10f,q+1.05f,z+.2f,z+bz-.2f,DARK,s,G_(hash(s+k,f+40)<.3f?.9f:.35f),0);}
    }else{   // ladrillo y hormigón: pilastras, y equipos de aire colgados bajo las ventanas
        F st=(a1-a0)/fmaxf(2,roundf((a1-a0)/9.3f));for(F q=a0;q<a1+.1f;q+=st)put(q-.45f,q+.45f,y,yt+.8f,c0-.5f,c0,DARK,s,G_(.6f),0);
        st=(c1-c0)/fmaxf(2,roundf((c1-c0)/9.3f));for(F q=c0;q<c1+.1f;q+=st)put(X,X+o*.5f,y,yt+.8f,q-.45f,q+.45f,DARK,s,G_(.6f),0);
        int n=far?12:46;for(int k=0;k<n;k++){F q=Y0+3.6f*floorf((in(y+3,yt-5)-Y0)/3.6f)+.10f;if(q<y)continue;if(k&1){F x=in(a0+1,a1-2);put(x,x+1.1f,q,q+.75f,c0-.55f,c0,DARK,80,G_(.9f),0);}else{F z=in(c0+1,c1-2);put(X,X+o*.55f,q,q+.75f,z,z+1.1f,DARK,80,G_(.9f),0);}}
    }
    // caños que bajan por la esquina, y una escalera de incendio
    for(int k=0;k<4;k++){F r=.09f+.05f*k,x=a1-1.2f-.55f*k;if(side<0)x=a0+1.2f+.55f*k;put(x-r,x+r,y,yt,c0-.62f-r,c0-.62f+r,DARK,s,k==2?v(.7f,.3f,.15f):G_(.5f),0);}
    if(!far&&kind!=GLASS){F z=mix(c0,c1,.3f+.3f*rnd());for(F q=y+3.6f;q<yt-3;q+=3.6f){put(X,X+o*1.5f,q-.08f,q+.04f,z,z+4,DARK,s,G_(.4f),0);put(X+o*1.44f,X+o*1.5f,q,q+1,z,z+4,DARK,s,G_(.25f),0);}}
    rs=before;
}
static void tower(F x0,F x1,F z0,F z1,F h,int s){
    F cx=(x0+x1)/2,cz=(z0+z1)/2,d=hypotf(cx,cz);int r=rnd()*100,kind=r<44?GLASS:r<76?WALL:FLATS;V tint=v(in(.25f,.8f),in(.25f,.8f),in(.35f,1));int side=cx<0?1:-1;   // (de qué lado queda la avenida)
    F pod=in(14,34);put(x0,x1,Y0,Y0+pod,z0,z1,WALL,s,tint,0);
    int n=h>190?2+2*rnd():1+1.6f*rnd();F y=Y0+pod,a0=x0+in(1.5f,6),a1=x1-in(1.5f,6),c0=z0+in(1.5f,7),c1=z1-in(1.5f,7),top=Y0+h;
    V glow=hue();int strips=rnd()<.42f;
    for(int l=0;l<n;l++){
        F yt=l==n-1?top:mix(y,top,in(.42f,.68f));put(a0,a1,y,yt,c0,c1,kind,s+l*37,tint,0);
        if(d<1100){F t=in(38,62);for(F q=y+t;q<yt-8;q+=t)put(a0-.7f,a1+.7f,q,q+1.1f,c0-.7f,c1+.7f,DARK,s,G_(.45f),0);}
        if(strips){F w=d<240?.13f:d<600?.26f:.32f*d/600;for(int k=0;k<4;k++){F X=k&1?a1:a0,Z=k&2?c1:c0;put(X-w,X+w,y,yt,Z-w,Z+w,STRIP,s,glow,1.5f);}}
        else if(rnd()<.3f&&d<1500)put(a0-.5f,a1+.5f,yt-2.2f,yt-1.2f,c0-.5f,c1+.5f,STRIP,s,glow,1.3f);
        // aletas verticales, cajas colgadas y caños
        if(d<800&&kind!=FLATS&&rnd()<.5f){F st=in(5,11);for(F X=a0+st*.5f;X<a1;X+=st)put(X-.25f,X+.25f,y,yt+1.5f,c0-.8f,c0,DARK,s,G_(.4f),0);F X=side>0?a1:a0;for(F Z=c0+st*.5f;Z<c1;Z+=st)put(X,X+side*.8f,y,yt+1.5f,Z-.25f,Z+.25f,DARK,s,G_(.4f),0);}
        if(d<560)for(int k=0;k<7;k++){F q=in(y+4,yt-16);if(q<y)continue;F H=in(4,15),W=in(3,9),D=in(1.2f,3.6f);int K=rnd()<.5f?FLATS:DARK;
            if(k&1){F X=in(a0,a1-W);put(X,X+W,q,q+H,c0-D,c0,K,rnd()*255,tint,0);}else{F Z=in(c0,c1-W),X=side>0?a1:a0;put(X,X+side*D,q,q+H,Z,Z+W,K,rnd()*255,tint,0);}}
        if(d<700)relief(kind,a0,a1,c0,c1,y,yt,side,d,s+l*37,tint);
        roof(a0,a1,c0,c1,yt,d,s);
        // carteles: banderas que salen de la fachada hacia la avenida, y pantallas de frente
        if(d<1300){int many=d<450?3:2;F X=side>0?a1:a0;
            for(int k=0;k<many;k++)if(rnd()<.62f){F W=in(3.6f,8.5f)*(1+d/2600),H=W*4,q=in(y+3,yt-H-3);if(q<y)continue;F Z=in(c0+1,c1-2);if(fabsf(X)>24+W||1)sign(X+side*.6f,X+side*(.6f+W),q,q+H,Z,Z+.8f,rnd()*8,hue(),2.f);
                put(X,X+side*.7f,q+H*.2f,q+H*.2f+.4f,Z+.2f,Z+.6f,DARK,s,G_(.4f),0);put(X,X+side*.7f,q+H*.8f,q+H*.8f+.4f,Z+.2f,Z+.6f,DARK,s,G_(.4f),0);}
            if(rnd()<.40f){F W=fminf(a1-a0-4,in(12,26)),H=W*in(.55f,1.5f),q=in(y+6,yt-H-4);if(q>y&&W>6){F M=in(a0+2,a1-W-2);Box *b=put(M,M+W,q,q+H,c0-1.2f,c0-.4f,LED,rnd()*255,hue(),1.1f);b->cell=rnd()*6;put(M-.5f,M+W+.5f,q-.5f,q+H+.5f,c0-.4f,c0,DARK,s,G_(.3f),0);}}
            if(rnd()<.34f){F W=fminf(a1-a0,in(14,30)),H=W/4,q=yt+1.6f;F M=mix(a0,a1-W,rnd());sign(M,M+W,q,q+H,c0+1,c0+1.5f,8+rnd()*8,hue(),2.2f);for(int k=0;k<4;k++)put(M+W*(.1f+.26f*k),M+W*(.1f+.26f*k)+.3f,yt,q+H*.9f,c0+1.5f,c0+1.9f,DARK,s,G_(.3f),0);}}
        F w=a1-a0,q=c1-c0;a0+=w*in(.03f,.2f);a1-=w*in(.03f,.2f);c0+=q*in(.03f,.22f);c1-=q*in(.03f,.2f);y=yt;
    }
}
static void terrace(void){int from=nb;
    V con=v(.42f,.42f,.45f),dk=G_(.35f),amber=v(1,.50f,.09f),cy=PAL[1],mg=PAL[0];
    // mi torre: el cuerpo de abajo y la pared de atrás, con el salón vidriado
    put(-17,17,Y0,-1.2f,-44,-3.2f,WALL,77,v(.5f,.5f,.6f),0);put(-5.9f,5.9f,-1.2f,-.35f,-3.2f,5.6f,CONCRETE,1,con,0);
    put(-5.5f,5.5f,-.35f,0,-3.2f,5.2f,FLOOR,2,con,0);put(-17,-5.5f,-1.2f,0,-3.2f,-1.f,CONCRETE,3,con,0);put(5.5f,17,-1.2f,0,-3.2f,-1.f,CONCRETE,4,con,0);
    put(-17,17,3.35f,64,-44,-3.2f,WALL,78,v(.5f,.5f,.6f),0);
    put(-3.4f,3.4f,.05f,2.75f,-3.6f,-3.5f,LOUNGE,5,amber,.55f);put(-17,17,0,3.35f,-44,-3.65f,CONCRETE,6,con,0);
    for(int i=0;i<=4;i++)put(-3.4f+1.7f*i-.04f,-3.4f+1.7f*i+.04f,0,2.8f,-3.6f,-3.38f,METAL,7,dk,0);put(-3.5f,3.5f,2.75f,2.95f,-3.6f,-3.3f,METAL,8,dk,0);put(-3.5f,3.5f,0,.06f,-3.6f,-3.3f,METAL,8,dk,0);
    put(-5.5f,-3.4f,0,3.35f,-3.65f,-3.2f,CONCRETE,9,con,0);put(3.4f,5.5f,0,3.35f,-3.65f,-3.2f,CONCRETE,10,con,0);put(-3.4f,3.4f,2.95f,3.35f,-3.65f,-3.2f,CONCRETE,11,con,0);
    put(-17,17,-1.2f,0,-3.66f,-3.2f,CONCRETE,6,con,0);   // (el umbral)
    // alero con luz
    put(-5.7f,5.7f,3.05f,3.22f,-3.2f,-.9f,METAL,12,dk,0);put(-5.5f,5.5f,3.0f,3.05f,-1.02f,-.96f,STRIP,13,amber,2.2f);
    for(int i=0;i<7;i++)put(-5.4f+1.8f*i-.05f,-5.4f+1.8f*i+.05f,2.86f,3.05f,-3.2f,-.95f,METAL,14,dk,0);
    // baranda: postes, pasamanos con luz escondida y vidrio
    for(int i=0;i<=6;i++)put(-5.4f+1.8f*i-.03f,-5.4f+1.8f*i+.03f,0,1.06f,5.05f,5.11f,METAL,15,dk,0);
    for(int s=-1;s<=1;s+=2)for(int i=0;i<4;i++)put(s*5.40f-.03f,s*5.40f+.03f,0,1.06f,-.6f+1.88f*i-.03f,-.6f+1.88f*i+.03f,METAL,15,dk,0);
    put(-5.45f,5.45f,1.06f,1.12f,5.02f,5.14f,METAL,16,dk,0);put(-5.46f,-5.34f,1.06f,1.12f,-.9f,5.14f,METAL,16,dk,0);put(5.34f,5.46f,1.06f,1.12f,-.9f,5.14f,METAL,16,dk,0);
    put(-5.3f,5.3f,1.035f,1.055f,5.05f,5.07f,STRIP,17,cy,1.1f);put(-5.41f,-5.39f,1.035f,1.055f,-.6f,5.0f,STRIP,17,mg,1.f);put(5.39f,5.41f,1.035f,1.055f,-.6f,5.f,STRIP,17,mg,1.f);
    put(-5.36f,5.36f,.08f,1.02f,5.075f,5.085f,RAIL,18,G_(1),0);put(-5.405f,-5.395f,.08f,1.02f,-.6f,5.05f,RAIL,18,G_(1),0);put(5.395f,5.405f,.08f,1.02f,-.6f,5.05f,RAIL,18,G_(1),0);
    put(-5.5f,5.5f,0,.08f,5.0f,5.2f,CONCRETE,19,con,0);put(-5.5f,-5.3f,0,.08f,-.9f,5.f,CONCRETE,19,con,0);put(5.3f,5.5f,0,.08f,-.9f,5.f,CONCRETE,19,con,0);
    // banco con luz abajo y mesita, a la derecha
    put(3.1f,4.6f,.12f,.42f,.6f,3.6f,CONCRETE,20,v(.30f,.29f,.31f),0);put(3.05f,4.6f,.42f,.52f,.55f,3.65f,METAL,21,v(.22f,.13f,.08f),0);put(4.6f,4.85f,.12f,.95f,.55f,3.65f,CONCRETE,20,v(.30f,.29f,.31f),0);
    put(3.16f,3.20f,.06f,.12f,.7f,3.5f,STRIP,22,amber,2.4f);put(3.2f,4.6f,0,.12f,.75f,3.45f,METAL,21,G_(.1f),0);
    put(1.95f,2.5f,.34f,.38f,1.7f,2.4f,METAL,23,G_(.16f),0);put(2.17f,2.27f,0,.34f,2.0f,2.1f,METAL,23,G_(.16f),0);put(2.02f,2.42f,0,.02f,1.85f,2.25f,METAL,23,G_(.16f),0);
    put(2.10f,2.19f,.38f,.50f,1.86f,1.95f,STRIP,24,amber,3.f);
    // maceteros a la izquierda y adelante
    put(-4.9f,-3.9f,0,.5f,2.9f,4.6f,CONCRETE,25,v(.30f,.30f,.33f),0);put(-4.82f,-3.98f,.44f,.47f,2.98f,4.52f,DARK,25,G_(.1f),0);put(-3.92f,-3.88f,.04f,.09f,3.f,4.5f,STRIP,26,mg,1.3f);
    put(3.4f,4.8f,0,.42f,4.05f,4.75f,CONCRETE,27,v(.30f,.30f,.33f),0);put(3.48f,4.72f,.36f,.39f,4.13f,4.67f,DARK,27,G_(.1f),0);
    // la pared técnica de la izquierda: equipos de aire, caños, bandejas de cables y un cartel de neón
    put(-5.3f,-4.75f,0,1.25f,-.7f,.55f,METAL,30,v(.42f,.43f,.45f),0);put(-5.3f,-4.8f,1.35f,2.35f,-.6f,.45f,METAL,31,v(.36f,.37f,.40f),0);put(-5.34f,-4.7f,1.25f,1.35f,-.75f,.6f,METAL,32,dk,0);
    for(int k=0;k<4;k++){F z=k&1?.38f:-.58f,x=k&2?-4.88f:-5.24f;put(x,x+.08f,0,.06f,z,z+.08f,DARK,44,G_(.08f),0);}                                  // patas de goma
    put(-4.765f,-4.735f,.06f,1.22f,.435f,.545f,METAL,82,v(.30f,.31f,.33f),0);put(-4.815f,-4.785f,1.40f,2.32f,.345f,.445f,METAL,82,v(.30f,.31f,.33f),0);      // la tapa de las conexiones
    put(-5.32f,-4.86f,0,.9f,.75f,1.75f,METAL,33,v(.40f,.30f,.18f),0);for(int i=0;i<5;i++)put(-4.86f,-4.84f,.12f+.15f*i,.19f+.15f*i,.85f,1.65f,DARK,34,G_(.1f),0);
    for(int i=0;i<4;i++){F y=2.45f+.0f*i,q=-5.28f+.12f*i;put(q-.035f,q+.035f,0,y+.3f,-.88f-.02f*i,-.81f-.02f*i,METAL,35+i,i==1?v(.5f,.2f,.06f):G_(.4f),0);}
    put(-5.36f,-4.9f,2.62f,2.68f,-3.2f,1.8f,DARK,39,dk,0);for(int i=0;i<3;i++)put(-5.30f+.13f*i,-5.24f+.13f*i,2.68f,2.74f,-3.2f,1.8f,METAL,40+i,i==0?v(.6f,.08f,.05f):G_(.12f+.1f*i),0);
    put(-5.36f,-5.28f,0,2.68f,1.72f,1.80f,METAL,43,dk,0);
    sign(-4.98f,-4.94f,1.28f,2.88f,2.02f,2.42f,2,mg,2.6f);put(-5.05f,-4.98f,1.2f,2.95f,1.96f,2.48f,DARK,44,G_(.1f),0);put(-5.3f,-5.02f,2.0f,2.06f,1.75f,2.2f,METAL,45,dk,0);
    sign(3.55f,5.35f,2.30f,2.75f,-3.19f,-3.14f,8,amber,2.4f);put(3.45f,5.42f,2.2f,2.82f,-3.2f,-3.19f,DARK,46,G_(.1f),0);
    // almohadones: asiento y respaldo
    for(int i=0;i<3;i++){F a=.66f+.97f*i;V c=i==1?v(.40f,.17f,.055f):v(.115f,.12f,.135f);put(3.12f,4.34f,.52f,.67f,a,a+.94f,CONCRETE,50+i,c,0)->cell=4;put(4.36f,4.60f,.52f,.98f,a,a+.94f,CONCRETE,53+i,c,0)->cell=4;}
    // De qué está hecho cada uno (materia.py): cell es la capa, y en las chapas em dice si es metal a la vista o pintado
    for(int i=from;i<nb;i++){Box *b=box+i;int s=b->seed;if(b->kind==FLOOR)b->cell=3;if(b->kind!=METAL)continue;b->cell=1;
        if(s==21||s==23||s==12)b->cell=2;else if((s>=7&&s<=8)||(s>=14&&s<=16)||s==43||s==45||s==38)b->em=1;}
}
static void build(void){
    put(-2600,2600,Y0-1,Y0,-500,3400,STREET,0,G_(1),.30f);
    terrace();
    const F PX=84,PZ=98;
    for(int j=-3;j<31;j++)for(int i=-16;i<16;i++){
        F x0=i<0?-24+(i+1)*PX-(PX-17):24+i*PX,x1=x0+PX-17,z0=22+j*PZ,z1=z0+PZ-17;if(j<0&&(i==-1||i==0))continue;if(z0+PZ<-250)continue;
        F cx=(x0+x1)/2,cz=(z0+z1)/2,d=hypotf(cx,cz),r=hash(i*7+3,j*13+5),near=ss(700,60,d),h=mix(95+330*powf(r,1.5f)*(.65f+.6f*noise(i*.31f+9,j*.27f)),250+190*r,near);
        // a la derecha, cerca, edificios más bajos: ahí se abre la vista
        if(j<=1&&i>=0&&i<3)h=j==0?118+34*r+i*40:150+60*r;if(j==0&&i==-1)h=372;if(j==1&&i==-1)h=300;if(j==2&&i==0)h=330;
        if(j>15&&j<21&&i>=-3&&i<3)continue;   // (ahí va la gran torre)
        if(rnd()<.45f&&d>90){F m=mix(x0,x1,in(.42f,.58f));tower(x0,m-2,z0,z1,h*in(.75f,1.1f),rnd()*255);tower(m+2,x1,z0,z1,h*in(.6f,1.15f),rnd()*255);}
        else tower(x0,x1,z0,z1,h,rnd()*255);
    }
    // puentes que cruzan la avenida, y la autopista de abajo
    const F BR[][3]={{250,-62,9},{446,22,12},{642,-20,10},{838,58,14},{1230,10,14}};
    for(int k=0;k<5;k++){F z=BR[k][0],y=BR[k][1],h=BR[k][2];put(-34,34,y,y+h,z,z+13,GLASS,k*40,v(.5f,.6f,.9f),0);put(-34,34,y-1.6f,y,z-1,z+14,DARK,k,G_(.4f),0);put(-34,34,y+h,y+h+1,z-1,z+14,DARK,k,G_(.4f),0);
        put(-33,33,y-1.f,y-.6f,z-1.2f,z-1,STRIP,k,PAL[k%4],1.8f);if(k!=1){Box *b=put(-15,15,y+h+1.4f,y+h+10,z+1,z+1.8f,LED,k*50,PAL[(k+1)%4],1.2f);b->cell=k%6;}}
    for(int s=-1;s<=1;s+=2){put(s*7,s*19,-128,-126,20,3300,DARK,9,G_(.5f),0);put(s*7,s*7.4f,-126,-124.8f,20,3300,DARK,9,G_(.5f),0);put(s*18.6f,s*19,-126,-124.8f,20,3300,DARK,9,G_(.5f),0);put(s*12.6f,s*13.4f,-125.98f,-125.9f,20,3300,STRIP,9,v(1,.62f,.30f),.55f);
        for(F z=60;z<2600;z+=49)put(s*11,s*15,Y0,-128,z,z+4,DARK,9,G_(.45f),0);}
    // la gran torre del fondo: una pirámide de terrazas con un anillo de luz
    F zc=1790;for(int k=0;k<17;k++){F t=k/17.f,w=mix(205,24,powf(t,.72f)),y=Y0+t*980,y1=Y0+(t+1/17.f)*980;put(-w,w,y,y1-3,zc-w,zc+w,k%4==3?DARK:GLASS,k*11,v(.6f,.5f,.8f),0);put(-w-2,w+2,y1-3,y1,zc-w-2,zc+w+2,DARK,k,G_(.4f),0);
        put(-w-2.6f,w+2.6f,y1-2.4f,y1-1.2f,zc-w-2.6f,zc-w-2,STRIP,k,k%3?PAL[2]:PAL[0],1.6f);}
    put(-3,3,Y0+980,Y0+1160,zc-3,zc+3,DARK,1,G_(.4f),0);put(-5,5,Y0+1160,Y0+1170,zc-5,zc+5,BEACON,1,v(1,.06f,.03f),5);
    for(int s=-1;s<=1;s+=2){put(s*150,s*166,Y0,Y0+640,zc-190,zc-174,DARK,3,G_(.4f),0);put(s*157,s*159,Y0+60,Y0+630,zc-191,zc-190,STRIP,3,PAL[1],1.8f);}
}
// ---- Rayos contra cajas, por una grilla de 32 m
#define CS 32.f
#define GN 170
#define GX -2720.f
#define GZ -1000.f
static int *cs,*ci;
static void grid(void){cs=calloc(GN*GN+1,4);for(int pass=0;pass<2;pass++){if(pass){int a=0;for(int i=0;i<=GN*GN;i++){int c=cs[i];cs[i]=a;a+=c;}ci=malloc(a*4);}
    int *w=pass?malloc(GN*GN*4):0;if(pass)memcpy(w,cs,GN*GN*4);
    for(int b=0;b<nb;b++){if(box[b].kind==STREET||box[b].kind==RAIL||box[b].kind==LEAF)continue;int x0=cl((box[b].lo.x-GX)/CS,0,GN-1),x1=cl((box[b].hi.x-GX)/CS,0,GN-1),z0=cl((box[b].lo.z-GZ)/CS,0,GN-1),z1=cl((box[b].hi.z-GZ)/CS,0,GN-1);
        for(int z=z0;z<=z1;z++)for(int x=x0;x<=x1;x++){if(pass)ci[w[z*GN+x]++]=b;else cs[z*GN+x]++;}}free(w);}}
static int cast_(V o,V d,F tmax,F *t,int *axis){   // -1 cielo, -2 calle, o la caja
    F best=tmax;int hit=-1;V iv=v(1/(fabsf(d.x)<1e-7f?1e-7f:d.x),1/(fabsf(d.y)<1e-7f?1e-7f:d.y),1/(fabsf(d.z)<1e-7f?1e-7f:d.z));
    if(d.y<-1e-6f){F s=(Y0-o.y)*iv.y;if(s<best){best=s;hit=-2;*axis=1;}}
    F px=(o.x-GX)/CS,pz=(o.z-GZ)/CS;int x=floorf(px),z=floorf(pz),sx=d.x>0?1:-1,sz=d.z>0?1:-1;F tx=((x+(d.x>0))-px)*CS*iv.x,tz=((z+(d.z>0))-pz)*CS*iv.z,dx=fabsf(CS*iv.x),dz=fabsf(CS*iv.z),in_=0;
    while(x>=0&&z>=0&&x<GN&&z<GN&&in_<best){
        if(d.y>0&&o.y+d.y*in_>980)break;
        for(int k=cs[z*GN+x];k<cs[z*GN+x+1];k++){const Box *b=box+ci[k];F a=(b->lo.x-o.x)*iv.x,c=(b->hi.x-o.x)*iv.x,n=fminf(a,c),f=fmaxf(a,c);a=(b->lo.y-o.y)*iv.y;c=(b->hi.y-o.y)*iv.y;F ny=fminf(a,c);f=fminf(f,fmaxf(a,c));a=(b->lo.z-o.z)*iv.z;c=(b->hi.z-o.z)*iv.z;F nz=fminf(a,c);f=fminf(f,fmaxf(a,c));
            F m=fmaxf(n,fmaxf(ny,nz));if(m<f&&m>1e-3f&&m<best){best=m;hit=ci[k];*axis=m==n?0:m==ny?1:2;}}
        if(tx<tz){in_=tx;tx+=dx;x+=sx;}else{in_=tz;tz+=dz;z+=sz;}}
    *t=best;return hit;}
#include "horno.h"
