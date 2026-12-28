// Cueva: el valle que se ve desde la boca. Lago, paredones, bosque y montañas; para cada punto, desde y hasta qué hora le da el sol.
// Metros; +z al frente, +x a la derecha, el piso de la gruta en 0. Uso: valle CARPETA      (-DFW=2048 -DFH=640: borrador)
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265358979
#define THREADS 2
#ifndef FW
#define FW 4096
#define FH 1280
#endif
#define LAKE -62.
static double cl(double x,double a,double b){return x<a?a:x>b?b:x;}
static double ss(double a,double b,double x){x=cl((x-a)/(b-a),0,1);return x*x*(3-2*x);}
static double mix(double a,double b,double t){return a+(b-a)*t;}
static double smax(double a,double b,double k){double h=cl(.5+.5*(a-b)/k,0,1);return mix(b,a,h)+k*h*(1-h);}
static double hash(int x,int y){uint32_t h=(uint32_t)x*374761393u+(uint32_t)y*668265263u;h=(h^(h>>13))*1274126177u;return ((h^(h>>16))&0xffffff)/16777215.;}
static double noise(double x,double y){
    double fx=floor(x),fy=floor(y);int i=(int)fx,j=(int)fy;x-=fx;y-=fy;
    double u=x*x*x*(x*(x*6-15)+10),v=y*y*y*(y*(y*6-15)+10);
    return 2*mix(mix(hash(i,j),hash(i+1,j),u),mix(hash(i,j+1),hash(i+1,j+1),u),v)-1;
}
static double fbm(double x,double y,int n){double s=0,a=.5;for(;n--;){s+=a*noise(x,y);double t=x*1.62-y*1.18+7.3;y=x*1.18+y*1.62-3.1;x=t;a*=.5;}return s;}
static double ridge(double x,double y,int n){double s=0,a=.55,w=1;for(;n--;){double q=1-fabs(noise(x,y));q*=q;q*=w;w=cl(q*1.7,0,1);s+=a*q;double t=x*1.66-y*1.22+4.3;y=x*1.22+y*1.66-9.1;x=t;a*=.5;}return s;}
// El lago: un corredor que dobla a la izquierda, hacia donde se pone el sol. {z, centro, medio ancho}
static const double PATH[][3]={{-400,0,250},{0,0,300},{420,30,330},{900,-60,300},{1500,-330,250},{2300,-760,300},{3300,-1270,330},{4600,-1700,360},{6200,-2150,260},{7200,-2400,60}};
#define NP (int)(sizeof PATH/sizeof *PATH)
// El río: baja de la nieve por su propio cañón, a los saltos, y cae al lago. {metros desde el borde de la cascada, alto del lecho}
#define RIVER .452
#define LIP 880.
static const double BED[][2]={{0,58},{70,63},{84,94},{210,104},{226,142},{430,170},{452,226},{700,268},{730,345},{1050,440},{1120,560},{1700,820},{2600,1330},{3700,1950}};
#define NBED (int)(sizeof BED/sizeof *BED)
static double bed(double s){int i=0;while(i<NBED-2&&s>BED[i+1][0])i++;return mix(BED[i][1],BED[i+1][1],cl((s-BED[i][0])/(BED[i+1][0]-BED[i][0]),0,1));}
static double bend(double s){return ss(15,160,s)*(13*sin(s/74.)+8*sin(s/33.+1));}
static double along(double x,double z,double *l){*l=x*cos(RIVER)-z*sin(RIVER);return x*sin(RIVER)+z*cos(RIVER)-LIP;}
static double shore(double x,double z){
    int i=0;while(i<NP-2&&z>PATH[i+1][0])i++;double t=cl((z-PATH[i][0])/(PATH[i+1][0]-PATH[i][0]),0,1);t=t*t*(3-2*t);
    double c=mix(PATH[i][1],PATH[i+1][1],t),w=mix(PATH[i][2],PATH[i+1][2],t),d=(fabs(x-c)-w)*.9;
    d=smax(d,(z-7100)*.8,120);
    {double l,s=along(x,z,&l);if(fabs(s)<400)d-=52*exp(-l*l/(105.*105.));}   // (la bahía donde cae el río)
    if(z<140) d=smax(d,(52-z)*.9+5*noise(x/22,3),30);
    return d+70*fbm(x/330,z/330,3)+13*noise(x/47,z/47)+4*noise(x/13,z/13);
}
// Cumbres {azimut en grados, distancia, alto, radio}, torres de piedra en el agua {x, z, radio, alto} y cascadas {x, z, ancho}
static const double PEAK[][4]={{8,8600,3500,3500},{15.5,9400,2500,2500},{-1.5,9900,2300,2500},{21,7600,2300,2300},{31,6400,2200,2300},{41,5200,1900,2000},{-9,14000,2500,3000},{-27,8800,2500,2600},{-35,6900,2200,2300},{-46,5200,1900,2000},{-60,4400,1500,1900},{56,4300,1700,1900},{74,3800,1400,1800},{-78,3900,1300,1800},{-18,17000,2300,3300},{26.5,4700,2350,2300}};
#define NK (int)(sizeof PEAK/sizeof *PEAK)
static const double TOWER[][4]={{-205,560,46,128},{-262,600,30,86},{-150,628,20,52},{118,980,42,116},{70,1010,24,60},{-420,1180,60,170},{-350,1240,30,84},{-300,1560,44,120},{-690,2000,70,190},{96,520,16,36}};
#define NW_ (int)(sizeof TOWER/sizeof *TOWER)
static double ground(double x,double z,double *cliffy){
    double d=shore(x,z),h=LAKE-14*ss(0,-60,d),k=0;
    if(d>0){
        // laderas y paredones: franjas verticales con repisas
        double big=ss(-.32,.22,fbm(x/820+3,z/820,2)+.42*ss(150,500,z)*ss(1500,900,z)*(x>0)+.12);
        double wob=26*fbm(x/95,z/95,3)+9*fabs(noise(x/21,z/21)),e=d+wob;
        double top=(150+130*fbm(x/420,z/420+7,3))*big,st=.50*ss(6,24,e)+.28*ss(58,82,e)+.22*ss(130,165,e);
        h=LAKE+.30*fmin(d,26)+st*top+.23*fmax(0,d-8)*(1-.55*big)+34*ss(40,500,d)*fbm(x/260,z/260,4);
        h+=ss(260,2400,d)*(420*ridge(x/1500,z/1500,5)-60);
        k=big;
    }
    double r=hypot(x,z);
    if(r>1900) for(int i=0;i<NK;i++){const double *p=PEAK[i];double a=p[0]*PI/180,X=x-sin(a)*p[1],Z=z-cos(a)*p[1],q=hypot(X,Z)/p[3];if(q>1.25)continue;
        double w=.20*fbm(x/1100+i,z/1100,4);q=fmax(0,q+w*ss(0,.4,q));
        // aristas que bajan de la cumbre y se abren, con valles entre medio
        double an=atan2(X,Z),wx=260*fbm(X/900,Z/900+i,4),ar=0;for(int e=0;e<2;e++){double f=e?7.:3.,g=fabs(sin(an*f*.5+i*1.7+e+(e?1.7:.9)*fbm(X/1300+e*5,Z/1300,3)));ar+=(1-g)*(e?.35:.65);}
        double body=pow(fmax(0,1-sqrt(q*q+.0016)),1.22),rg=ridge((X+wx)/1250+i*3.1,(Z-wx)/1250,7);
        double y=p[2]*(body*(1-ss(0,.30,q)*(.42-.36*ar))+.40*body*ss(.02,.26,q)*(rg-.38)+.05*(rg-.5)*ss(1.1,.6,q))+LAKE;
        y+=p[2]*.075*(1-body)*body*4*(ridge(X/330,Z/330,5)-.4);
        h=smax(h,y,60);if(y>h-60)k=1;}
    // la montaña donde está la gruta
    h=fmax(h,z<6?ss(6,-10,z)*30+fmin(620,fmax(0,-z)*1.5):-1e9);
    if(d<40) for(int i=0;i<NW_;i++){const double *p=TOWER[i];double X=x-p[0],Z=z-p[1],R=hypot(X,Z);if(R>p[2]*2.2)continue;
        double q=R/p[2]+.24*fbm(X/(p[2]*.8)+i,Z/(p[2]*.8),4)+.10*fabs(noise(X/6,Z/6))+.05*noise(X/2.7,Z/2.7),y=LAKE-6+5.6*ss(1.42,1.0,q)+(p[3]+6)*(.60*ss(1.02,.80,q)+.40*pow(fmax(0,1-q),.55))+3*noise(X/9,Z/9);if(y>h){h=y;k=1;}}
    {   // el cañón: paredes en V alrededor del lecho, y un anfiteatro de roca donde cae
        double l,s=along(x,z,&l);
        if(s>-120&&s<3700&&fabs(l)<420){
            // (los saltos son solo del lecho: las laderas suben parejas, con sus propias rocas)
            double L=fabs(l-bend(s)),S=fmax(0,s+55*fbm(x/90,z/90,3)*ss(15,70,L)),even=(bed(fmax(0,S-130))+bed(S)+bed(S+130)+bed(S+260))/4,
                V=mix(bed(fmax(0,s)),even-14,ss(9,46,L))+pow(fmax(0,L-7)/58,1.3)*52+(30*fbm(x/62,z/62,4)+9*fabs(noise(x/17,z/17)))*ss(8,55,L),cap=mix(118+34*fbm(x/70,z/70,3),4000,ss(60,420,s));
            double q=cl(L/80,0,1.4),face=ss(-7,5,s+20*q*q-4*noise(l/9,3)),T=mix(LAKE-9,fmin(V,cap),face);
            double w=ss(150+.09*fmax(0,s),75,fabs(l-bend(s)));h=mix(h,T,w);if(w>.3)k=1;}}
    *cliffy=k;return h;
}
// Grillas anidadas: lo cercano más fino. Alto, y de qué es cada punto (0 agua, 1 roca, 2 pasto, 3 árbol, 4 nieve)
#define G 4096
static const double CELL[3]={.6,2.,8.},OX[3]={0,0,0},OZ[3]={1270,2600,6400};
static float *grid[3],*bare;static uint8_t *mat[3];
static double look(double x,double z){
    for(int l=0;l<3;l++){double u=(x-OX[l])/CELL[l]+G/2,v=(z-OZ[l])/CELL[l]+G/2;
        if(u>=1&&v>=1&&u<G-2&&v<G-2){int i=(int)u,j=(int)v;u-=i;v-=j;const float *g=grid[l]+(size_t)j*G+i;return mix(mix(g[0],g[1],u),mix(g[G],g[G+1],u),v);}}
    return -200;
}
static int what(double x,double z){for(int l=0;l<3;l++){int i=lrint((x-OX[l])/CELL[l]+G/2),j=lrint((z-OZ[l])/CELL[l]+G/2);if(i>=0&&j>=0&&i<G&&j<G)return mat[l][(size_t)j*G+i];}return 0;}
static int lev;
static void rowBare(int j){for(int i=0;i<G;i++){double k;size_t at=(size_t)j*G+i;double h=ground(OX[lev]+(i-G/2)*CELL[lev],OZ[lev]+(j-G/2)*CELL[lev],&k);bare[at]=h;mat[lev][at]=k*200;}}
static void rowTree(int j){double c=CELL[lev];for(int i=0;i<G;i++){size_t at=(size_t)j*G+i;double x=OX[lev]+(i-G/2)*c,z=OZ[lev]+(j-G/2)*c,h=bare[at],best=h;int m;
    int a=i>0&&i<G-1&&j>0&&j<G-1;double sx=a?(bare[at+1]-bare[at-1])/(2*c):0,sz=a?(bare[at+G]-bare[at-G])/(2*c):0,sl=hypot(sx,sz);
    // piedras caídas en la orilla: el agua no corta la roca con una línea recta
    if(h>LAKE-4.5&&h<LAKE+3&&lev<2) for(int e=0;e<2;e++){double cell=e?2.6:6.;int ci=floor(x/cell),cj=floor(z/cell);for(int q=-1;q<=1;q++)for(int p=-1;p<=1;p++){int I=ci+p,J=cj+q;if(hash(I+e*50,J)>.55)continue;
        double tx=(I+.2+.6*hash(J,I+9))*cell,tz=(J+.2+.6*hash(I+4,J))*cell,R=cell*(.25+.35*hash(I,J+31)),D=hypot(x-tx,z-tz)/R;if(D<1){double y=LAKE-.5*R+R*1.25*sqrt(1-D*D)*(.8+.3*noise(x*1.1,z*1.1));if(y>h){h=best=y;}}}}
    if(h<=LAKE+.02){grid[lev][at]=LAKE;mat[lev][at]=0;continue;}
    double snow=820+260*fbm(x/500,z/500,3);
    m=h>snow&&sl<1.05+.7*fbm(x/140,z/140,4)+(h-snow)/1500?4:sl>.82+.25*noise(x/30,z/30)?1:2;
    {double l,s=along(x,z,&l);if(s>2&&s<3500&&fabs(l-bend(s))<5.5+.0035*s){grid[lev][at]=h;mat[lev][at]=5;continue;}if(s>-60&&s<900&&fabs(l-bend(s))<13)m=1;}
    // el bosque: cada pino en su lugar, con pisos de ramas
    const double cell=6.4;int ci=floor(x/cell),cj=floor(z/cell);
    if(h<760&&h>LAKE+1.5) for(int q=-1;q<=1;q++)for(int p=-1;p<=1;p++){int I=ci+p,J=cj+q;double tx=(I+.15+.7*hash(I,J))*cell,tz=(J+.15+.7*hash(J+77,I))*cell;
        double L_,S_=along(tx,tz,&L_);if(S_>-40&&S_<2500&&fabs(L_-bend(S_))<17+.004*fmax(0,S_))continue;double dense=fbm(tx/170+9,tz/170,3)+.30-.0007*fmax(0,h-250);if(hash(I*3+1,J*5)>ss(-.22,.22,dense)*.96)continue;
        int gi=lrint((tx-OX[lev])/c+G/2),gj=lrint((tz-OZ[lev])/c+G/2);if(gi<1||gj<1||gi>=G-1||gj>=G-1)continue;size_t g=(size_t)gj*G+gi;
        double s=hypot(bare[g+1]-bare[g-1],bare[g+G]-bare[g-G])/(2*c),b=bare[g];if(s>1.15||b<LAKE+1.2)continue;
        double H=(9+13*hash(I+31,J+5)*(.6+.8*hash(J,I+3)))*(1-.35*ss(300,760,b)),R=.17*H+.7,D=hypot(x-tx,z-tz);if(D>R)continue;
        double y=b+H*(1-D/R)*(.93+.07*sin(D*5+H))-.4;if(y>best){best=y;m=3;}}
    grid[lev][at]=best;mat[lev][at]=m;}}
#define AZ -.30
static void sunDir(double s,double *d){double t=s*PI,e=62*PI/180,c=-cos(t),k=sin(t);d[0]=c*sin(AZ)+k*cos(e)*cos(AZ);d[1]=k*sin(e);d[2]=c*cos(AZ)-k*cos(e)*sin(AZ);}
#define NT 80
static double ST[NT][3],SL[NT];
static void light(double x,double y,double z,double step,double *rise,double *set,double *ao){
    double m[NT],open=0;
    for(int k=0;k<NT;k++){double hor=-1;for(double t=step;t<16000;t*=1.13){double h=(look(x+ST[k][0]*t,z+ST[k][2]*t)-y)/t;if(h>hor)hor=h;if(hor>SL[k]+.25)break;}m[k]=SL[k]-hor;}
    // el tramo más largo con sol
    int bi=-1,bn=0;for(int k=0;k<NT;){if(m[k]<=0){k++;continue;}int c=k;while(k<NT&&m[k]>0)k++;if(k-c>bn){bn=k-c;bi=c;}}
    if(bi<0){*rise=*set=.5;}else{int e=bi+bn-1;*rise=bi?(bi-1+(0-m[bi-1])/(m[bi]-m[bi-1]+1e-9)+.5)/NT:-.02;*set=e<NT-1?(e+m[e]/(m[e]-m[e+1]+1e-9)+.5)/NT:1.02;}
    for(int k=0;k<12;k++){double a=k*PI/6,hor=0;for(double t=step*1.5;t<900;t*=1.7){double h=(look(x+sin(a)*t,z+cos(a)*t)-y)/t;if(h>hor)hor=h;}open+=1/(1+hor*hor);}
    *ao=open/12;
}
static void normal(double x,double z,double e,double *n){double a=look(x+e,z)-look(x-e,z),b=look(x,z+e)-look(x,z-e);n[0]=-a/(2*e);n[1]=1;n[2]=-b/(2*e);double l=sqrt(n[0]*n[0]+1+n[2]*n[2]);for(int k=0;k<3;k++)n[k]/=l;}
// La imagen: 168° de azimut × seno de la elevación, con más filas donde hay más para ver (el shader usa los mismos tramos)
#define SPAN 2.9321531
static const double RY[6]={-.80,-.36,-.14,0,.34,.62},RV[6]={0,.07,.19,.53,.89,1};   // (la mayor parte de las filas, al pie de las torres: la orilla se ve casi de canto)
static double rowY(double q){int k=0;while(k<4&&q>RV[k+1])k++;return RY[k]+(RY[k+1]-RY[k])*(q-RV[k])/(RV[k+1]-RV[k]);}
static double yRow(double y){int k=0;while(k<4&&y>RY[k+1])k++;return RV[k]+(RV[k+1]-RV[k])*(y-RY[k])/(RY[k+1]-RY[k]);}
#define NEAR 60.
#define DEEP 24000.
static uint32_t *lightOut;static uint8_t *shapeOut;static uint16_t *colorOut,*horizon;
static void paint(int m,double x,double h,double z,double ny,double *c){
    double a=fbm(x/60,z/60,4),b=noise(x/7,z/7+h/9),s=.5+.5*noise((h+6*noise(x/60,z/60))/6.5,2)*.6+.25*noise(h/1.9,7);
    const double rk[3]={.36,.335,.30},rd[3]={.215,.20,.185},gr[3]={.105,.150,.045},gd[3]={.20,.185,.075},t0[3]={.022,.048,.022},t1[3]={.060,.092,.030},sn[3]={.80,.84,.90};
    for(int k=0;k<3;k++){
        double rock=mix(rd[k],rk[k],cl(.5*s+.45+.55*a+.12*b,0,1));
        c[k]=m==5?.74+.05*k:m==4?mix(rock,sn[k],ss(.42,.62,ny+.1*b)):m==1?rock:m==2?mix(gr[k],gd[k],cl(.5+1.1*a+.2*b,0,1)):m==3?0:.02;
    }
    if(m==3){double t=hash(floor(x/6.4),floor(z/6.4)),g=cl(.35+.8*a+.5*(t-.5),0,1);for(int k=0;k<3;k++)c[k]=mix(t0[k],t1[k],g);if(t>.90&&h<420){c[0]=.17;c[1]=.115;c[2]=.025;}}
    // (mojado: la roca se oscurece al ras del agua)
    if(m!=3&&m!=0&&m!=5){double w=ss(LAKE+3.4+1.5*b,LAKE+.6,h);for(int k=0;k<3;k++)c[k]*=1-.62*w;}
    if(m==1&&ny>.45){double g=ss(.45,.75,ny)*.6;for(int k=0;k<3;k++)c[k]=mix(c[k],gr[k],h<700?g:0);}
}
static int farAt(double a,double y,double *o,int full){ // desde, hasta, cielo, normal x z, color, distancia, agua
    double q=sqrt(1-y*y),dx=q*sin(a),dz=q*cos(a),eye=1.6,t=NEAR,prev=t;int hit=0;
    for(;t<DEEP;){double g=eye+y*t-look(dx*t,dz*t);if(g<0){hit=1;break;}prev=t;t+=fmax(t*.0009,fmin(g*.38,t*.005));if(y>0&&eye+y*t>3500)break;}
    if(!hit)return 0;
    for(int b=0;b<10;b++){double c=.5*(prev+t);if(eye+y*c<look(dx*c,dz*c))t=c;else prev=c;}
    double x=dx*t,z=dz*t,h=look(x,z),n[3];int m=what(x,z);
    if(h<=LAKE+.05){m=0;n[0]=n[2]=0;n[1]=1;}else {if(!m)m=1;normal(x,z,fmax(m==3?.7:.8,t*.0006),n);}
    if(full)light(x,h+.4+t*.0005,z,fmax(1.2,t*.0022),o,o+1,o+2);
    o[3]=n[0];o[4]=n[2];paint(m,x,h,z,n[1],o+5);o[8]=log(t/NEAR)/log(DEEP/NEAR);o[9]=0;
    // agua: 128 lejos de la orilla, 255 en la orilla (para la espuma). El río: 60
    if(m==5)o[9]=60/255.;
    else if(m==0){double near=16;for(double r=.8;r<16&&near>15;r*=1.35)for(int k=0;k<8;k++)if(look(x+r*sin(k*PI/4),z+r*cos(k*PI/4))>LAKE+.05){near=r;break;}o[9]=(136+119*(1-cl(near/14,0,1)))/255.;}
    return 1;}
static void rowFar(int j){static const double SUB[4][2]={{.125,.625},{.625,.875},{.375,.125},{.875,.375}};
    for(int i=0;i<FW;i++){double s[10]={0},o[10];int n=0,nl=0;
        for(int k=0;k<4;k++){int full=k<2||!nl;if(farAt(((i+SUB[k][0])/FW-.5)*SPAN,rowY((j+SUB[k][1])/FH),o,full)){n++;nl+=full;for(int e=full?0:3;e<10;e++)s[e]+=o[e];}}
        size_t k=(size_t)j*FW+i;uint8_t *p=shapeOut+k*4;
        if(!n){lightOut[k]=1023u<<10|1023u<<20;p[0]=p[1]=128;p[2]=255;p[3]=0;colorOut[k]=0x4208;continue;}
        for(int e=0;e<10;e++)s[e]/=e<3?nl:n;
        uint32_t A=cl(.05+.9*s[0],0,1)*1023+.5,B=cl(.05+.9*s[1],0,1)*1023+.5,C=cl(s[2],0,1)*1023+.5;lightOut[k]=A|B<<10|C<<20|3u<<30;
        p[0]=cl(s[3]*.5+.5,0,1)*255+.5;p[1]=cl(s[4]*.5+.5,0,1)*255+.5;p[2]=cl(s[8],0,1)*255+.5;p[3]=s[9]*255+.5;
        // (color en raíz cuadrada: los verdes oscuros no salen en escalones)
        int r=sqrt(cl(s[5],0,1))*31+hash(i,j),g=sqrt(cl(s[6],0,1))*63+hash(j,i),b=sqrt(cl(s[7],0,1))*31+hash(i+9,j);colorOut[k]=(r>31?31:r)<<11|(g>63?63:g)<<5|(b>31?31:b);}}
static int next,total;static void(*job)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void *work(void *u){(void)u;for(;;){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);if(j>=total)return 0;job(j);}}
static void run(void(*f)(int),int n){job=f;total=n;next=0;pthread_t t[THREADS];for(int i=0;i<THREADS;i++)pthread_create(t+i,0,work,0);for(int i=0;i<THREADS;i++)pthread_join(t[i],0);}
static void save(const char *d,const char *n,const void *p,size_t s){char b[512];snprintf(b,512,"%s/%s",d,n);FILE *f=fopen(b,"wb");fwrite(p,1,s,f);fclose(f);}
int main(int c,char **a){(void)c;
    for(int k=0;k<NT;k++){sunDir((k+.5)/NT,ST[k]);double l=hypot(ST[k][0],ST[k][2]);SL[k]=ST[k][1]/l;ST[k][0]/=l;ST[k][2]/=l;}
    bare=malloc((size_t)G*G*4);for(lev=0;lev<3;lev++){grid[lev]=malloc((size_t)G*G*4);mat[lev]=malloc((size_t)G*G);run(rowBare,G);run(rowTree,G);}
    fprintf(stderr,"terreno listo\n");
    // dónde quedan los saltos del río, para el shader: azimut, seno de abajo y de arriba, medio ancho; y a qué distancia
    for(int i=0;i<NBED-1;i++){double s0=BED[i][0],s1=BED[i+1][0],y0=i?BED[i][1]:LAKE,y1=i?BED[i+1][1]:BED[0][1];if(i&&(y1-y0)/(s1-s0)<1)continue;if(!i)s0=s1=0;
        double D=LIP+s0,r=RIVER+atan(bend(s1)/D);fprintf(stderr,"salto: a %.0f m, vec4(%.4f,%.4f,%.4f,%.4f)\n",D,r,(y0-1.6)/hypot(D,y0-1.6),(y1-1.6)/hypot(LIP+s1,y1-1.6),(i?7.5:11.)/D);}
    lightOut=malloc((size_t)FW*FH*4);shapeOut=malloc((size_t)FW*FH*4);colorOut=malloc((size_t)FW*FH*2);horizon=malloc(FW*2);
    run(rowFar,FH);
    for(int i=0;i<FW;i++){double az=((i+.5)/FW-.5)*SPAN,best=-1;for(double t=NEAR;t<DEEP;t*=1.0009){double g=(look(sin(az)*t,cos(az)*t)-1.6)/t;if(g>best)best=g;}horizon[i]=cl(yRow(best/sqrt(1+best*best)),0,1)*65535;}
    save(a[1],"cueva_valle_luz",lightOut,(size_t)FW*FH*4);save(a[1],"cueva_valle",shapeOut,(size_t)FW*FH*4);save(a[1],"cueva_valle_color",colorOut,(size_t)FW*FH*2);save(a[1],"cueva_horizonte",horizon,FW*2);
    return 0;}
