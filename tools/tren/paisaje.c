// Lo que pasa por la ventana del Tren: tiras que se repiten, cada una a su distancia. Las tres de adelante traen dos versiones, que el
// visor va alternando (TREN_SKY_FS). Nada toca el borde de una tira, así cualquiera puede ir al lado de cualquiera. Salen sin la luz del
// momento, como el jardín del Estudio. También el suelo y las nubes. Uso: paisaje CARPETA
#define S 2
#define W (4096*S)
#define H (512*S)
#include "../pinceles.h"
#undef S
#define S 2
static char *dir;
static void out(const char*name){save(dir,name);char b[512];snprintf(b,512,"%s/%s.luz",dir,name);lights(0);uint8_t*o=malloc((W/S)*(H/S));for(int i=0;i<(W/S)*(H/S);i++)o[i]=lit[i*4];FILE*f=fopen(b,"wb");fwrite(o,1,(W/S)*(H/S),f);fclose(f);free(o);}
static const F G=-2.2f;   // el suelo, respecto del piso del tren
static F far_(F wide,F edge){return in(-wide/2+edge,wide/2-edge);}
static void poles(void){   // los postes del telégrafo, cada 32 m, con los cables que bajan y suben
    C w=c3(.075f,.052f,.036f),k=c3(.020f,.020f,.022f);for(int p=0;p<2;p++){F x=p?16:-16;stroke(x,G,x+.02f,4.7f,.125f,.090f,w);for(int a=0;a<2;a++){F y=4.35f-a*.55f;stroke(x-.72f,y,x+.72f,y,.050f,.050f,w);for(int i=0;i<4;i++){F q=x+(i<2?-.62f+i*.30f:.32f+(i-2)*.30f);stroke(q,y+.04f,q,y+.17f,.030f,.024f,c3(.30f,.32f,.30f));}}stroke(x-.45f,4.30f,x,3.95f,.020f,.020f,w);stroke(x+.45f,4.30f,x,3.95f,.020f,.020f,w);}
    for(int a=0;a<4;a++){F y=(a&1?3.80f:4.35f)+.17f,o=(a<2?-.32f:.32f)+(a&1?.05f:0);for(int i=0;i<W;i++){F x=(F)i/W*64-32,u=(x-o+16)/32;u=u-floorf(u)-.5f;F s=y-(.62f+.05f*a)*(1-4*u*u),Y=H-1-(s-baseY)*ppm;for(int j=-1;j<=1;j++)put(i,(int)Y+j,k,cl(1.05f-fabsf((int)Y+j+.5f-Y)*.8f,0,1)*.9f);}}}
static void near_(int v){
    C moss=c3(.115f,.150f,.045f),dry=c3(.34f,.235f,.085f),rust=c3(.36f,.140f,.035f),deep=c3(.060f,.095f,.036f);layer(64,-2.6f);
    for(int k=0;k<(v?14:26);k++){F r=in(.45f,v?.75f:1.15f);shrub(far_(64,2.6f),G+in(-.05f,.25f),r,k%6==0?rust:k%3==0?dry:mulc(moss,in(.6f,1.1f)),.030f,5200);}
    poles();
    if(v){C w=c3(.13f,.095f,.065f);F y0=0;for(int i=0;i<22;i++){F x=-30+i*2.72f+in(-.06f,.06f),h=in(1.12f,1.22f);if(i<21)for(int r=0;r<2;r++)stroke(x,G+.45f+r*.42f+in(-.03f,.03f),x+2.72f,G+.45f+r*.42f+in(-.03f,.03f),.045f,.045f,mulc(w,.9f));stroke(x,G,x+in(-.03f,.03f),G+h,.070f,.062f,w);y0=x;}(void)y0;}
    for(int k=0;k<1500;k++)grass(far_(64,.7f),G+in(-.25f,.05f),in(.35f,v?1.05f:.85f),k%5==0?rust:k%3==0?dry:k%7==0?deep:moss);
    for(int k=0;k<(v?1500:500);k++){F x=far_(64,.6f),y=G+in(.10f,.75f);C c=k%4==0?c3(.62f,.36f,.05f):k%4==1?c3(.55f,.50f,.40f):k%4==2?c3(.50f,.16f,.05f):c3(.34f,.20f,.30f);for(int i=0;i<4;i++)dab(x+in(-.03f,.03f),y+in(-.03f,.03f),.020f,.014f,in(0,PI),mulc(c,in(.7f,1.2f)));}
    out(v?"cerca_b":"cerca_a");}
// El follaje, hoja por hoja: la forma de la copa, mordida por el ruido, con la luz de arriba según cómo se amontona. y: dónde empieza
static void foliage(F x,F y,F h,F w,F fat,C g,F leafs,int n){
    F ox=in(0,900),oy=in(0,900),z=h*.085f;
    for(int i=0;i<n;i++){F q=rnd(),e=sinf(PI*powf(.05f+.92f*q,fat)),o=in(-1,1),X=o*e*w,Y=q*h,u=(X+ox)/z,t=(Y+oy)/z;
        F a=.50f*noise(u,t,1<<20)+.29f*noise(u*2.1f,t*2.1f,1<<20)+.21f*noise(u*4.6f,t*4.6f,1<<20),up=.50f*noise(u,t+.55f,1<<20)+.29f*noise(u*2.1f,t*2.1f+.8f,1<<20)+.21f*noise(u*4.6f,t*4.6f+.9f,1<<20);
        F edge=fmaxf(fabsf(o),fabsf(q*2-1)*.92f);if(a+in(-.07f,.07f)<.19f+.38f*edge*edge*edge)continue;   // (los bordes, y algún hueco)
        F deep=(F)i/n,k=(.30f+.52f*deep)*cl(.62f+2.6f*(a-up),.18f,1.55f)*(.74f+.42f*q)*(1.06f-.24f*o*o+.10f*o)*in(.55f,1.45f);
        dab(x+X,y+Y,leafs*in(.7f,1.3f),leafs*in(.32f,.6f),in(0,PI),mulc(g,k));}}
static void birch(F x,F y,F h,C g){C b=c3(.46f,.43f,.38f);stroke(x,y,x+in(-.1f,.1f),y+h*.5f,h*.014f,h*.011f,b);stroke(x,y+h*.5f,x,y+h*.93f,h*.010f,h*.003f,b);for(int i=0;i<12;i++){F q=in(.3f,.8f),d=in(-1,1);stroke(x,y+h*q,x+d*h*.12f,y+h*(q+.13f),h*.004f,h*.002f,b);}
    foliage(x,y+h*.24f,h*.76f,h*.155f,.86f,g,.052f,13000);for(int i=0;i<12;i++)dab(x+in(-.06f,.06f),y+in(0,h*.30f),h*.007f,h*.0025f,0,c3(.05f,.045f,.04f));}
static void full(F x,F h,C g){   // un árbol de copa llena, que baja casi hasta el suelo
    C b=c3(.060f,.050f,.040f);stroke(x,G,x+in(-.1f,.1f),G+h*.5f,h*.026f,h*.016f,b);for(int i=0;i<6;i++){F a=PI/2+(i-2.5f)*.34f;stroke(x,G+h*in(.22f,.42f),x+cosf(a)*h*.30f,G+h*.40f+sinf(a)*h*.24f,h*.011f,h*.005f,b);}
    foliage(x,G+h*.15f,h*.85f,h*in(.35f,.44f),in(.62f,.80f),g,.066f,36000);}
static void middle(int v){
    C fir=c3(.052f,.100f,.066f),moss=c3(.110f,.148f,.045f),rust=c3(.42f,.165f,.040f),gold=c3(.47f,.29f,.060f);layer(96,-2.8f);
    // atrás, tres filas más, cada vez más chicas y con más aire en el medio: el bosque sigue para adentro
    for(int r=0;r<3;r++){F air=.62f-.20f*r,sz=.52f+.15f*r;for(int k=0;k<(v?15:32);k++){F x=far_(96,3.6f),h=in(6.8f,10.4f)*sz,t=v?(x>-26&&x<-6)||(x>22&&x<40):1;if(!t)continue;C g=mixc(mulc(fir,in(.75f,1.05f)),c3(.15f,.19f,.20f),air);
        if(k%4)spruce(x,G+.35f-.1f*r,h,g);else{C w=mixc(k%8?moss:k%3?rust:gold,c3(.17f,.19f,.18f),air);foliage(x,G+.3f,h*.92f,h*.34f,.72f,w,.060f,7000);}}}
    if(!v){for(int k=0;k<20;k++){F x=far_(96,4.5f),h=in(6.5f,10.6f);spruce(x,G+in(0,.4f),h,mulc(fir,in(.6f,.9f)));}
        for(int k=0;k<13;k++){F x=-40.5f+k*6.75f+in(-1.5f,1.5f),h=in(6.8f,9.6f);if(k%3==1)spruce(x,G,in(8.f,10.8f),fir);else full(x,h,k%4==0?rust:k%4==2?gold:moss);}
        for(int k=0;k<44;k++)shrub(far_(96,3.2f),G+in(-.1f,.3f),in(.7f,1.5f),k%7==0?rust:mulc(moss,in(.5f,1.f)),.055f,1900);}
    else{for(int k=0;k<9;k++){F x=(k<4?-22.f:k<7?4.f:27.f)+in(-3.5f,3.5f),h=in(5.5f,9.4f);spruce(x,G+in(0,.3f),h,mulc(fir,in(.65f,1.f)));}birch(-34,G,8.6f,gold);birch(-31.6f,G,7.4f,gold);full(-8,9.6f,moss);birch(14.5f,G,8.0f,mulc(gold,.9f));full(36,8.2f,rust);
        for(int i=0;i<7;i++){F x=(i<3?-24.f+i*4.4f:19+(i-3)*3.9f)+in(-.5f,.5f),r=.72f;for(int k=0;k<5200;k++){F a=in(0,2*PI),q=sqrtf(rnd()),px=cosf(a)*q*r*1.05f,py=sinf(a)*q*r;F s=.42f+.55f*(py/r*.5f+.5f)+.10f*sinf(q*26);dab(x+px,G+r*.96f+py,.055f,.012f,a+PI/2+in(-.3f,.3f),mulc(c3(.50f,.36f,.14f),s*in(.75f,1.2f)));}}
        for(int k=0;k<16;k++)shrub(far_(96,3.f),G+in(-.1f,.1f),in(.4f,.9f),k%5==0?rust:mulc(moss,in(.6f,1.1f)),.050f,1500);}
    for(int k=0;k<1300;k++)grass(far_(96,1.f),G+in(-.2f,.05f),in(.3f,.7f),k%3?moss:c3(.32f,.22f,.08f));
    out(v?"arboles_b":"arboles_a");}
static void home(F x,F w,F h,C wall,C roof){   // una casa a dos aguas vista de frente al alero, con sus ventanas
    F rh=w*.30f;for(F a=-w/2;a<=w/2;a+=.8f/ppm)for(F b=-.4f;b<=h;b+=.8f/ppm)put((x+a-baseX)*ppm,H-1-(G+b-baseY)*ppm,mulc(wall,.78f+.22f*b/h+.10f*noise(a*5+x,b*9,1<<20)),1);
    for(F b=0;b<=rh;b+=.8f/ppm){F e=w/2+.35f-b*.42f;for(F a=-e;a<=e;a+=.8f/ppm)put((x+a-baseX)*ppm,H-1-(G+h+b-baseY)*ppm,mulc(roof,.75f+.35f*b/rh+.22f*(noise(a*3+x*7,b*8,1<<20)-.5f)),1);}
    stroke(x+w*.24f,G+h+rh*.4f,x+w*.24f,G+h+rh*1.35f,.32f,.32f,mulc(wall,.6f));int n=w/2.6f;for(int f=0;f<(h>4.2f?2:1);f++)for(int i=0;i<n;i++){F wx=x-w/2+w*(i+.5f)/n,wy=G+1.5f+f*2.6f;int door=!f&&i==n/2;for(F a=-.42f;a<=.42f;a+=.8f/ppm)for(F b=door?-1.5f:-.6f;b<=.65f;b+=.8f/ppm){int X=(wx+a-baseX)*ppm,Y=H-1-(wy+b-baseY)*ppm;int bar=fabsf(a)<.05f||(!door&&fabsf(b)<.05f);put(X,Y,door?c3(.10f,.05f,.03f):bar?mulc(wall,1.1f):c3(.05f,.06f,.07f),1);if(!door&&!bar&&(i*7+f*3+(int)fabsf(x))%3)shine(X,Y,2.3f);}if(!door&&(i*7+f*3+(int)fabsf(x))%3)glow(wx,wy,.7f,1.8f);}}
static void church(F x){C st=c3(.36f,.32f,.27f),ro=c3(.075f,.065f,.065f);home(x+6.8f,11,5.2f,st,c3(.16f,.070f,.045f));for(F b=0;b<=13;b+=.7f/ppm)for(F a=-2.1f;a<=2.1f;a+=.7f/ppm)put((x+a-baseX)*ppm,H-1-(G+b-baseY)*ppm,mulc(st,(.72f+.14f*(a/2.1f)+.14f*b/13)*(1+.12f*(noise(a*4,b*4,1<<20)-.5f))),1);
    for(F b=0;b<=8.5f;b+=.7f/ppm){F e=2.4f*powf(1-b/8.5f,1.15f);for(F a=-e;a<=e;a+=.7f/ppm)put((x+a-baseX)*ppm,H-1-(G+13+b-baseY)*ppm,mulc(ro,.8f+.5f*(a/fmaxf(e,.05f)*.5f+.5f)),1);}
    stroke(x,G+21.4f,x,G+23.2f,.07f,.05f,ro);for(int f=0;f<2;f++)for(F b=-1;b<=1;b+=.6f/ppm)for(F a=-.45f;a<=.45f;a+=.6f/ppm)if(b<.55f||hypotf(a,b-.55f)<.45f){int X=(x+a-baseX)*ppm,Y=H-1-(G+5+f*5.3f+b-baseY)*ppm;put(X,Y,c3(.05f,.05f,.06f),1);if(!f)shine(X,Y,1.6f);}glow(x,G+5,.9f,1.6f);}
static void distant(int v){
    C fir=c3(.055f,.100f,.070f),moss=c3(.115f,.150f,.050f),rust=c3(.40f,.165f,.045f),gold=c3(.45f,.29f,.065f);static const C wl[5]={{.50f,.44f,.35f},{.44f,.33f,.20f},{.40f,.22f,.13f},{.52f,.49f,.43f},{.36f,.30f,.24f}},rf[3]={{.20f,.080f,.045f},{.12f,.070f,.050f},{.24f,.105f,.055f}};layer(256,-4);
    #define TREE_(x_,h_) {F h__=h_;int q=rnd()*6;if(q<3)spruce(x_,G+in(-.3f,.6f),h__,mulc(fir,in(.8f,1.15f)));else crown_(x_,h__*.72f,q==3?rust:q==4?gold:moss);}
    auto void crown_(F x,F h,C g);void crown_(F x,F h,C g){stroke(x,G,x,G+h*.5f,h*.022f,h*.014f,c3(.06f,.05f,.04f));for(int i=0;i<44;i++){F q=(i+rnd())/44,e=sinf(PI*powf(.12f+.86f*(1-q),.75f));crown(x+in(-1,1)*e*h*.33f,G+h*(.24f+.70f*(1-q)),h*in(.06f,.12f),h*in(.04f,.075f),mulc(g,in(.74f,1.10f)*(.72f+.4f*(1-q))),.13f,170);}}
    if(!v){for(int k=0;k<46;k++)TREE_(far_(256,9),in(9,17))for(int i=0;i<15;i++){F x=-92+i*13.2f+in(-2,2);if(i==7)continue;home(x,in(7.5f,12),in(3.6f,6.2f),wl[i%5],rf[i%3]);}church(-1.5f);for(int k=0;k<34;k++)TREE_(far_(256,8),in(4.5f,9))}
    else{for(int k=0;k<70;k++){F x=far_(256,9);TREE_(x,fabsf(x+58)<40||fabsf(x-84)<26?in(12,20):in(5,11))}home(24,12,4.6f,wl[1],rf[0]);home(38,17,5.6f,c3(.26f,.075f,.045f),rf[1]);for(int k=0;k<12;k++)TREE_(in(8,56),in(4,7))}
    for(int k=0;k<240;k++)shrub(far_(256,4),G+in(-.5f,.3f),in(.8f,2.f),k%6==0?rust:mulc(moss,in(.6f,1.1f)),.15f,220);
    out(v?"lejos_b":"lejos_a");}
static void hills(void){   // las lomas, a 260 m: bosque, prados en la ladera y alguna luz
    layer(1024,-8);C fir=c3(.050f,.090f,.066f);for(int r=0;r<3;r++){F top[3]={52,30,13},amp[3]={34,24,12};for(int i=0;i<W;i++){F u=(F)i/W;int per=4+r*3;F t=G+top[r]+amp[r]*(fbm(u*per,r*7.7f+2,per)-.47f)*2;for(int y=(baseY+(F)H/ppm-t)*ppm;y<H;y++){if(y<0)continue;F yy=baseY+(H-y)/ppm,m=fbm(u*42,yy*.055f+r*9,42),f=noise(u*900,yy*.7f,900);C g=m>.50f?mulc(c3(.155f,.175f,.060f),.75f+.5f*f):mulc(fir,.6f+.9f*f);put(i,y,mulc(mixc(g,c3(.16f,.20f,.22f),(2-r)*.16f),.8f+.3f*cl((yy-t+16)/16,0,1)),1);}}
        for(int k=0;k<(r==2?1500:2300);k++){F x=in(-512,512),u=(x+512)/1024;int per=4+r*3;F t=G+top[r]+amp[r]*(fbm(u*per,r*7.7f+2,per)-.47f)*2,y=t-powf(rnd(),1.7f)*(r==2?16:26)-1;if(y<G-6||fbm(u*42,y*.055f+r*9,42)>.52f)continue;F h=in(7,13);C g=k%9==0?c3(.36f,.16f,.045f):k%7==0?c3(.38f,.25f,.06f):mulc(fir,in(.7f,1.25f));g=mixc(g,c3(.16f,.20f,.22f),(2-r)*.16f);for(int i=0;i<26;i++){F q=rnd(),w=(1-q)*h*.22f;dab(x+in(-w,w),y+q*h,h*.055f,h*.030f,in(-.6f,.6f),mulc(g,(.45f+.7f*q)*in(.7f,1.3f)));}}
        if(r)for(int k=0;k<9;k++){F x=in(-512,512),u=(x+512)/1024;int per=4+r*3;F t=G+top[r]+amp[r]*(fbm(u*per,r*7.7f+2,per)-.47f)*2;glow(x,G+(t-G)*in(.25f,.8f),.7f,in(5,12));}}
    out("lomas");}
static F ridge(F x,F y,int per){F a=.5f,s=0;for(int i=0;i<7;i++){F n=1-fabsf(noise(x,y,per)*2-1);s+=a*n*n;x*=2;y*=2;per*=2;y+=5.1f;a*=.5f;}return s;}
static void mounts(void){   // la cordillera, en ángulos: 180° a lo ancho, de −1,5° a 21° de alto
    layer(180,-1.5f);for(int r=0;r<2;r++)for(int i=0;i<W;i++){F u=(F)i/W;int per=r?9:6;F t=(r?1.2f:4.5f)+(r?8.5f:13.f)*powf(ridge(u*per,r*3.3f+1.7f,per),1.25f);for(int y=(baseY+(F)H/ppm-t)*ppm;y<H;y++){if(y<0)continue;F e=baseY+(H-y)/ppm,d=t-e;
        // la pendiente: hacia dónde baja cada filo, para que unas caras den al sol y otras no
        F n=ridge(u*per*3.1f+d*.05f,e*.30f+r*4,per*3),n2=ridge((u+.0016f)*per*3.1f+d*.05f,e*.30f+r*4,per*3),s=cl(.5f+(n-n2)*5.5f,0,1),line=(r?7.6f:7.0f)+2.4f*(fbm(u*30,e*.4f,30)-.5f)*2,snow=cl((e-line)*.75f+(n-.45f)*3.2f,0,1);
        C rock=mulc(c3(.115f,.115f,.125f),.45f+1.1f*s),ice=mulc(c3(.60f,.63f,.68f),.40f+.72f*s),low=mulc(c3(.060f,.085f,.070f),.6f+.7f*s);C c=mixc(mixc(low,rock,cl((e-3.2f)*.5f,0,1)),ice,snow);put(i,y,c,1);}}
    out("montes");}
static void floor_(void){   // el suelo: RGB, el pasto de cerca (24 m); A, manchas grandes. Y las nubes: R, cuánto tapan; G, estrellas
    int N=1024;uint8_t*o=malloc(N*N*4);for(int y=0;y<N;y++)for(int x=0;x<N;x++){F u=(F)x/N,w=(F)y/N,a=0,b=0,am=.5f;int per=6;F X=u*6,Y=w*6;
            #define N2(x_,y_,p_) ({int i_=floorf(x_),j_=floorf(y_);F fu=(x_)-i_,fw=(y_)-j_;fu=fu*fu*(3-2*fu);fw=fw*fw*(3-2*fw);mix(mix(h2((i_%(p_)+(p_))%(p_),(j_%(p_)+(p_))%(p_)),h2(((i_+1)%(p_)+(p_))%(p_),(j_%(p_)+(p_))%(p_)),fu),mix(h2((i_%(p_)+(p_))%(p_),((j_+1)%(p_)+(p_))%(p_)),h2(((i_+1)%(p_)+(p_))%(p_),((j_+1)%(p_)+(p_))%(p_)),fu),fw);})
            for(int i=0;i<7;i++){a+=am*N2(X,Y,per);X*=2;Y*=2;per*=2;am*=.6f;}a/=1.22f;X=u*4;Y=w*4;per=4;am=.5f;for(int i=0;i<6;i++){b+=am*N2(X,Y,per);X*=2;Y*=2;per*=2;am*=.5f;}
            F t=cl((a-.35f)*2.6f,0,1);C c=mixc(c3(.070f,.100f,.030f),c3(.205f,.215f,.072f),t);c=mixc(c,c3(.36f,.26f,.095f),cl((b-.50f)*3.5f,0,1)*.75f);uint8_t*p=o+(y*N+x)*4;p[0]=sqrtf(c.r)*255;p[1]=sqrtf(c.g)*255;p[2]=sqrtf(c.b)*255;p[3]=cl(b,0,1)*255;}
    for(int k=0;k<9000;k++){int x=rnd()*N,y=rnd()*N,q=k%3;static const C F_[3]={{.60f,.38f,.06f},{.55f,.50f,.42f},{.48f,.17f,.06f}};for(int j=0;j<2;j++)for(int i=0;i<2;i++){uint8_t*p=o+(((y+j)%N)*N+(x+i)%N)*4;p[0]=sqrtf(F_[q].r)*255;p[1]=sqrtf(F_[q].g)*255;p[2]=sqrtf(F_[q].b)*255;}}
    char b[512];snprintf(b,512,"%s/suelo.cruda",dir);FILE*f=fopen(b,"wb");fwrite(o,4,N*N,f);fclose(f);
    memset(o,0,N*N*4);for(int y=0;y<N;y++)for(int x=0;x<N;x++){F u=(F)x/N,w=(F)y/N,X=u*5,Y=w*5,a=0,am=.5f,q=0;int per=5;F wx=N2(u*6+3,w*6,6)*.18f;(void)wx;for(int i=0;i<8;i++){a+=am*N2(X,Y,per);q+=am;X*=2;Y*=2;per*=2;am*=.55f;}o[(y*N+x)*4]=cl(a/q,0,1)*255;o[(y*N+x)*4+3]=255;}
    for(int k=0;k<1500;k++){F x=rnd()*N,y=rnd()*N,m=powf(rnd(),5);for(int j=-2;j<=2;j++)for(int i=-2;i<=2;i++){int X=((int)x+i+N)%N,Y=((int)y+j+N)%N;F d=hypotf((int)x+i-x,(int)y+j-y);uint8_t*p=o+(Y*N+X)*4+1;*p=fmaxf(*p,cl(1.25f-d*.85f,0,1)*(.10f+.90f*m)*255);}}
    snprintf(b,512,"%s/nubes.cruda",dir);f=fopen(b,"wb");fwrite(o,4,N*N,f);fclose(f);free(o);}
int main(int c,char**a){(void)c;dir=a[1];im=malloc((size_t)W*H*16);em=malloc((size_t)W*H*4);lit=calloc((size_t)(W/S)*(H/S),4);
    for(int v=0;v<2;v++){rs=11+v;near_(v);rs=21+v;middle(v);rs=31+v;distant(v);}hills();mounts();floor_();return 0;}
