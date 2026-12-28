// Órbita: lo que se ve por la ventana. El planeta (bandas y remolinos: cada punto se deja llevar hacia atrás por los vientos), los
// anillos, la luna y la Vía Láctea. Uso: planeta CARPETA → planeta.cruda 4096×2048, vialactea.cruda y luna.cruda 2048×1024 (RGBA), orbita_anillos 4096×1
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef float F;typedef struct{F x,y,z;} V;
static inline V v(F x,F y,F z){V r={x,y,z};return r;}static inline V add(V a,V b){return v(a.x+b.x,a.y+b.y,a.z+b.z);}static inline V sub(V a,V b){return v(a.x-b.x,a.y-b.y,a.z-b.z);}static inline V mul(V a,F k){return v(a.x*k,a.y*k,a.z*k);}
static inline F dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}static inline V cross(V a,V b){return v(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}static inline V norm(V a){return mul(a,1/sqrtf(dot(a,a)+1e-20f));}
static inline F cl(F x,F a,F b){return x<a?a:x>b?b:x;}static inline F ss(F a,F b,F x){x=cl((x-a)/(b-a),0,1);return x*x*(3-2*x);}static inline F mix(F a,F b,F t){return a+(b-a)*t;}static inline V mixv(V a,V b,F t){return add(mul(a,1-t),mul(b,t));}
static inline uint32_t hh(int x,int y,int z){uint32_t h=(uint32_t)x*374761393u+(uint32_t)y*668265263u+(uint32_t)z*2147483647u*3u+(uint32_t)z*982451653u;h=(h^(h>>13))*1274126177u;h^=h>>15;h*=2246822519u;return h^(h>>16);}
static inline F h1(int x,int y,int z){return (hh(x,y,z)&0xffffff)/16777216.f;}
static F noise(V p){int X=floorf(p.x),Y=floorf(p.y),Z=floorf(p.z);F x=p.x-X,y=p.y-Y,z=p.z-Z;x=x*x*x*(x*(x*6-15)+10);y=y*y*y*(y*(y*6-15)+10);z=z*z*z*(z*(z*6-15)+10);
    return 2*mix(mix(mix(h1(X,Y,Z),h1(X+1,Y,Z),x),mix(h1(X,Y+1,Z),h1(X+1,Y+1,Z),x),y),mix(mix(h1(X,Y,Z+1),h1(X+1,Y,Z+1),x),mix(h1(X,Y+1,Z+1),h1(X+1,Y+1,Z+1),x),y),z)-1;}
static F fbm(V p,int o){F a=.5f,s=0;for(int i=0;i<o;i++){s+=a*noise(p);p=add(mul(p,2.03f),v(3.1f,7.7f,1.3f));a*=.5f;}return s;}
static int job_(void);static int next,total;static void(*work)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static int job_(void){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);return j;}
static void *w_(void*u){(void)u;for(int j;(j=job_())<total;)work(j);return 0;}
static void run(void(*f)(int),int n){work=f;next=0;total=n;pthread_t t[2];for(int i=0;i<2;i++)pthread_create(t+i,0,w_,0);for(int i=0;i<2;i++)pthread_join(t[i],0);}
static uint8_t *out;static int W,H;
static V dirOf(int x,int y){F a=((x+.5f)/W-.5f)*6.2831853f,b=((y+.5f)/H-.5f)*3.14159265f;return v(sinf(a)*cosf(b),sinf(b),cosf(a)*cosf(b));}
static void put(int x,int y,V c,F a){uint8_t*o=out+((size_t)y*W+x)*4;o[0]=cl(sqrtf(cl(c.x,0,1)),0,1)*255+.5f;o[1]=cl(sqrtf(cl(c.y,0,1)),0,1)*255+.5f;o[2]=cl(sqrtf(cl(c.z,0,1)),0,1)*255+.5f;o[3]=cl(a,0,1)*255+.5f;}
// ---- El planeta
#define NV 26
static struct{V c;F r,s;} vor[NV];
static F lane(F h){return .55f*sinf(h*21.f+.7f)+.35f*sinf(h*37.f+2.1f)+.22f*sinf(h*61.f);}   // (los vientos: cada banda para su lado)
static V wind(V p){
    F e=.006f;V g;
    #define PSI(q) (.0075f*noise(v((q).x*5.5f+3,(q).y*17.f,(q).z*5.5f))+.0050f*noise(v((q).x*14.f,(q).y*25.f+9,(q).z*14.f))+.0024f*noise(v((q).x*38.f,(q).y*54.f,(q).z*38.f+5)))
    F o=PSI(p);g=v(PSI(add(p,v(e,0,0)))-o,PSI(add(p,v(0,e,0)))-o,PSI(add(p,v(0,0,e)))-o);g=mul(g,1/e);
    V u=cross(p,g);F calm=1-ss(.80f,.97f,fabsf(p.y))*.3f;u=mul(u,calm);
    u=add(u,mul(v(p.z,0,-p.x),.17f*lane(p.y)));
    for(int i=0;i<NV;i++){V d=sub(p,vor[i].c);d.y*=1.7f;F q=dot(d,d)/(vor[i].r*vor[i].r);if(q<7)u=add(u,mul(cross(p,mul(d,1/vor[i].r)),vor[i].s*expf(-q)));}
    return u;}
static void planet(int y){for(int x=0;x<W;x++){V p=dirOf(x,y),q=p;F spin=0;
    for(int i=0;i<46;i++){V u=wind(q);q=norm(sub(q,mul(u,.034f)));}
    F big=0,oval=0;for(int i=0;i<NV;i++){V d=sub(p,vor[i].c);d.y*=1.7f;F k=dot(d,d)/(vor[i].r*vor[i].r);if(i==0)big=k;else if(k<3)oval=fmaxf(oval,expf(-k*2.2f)*(vor[i].s>0?1:-.6f));}
    F h=q.y+.010f*fbm(v(q.x*3,q.y*7,q.z*3),4);
    // bandas: claras (zonas) y oscuras (cinturones)
    F b=.50f+.27f*sinf(h*17.f+.4f)+.17f*sinf(h*31.f+1.9f)+.10f*sinf(h*58.f+.3f)+.07f*sinf(h*103.f);b+=.13f*fbm(v(q.x*5,q.y*30,q.z*7),5);
    F fine=fbm(v(q.x*24,q.y*90,q.z*24),4),wisp=fbm(v(p.x*60,p.y*130,p.z*60),3);
    V cream=v(.80f,.66f,.47f),white=v(.93f,.86f,.73f),rust=v(.47f,.215f,.095f),ochre=v(.66f,.40f,.19f),slate=v(.235f,.255f,.30f);
    V c=mixv(rust,ochre,ss(.12f,.42f,b));c=mixv(c,cream,ss(.36f,.62f,b));c=mixv(c,white,ss(.64f,.92f,b));
    F eq=expf(-powf((h+.02f)*7.5f,2));c=mixv(c,mixv(cream,white,.5f),eq*.55f);
    F pole=ss(.60f,.93f,fabsf(h)+.03f*fine);c=mixv(c,mixv(slate,mul(slate,1.7f),ss(.3f,.7f,b)),pole*.88f);
    c=mul(c,1+.30f*fine+.10f*wisp);
    // la gran mancha, con su collar claro
    c=mixv(c,v(.60f,.19f,.075f),expf(-big*1.6f)*.85f);c=mixv(c,white,.6f*expf(-powf((sqrtf(big)-1.45f)*3.f,2)));c=mixv(c,oval>0?white:rust,cl(fabsf(oval),0,1)*.75f);
    put(x,y,c,.5f+.32f*(b-.5f)+.35f*fine+.12f*wisp);(void)spin;}}
// ---- La Vía Láctea: dos brazos de luz con polvo adelante
static void milky(int y){static const V axis={.42f,.70f,-.578f};for(int x=0;x<W;x++){V d=dirOf(x,y);F b=dot(d,norm(axis));V A=norm(cross(axis,v(0,1,0))),B=cross(norm(axis),A);F lon=atan2f(dot(d,A),dot(d,B)),core=expf(-lon*lon*.9f);
    V w=v(fbm(add(mul(d,3.f),v(9,0,0)),5),fbm(add(mul(d,3.f),v(0,9,0)),5),fbm(add(mul(d,3.f),v(0,0,9)),5)),q=add(d,mul(w,.23f));
    F B2=b+.10f*w.x,glow=expf(-powf(B2/(.13f+.13f*core),2)),wide=expf(-powf(b/.42f,2));F cloud=.5f+.9f*fbm(mul(q,6.f),6);
    F lane2=B2+.045f*fbm(mul(q,4.f),4),dust=ss(-.02f,.42f,fbm(add(mul(q,8.f),v(4,4,4)),6)+.62f*expf(-powf(lane2/.055f,2))-.10f);
    F l=glow*(.30f+.95f*core)*cl(cloud,0,2)*(1-.88f*dust*expf(-powf(b/.20f,2)))+wide*.055f;
    V c=mixv(v(.62f,.72f,1.f),v(1.f,.80f,.56f),ss(.05f,.75f,core*glow));c=mixv(c,v(1.f,.55f,.34f),.35f*dust*glow);
    // nebulosas rosadas, pocas
    F neb=ss(.44f,.75f,fbm(add(mul(d,2.3f),v(1,5,2)),3)+.42f*glow)*ss(.0f,.5f,fbm(mul(q,11.f),5)+.25f);V e=add(mul(c,l*.75f),mul(v(.55f,.13f,.17f),neb*.20f*glow));
    // el polvo de estrellas que no se llega a separar
    F s=h1(x,y,7);e=mul(e,.80f+.40f*s*s+(s>.985f?2.2f*(s-.985f)/.015f:0));
    e=add(e,v(.0016f,.0020f,.0034f));put(x,y,e,1);}}
// ---- La luna: cráteres con sus rayos, mares oscuros. RG: inclinación, B: tono
#define NC 2600
static struct{V c;F r;} cr[NC];static F *hm;
static F moonH(V p,F *ray){F h=.030f*fbm(mul(p,3.f),5)+.006f*fbm(mul(p,22.f),4);*ray=0;for(int i=0;i<NC;i++){F c=dot(p,cr[i].c),r=cr[i].r;if(c<1-r*r*3.2f&&!(i<9&&c>.5f))continue;F d=sqrtf(fmaxf(0,2-2*c))/r;
        if(d<1.9f)h+=r*(d<1?-.20f*(1-powf(d,3.5f))+.075f*powf(d,6):.075f*expf(-(d-1)*4.5f))+(r>.06f&&d<.3f?r*.07f*(1-ss(0,.22f,d)):0);
        if(i<9&&d<9){V t=norm(sub(p,mul(cr[i].c,c)));F a=noise(add(mul(t,7.f),v(i*3.f,0,0)))+.5f*noise(mul(t,19.f));*ray+=ss(.1f,.7f,a)*expf(-d*.42f)*ss(.9f,1.3f,d);}}return h;}
static F *rm_;static void moonA(int y){for(int x=0;x<W;x++)hm[(size_t)y*W+x]=moonH(dirOf(x,y),rm_+(size_t)y*W+x);}
static void moonB(int y){for(int x=0;x<W;x++){V p=dirOf(x,y);F c=fmaxf(.05f,sqrtf(1-p.y*p.y));int l=(x+W-1)%W,r=(x+1)%W,u=y+1<H?y+1:y,d=y?y-1:y;F gx=(hm[(size_t)y*W+r]-hm[(size_t)y*W+l])/(2*6.2831853f/W*c),gy=(hm[(size_t)u*W+x]-hm[(size_t)d*W+x])/(2*3.14159f/H);
        F mare=ss(.02f,.22f,fbm(add(mul(p,1.7f),v(5,1,2)),4)),t=.50f-.20f*mare+.13f*fbm(mul(p,14.f),5)+.42f*rm_[(size_t)y*W+x];uint8_t*o=out+((size_t)y*W+x)*4;o[0]=cl(.5f-gx*.55f,0,1)*255;o[1]=cl(.5f-gy*.55f,0,1)*255;o[2]=cl(t,0,1)*255;o[3]=255;}}
static void save(const char*d,const char*n,const void*p,size_t s){char b[512];snprintf(b,512,"%s/%s",d,n);FILE*f=fopen(b,"wb");fwrite(p,1,s,f);fclose(f);}
int main(int c,char**a){(void)c;srand(11);
    #define RN (rand()/(F)RAND_MAX)
    vor[0].c=norm(v(.10f,-.37f,-.92f));vor[0].r=.155f;vor[0].s=.55f;for(int i=1;i<NV;i++){F h=(RN*2-1)*.82f,t=RN*6.2831853f,q=sqrtf(1-h*h);vor[i].c=v(q*sinf(t),h,q*cosf(t));vor[i].r=.018f+.055f*RN*RN;vor[i].s=(RN<.5f?1:-1)*(.20f+.25f*RN);}
    W=4096;H=2048;out=calloc(W*H,4);run(planet,H);save(a[1],"planeta.cruda",out,(size_t)W*H*4);
    W=2048;H=1024;run(milky,H);save(a[1],"vialactea.cruda",out,(size_t)W*H*4);
    for(int i=0;i<NC;i++){F h=RN*2-1,t=RN*6.2831853f,q=sqrtf(1-h*h);cr[i].c=v(q*sinf(t),h,q*cosf(t));cr[i].r=i<9?.05f+.04f*RN:.0065f*powf(RN+.0009f,-.42f);if(cr[i].r>.30f)cr[i].r=.30f;}
    hm=malloc((size_t)W*H*4);rm_=malloc((size_t)W*H*4);run(moonA,H);run(moonB,H);save(a[1],"luna.cruda",out,(size_t)W*H*4);
    // Los anillos: del borde de adentro (1,24 radios) al de afuera (2,27). RGB: color; A: cuánto tapan
    static uint8_t r[4096*4];for(int i=0;i<4096;i++){F t=(i+.5f)/4096,R=1.24f+1.03f*t;V p=v(R*34,0,3),q=v(R*170,1,8),s=v(R*800,2,1);F n=.5f+.8f*noise(p),m=.5f+.7f*noise(q),k=.5f+.6f*noise(s);
        F C_=ss(1.24f,1.31f,R)*(1-ss(1.50f,1.53f,R)),B=ss(1.52f,1.56f,R)*(1-ss(1.943f,1.950f,R)),A=ss(2.022f,2.030f,R)*(1-ss(2.262f,2.269f,R)),enc=1-ss(.0035f,.0055f,fabsf(R-2.214f))<.5f?1:0,gap=ss(.0025f,.005f,fabsf(R-1.968f))<1&&0;(void)gap;
        F o=C_*(.10f+.20f*m*n+.10f*k)+B*cl(.62f+.38f*n+.22f*(m-.5f)+.18f*(k-.5f),.25f,1)+A*cl(.50f+.22f*m+.16f*(k-.5f),0,1)*enc+.05f*ss(1.945f,1.955f,R)*(1-ss(2.015f,2.03f,R))*(.5f+k);
        F tone=C_*.42f+B*cl(.66f+.26f*(n-.5f)+.20f*(m-.5f)+.12f*(k-.5f),0,1)+A*(.60f+.10f*(m-.5f)+.07f*(k-.5f));if(tone<.35f)tone=.4f;V c_=mixv(v(.80f,.62f,.44f),v(1.f,.93f,.82f),ss(.42f,.85f,tone));
        r[i*4]=cl(sqrtf(tone*c_.x),0,1)*255;r[i*4+1]=cl(sqrtf(tone*c_.y),0,1)*255;r[i*4+2]=cl(sqrtf(tone*c_.z),0,1)*255;r[i*4+3]=cl(o,0,1)*255;}
    save(a[1],"orbita_anillos",r,sizeof r);return 0;}
