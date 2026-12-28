// Siroco: esculpe el desierto y hornea lo que el visor necesita para iluminarlo a cualquier hora.
// Metros; +z al frente, +x a la derecha, el piso donde estás en 0. Uso: terreno CARPETA [vista]
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265358979
#define THREADS 2
static double cl(double x,double a,double b){return x<a?a:x>b?b:x;}
static double ss(double a,double b,double x){x=cl((x-a)/(b-a),0,1);return x*x*(3-2*x);}
static double mix(double a,double b,double t){return a+(b-a)*t;}
static double smax(double a,double b,double k){double h=cl(.5+.5*(a-b)/k,0,1);return mix(b,a,h)+k*h*(1-h);}
static double hash(int x,int y){uint32_t h=(uint32_t)x*374761393u+(uint32_t)y*668265263u;h=(h^(h>>13))*1274126177u;return ((h^(h>>16))&0xffffff)/16777215.;}
static double noise(double x,double y){ // -1..1
    double fx=floor(x),fy=floor(y);int i=(int)fx,j=(int)fy;x-=fx;y-=fy;
    double u=x*x*x*(x*(x*6-15)+10),v=y*y*y*(y*(y*6-15)+10);
    return 2*mix(mix(hash(i,j),hash(i+1,j),u),mix(hash(i,j+1),hash(i+1,j+1),u),v)-1;
}
static double fbm(double x,double y,int n){double s=0,a=.5;for(;n--;){s+=a*noise(x,y);double t=x*1.62-y*1.18+7.3;y=x*1.18+y*1.62-3.1;x=t;a*=.5;}return s;}
// Una familia de dunas: cara de barlovento larga y suave, cresta filosa y cara de sotavento en su ángulo de reposo
static double dunes(double x,double z,double dir,double L,double H,double wav,int seed){
    double c=cos(dir),s=sin(dir),a=x*s+z*c,t=x*c-z*s;
    double w=wav*L*(.62*noise(t/(L*2.1)+seed,a/(L*4.5))+.27*noise(t/(L*.83)-seed,a/(L*2.6)+4.)+.012*noise(t/(L*.24),a/(L*.9)+seed));
    double p=(a+w)/L+seed*.37,k=floor(p),f=p-k,crest=.76;
    double amp=.42+.58*ss(-.6,.6,noise(t/(L*3.1)+k*5.71,k*3.3+seed));
    double y;
    if(f<crest){double q=f/crest;y=q*q*(1.9-.9*q);y=mix(y,q,.22);}
    else {double q=1-(f-crest)/(1-crest);y=q<.18?q*q/.36+.0:q-.09;y/=.91;}
    return H*amp*y;
}
// Monolitos de arenisca: {azimut en grados, distancia, alto, medio ancho, medio fondo, giro}
static const double ROCKS[][6]={
    {4.5,6100,1080,520,400,.3},{8.6,5700,900,105,90,.2},{-1.6,7300,760,460,380,1.1},{33,4900,1120,430,520,-.4},{27.3,5300,860,88,74,.5},{39.5,6300,840,620,420,.5},{45.5,4300,470,190,220,.2},
    {-23.5,3700,900,330,300,.7},{-18.6,3500,700,80,66,.1},{-30.5,4700,980,540,380,-.2},{-13,8600,1050,900,500,.1},{-45,6600,760,760,420,.4},{-62,4600,820,280,400,.9},{-55.5,4300,640,78,84,.4},
    {63,3900,820,300,260,.1},{57.6,3700,560,74,60,.3},{74,5200,980,640,430,.8},{90,7400,900,900,460,-.3},{108,4300,640,340,280,.4},{128,6100,900,640,520,1.},
    {150,3900,520,210,240,.1},{163,6800,1000,780,460,.6},{186,5200,820,420,380,-.5},{205,8000,1100,1000,560,.2},{228,4200,680,300,340,.7},
    {246,6000,900,560,460,0},{268,7200,820,820,420,.3},{17.5,14500,1150,1500,700,.1},{-8,13800,1250,1100,700,.4},{54,12500,1150,1200,800,.2},{-36,12800,1000,1400,800,.6}};
#define NR (int)(sizeof ROCKS/sizeof *ROCKS)
static double rockAt(double x,double z,double base,double *mat){
    double best=-1e9;
    for(int i=0;i<NR;i++){
        const double *r=ROCKS[i];double az=r[0]*PI/180,X=x-sin(az)*r[1],Z=z-cos(az)*r[1];
        double lim=fmax(r[3],r[4])*2.+r[2];if(X*X+Z*Z>lim*lim) continue;
        double c=cos(r[5]),s=sin(r[5]),u=(X*c+Z*s),v=(-X*s+Z*c);
        double small=ss(60,300,fmin(r[3],r[4])),wob=(.16+.20*small)*fbm(X/(180+340*small)+i*3.7,Z/(180+340*small)-i,4)+.09*fbm(X/90,Z/90+i,3)*small;
        double q=pow(pow(fabs(u)/r[3],2.6)+pow(fabs(v)/r[4],2.6),1/2.6)+wob;
        double d=(q-1)*fmin(r[3],r[4]);                         // metros afuera del borde
        double flute=(6*fabs(noise(X/34+i,Z/34))+26*fabs(noise(X/120-i,Z/120)))*(.25+.75*small); d+=flute;
        // paredes en terrazas: tramos verticales y repisas
        double in=cl(-d/(30+80*small),0,1),st=0;const double cut[4]={.0,.10,.34,.72},rise[4]={.46,.27,.17,.10};
        for(int k=0;k<4;k++) st+=rise[k]*ss(cut[k],cut[k]+.055,in);
        double top=r[2]*(.80+.42*fbm(X/420-i,Z/420,4)*small+.10*(1-q));
        double cliff=base+st*top+7*noise(X/60,Z/60)*st;
        double talus=base+fmax(0,r[2]*.21*(1-cl((d+4)/(r[2]*.44),0,1)))*(.75+.4*fbm(X/160,Z/160,3)); // pedrero
        double h=d<30?fmax(cliff,talus):talus;
        if(h>best){best=h;}
    }
    if(best<-1e8){*mat=0;return base;}
    *mat=ss(3,26,best-base);
    return best>base?smax(best,base,9):base;
}
// La gran cresta en S que sale de tu lado y va hacia el sol
static const double SP[][3]={{-280,-800,-50},{-150,-430,-30},{-62,-200,-13},{-16,-60,-3},{5.5,-16,.2},{6.8,3,.25},{7.5,18,-1.6},{1,40,-5.5},{-7,66,-10},{-4,98,-14.5},{16,134,-18},{38,176,-21.5},{40,226,-24.5},{18,286,-28},{-8,350,-31},{4,440,-35},{50,560,-40},{150,900,-60}};
#define NS (int)(sizeof SP/sizeof *SP)
static double crest(double x,double z){
    double best=-1e9;
    for(int i=0;i<NS-1;i++){
        const double *p0=SP[i?i-1:0],*p1=SP[i],*p2=SP[i+1],*p3=SP[i+2<NS?i+2:NS-1];
        double mx=.5*(p1[0]+p2[0])-x,mz=.5*(p1[1]+p2[1])-z,len=hypot(p2[0]-p1[0],p2[1]-p1[1]);
        if(fmax(p1[2],p2[2])+2-.14*fmax(0,sqrt(mx*mx+mz*mz)-len)<best) continue;
        double px=0,pz=0,ph=0;
        for(int k=0;k<=14;k++){
            double t=k/14.,t2=t*t,t3=t2*t,c[3];
            for(int j=0;j<3;j++) c[j]=.5*(2*p1[j]+(p2[j]-p0[j])*t+(2*p0[j]-5*p1[j]+4*p2[j]-p3[j])*t2+(3*p1[j]-p0[j]-3*p2[j]+p3[j])*t3);
            if(k){double ex=c[0]-px,ez=c[1]-pz,l=ex*ex+ez*ez,w=cl(((x-px)*ex+(z-pz)*ez)/l,0,1),dx=x-px-w*ex,dz=z-pz-w*ez,d=sqrt(dx*dx+dz*dz);
                // derecha: cara de avalancha (32°); izquierda: suave
                double side=d>1e-6?((x-px)*ez-(z-pz)*ex)/(sqrt(l)*d):0,q=ss(-.75,.75,side);
                double left=(.20+.16*exp(-d/22))*d,right=.60*d-.0011*fmin(d*d,9e4)*.8;
                double h=mix(ph,c[2],w)-mix(left,right,q); if(h>best)best=h;}
            px=c[0];pz=c[1];ph=c[2];
        }
    }
    return best;
}
static double raw(double x,double z){
    double r=hypot(x,z),far=ss(700,2600,r);
    double h=-100,big=dunes(x,z,.42,390,62,.62,3);
    h+=big+dunes(x,z,.47,150,3.,.8,11)*(1-.6*far)*ss(34,8,big);
    h+=far*(dunes(x,z,.30,1450,205,.5,5)-70)+12*fbm(x/900,z/900,3);
    if(r<900) h=smax(h,crest(x,z),1.1);
    return h+dunes(x,z,.62,23,.55,.4,17)*(1-ss(40,130,r));
}
static double H0;
static double height(double x,double z,double *mat){
    double r=hypot(x,z),h=raw(x,z)-H0,m=0;
    // donde estás la arena baja y deja la repisa a la vista (rocas.py); atrás la tapa
    if(r<26){
        double flat=ss(13,3.,r),front=ss(-2.,1.6,z-.25*fabs(x));
        double in=-.05-.36*front*ss(0,2.6,r)-.42*ss(2.4,5.5,z)*front+.05*noise(x*.7,z*.7);
        h=mix(h,in-.13*fmax(0,z-2)*ss(13,3,r)*.6,flat);
    }
    if(r>1500){double k;h=rockAt(x,z,h,&k);m=fmax(m,k);}
    if(mat)*mat=m;
    return h;
}
// Grillas anidadas para las sombras
#define G 4096
static float *grid[4];static const double CELL[4]={.0625,.5,3,16};
static double look(double x,double z){
    for(int l=0;l<4;l++){double u=x/CELL[l]+G/2,v=z/CELL[l]+G/2;
        if(u>=1&&v>=1&&u<G-2&&v<G-2){int i=(int)u,j=(int)v;u-=i;v-=j;const float *g=grid[l]+j*G+i;
            return mix(mix(g[0],g[1],u),mix(g[G],g[G+1],u),v);}}
    return -80;
}
static float *rv;static uint32_t rn,rt_,*ri;
static void loadRocks(const char *dir){
    char b[512];snprintf(b,512,"%s/rocas.bin",dir);FILE *f=fopen(b,"rb");uint32_t n[2];if(!f||fread(n,4,2,f)!=2)exit(1);rn=n[0];rt_=n[1];
    rv=malloc(rn*44);ri=malloc(rt_*12);if(fread(rv,44,rn,f)!=rn||fread(ri,12,rt_,f)!=rt_)exit(1);fclose(f);
    // las piedras sueltas se apoyan (y se hunden un poco) en la arena
    for(uint32_t i=0;i<rn;i++){float *v=rv+i*11;if(v[10]>0){double low=1e9;for(int k=0;k<8;k++){double h=height(v[8]+sin(k*PI/4)*v[10]*.95,v[9]+cos(k*PI/4)*v[10]*.95,0);if(h<low)low=h;}v[1]+=low+v[10]*.40;}}
    float *g=grid[0];
    for(uint32_t t=0;t<rt_;t++){float *p[3];for(int k=0;k<3;k++)p[k]=rv+ri[t*3+k]*11;if(p[0][7]>0)continue;
        for(int a=0;a<=8;a++)for(int c=0;a+c<=8;c++){double w0=a/8.,w1=c/8.,w2=1-w0-w1,x=w0*p[0][0]+w1*p[1][0]+w2*p[2][0],y=w0*p[0][1]+w1*p[1][1]+w2*p[2][1],z=w0*p[0][2]+w1*p[1][2]+w2*p[2][2];
            int i=lrint(x/CELL[0])+G/2,j=lrint(z/CELL[0])+G/2;if(i>=0&&j>=0&&i<G&&j<G&&g[j*G+i]<y)g[j*G+i]=y;}}
}
// El recorrido del sol: se pone al frente, apenas a la derecha, y al mediodía llega a 62°
#define AZ .32
static void sunDir(double s,double *d){double t=s*PI,e=62*PI/180,c=-cos(t),k=sin(t);
    d[0]=c*sin(AZ)+k*cos(e)*cos(AZ);d[1]=k*sin(e);d[2]=c*cos(AZ)-k*cos(e)*sin(AZ);}
#define NT 80
static double ST[NT][3],SL[NT];
static void light(double x,double y,double z,double step,double *rise,double *set,double *ao){
    double m[NT],open=0;
    for(int k=0;k<NT;k++){
        double hor=-1;
        for(double t=step;t<16000;t*=1.115){double h=(look(x+ST[k][0]*t,z+ST[k][2]*t)-y)/t;if(h>hor)hor=h;if(hor>SL[k]+.25)break;}
        m[k]=SL[k]-hor;
    }
    int mid=NT/2;*rise=*set=.5;
    if(m[mid]>0||m[mid-1]>0||m[mid+1]>0){
        int a=mid;while(a>0&&(m[a-1]>0||(a>1&&m[a-2]>0&&0)))a--;*rise=a?(a-1+(0-m[a-1])/(m[a]-m[a-1]+1e-9)+.5)/NT:-.02;
        int b=mid;while(b<NT-1&&m[b+1]>0)b++;*set=b<NT-1?(b+m[b]/(m[b]-m[b+1]+1e-9)+.5)/NT:1.02;
    }
    for(int k=0;k<12;k++){double a=k*PI/6,hor=0;for(double t=step*1.5;t<900;t*=1.7){double h=(look(x+sin(a)*t,z+cos(a)*t)-y)/t;if(h>hor)hor=h;}open+=1/(1+hor*hor);}
    *ao=open/12;
}
static void normal(double x,double z,double e,double *n){double a=height(x+e,z,0)-height(x-e,z,0),b=height(x,z+e,0)-height(x,z-e,0);
    n[0]=-a/(2*e);n[1]=1;n[2]=-b/(2*e);double l=sqrt(n[0]*n[0]+1+n[2]*n[2]);for(int k=0;k<3;k++)n[k]/=l;}
static uint32_t pack(double a,double b,double c){uint32_t A=cl(a,0,1)*1023+.5,B=cl(b,0,1)*1023+.5,C=cl(c,0,1)*1023+.5;return A|B<<10|C<<20|3u<<30;}
// Texturas. Cerca: ángulo × log(radio). Lejos: azimut × seno de la elevación
#ifndef FW   // (-DFW=2048 -DFH=288 -DNW=1024 -DNH=512: borrador rápido)
#define NW 2048
#define NH 1024
#define FW 8192
#define FH 576
#endif
#define R0 .3
#define R1 260.
// (más filas en la franja donde están las dunas; el shader usa los mismos tres tramos)
static double rowY(double v){return v<.08?-.30+.18*v/.08:v<.51?-.12+.13*(v-.08)/.43:.01+.29*(v-.51)/.49;}
static double yRow(double y){return y<-.12?.08*(y+.30)/.18:y<.01?.08+.43*(y+.12)/.13:.51+.49*(y-.01)/.29;}
#define FAR 240.
static uint32_t *nearL,*farL;static uint8_t *nearN,*farN;static uint16_t *horizon;
static double rowR(double v){return R0*pow(R1/R0,v);}
static double strata(double x,double y,double z){double w=y+9*noise(x/210,z/210);return .5*noise(w/17,3.)+.3*noise(w/5.3,9.)+.2*noise(x/14,z/14);}
static void rowNear(int j){for(int i=0;i<NW;i++){
    double a=(i+.5)/NW*2*PI-PI,r=rowR((j+.5)/NH),x=r*sin(a),z=r*cos(a),m,h=height(x,z,&m),n[3],rise,set,ao;
    normal(x,z,fmax(.012,r*.004),n);rise=set=ao=0;
    // (cerca, cuatro muestras: el borde de las sombras de las rocas queda parejo)
    int many=r>1&&r<70?4:1;
    for(int k=0;k<many;k++){double b=many>1?((k&1)-.5)*.5:0,c=many>1?((k>>1)-.5)*.5:0,A=(i+.5+b*2)/NW*2*PI-PI,R=rowR((j+.5+c*2)/NH),X=R*sin(A),Z=R*cos(A),q[3];
        light(X,height(X,Z,0)+.012+r*.0012,Z,fmax(.07,r*.010),q,q+1,q+2);rise+=q[0]/many;set+=q[1]/many;ao+=q[2]/many;}
    int k=j*NW+i;nearL[k]=pack(.05+.9*rise,.05+.9*set,ao);uint8_t *p=nearN+k*4;
    p[0]=cl(n[0]*.5+.5,0,1)*255+.5;p[1]=cl(n[2]*.5+.5,0,1)*255+.5;p[2]=m*255;
    double tone=.5+.34*fbm(x/19,z/19,4)+.22*noise(x/2.3,z/2.3)*exp(-r/20);
    if(m>.02) tone=mix(tone,.5+.5*(.6*noise(h*13+.8*noise(x*.8,z*.8),5.)+.4*fbm(x*3,z*3,3)),m);
    p[3]=cl(tone,0,1)*255;}}
static int farAt(double a,double y,double *o){   // desde, hasta, cielo, normal x y z, tono, distancia
    double q=sqrt(1-y*y),dx=q*sin(a),dz=q*cos(a),eye=1.6,t=FAR,prev=t;int hit=0;
    for(;t<30000;){double g=eye+y*t-look(dx*t,dz*t);if(g<0){hit=1;break;}prev=t;t+=fmax(t*.0011,fmin(g*.55,t*.03));if(y>0&&eye+y*t>1900)break;}
    if(!hit)return 0;
    for(int b=0;b<9;b++){double c=.5*(prev+t);if(eye+y*c<look(dx*c,dz*c))t=c;else prev=c;}
    double x=dx*t,z=dz*t,h,m,n[3];h=height(x,z,&m);normal(x,z,fmax(.5,t*.0008),n);
    light(x,fmax(h,look(x,z))+.3+t*.0004,z,fmax(2,t*.003),o,o+1,o+2);
    double sand=.25+.18*fbm(x/140,z/140,3);
    o[3]=n[0];o[4]=n[2];o[5]=mix(sand,.70+.28*strata(x,h,z),m);o[6]=log(t/FAR)/log(30000/FAR);return 1;}
static void rowFar(int j){static const double SUB[4][2]={{.125,.625},{.375,.125},{.625,.875},{.875,.375}};
    for(int i=0;i<FW;i++){double s[7]={0},o[7];int n=0;
        for(int k=0;k<4;k++) if(farAt((i+SUB[k][0])/FW*2*PI-PI,rowY((j+SUB[k][1])/FH),o)){n++;for(int e=0;e<7;e++)s[e]+=o[e];}
        int k=j*FW+i;uint8_t *p=farN+k*4;
        if(!n){farL[k]=pack(0,1,1);p[0]=p[1]=128;p[2]=80;p[3]=255;continue;}
        for(int e=0;e<7;e++)s[e]/=n;
        farL[k]=pack(.05+.9*s[0],.05+.9*s[1],s[2]);
        p[0]=cl(s[3]*.5+.5,0,1)*255+.5;p[1]=cl(s[4]*.5+.5,0,1)*255+.5;p[2]=cl(s[5],0,1)*255;p[3]=cl(s[6],0,1)*255+.5;}}
static uint8_t *rockOut;
static void rowRock(int j){for(uint32_t i=j*256;i<rn&&i<(j+1)*256u;i++){float *v=rv+i*11;double rise,set,ao;
    double o=v[7]>0?.05:.16;light(v[0]+v[3]*o,v[1]+v[4]*o*.4+.03,v[2]+v[5]*o,.16,&rise,&set,&ao);
    uint8_t *p=rockOut+i*20;memcpy(p,v,12);for(int k=0;k<3;k++)p[12+k]=cl(v[3+k]*.5+.5,0,1)*255+.5;p[15]=v[6]*255;
    p[16]=cl(.05+.9*rise,0,1)*255+.5;p[17]=cl(.05+.9*set,0,1)*255+.5;p[18]=ao*(.55+.45*cl(v[4]+.6,0,1))*255;p[19]=v[7]*85;}}
static int next,total;static void (*job)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void *work(void *v){(void)v;for(;;){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);if(j>=total)return 0;job(j);}}
static void run(void(*f)(int),int n){job=f;total=n;next=0;pthread_t t[THREADS];for(int i=0;i<THREADS;i++)pthread_create(t+i,0,work,0);for(int i=0;i<THREADS;i++)pthread_join(t[i],0);}
static void rowGrid(int j){int l=j/G;j%=G;for(int i=0;i<G;i++)grid[l][j*G+i]=height((i-G/2)*CELL[l],(j-G/2)*CELL[l],0);}
static void save(const char *d,const char *n,const void *p,size_t s){char b[512];snprintf(b,512,"%s/%s",d,n);FILE *f=fopen(b,"wb");fwrite(p,1,s,f);fclose(f);}
int main(int c,char **v){
    (void)c;H0=raw(0,0);
    for(int k=0;k<NT;k++){sunDir((k+.5)/NT,ST[k]);double l=hypot(ST[k][0],ST[k][2]);SL[k]=ST[k][1]/l;ST[k][0]/=l;ST[k][2]/=l;}
    for(int l=0;l<4;l++)grid[l]=malloc((size_t)G*G*4);
    run(rowGrid,G*4);loadRocks(v[1]);rockOut=malloc(rn*20);run(rowRock,(rn+255)/256);
    {char b[512];snprintf(b,512,"%s/siroco.rocas",v[1]);FILE *f=fopen(b,"wb");uint32_t n[2]={rn,rt_*3};fwrite(n,4,2,f);fwrite(rockOut,20,rn,f);for(uint32_t i=0;i<rt_*3;i++){uint16_t k=ri[i];fwrite(&k,2,1,f);}fclose(f);}
    fprintf(stderr,"terreno listo\n");
    // malla: ángulo × radio, solo alturas (x y z salen del número de vértice)
    enum{NA=320,NRG=152};float *hs=malloc((NA+1)*NRG*4);
    for(int j=0;j<NRG;j++)for(int i=0;i<=NA;i++){double a=(double)(i%NA)/NA*2*PI-PI,r=j?rowR((double)j/(NRG-1)):0;hs[j*(NA+1)+i]=height(r*sin(a),r*cos(a),0);}
    save(v[1],"siroco.alt",hs,(NA+1)*NRG*4);
    if(c>2&&!strcmp(v[2],"malla"))return 0;
    nearL=malloc(NW*NH*4);nearN=malloc(NW*NH*4);farL=malloc(FW*FH*4);farN=malloc(FW*FH*4);horizon=malloc(FW*2);
    run(rowNear,NH);save(v[1],"siroco_cerca_luz",nearL,NW*NH*4);save(v[1],"siroco_cerca",nearN,NW*NH*4);fprintf(stderr,"cerca listo\n");
    run(rowFar,FH);
    // el borde del horizonte, más fino que la imagen
    for(int i=0;i<FW;i++){double a=(i+.5)/FW*2*PI-PI,best=-1;for(double t=FAR;t<30000;t*=1.0012){double g=(look(sin(a)*t,cos(a)*t)-1.6)/t;if(g>best)best=g;}
        double y=best/sqrt(1+best*best);horizon[i]=cl(yRow(y),0,1)*65535;}
    save(v[1],"siroco_lejos_luz",farL,FW*FH*4);save(v[1],"siroco_lejos",farN,FW*FH*4);save(v[1],"siroco_horizonte",horizon,FW*2);
    return 0;}
