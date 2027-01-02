// Lo que se ve por el ventanal del Estudio: un jardín en cuatro capas a distintas distancias (así, al moverte, lo cercano se corre
// sobre lo lejano). Cada árbol son ramas y miles de hojas sueltas, de atrás para adelante. Sale sin la luz del momento: el visor le
// pone la hora, la niebla y las luces (ESTUDIO_GARDEN_FS). Y las gotas quietas del vidrio. Salida, RGBA: jardin1..3.cruda (lo que hay);
// jardin0.cruda, el fondo (R, cuánta niebla tiene adelante cada sierra; G, nubes; A, si es sierra o cielo); luces.cruda (lo que
// alumbra en las capas 0, 1 y 2) y gotas.cruda. Uso: jardin CARPETA
#include "../pinceles.h"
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
