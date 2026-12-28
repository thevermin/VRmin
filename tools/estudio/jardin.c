// Lo que se ve por el ventanal del Estudio: un jardín en cuatro capas a distintas distancias (así, al moverte, lo cercano se corre
// sobre lo lejano). Cada árbol son ramas y miles de hojas sueltas, de atrás para adelante. Sale sin la luz del momento: el visor le
// pone la hora, la niebla y las luces (ESTUDIO_GARDEN_FS). Y las gotas quietas del vidrio. Salida, RGBA: jardin1..3.cruda (lo que hay);
// jardin0.cruda, el fondo (R, cuánta niebla tiene adelante cada sierra; G, nubes; A, si es sierra o cielo); luces.cruda (lo que
// alumbra en las capas 0, 1 y 2) y gotas.cruda. Uso: jardin CARPETA
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef float F;typedef struct{F r,g,b;} C;
#define PI 3.14159265f
#define S 2                 // (se dibuja al doble y se achica)
#define W (2048*S)
#define H (1024*S)
static F *im,*em;static uint32_t rs=5;static F rnd(void){rs=rs*1664525u+1013904223u;return (rs>>8)/16777216.f;}static F in(F a,F b){return a+(b-a)*rnd();}static F cl(F x,F a,F b){return x<a?a:x>b?b:x;}static F mix(F a,F b,F t){return a+(b-a)*t;}
static C c3(F r,F g,F b){C c={r,g,b};return c;}static C mulc(C a,F k){return c3(a.r*k,a.g*k,a.b*k);}static C mixc(C a,C b,F t){return c3(mix(a.r,b.r,t),mix(a.g,b.g,t),mix(a.b,b.b,t));}
static F baseX,baseY,ppm;   // de metros a puntos
static F h2(int x,int y){uint32_t n=x*374761393u+y*668265263u;n=(n^(n>>13))*1274126177u;return ((n^(n>>16))&0xffffff)/16777216.f;}
static F noise(F x,F y,int per){int i=floorf(x),j=floorf(y);F u=x-i,w=y-j;u=u*u*(3-2*u);w=w*w*(3-2*w);
    #define Q(a) (((a)%per+per)%per)
    return mix(mix(h2(Q(i),j),h2(Q(i+1),j),u),mix(h2(Q(i),j+1),h2(Q(i+1),j+1),u),w);}
static F fbm(F x,F y,int per){F a=.5f,s=0;for(int i=0;i<6;i++){s+=a*noise(x,y,per);x*=2;y*=2;per*=2;y+=7.3f;a*=.5f;}return s;}
static void put(int x,int y,C c,F a){if(y<0||y>=H||a<=0)return;x=(x%W+W)%W;F*p=im+((size_t)y*W+x)*4;p[0]=p[0]*(1-a)+c.r*a;p[1]=p[1]*(1-a)+c.g*a;p[2]=p[2]*(1-a)+c.b*a;p[3]=p[3]*(1-a)+a;em[(size_t)y*W+x]*=1-a;}
static void shine(int x,int y,F a){if(y<0||y>=H)return;em[(size_t)y*W+(x%W+W)%W]+=a;}
static void dab(F x,F y,F l,F w,F a,C c){   // una hoja: una elipse girada (en metros)
    F X=(x-baseX)*ppm,Y=H-1-(y-baseY)*ppm,L=fmaxf(l*ppm,.75f),K=fmaxf(w*ppm,.6f),ca=cosf(a),sa=-sinf(a);int r=ceilf(L+1);for(int j=-r;j<=r;j++)for(int i=-r;i<=r;i++){F dx=floorf(X)+i+.5f-X,dy=floorf(Y)+j+.5f-Y,u=(dx*ca+dy*sa)/L,v=(-dx*sa+dy*ca)/K,q=u*u+v*v;if(q<1.3f)put(floorf(X)+i,floorf(Y)+j,c,cl((1.15f-q)*2.2f,0,1));}}
static void stroke(F ax,F ay,F bx,F by,F ra,F rb,C c){   // una rama, más clara del lado del cielo
    F len=hypotf(bx-ax,by-ay);int n=fmaxf(1,len*ppm/fmaxf(1,.5f*fminf(ra,rb)*ppm));n=n>4000?4000:n;for(int i=0;i<=n;i++){F t=(F)i/n,x=mix(ax,bx,t),y=mix(ay,by,t),r=mix(ra,rb,t);F X=(x-baseX)*ppm,Y=H-1-(y-baseY)*ppm,R=fmaxf(r*ppm,.55f);int q=ceilf(R+1);for(int j=-q;j<=q;j++)for(int k=-q;k<=q;k++){F dx=floorf(X)+k+.5f-X,dy=floorf(Y)+j+.5f-Y,d=hypotf(dx,dy);if(d<R+.5f)put(floorf(X)+k,floorf(Y)+j,mulc(c,.62f-.55f*dx/R*.6f+.16f*(noise(x*60,y*9,1<<20)-.5f)*2),cl(R+.5f-d,0,1));}}}
static void spruce(F x,F y,F h,C g){   // una conífera: pisos de ramas que caen
    stroke(x,y,x,y+h*.96f,h*.012f,h*.002f,c3(.045f,.035f,.028f));int fl=30+h*1.6f;for(int k=0;k<fl;k++){F q=(F)k/fl,yy=y+h*(.06f+.93f*q),R=h*.20f*powf(1-q,.85f)*in(.82f,1.12f)+h*.006f;int nb=9+(int)(9*(1-q));
        for(int b=0;b<nb;b++){F a=in(0,2*PI),cx=cosf(a),front=sinf(a),L=R*in(.72f,1.08f);int n=L/(h*.0032f)+5;n=n>170?170:n;for(int i=0;i<n;i++){F t=(i+rnd())/n,px=x+cx*L*t,py=yy-L*(.30f*t+.30f*t*t)+in(-1,1)*h*.004f,sh=.26f+.52f*t+.22f*front;F up=in(0,1);C c=mulc(g,sh*(.55f+.9f*up*up));
            for(int s=0;s<2;s++)dab(px+in(-1,1)*h*.006f,py-in(0,1)*h*.012f*(1-.5f*t),h*in(.0045f,.0085f),h*.0011f,(cx>0?-.5f:PI+.5f)+in(-.8f,.8f)-(s?PI/2*in(.5f,1.f)*(cx>0?1:-1):0),c);}}}}
static void crown(F x,F y,F rx,F ry,C g,F leafs,int n){   // un manojo de hojas con volumen
    for(int i=0;i<n;i++){F a=in(0,2*PI),r=powf(rnd(),.42f),z=in(-1,1),u=cosf(a)*r,w=sinf(a)*r;F e=.80f+.35f*noise(x*3+u*5,y*3+w*5,1<<20);F top=cl(.5f+.62f*w+.18f*z,0,1),k=(.16f+.95f*top*top)*in(.72f,1.28f);if(rnd()<.035f)k*=1.7f;dab(x+u*rx*e,y+w*ry*e,leafs*in(.7f,1.3f),leafs*in(.30f,.55f),in(0,PI),mulc(g,k));}}
static void branch(F x,F y,F a,F l,F r,int d,C bark,C g,F leafs,F*out,int*no){F bx=x+cosf(a)*l,by=y+sinf(a)*l;F mx=(x+bx)/2+in(-.05f,.05f)*l,my=(y+by)/2+in(-.04f,.04f)*l;stroke(x,y,mx,my,r,r*.86f,bark);stroke(mx,my,bx,by,r*.86f,r*.70f,bark);if(d<=2||r<.004f){if(*no<3999){out[*no*2]=bx;out[*no*2+1]=by;(*no)++;}if(d<=0||r<.004f)return;}int k=d>3?2:2+(rnd()<.5f);for(int i=0;i<k;i++){F s=k==2?(i?1:-1):i-1;branch(bx,by,a+s*in(.20f,.48f)+in(-.12f,.12f)+(PI/2-a)*.05f,l*in(.70f,.86f),r*in(.58f,.72f),d-1,bark,g,leafs,out,no);}}
static void broad(F x,F y,F h,C g,F leafs,int depth,int per){   // un árbol de copa ancha
    static F e[8000];int n=0;C bark=c3(.060f,.050f,.042f);uint32_t s=rs;branch(x,y,PI/2+in(-.06f,.06f),h*.27f,h*.022f,depth,bark,g,leafs,e,&n);
    for(int i=n-1;i>=0;i--)if(i%2)crown(e[i*2]+in(-1,1)*h*.08f,e[i*2+1]+in(-1.6f,.8f)*h*.07f,h*in(.045f,.105f),h*in(.035f,.075f),mulc(g,in(.55f,.75f)),leafs,per);
    (void)s;for(int i=0;i<n;i+=2)crown(e[i*2]+in(-1,1)*h*.06f,e[i*2+1]+in(-.5f,1)*h*.05f,h*in(.030f,.070f),h*in(.022f,.050f),mulc(g,in(.85f,1.2f)),leafs,per/2);}
static void shrub(F x,F y,F r,C g,F leafs,int n){for(int k=0;k<9;k++){F a=in(0,PI);crown(x+cosf(a)*r*in(.2f,.9f),y+sinf(a)*r*in(.0f,.6f),r*in(.35f,.6f),r*in(.28f,.45f),mulc(g,in(.7f,1.2f)),leafs,n/9);}}
static void grass(F x,F y,F h,C g){for(int i=0;i<26;i++){F a=PI/2+in(-.7f,.7f),l=h*in(.5f,1.f);F px=x,py=y;C c=mulc(g,in(.4f,1.3f));for(int s=0;s<7;s++){F t=s/7.f,b=a+(a>PI/2?1:-1)*t*t*1.1f;F nx=px+cosf(b)*l/7,ny=py+sinf(b)*l/7;dab((px+nx)/2,(py+ny)/2,l/12,fmaxf(.0025f,.006f*(1-t)),b,mulc(c,.6f+.7f*t));px=nx;py=ny;}}}
static void glow(F x,F y,F r,F k){   // luz con su halo en la niebla (se suma)
    F X=(x-baseX)*ppm,Y=H-1-(y-baseY)*ppm,R=r*ppm;int q=R*14;for(int j=-q;j<=q;j++)for(int i=-q;i<=q;i++){int yy=Y+j,xx=((int)X+i)%W;if(yy<0||yy>=H)continue;if(xx<0)xx+=W;F d=hypotf(i,j)/R,e=d/14;if(e>=1)continue;F g=k*(.030f/(1+d*d*.35f)+.012f*(1-e)*(1-e)*(1-e))*(1-e*e);em[(size_t)yy*W+xx]+=g;}}
static void lamp(F x,F y,F h){C i=c3(.022f,.022f,.024f);F u=h/3.2f;stroke(x,y,x,y+h,.038f*u,.030f*u,i);stroke(x,y,x,y+.35f*u,.075f*u,.05f*u,i);stroke(x-.15f*u,y+h,x+.15f*u,y+h,.020f*u,.020f*u,i);for(int k=0;k<60;k++)dab(x+in(-.085f,.085f)*u,y+h+in(.04f,.32f)*u,.045f*u,.045f*u,0,c3(.16f,.15f,.13f));for(F a=-.115f*u;a<=.115f*u;a+=1/ppm)for(F b=.02f*u;b<=.345f*u;b+=1/ppm)shine((x+a-baseX)*ppm,H-1-(y+h+b-baseY)*ppm,3.6f);stroke(x-.13f*u,y+h,x-.16f*u,y+h+.36f*u,.012f*u,.012f*u,i);stroke(x+.13f*u,y+h,x+.16f*u,y+h+.36f*u,.012f*u,.012f*u,i);for(int k=0;k<9;k++)stroke(x-(.21f-.022f*k)*u,y+h+(.37f+.02f*k)*u,x+(.21f-.022f*k)*u,y+h+(.37f+.02f*k)*u,.014f*u,.014f*u,i);glow(x,y+h+.18f*u,.20f*u,7.f);}
static void house(F x,F y,F w,F h){C wall=c3(.13f,.095f,.075f),roof=c3(.030f,.030f,.036f);F X0=(x-w/2-baseX)*ppm,X1=(x+w/2-baseX)*ppm;F rh=w*.42f;for(F X=X0-w*.08f*ppm;X<X1+w*.08f*ppm;X++){F u=fabsf((X/ppm+baseX-x)/(w/2)),t=y+h+rh*(1-u);for(F yy=y-(u<=1?2.f:0);yy<t;yy+=1/ppm)if(!(u>1&&yy<t-.22f))put(X,H-1-(yy-baseY)*ppm,yy>t-.22f?roof:mulc(wall,.8f+.3f*noise(yy*9,2,1<<20)),1);}
    stroke(x+w*.26f,y+h+rh*.4f,x+w*.26f,y+h+rh*1.05f,.22f,.22f,roof);for(int i=0;i<3;i++){F wx=x+(i-1)*w*.29f,wy=y+h*(i==1?1.13f:.38f),ww=w*.075f,wh=h*.17f;for(F a=-ww;a<=ww;a+=1/ppm)for(F b=-wh;b<=wh;b+=1/ppm){int bar=fabsf(a)<.045f||fabsf(b)<.045f;int X_=(wx+a-baseX)*ppm,Y_=H-1-(wy+b-baseY)*ppm;put(X_,Y_,bar?c3(.10f,.06f,.03f):c3(.05f,.055f,.065f),1);if(!bar)em[(size_t)Y_*W+X_]=2.1f*(.7f+.3f*noise(a*3+i*9,b*2,1<<20));}}for(int i=0;i<3;i++)glow(x+(i-1)*w*.29f,y+h*(i==1?1.13f:.38f),w*.11f,2.6f);}
static void lawn(F top,F blade){   // el pasto: de atrás para adelante, con un sendero mojado que devuelve el cielo
    for(F y=top;y>baseY;y-=blade*.35f)for(F x=baseX;x<-baseX;x+=blade*.30f){F d=(top-y)/(top-baseY),n=fbm(x*.35f+60,y*2.2f,1<<20),path=fabsf(x-1.2f-2.6f*sinf(d*2.4f)*(.4f+d))-(.35f+1.5f*d);C g=path<0?mixc(c3(.12f,.125f,.125f),c3(.30f,.345f,.40f),cl(n*1.6f-.45f,0,1)):mulc(c3(.085f,.130f,.048f),.45f+1.1f*n*in(.6f,1.4f));if(path>=0||rnd()<.5f)dab(x+in(-1,1)*blade*.3f,y+in(-.3f,.3f)*blade,blade*(path<0?.8f:in(.4f,.9f)),blade*(path<0?.25f:.10f),path<0?0:PI/2+in(-.5f,.5f),g);}}
static void save(const char*dir,const char*name){char b[512];snprintf(b,512,"%s/%s.cruda",dir,name);uint8_t*o=malloc((size_t)W/S*(H/S)*4);for(int y=0;y<H/S;y++)for(int x=0;x<W/S;x++){F s[4]={0};for(int j=0;j<S;j++)for(int i=0;i<S;i++)for(int c=0;c<4;c++)s[c]+=im[((size_t)(y*S+j)*W+x*S+i)*4+c]/(S*S);uint8_t*p=o+((size_t)y*(W/S)+x)*4;for(int c=0;c<3;c++)p[c]=cl(sqrtf(s[c]/(1+s[c])),0,1)*255+.5f;p[3]=cl(s[3],0,1)*255+.5f;}FILE*f=fopen(b,"wb");fwrite(o,4,(size_t)W/S*(H/S),f);fclose(f);free(o);fprintf(stderr,"%s\n",name);}
static uint8_t *lit;static void lights(int k){for(int y=0;y<H/S;y++)for(int x=0;x<W/S;x++){F s=0;for(int j=0;j<S;j++)for(int i=0;i<S;i++)s+=em[(size_t)(y*S+j)*W+x*S+i]/(S*S);lit[((size_t)y*(W/S)+x)*4+k]=cl(sqrtf(s/(1+s)),0,1)*255+.5f;}}
static void layer(F wide,F low){memset(im,0,(size_t)W*H*16);memset(em,0,(size_t)W*H*4);ppm=W/wide;baseX=-wide/2;baseY=low;}
static void drops(const char*dir){   // las gotas quietas: 0,64 m de vidrio. RG, hacia dónde se inclina; B, cuál es cada una; A, si hay agua
    int N=1024;F*h=calloc(N*N,4),*id=calloc(N*N,4),*m=calloc(N*N,4);for(int k=0;k<4200;k++){F q=rnd(),r=k<70?in(8,12):k<420?in(4.5f,8):k<1300?in(2.8f,4.5f):in(1.2f,2.4f);int cx=rnd()*N,cy=rnd()*N;if(k>=70&&noise(cx*7.f/N,cy*7.f/N,7)*.75f+noise(cx*3.f/N+.5f,cy*3.f/N,3)*.25f<in(.30f,.72f))continue;   // (en manchones, como en un vidrio de verdad)
        F sq=in(.9f,1.25f),me=rnd(),wob=in(0,6);int R=r*1.5f+2,hit=0;for(int j=-R;j<=R&&!hit;j+=2)for(int i=-R;i<=R;i+=2)if(i*i+j*j<r*r*1.7f&&m[((cy+j+N)%N)*N+(cx+i+N)%N]>0){hit=1;break;}if(hit)continue;
        for(int j=-R;j<=R;j++)for(int i=-R;i<=R;i++){F a=atan2f(j,i),rr=r*(1+.09f*sinf(2*a+wob)+.06f*sinf(3*a+wob*2)),d=hypotf(i,j/sq)/rr;int o=((cy+j+N)%N)*N+(cx+i+N)%N;if(d<1.45f&&m[o]<=0)id[o]=me;if(d<1){h[o]=sqrtf(1-d*d)*r*.62f;m[o]=1;}}(void)q;}
    uint8_t*o=malloc(N*N*4);for(int y=0;y<N;y++)for(int x=0;x<N;x++){int i=y*N+x;F gx=(h[y*N+(x+1)%N]-h[y*N+(x+N-1)%N])*.5f,gy=(h[((y+1)%N)*N+x]-h[((y+N-1)%N)*N+x])*.5f;F k=1/sqrtf(1+gx*gx+gy*gy);o[i*4]=cl(.5f-.5f*gx*k,0,1)*255+.5f;o[i*4+1]=cl(.5f-.5f*gy*k,0,1)*255+.5f;o[i*4+2]=id[i]*255;o[i*4+3]=m[i]*255;}char b[512];snprintf(b,512,"%s/gotas.cruda",dir);FILE*f=fopen(b,"wb");fwrite(o,4,N*N,f);fclose(f);}
int main(int c,char**a){(void)c;im=malloc((size_t)W*H*16);em=malloc((size_t)W*H*4);lit=calloc((size_t)(W/S)*(H/S),4);char*d=a[1];
    C fir=c3(.060f,.115f,.085f),moss=c3(.105f,.150f,.050f),rust=c3(.42f,.165f,.040f),gold=c3(.46f,.27f,.055f);
    // 0: el fondo, en ángulos (±80° a lo ancho, de −28° a 52° de alto): nubes, sierras con pinos y luces muy lejos
    layer(160,-28);for(int y=0;y<H;y++)for(int x=0;x<W;x++){F e=52-80.f*y/H,n=fbm((F)x/W*8,e*.085f+3,8);im[((size_t)y*W+x)*4+1]=n;}
    for(int r=0;r<4;r++){static const F Hs[4]={9,6.2f,3.6f,.6f},A[4]={7,5,4,2.6f},Hz[4]={.90f,.80f,.67f,.52f};for(int x=0;x<W;x++){F u=(F)x/W;int per=4+r*2;F t=Hs[r]+A[r]*(fbm(u*per,r*9.1f+.5f,per)-.45f)*2;F tree_=0;for(int o=0;o<2;o++){F fr=(150+r*-18+o*77);F q=u*fr,i=floorf(q),z=q-i-.5f;F hh=(.55f+.9f*h2(((int)i)%(int)fr,r*5+o))*(.9f+.55f*r);tree_=fmaxf(tree_,hh*(1-fabsf(z)*2.3f));}t+=fmaxf(0,tree_);
        for(int y=(52-t)/80*H;y<H;y++){if(y<0)continue;F e=52-80.f*y/H,dn=cl((t-e)/7,0,1),*p=im+((size_t)y*W+x)*4;p[0]=cl(Hz[r]+.12f*dn,0,1);if(y>(int)((52-t)/80*H)||p[3]>0)p[3]=1;else p[3]=.5f;}}
        if(r==2)for(int i=0;i<26;i++){F X=in(-75,75),Y=in(-1.5f,2.4f);glow(X,Y,.11f,in(4,14));}}
    for(size_t i=0;i<(size_t)W*H;i++){F*p=im+i*4;for(int c_=0;c_<2;c_++)p[c_]=p[c_]*p[c_]/(1.0001f-p[c_]*p[c_]);}   // (save guarda la raíz: así queda tal cual)
    lights(0);save(d,"jardin0");
    // 1: a 34 m, la arboleda y una casa con las luces prendidas
    layer(110,-15);for(int k=0;k<34;k++){F x=in(-55,55);spruce(x,in(-9,-6),in(11,21),mulc(fir,in(.8f,1.2f)));}for(int k=0;k<9;k++)broad(in(-55,55),in(-9,-7),in(9,13),k%3?moss:gold,.13f,6,150);house(17.5f,-6.8f,8.2f,3.6f);for(int k=0;k<8;k++){F x=k<4?in(-52,8):in(27,54);spruce(x,in(-11,-9),in(10,17),fir);}lawn(-8.6f,.10f);for(int k=0;k<60;k++)shrub(in(-55,55),in(-10.5f,-7.6f),in(1.2f,2.4f),mulc(moss,in(.6f,1.1f)),.10f,1600);lights(1);save(d,"jardin1");
    // 2: a 15 m, los árboles grandes, los faroles y los canteros
    layer(48,-8.5f);{static const F X[7]={-20,-12.5f,-7.4f,9.5f,14.5f,20.5f,-23.5f};for(int k=0;k<7;k++){if(k==1||k==4)spruce(X[k],-6.6f,in(13,16),fir);else broad(X[k],-6.4f,in(9.f,12.f),k==2?rust:k==3?gold:moss,.070f,7,230);}}
    lawn(-6.0f,.045f);for(int k=0;k<44;k++)shrub(in(-24,24),in(-6.5f,-5.3f),in(.7f,1.5f),k%7==0?rust:mulc(moss,in(.6f,1.2f)),.052f,2200);lamp(-3.9f,-5.2f,3.5f);lamp(5.6f,-5.6f,3.4f);for(int k=0;k<60;k++)shrub(in(-24,24),in(-8.4f,-7.2f),in(.7f,1.3f),mulc(moss,in(.5f,1.f)),.050f,2200);lights(2);save(d,"jardin2");
    // 3: a 6,5 m, el borde del jardín y un arce que entra por la izquierda
    layer(22,-3.6f);{static F e[8000];for(int t=0;t<2;t++){int n=0;F bx=t?10.6f:-7.2f,side=t?-1:1;C g=t?mulc(gold,.9f):rust;stroke(bx-side*.5f,-3.6f,bx-side*.15f,3.2f,.19f,.15f,c3(.050f,.042f,.036f));stroke(bx-side*.15f,3.2f,bx+side*.1f,7.4f,.15f,.09f,c3(.050f,.042f,.036f));for(int b=0;b<6;b++)branch(bx-side*.1f,2.7f+b*.75f,(t?PI:0)+side*in(.05f,.55f),in(.95f,1.35f),.055f,5,c3(.050f,.042f,.036f),g,.05f,e,&n);for(int i=0;i<n;i++)crown(e[i*2],e[i*2+1],in(.22f,.42f),in(.13f,.24f),mulc(g,in(.5f,1.15f)),.036f,75);}}
    for(int k=0;k<46;k++)shrub(in(-11,11),in(-3.3f,-1.75f),in(.35f,.75f),k%9==0?mulc(rust,.8f):mulc(moss,in(.5f,1.f)),.026f,3200);for(int k=0;k<150;k++)grass(in(-11,11),in(-2.6f,-1.5f),in(.35f,.95f),k%3?moss:gold);for(int k=0;k<44;k++)shrub(in(-11,11),in(-3.9f,-2.6f),in(.4f,.8f),mulc(moss,in(.35f,.75f)),.026f,2600);save(d,"jardin3");
    {char b[512];snprintf(b,512,"%s/luces.cruda",d);FILE*f=fopen(b,"wb");fwrite(lit,4,(size_t)(W/S)*(H/S),f);fclose(f);}
    drops(d);return 0;}
