// Cueva: esculpe la gruta, la convierte en malla y hornea cómo rebota la luz adentro, para que el visor la ilumine a cualquier hora.
// Metros; +z hacia la boca, +x a la derecha, el piso donde estás en 0. Uso: cueva CARPETA [borrador]
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265358979
#define THREADS 2
typedef float F;
typedef struct{F x,y,z;} V;
static inline V v(F x,F y,F z){V r={x,y,z};return r;}
static inline V add(V a,V b){return v(a.x+b.x,a.y+b.y,a.z+b.z);}
static inline V sub(V a,V b){return v(a.x-b.x,a.y-b.y,a.z-b.z);}
static inline V mul(V a,F k){return v(a.x*k,a.y*k,a.z*k);}
static inline F dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static inline F len(V a){return sqrtf(dot(a,a));}
static inline V norm(V a){return mul(a,1/(len(a)+1e-12f));}
static inline V cross(V a,V b){return v(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
static inline F cl(F x,F a,F b){return x<a?a:x>b?b:x;}
static inline F ss(F a,F b,F x){x=cl((x-a)/(b-a),0,1);return x*x*(3-2*x);}
static inline F mix(F a,F b,F t){return a+(b-a)*t;}
static inline F smin(F a,F b,F k){F h=cl(.5f+.5f*(b-a)/k,0,1);return mix(b,a,h)-k*h*(1-h);}
static inline F smax(F a,F b,F k){return -smin(-a,-b,k);}
static inline F hash(int x,int y,int z){uint32_t h=(uint32_t)x*374761393u+(uint32_t)y*668265263u+(uint32_t)z*2147483647u*3u+(uint32_t)z*974711u;h=(h^(h>>13))*1274126177u;h^=h>>15;h*=2246822519u;return ((h^(h>>16))&0xffffff)/16777215.f;}
static F noise(F x,F y,F z){ // -1..1
    F fx=floorf(x),fy=floorf(y),fz=floorf(z);int i=fx,j=fy,k=fz;x-=fx;y-=fy;z-=fz;
    F a=x*x*x*(x*(x*6-15)+10),b=y*y*y*(y*(y*6-15)+10),c=z*z*z*(z*(z*6-15)+10);
#define H(p,q,r) hash(i+p,j+q,k+r)
    return 2*mix(mix(mix(H(0,0,0),H(1,0,0),a),mix(H(0,1,0),H(1,1,0),a),b),mix(mix(H(0,0,1),H(1,0,1),a),mix(H(0,1,1),H(1,1,1),a),b),c)-1;
}
static F fbm(F x,F y,F z,int n){F s=0,a=.5f;for(;n--;){s+=a*noise(x,y,z);F t=x*1.6f-z*1.2f+3.1f;z=x*1.2f+z*1.6f+7.7f;x=t;y=y*2+5.3f;a*=.5f;}return s;}

// ---- El recorrido del sol: se pone al frente, a la izquierda, sobre el lago. Al mediodía entra por el hueco del techo.
#define AZ -.30
static V sunDir(double s){double t=s*PI,e=62*PI/180,c=-cos(t),k=sin(t);
    return v(c*sin(AZ)+k*cos(e)*cos(AZ),k*sin(e),c*cos(AZ)-k*cos(e)*sin(AZ));}
static V HOLE_D;static const V HOLE_P={2.75f,-.2f,2.55f};   // (el rayo del mediodía cae en la pileta)

// ---- La forma. Positivo: aire; negativo: roca
typedef struct{F x,z,top,len,r;int up;F bend;} Cone;
static Cone cones[400];static int nc;
typedef struct{V c,s;F turn;int seed;} Block;
static const Block BLOCKS[]={
    {{-4.6f,.25f,4.7f},{1.3f,.75f,.95f},.4f,1},{{-3.1f,.0f,5.9f},{.9f,.55f,.7f},1.1f,2},{{5.0f,.25f,4.9f},{1.2f,.9f,1.0f},.8f,3},{{3.9f,-.1f,6.2f},{.85f,.5f,.6f},.2f,4},
    {{-1.95f,.10f,2.55f},{.50f,.30f,.38f},.5f,5},{{-5.6f,.3f,1.6f},{.8f,.7f,.9f},.3f,6},{{6.2f,.4f,1.2f},{1.f,1.1f,1.2f},.9f,7},{{-2.9f,.05f,-4.2f},{.9f,.6f,.7f},.7f,8},{{3.4f,.1f,-4.4f},{1.2f,.7f,.9f},1.9f,9},{{.9f,-.25f,6.7f},{1.1f,.35f,.6f},.1f,10}};
#define NB (int)(sizeof BLOCKS/sizeof *BLOCKS)
static F LEVEL=-.115f;   // el agua de la pileta
static F pool(F x,F z){ // metros hasta el borde: negativo adentro
    F X=x-2.55f,Z=z-2.55f,c=cosf(.5f),s=sinf(.5f),a=X*c+Z*s,b=-X*s+Z*c;
    F w=.24f*noise(x*1.1f,3,z*1.1f)+.10f*fabsf(noise(x*3.1f,5,z*3.1f));
    F d=(sqrtf(a*a/(1.75f*1.75f)+b*b/(1.15f*1.15f))-1)*1.25f+w;
    X=x-3.3f;Z=z-4.65f;F e=(sqrtf(X*X/(1.15f*1.15f)+Z*Z/(.75f*.75f))-1)*.85f+w;
    return smin(d,e,.35f);
}
static F floorAt(F x,F z){
    F r=sqrtf(x*x+z*z),out=ss(1.6f,5.5f,r);
    F h=.02f*noise(x*1.3f,0,z*1.3f)*ss(.4f,1.8f,r)+out*(.34f*fbm(x*.42f,1,z*.42f,4)+.05f*noise(x*2.2f,2,z*2.2f));
    h+=.9f*ss(4.5f,8.5f,fabsf(x))+.5f*ss(-4.5f,-8.f,z)*ss(1.2f,3.f,fabsf(x+.5f))*ss(-11.f,-8.f,z)-.42f*ss(3.6f,7.f,z)*(1-.6f*ss(3.f,6.f,fabsf(x)));
    F d=pool(x,z);
    // la pileta: un borde de calcita que rebalsa, y el fondo que baja
    if(d<1.2f){F rim=LEVEL+.05f+.035f*noise(x*2,9,z*2);h=mix(h,smin(h,rim,.05f),ss(1.2f,.25f,d));h=mix(rim,h,ss(.02f,.34f,d));if(d<0)h=rim-.62f*(1-expf(d*2.4f))-.10f*ss(0,-.06f,d);}
    return h;
}
static F base(V p){
    F wx=.55f*noise(p.x*.31f,p.y*.31f,p.z*.31f)+.17f*noise(p.x*.9f+7,p.y*.9f,p.z*.9f),wy=.40f*noise(p.x*.33f+20,p.y*.33f,p.z*.33f)+.13f*noise(p.x*1.1f,p.y*1.1f+9,p.z*1.1f),wz=.55f*noise(p.x*.31f,p.y*.31f+40,p.z*.31f)+.17f*noise(p.x*.9f,p.y*.9f,p.z*.9f+30);
    F x=p.x+wx,y=p.y+wy,z=p.z+wz,q,a;
    q=sqrtf(x*x/(7.6f*7.6f)+(y-1.9f)*(y-1.9f)/(4.3f*4.3f)+(z+1.6f)*(z+1.6f)/(6.8f*6.8f));a=(1-q)*4.3f;
    F X=x+6.2f,Z=z+5.2f;q=sqrtf(X*X/(3.8f*3.8f)+(y-1.6f)*(y-1.6f)/(2.9f*2.9f)+Z*Z/(4.2f*4.2f));a=smax(a,(1-q)*2.9f,.7f);
    // el pasillo del fondo: se angosta, dobla a la derecha y no se ve adónde va
    {static const V P[4]={{-.6f,1.15f,-6.2f},{-.3f,1.1f,-9.f},{2.3f,1.f,-11.4f},{6.6f,.9f,-12.2f}};static const F R[4]={1.75f,1.35f,1.3f,1.1f};F best=-9;
     for(int i=0;i<3;i++){V s=sub(P[i+1],P[i]),o=sub(v(x*.5f+p.x*.5f,y*.5f+p.y*.5f,z*.5f+p.z*.5f),P[i]);F t=cl(dot(o,s)/dot(s,s),0,1);V c=sub(o,mul(s,t));c.y*=.82f;best=fmaxf(best,mix(R[i],R[i+1],t)-len(c));}
     a=smax(a,best*1.15f,.55f);}
    // la boca: un arco ancho y torcido
    {F lean=.16f*(y-2),w=5.9f+.25f*ss(4,8,z),h=3.55f+.45f*ss(4,9,z),u=(x-.35f+lean)/w,t=(y-1.55f-.35f*sinf(x*.5f+.6f))/h;
     F e=powf(powf(fabsf(u),2.4f)+powf(fabsf(t),2.4f),1/2.4f),m=(1-e)*3.3f;m=smin(m,(z-.5f)*.8f,.8f);a=smax(a,m,.8f);}
    a=smax(a,z-8.4f-.5f*noise(p.x*.4f,p.y*.4f,60),.5f);
    // el hueco del techo, en la dirección del sol del mediodía
    {V d=sub(p,HOLE_P);F t=dot(d,HOLE_D);V c=sub(d,mul(HOLE_D,t));F r=1.12f+.22f*noise(p.x*1.1f,p.y*1.1f,p.z*1.1f)+.10f*(p.y-5);if(t>3)a=smax(a,(r-len(c)),.35f);}
    // coladas: la calcita baja por las paredes en pliegues verticales; y estratos cerca de la boca
    F in=ss(7.f,2.f,p.z),wall=1;
    F fl=noise(p.x*2.1f,p.y*.16f,p.z*2.1f),f2=noise(p.x*5.3f,p.y*.3f,p.z*5.3f);
    a+=wall*in*(.15f*(1-fabsf(fl)*2)+.035f*f2);
    F bed=p.y+.35f*noise(p.x*.3f,8,p.z*.3f)+.1f*p.x;
    a+=(1-.7f*in)*(.10f*noise(3,bed*2.3f,5)+.05f*noise(9,bed*6.1f,1))+.07f*fbm(p.x*1.7f,p.y*1.7f,p.z*1.7f,3);
    return a*.72f;
}
static F ground(V p){
    F lip=7.2f+.7f*noise(p.x*.45f,p.y*.2f,3)+.25f*noise(p.x*1.7f,p.y*.9f,8)-.05f*p.x*p.x*.35f;
    F y=(p.y-floorAt(p.x,p.z))*.86f;
    return smax(y,(p.z-lip)*.8f-.25f*ss(0,-3,p.y),.18f);
}
static F cone(const Cone *c,V p){
    F t=c->up?(p.y-c->top):(c->top-p.y);t/=c->len;   // 0 en la base, 1 en la punta
    F k=cl(t,-.3f,1),x=p.x-c->x-c->bend*k*k,z=p.z-c->z-c->bend*.6f*k,d=sqrtf(x*x+z*z);
    F r=c->up?c->r*(sqrtf(fmaxf(0,1-k*.985f))*.62f+.38f*(1-k*.7f)):c->r*(powf(fmaxf(0,1-k),1.25f)*.86f+.14f*(1-k)+.05f);
    r*=1+.13f*noise(p.x*3,p.y*(c->up?5.5f:3.2f),p.z*3)+.05f*sinf(p.y*(c->up?26:17)+c->x*9);
    F side=(d-r)*.8f,tip=(t-1)*c->len;return t>1?sqrtf(fmaxf(side,0)*fmaxf(side,0)+tip*tip)-.004f:side;
}
static F block(const Block *b,V p){
    V q=sub(p,b->c);F c=cosf(b->turn),s=sinf(b->turn);q=v(q.x*c+q.z*s,q.y+.12f*q.x,-q.x*s+q.z*c);
    F n=.30f*noise(p.x*1.05f+b->seed,p.y*1.2f,p.z*1.05f)+.13f*noise(p.x*2.6f,p.y*2.9f+b->seed,p.z*2.6f)+.05f*noise(p.x*6.f,p.y*7.f+b->seed,p.z*6.f);
    F k=.55f*fminf(b->s.y,b->s.z);V d=v(fabsf(q.x)-b->s.x+k,fabsf(q.y)-b->s.y+k,fabsf(q.z)-b->s.z+k);
    F cut=dot(q,norm(v(.6f,.7f,.4f)))-.66f*(b->s.x*.6f+b->s.y*.5f);cut=smax(cut,dot(q,norm(v(-.8f,.45f,-.3f)))-.70f*(b->s.x*.7f+b->s.y*.35f),.1f);cut=smax(cut,dot(q,norm(v(.1f,.75f,-.6f)))-.72f*(b->s.y*.7f+b->s.z*.5f),.1f);
    F o=len(v(fmaxf(d.x,0),fmaxf(d.y,0),fmaxf(d.z,0)))+fminf(fmaxf(d.x,fmaxf(d.y,d.z)),0)-k;
    return smax(o,cut,.12f)+n*fminf(1,b->s.y*1.4f);
}
static F field(V p,F *calcite){
    F a=base(p),g=ground(p),c=1e9f,k=9;
    for(int i=0;i<nc;i++){const Cone *q=cones+i;F dx=p.x-q->x,dz=p.z-q->z,R=q->r*2.4f+fabsf(q->bend)+.7f;if(dx*dx+dz*dz<R*R)c=smin(c,cone(q,p),.10f);}
    for(int i=0;i<NB;i++){V d=sub(p,BLOCKS[i].c);if(dot(d,d)<9)k=fminf(k,block(BLOCKS+i,p));}
    F f=smin(a,g,.22f);f=smin(f,k,.10f);
    if(calcite)*calcite=ss(.10f,-.02f,c)*(c<f+.12f);
    return c<1e8f?smin(f,c,.17f):f;
}
static F rnd(void){static uint32_t s=20261226;s=s*1664525u+1013904223u;return (s>>8)/16777216.f;}
static F ceilingAt(F x,F z){F y=1.6f;for(int i=0;i<200;i++){F d=base(v(x,y,z));if(d<.004f)break;y+=fmaxf(.01f,d*.7f);if(y>9)return 99;}return y;}
static void grow(void){
    // estalactitas: sueltas por toda la gruta, y una fila que enmarca la boca
    for(int i=0;i<900 && nc<340;i++){
        int lip=i>520;F x=lip?-6.4f+12.8f*rnd():-8+16*rnd(),z=lip?3.4f+3.2f*rnd():-7.5f+11.5f*rnd(),r=hypotf(x,z);
        F big=rnd();big*=big;if(noise(x*.55f,17,z*.55f)<(lip?-.25f:-.05f))continue;
        F y=ceilingAt(x,z);if(y>8.2f||y<1.9f||(z<-5.f&&fabsf(x+.5f)<1.9f))continue;
        {V d=sub(v(x,y-.4f,z),HOLE_P);F t=dot(d,HOLE_D);if(len(sub(d,mul(HOLE_D,t)))<1.75f)continue;}   // (nada tapa el rayo del mediodía)
        F L=.22f+(lip?1.9f:2.3f)*big*(.6f+.4f*rnd()),floor=fmaxf(floorAt(x,z),-.2f)+(r<3.2f?2.75f:1.2f);
        // (el centro de la vista queda libre)
        if(z>3 && fabsf(x)<2.6f)L*=.40f;
        if(y-L<floor)L=y-floor;if(L<.12f)continue;
        Cone c={x,z,y+.10f,L+.10f,.045f+L*(.095f+.06f*rnd()),0,(rnd()-.5f)*.06f};cones[nc++]=c;
        if(L>.8f && r>3.3f && hypotf(x-2.6f,z-2.6f)>2.f && rnd()<.75f && z<5){F h=.25f+L*(.35f+.4f*rnd());Cone s={x+(rnd()-.5f)*.1f,z,floorAt(x,z)-.08f,h,.11f+h*.17f,1,0};cones[nc++]=s;}
    }
    // columnas
    const F C[][3]={{-4.9f,.1f,.40f},{-5.6f,-2.0f,.27f},{5.5f,-2.6f,.46f},{-3.4f,-5.1f,.33f},{2.1f,-6.0f,.38f},{6.1f,2.9f,.30f}};
    for(int i=0;i<6;i++){F x=C[i][0],z=C[i][1],r=C[i][2],y=ceilingAt(x,z),f=floorAt(x,z);if(y>9)continue;F h=y-f;
        Cone a={x,z,y+.2f,h*.78f,r,0,0},b={x,z,f-.2f,h*.62f,r*1.15f,1,0};cones[nc++]=a;cones[nc++]=b;
        for(int k=0;k<5;k++){F t=k*1.257f+i,X=x+cosf(t)*r*1.25f,Z=z+sinf(t)*r*1.25f;Cone e={X,Z,ceilingAt(X,Z)+.1f,h*(.18f+.3f*rnd()),r*.34f,0,0};cones[nc++]=e;}}
}

// ---- La grilla: el mismo campo, muestreado, para la malla y para seguir los rayos
static F H=.09f;static const V LO={-11.5f,-3.f,-15.f},HI={11.5f,9.4f,10.6f};static int NX,NY,NZ;static F *G;
static inline V at(int i,int j,int k){return v(LO.x+i*H,LO.y+j*H,LO.z+k*H);}
#define IX(i,j,k) ((size_t)(k)*NY*NX+(size_t)(j)*NX+(i))
static inline F look(V p){
    F x=(p.x-LO.x)/H,y=(p.y-LO.y)/H,z=(p.z-LO.z)/H;if(x<0||y<0||z<0||x>=NX-1||y>=NY-1||z>=NZ-1)return p.z>LO.z+(NZ-2)*H||p.y>LO.y+(NY-2)*H?9:-1;
    int i=x,j=y,k=z;x-=i;y-=j;z-=k;const F *a=G+IX(i,j,k),*b=a+(size_t)NX*NY;
    return mix(mix(mix(a[0],a[1],x),mix(a[NX],a[NX+1],x),y),mix(mix(b[0],b[1],x),mix(b[NX],b[NX+1],x),y),z);
}
static V slope(V p,F e){return norm(v(look(v(p.x+e,p.y,p.z))-look(v(p.x-e,p.y,p.z)),look(v(p.x,p.y+e,p.z))-look(v(p.x,p.y-e,p.z)),look(v(p.x,p.y,p.z+e))-look(v(p.x,p.y,p.z-e))));}
static V fine(V p,F e){return norm(v(field(v(p.x+e,p.y,p.z),0)-field(v(p.x-e,p.y,p.z),0),field(v(p.x,p.y+e,p.z),0)-field(v(p.x,p.y-e,p.z),0),field(v(p.x,p.y,p.z+e),0)-field(v(p.x,p.y,p.z-e),0)));}
// 0: sale al aire libre; 1: pega en *h
static int trace(V o,V d,V *h){
    F t=.02f;for(int i=0;i<160;i++){V p=add(o,mul(d,t));if(p.z>HI.z-.2f||p.y>HI.y-.2f)return 0;F q=look(p);if(q<.004f){if(h)*h=p;return 1;}t+=fmaxf(q*.95f,.012f);}
    if(h)*h=add(o,mul(d,t));return 1;
}
static int next,total;static void(*job)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void *worker(void *u){(void)u;for(;;){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);if(j>=total)return 0;job(j);}}
static void run(void(*f)(int),int n){job=f;total=n;next=0;pthread_t t[THREADS];for(int i=0;i<THREADS;i++)pthread_create(t+i,0,worker,0);for(int i=0;i<THREADS;i++)pthread_join(t[i],0);}
static void slab(int k){for(int j=0;j<NY;j++)for(int i=0;i<NX;i++)G[IX(i,j,k)]=field(at(i,j,k),0);}

// ---- La malla (surface nets): un vértice por celda que cruza la superficie
typedef struct{V p,n;F a0,a1,b0,b1,sky,lamp,far,gi[4],tone,calc,moss,wet,sway;int kind;} Vx;
static Vx *vx;static int nv,cap;static uint32_t *ix;static int ni,icap;
static int push(Vx q){if(nv==cap){cap=cap?cap*2:1<<17;vx=realloc(vx,cap*sizeof(Vx));}vx[nv]=q;return nv++;}
static void tri(int a,int b,int c){if(ni+3>icap){icap=icap?icap*2:1<<19;ix=realloc(ix,icap*4);}ix[ni++]=a;ix[ni++]=b;ix[ni++]=c;}
static void nets(void){
    int *id=malloc((size_t)NX*NY*NZ*4);memset(id,255,(size_t)NX*NY*NZ*4);
    for(int k=0;k<NZ-1;k++)for(int j=0;j<NY-1;j++)for(int i=0;i<NX-1;i++){
        F c[8];int m=0;for(int e=0;e<8;e++){c[e]=G[IX(i+(e&1),j+(e>>1&1),k+(e>>2))];m|=(c[e]<0)<<e;}
        if(m==0||m==255)continue;
        V s=v(0,0,0);int n=0;
        for(int a=0;a<8;a++)for(int b=1;b<8;b<<=1)if(!(a&b)){int w=a|b;if((c[a]<0)!=(c[w]<0)){F t=c[a]/(c[a]-c[w]);V p=v(a&1,a>>1&1,a>>2),q=v(w&1,w>>1&1,w>>2);s=add(s,add(p,mul(sub(q,p),t)));n++;}}
        s=mul(s,1.f/n);Vx q;memset(&q,0,sizeof q);q.p=v(LO.x+(i+s.x)*H,LO.y+(j+s.y)*H,LO.z+(k+s.z)*H);id[IX(i,j,k)]=push(q);
    }
    for(int k=1;k<NZ-1;k++)for(int j=1;j<NY-1;j++)for(int i=1;i<NX-1;i++){
        int in=G[IX(i,j,k)]<0;
        for(int a=0;a<3;a++){int o[3]={a==0,a==1,a==2};if((G[IX(i+o[0],j+o[1],k+o[2])]<0)==in)continue;
            int b=(a+1)%3,c=(a+2)%3,u[3]={0},w[3]={0};u[b]=1;w[c]=1;
            int q0=id[IX(i,j,k)],q1=id[IX(i-u[0],j-u[1],k-u[2])],q2=id[IX(i-u[0]-w[0],j-u[1]-w[1],k-u[2]-w[2])],q3=id[IX(i-w[0],j-w[1],k-w[2])];
            if(q0<0||q1<0||q2<0||q3<0)continue;
            if(in){tri(q0,q1,q2);tri(q0,q2,q3);}else{tri(q0,q2,q1);tri(q0,q3,q2);}}
    }
    free(id);
}
// Lo que no se ve desde ningún lugar donde puedas poner la cabeza, afuera
static uint8_t *seen;static V heads[40];
static void lookRow(int j){for(int i=j*256;i<nv&&i<(j+1)*256;i++){V o=add(vx[i].p,mul(vx[i].n,.05f));
    for(int k=0;k<40&&!seen[i];k++){V d=sub(heads[k],o);F l=len(d);d=mul(d,1/l);if(dot(d,vx[i].n)<-.15f)continue;F t=.03f;int hit=0;while(t<l){F q=look(add(o,mul(d,t)));if(q<.002f){hit=1;break;}t+=fmaxf(q,.02f);}if(!hit)seen[i]=1;}}}
static void compact(void){
    seen=calloc(nv,1);for(int k=0;k<40;k++){F a=k*2.4f,r=1.9f*sqrtf(k/40.f);heads[k]=v(r*sinf(a),.7f+1.2f*((k*7)%10)/9.f,r*cosf(a));}
    run(lookRow,(nv+255)/256);
    // (y tres vueltas de vecinos: que no quede ningún agujerito)
    for(int g=0;g<3;g++){uint8_t *w=malloc(nv);memcpy(w,seen,nv);for(int t=0;t<ni;t+=3)if(seen[ix[t]]|seen[ix[t+1]]|seen[ix[t+2]])w[ix[t]]=w[ix[t+1]]=w[ix[t+2]]=1;free(seen);seen=w;}
    int n=0;for(int t=0;t<ni;t+=3)if(seen[ix[t]]|seen[ix[t+1]]|seen[ix[t+2]]){for(int k=0;k<3;k++)ix[n+k]=ix[t+k];n+=3;}ni=n;
    int *to=malloc(nv*4);memset(to,255,nv*4);n=0;Vx *o=malloc(nv*sizeof(Vx));for(int t=0;t<ni;t++){int i=ix[t];if(to[i]<0){to[i]=n;o[n++]=vx[i];}ix[t]=to[i];}
    free(vx);vx=o;cap=nv;nv=n;free(to);free(seen);
}
static void shape(int j){for(int i=j*256;i<nv&&i<(j+1)*256;i++){Vx *q=vx+i;
    for(int k=0;k<3;k++){V n=slope(q->p,.03f);F d=field(q->p,0);q->p=sub(q->p,mul(n,cl(d,-.03f,.03f)));}
    q->n=fine(q->p,.012f);F cal;field(q->p,&cal);q->calc=cal;}}

// ---- La luz. Con el sol en varias horas, el cielo que entra y el farol; con tres rebotes
#define NT 192
#define SPLIT .66f   // (antes: el hueco del techo; después: la boca)
static V SUN[NT],ANCHOR[4];static const F WHEN[4]={.12f,.46f,.74f,.90f};
static V LAMP;static int PATHS=128;
static void spans(V o,V n,F *a0,F *a1,F *b0,F *b1){
    uint8_t s[NT];for(int k=0;k<NT;k++)s[k]=(n.x==0&&n.y==0&&n.z==0||dot(n,SUN[k])>0)&&!trace(o,SUN[k],0);
    for(int k=1;k+2<NT;k++)if(s[k-1]&&!s[k]&&(s[k+1]||s[k+2]))s[k]=1;   // (una hoja o una punta que pasa por delante no corta el rato)
    F *q[2][2]={{a0,a1},{b0,b1}};int cut=SPLIT*NT;
    for(int e=0;e<2;e++){int lo=e?cut:0,hi=e?NT:cut,best=0,at=0;for(int k=lo;k<hi;){if(!s[k]){k++;continue;}int c=k;while(k<hi&&s[k])k++;if(k-c>best){best=k-c;at=c;}}
        if(best<3)best=0;
        F mid=e?.83f:.46f;*q[e][0]=best?(F)at/NT:mid+.06f;*q[e][1]=best?(F)(at+best)/NT:mid-.06f;if(best&&at==cut&&e)*q[e][0]=SPLIT-.03f;if(best&&at+best==NT)*q[e][1]=1.04f;}
}
static inline uint32_t xs(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}
static inline F uf(uint32_t *s){return (xs(s)>>8)/16777216.f;}
static F lampOne(V p,V n,V from){V l=sub(from,p);F q=dot(l,l),c=n.x==0&&n.y==0&&n.z==0?.5f:dot(n,l)/sqrtf(q);if(c<=0)return 0;F d=sqrtf(q);V u=mul(l,1/d),o=add(p,mul(n,.025f));F t=.02f;while(t<d-.16f){F k=look(add(o,mul(u,t)));if(k<.003f)return 0;t+=fmaxf(k,.012f);}return c/(q+.09f);}
static F lampAt(V p,V n){   // (la llama no es un punto: la sombra sale con el borde suave)
    F s=0;for(int k=0;k<9;k++){F a=k*2.4f,y=k/8.f*2-1,r=sqrtf(1-y*y)*.085f;s+=lampOne(p,n,add(LAMP,v(r*cosf(a),y*.07f+.03f,r*sinf(a))));}return s/9;}
static void gather(V p,V n,uint32_t *seed,F *sky,F *lamp,F *gi){
    F S=0,L=0,g[4]={0};
    for(int k=0;k<PATHS;k++){V o=p,m=n;F w=1;
        for(int b=0;b<4;b++){
            F u=uf(seed),t=6.2831853f*uf(seed),r=sqrtf(u);V X=norm(cross(fabsf(m.y)<.9f?v(0,1,0):v(1,0,0),m)),Y=cross(m,X);
            V d=norm(add(add(mul(X,r*cosf(t)),mul(Y,r*sinf(t))),mul(m,sqrtf(1-u)))),h;
            if(!trace(add(o,mul(m,.03f)),d,&h)){S+=w*(d.y>0?.75f+.25f*d.y:.42f);for(int e=0;e<4;e++)g[e]+=w*(d.y<.12f?.10f:.0f);break;}
            V q=slope(h,.03f);o=add(h,mul(q,.01f));m=q;w*=.50f;
            L+=w*fminf(1.2f,lampOne(o,m,LAMP));
            for(int e=0;e<4;e++){F c=dot(m,ANCHOR[e]);if(c>0&&!trace(add(o,mul(m,.03f)),ANCHOR[e],0))g[e]+=w*c;}
        }}
    *sky=S/PATHS;*lamp=L/PATHS;for(int e=0;e<4;e++)gi[e]=g[e]/PATHS;
}
static void lightRow(int j){uint32_t seed=j*7919+17;for(int i=j*64;i<nv&&i<(j+1)*64;i++){Vx *q=vx+i;V o=add(q->p,mul(q->n,.035f));
    spans(o,q->n,&q->a0,&q->a1,&q->b0,&q->b1);gather(q->p,q->n,&seed,&q->sky,&q->far,q->gi);q->lamp=lampAt(q->p,q->n);
    F n1=fbm(q->p.x*.9f,q->p.y*.9f,q->p.z*.9f,4);
    q->tone=cl(.5f+.55f*n1+.25f*noise(q->p.x*3,q->p.y*.5f,q->p.z*3),0,1);
    // musgo donde llega la luz del día y hay humedad
    F near=ss(1.5f,6.5f,q->p.z)+.8f*ss(2.2f,.6f,hypotf(q->p.x-HOLE_P.x,q->p.z-HOLE_P.z)-.4f)*ss(1.f,.0f,q->p.y);
    {V d=sub(q->p,HOLE_P);F t=dot(d,HOLE_D);if(q->p.y>4)near+=.9f*ss(2.6f,1.2f,len(sub(d,mul(HOLE_D,t))));}
    q->moss=cl(near*ss(-.35f,.55f,q->n.y+.5f*noise(q->p.x*1.4f,q->p.y*1.4f,q->p.z*1.4f))*ss(.02f,.32f,q->sky)*ss(-.35f,.25f,noise(q->p.x*.8f+3,q->p.y*.8f,q->p.z*.8f)+.35f*noise(q->p.x*4,q->p.y*4,q->p.z*4)),0,1)*(1-ss(1.8f,.9f,hypotf(q->p.x,q->p.z)));
    F d=pool(q->p.x,q->p.z);q->wet=cl(ss(1.1f,.0f,d)*ss(.6f,.1f,q->p.y)+q->calc*.7f+.55f*ss(.1f,.5f,noise(q->p.x*.7f,q->p.y*.12f+4,q->p.z*.7f)),0,1);
    if(d<.35f&&q->p.y<.05f)q->calc=fmaxf(q->calc,ss(.35f,.05f,d)*.9f);
}}
static void smooth(int from,int times){   // (el ruido de los rayos, promediado con los vecinos)
    F *s=malloc(nv*28),*c=malloc(nv*4);
    while(times--){memset(s,0,nv*28);memset(c,0,nv*4);
        for(int t=0;t<ni;t++){int a=ix[t],b=ix[t%3==2?t-2:t+1];if(a<from||b<from)continue;for(int e=0;e<2;e++){Vx *q=vx+(e?a:b);F *o=s+(e?b:a)*7;o[0]+=q->sky;o[1]+=q->far;for(int g=0;g<4;g++)o[2+g]+=q->gi[g];c[e?b:a]++;}}
        for(int i=from;i<nv;i++)if(c[i]){Vx *q=vx+i;F *o=s+i*7,k=1/c[i];q->sky=mix(q->sky,o[0]*k,.6f);q->far=mix(q->far,o[1]*k,.8f);for(int g=0;g<4;g++)q->gi[g]=mix(q->gi[g],o[2+g]*k,.6f);}}
    free(s);free(c);
}
static int less(const void *a,const void *b){F x=*(const F*)a,y=*(const F*)b;return x<y?-1:x>y;}
static void outliers(void){   // un punto con un rato de sol distinto al de sus vecinos se veía como un agujero en la mancha de sol
    enum{K=12};int *n=malloc(nv*K*4),*c=malloc(nv*4);F *o=malloc(nv*16);
    memset(c,0,nv*4);for(int t=0;t<ni;t++){int a=ix[t],b=ix[t%3==2?t-2:t+1];if(c[a]<K)n[a*K+c[a]++]=b;}
    for(int r=0;r<3;r++){for(int i=0;i<nv;i++){memcpy(o+i*4,&vx[i].a0,16);for(int e=0;e<4;e++){F q[K+1];for(int k=0;k<c[i];k++)q[k]=(&vx[n[i*K+k]].a0)[e];q[c[i]]=(&vx[i].a0)[e];qsort(q,c[i]+1,4,less);if(c[i]>3)o[i*4+e]=q[(c[i]+1)/2];}}
        for(int i=0;i<nv;i++)memcpy(&vx[i].a0,o+i*4,16);}
    free(n);free(c);free(o);
}
static void even(void){   // (las horas de sol, parejas entre vecinos con sol: el borde de la sombra no va a los saltos)
    F *s=malloc(nv*20);
    for(int r=0;r<3;r++){for(int e=0;e<2;e++){memset(s,0,nv*12);
        for(int t=0;t<ni;t++){int a=ix[t],b=ix[t%3==2?t-2:t+1];F *x=e?&vx[a].b0:&vx[a].a0,*y=e?&vx[b].b0:&vx[b].a0;if(x[0]<x[1]&&y[0]<y[1]){s[a*3]+=y[0];s[a*3+1]+=y[1];s[a*3+2]++;s[b*3]+=x[0];s[b*3+1]+=x[1];s[b*3+2]++;}}
        for(int i=0;i<nv;i++)if(s[i*3+2]>3){F *x=e?&vx[i].b0:&vx[i].a0,k=1/s[i*3+2];x[0]=mix(x[0],s[i*3]*k,.5f);x[1]=mix(x[1],s[i*3+1]*k,.5f);}}}
    free(s);
}
static void darkSide(void){   // el que no recibe sol copia la hora de sus vecinos con sol, al revés: así el borde se achica sin prender lo que no debe
    F *s=calloc(nv,8);
    for(int e=0;e<2;e++){memset(s,0,nv*8);
        for(int t=0;t<ni;t++){int a=ix[t],b=ix[t%3==2?t-2:t+1];for(int k=0;k<2;k++){F *x=e?&vx[a].b0:&vx[a].a0,*y=e?&vx[b].b0:&vx[b].a0;if(x[0]>=x[1]&&y[0]<y[1]){s[a*2]+=(y[0]+y[1])/2;s[a*2+1]++;}int q=a;a=b;b=q;}}
        for(int i=0;i<nv;i++)if(s[i*2+1]){F *x=e?&vx[i].b0:&vx[i].a0,m=s[i*2]/s[i*2+1];x[0]=m+.06f;x[1]=m-.06f;}}
    free(s);
}
#include "cosas.h"

// ---- El aire: desde y hasta qué hora le da el sol a cada lugar de la gruta, para los rayos que se ven en la humedad
enum{AX=64,AY=36,AZN=64};static uint8_t *air;static const V ALO={-8.5f,-1.f,-8.f},AHI={8.5f,7.6f,9.5f};
static void airSlab(int k){for(int j=0;j<AY;j++)for(int i=0;i<AX;i++){V p=v(ALO.x+(i+.5f)/AX*(AHI.x-ALO.x),ALO.y+(j+.5f)/AY*(AHI.y-ALO.y),ALO.z+(k+.5f)/AZN*(AHI.z-ALO.z));
    F a0=.52f,a1=.40f,b0=.89f,b1=.77f;if(look(p)>.0f)spans(p,v(0,0,0),&a0,&a1,&b0,&b1);
    uint8_t *q=air+((size_t)(k*AY+j)*AX+i)*4;q[0]=cl(.05f+.9f*a0,0,1)*255+.5f;q[1]=cl(.05f+.9f*a1,0,1)*255+.5f;q[2]=cl(.05f+.9f*b0,0,1)*255+.5f;q[3]=cl(.05f+.9f*b1,0,1)*255+.5f;}}
// Lo que se refleja en la pileta: la gruta vista desde el agua. R: aire libre; G: cielo; B: farol; A: rebote del sol de la tarde
enum{PW=1024,PH=512};static uint8_t *mirror;
static void mirrorRow(int j){uint32_t seed=j+99;for(int i=0;i<PW;i++){F a=(i+.5f)/PW*2*PI-PI,y=(j+.5f)/PH,q=sqrtf(1-y*y);V d=v(q*sinf(a),y,q*cosf(a)),h;uint8_t *p=mirror+(j*PW+i)*4;
    if(!trace(v(2.6f,LEVEL+.03f,2.7f),d,&h)){p[0]=255;p[1]=p[2]=p[3]=0;continue;}
    V n=slope(h,.03f);F s,l,g[4];int keep=PATHS;(void)keep;gather(h,n,&seed,&s,&l,g);l+=lampAt(h,n);p[0]=0;p[1]=sqrtf(cl(s,0,1))*255;p[2]=l/(l+1)*255;p[3]=sqrtf(cl(g[2]*2,0,1))*255;}}
static void soften(void){   // (el borde de la boca reflejado, sin dientes)
    uint8_t *w=malloc(PW*PH);for(int r=0;r<2;r++){for(int j=0;j<PH;j++)for(int i=0;i<PW;i++){int s=0;for(int b=-3;b<=3;b++)for(int a=-3;a<=3;a++)s+=mirror[((j+b<0?0:j+b>=PH?PH-1:j+b)*PW+((i+a)&(PW-1)))*4];w[j*PW+i]=s/49;}for(int k=0;k<PW*PH;k++)mirror[k*4]=w[k];}
    free(w);}
static void save(const char *d,const char *n,const void *p,size_t s){char b[512];snprintf(b,512,"%s/%s",d,n);FILE *f=fopen(b,"wb");fwrite(p,1,s,f);fclose(f);}
static uint8_t U(F x){return cl(x,0,1)*255+.5f;}
int main(int c,char **a){
    int draft=c>2;if(draft){H=.10f;PATHS=32;}
    HOLE_D=sunDir(.47);for(int k=0;k<NT;k++)SUN[k]=sunDir((k+.5)/NT);for(int k=0;k<4;k++)ANCHOR[k]=sunDir(WHEN[k]);
    grow();NX=(HI.x-LO.x)/H+1;NY=(HI.y-LO.y)/H+1;NZ=(HI.z-LO.z)/H+1;G=malloc((size_t)NX*NY*NZ*4);
    run(slab,NZ);nets();for(int i=0;i<nv;i++)vx[i].n=slope(vx[i].p,.05f);fprintf(stderr,"malla %d\n",nv);
    compact();run(shape,(nv+255)/256);fprintf(stderr,"a la vista: %d puntos, %d triángulos, %d conos\n",nv,ni/3,nc);
    LAMP=lampPlace();
    run(lightRow,(nv+63)/64);smooth(0,draft?6:5);for(int i=0;i<nv;i++)vx[i].lamp+=vx[i].far;outliers();even();darkSide();fprintf(stderr,"luz lista\n");
    things();sortZones();int solid=ni;water();
    // malla: 32 bytes por punto
    uint8_t *o=malloc((size_t)nv*32);
    for(int i=0;i<nv;i++){Vx *q=vx+i;uint8_t *p=o+i*32;memcpy(p,&q->p,12);p[12]=U(q->n.x*.5f+.5f);p[13]=U(q->n.y*.5f+.5f);p[14]=U(q->n.z*.5f+.5f);p[15]=q->kind*40;
        p[16]=U(.05f+.9f*q->a0);p[17]=U(.05f+.9f*q->a1);p[18]=U(.05f+.9f*q->b0);p[19]=U(.05f+.9f*q->b1);
        for(int e=0;e<4;e++)p[20+e]=U(sqrtf(fmaxf(0,q->gi[e])*2));p[24]=U(sqrtf(fmaxf(0,q->sky)));p[25]=U(q->lamp/(q->lamp+1));p[26]=U(q->sway);p[27]=U(q->tone);
        p[28]=U(q->calc);p[29]=U(q->moss);p[30]=U(q->wet);p[31]=q->kind==0&&q->p.y<LEVEL+.02f&&pool(q->p.x,q->p.z)<.12f?255:0;}
    char b[512];snprintf(b,512,"%s/cueva.cruda",a[1]);FILE *f=fopen(b,"wb");uint32_t n[3]={nv,solid,ni-solid};fwrite(n,4,3,f);fwrite(o,32,nv,f);fwrite(ix,4,ni,f);fclose(f);
    air=malloc(AX*AY*AZN*4);run(airSlab,AZN);save(a[1],"cueva_aire",air,AX*AY*AZN*4);
    PATHS=PATHS/2;mirror=malloc(PW*PH*4);run(mirrorRow,PH);soften();save(a[1],"cueva_espejo",mirror,PW*PH*4);
    fprintf(stderr,"total: %d puntos, %d triángulos\n",nv,ni/3);
    return 0;}
