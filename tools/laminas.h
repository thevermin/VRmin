#pragma once
// Las formas de los espacios horneados (Órbita, el Estudio): láminas curvas, cada una con su material y su lugar en el mapa de luz.
// Quien lo incluye define antes sus materiales; tienen que estar LUZ, PANTALLA, HOJA, METAL y FOIL.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265f
typedef float F;typedef struct{F x,y,z;} V;
static inline V v(F x,F y,F z){V r={x,y,z};return r;}static inline V add(V a,V b){return v(a.x+b.x,a.y+b.y,a.z+b.z);}static inline V sub(V a,V b){return v(a.x-b.x,a.y-b.y,a.z-b.z);}static inline V mul(V a,F k){return v(a.x*k,a.y*k,a.z*k);}
static inline F dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}static inline V cross(V a,V b){return v(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}static inline F len(V a){return sqrtf(dot(a,a));}static inline V norm(V a){return mul(a,1/(len(a)+1e-12f));}
static inline F cl(F x,F a,F b){return x<a?a:x>b?b:x;}static inline F mix(F a,F b,F t){return a+(b-a)*t;}static inline V mixv(V a,V b,F t){return add(mul(a,1-t),mul(b,t));}static inline F rad(F d){return d*PI/180;}
static uint32_t rs=77;static F rnd(void){rs=rs*1664525u+1013904223u;return (rs>>8)/16777216.f;}static F in(F a,F b){return a+(b-a)*rnd();}
// ---- Láminas: una grilla de puntos, un material y un lugar en el mapa de luz
typedef struct{int nu,nv,at;F lu,lv;int mat,code,W,H,X,Y,far;V col,em;} Lam;   // (code: qué detalle le dibuja el shader)
static Lam *L;static int nl,cap;static V *P;static int np,cp;
static struct{int mat,code,far;V col,em;} pen;
static void use(int mat,V col,int code){pen.mat=mat;pen.col=col;pen.code=code;pen.em=v(0,0,0);}static void light(V c,F e){pen.mat=LUZ;pen.code=0;pen.col=c;pen.em=mul(c,e);}
typedef struct{V x,y,z,o;} M;static M T={{1,0,0},{0,1,0},{0,0,1},{0,0,0}};
static V ap(V p){return add(T.o,add(mul(T.x,p.x),add(mul(T.y,p.y),mul(T.z,p.z))));}
static M turn(M m,V o,F yaw,F pitch,F roll){   // corre y gira lo que se dibuja después
    F a=sinf(yaw),b=cosf(yaw),c=sinf(pitch),d=cosf(pitch),e=sinf(roll),f=cosf(roll);V X=v(b*f+a*c*e,d*e,-a*f+b*c*e),Y=v(-b*e+a*c*f,d*f,a*e+b*c*f),Z=v(a*d,-c,b*d);M r;M k=T;T=m;r.o=ap(o);r.x=sub(ap(X),m.o);r.y=sub(ap(Y),m.o);r.z=sub(ap(Z),m.o);T=k;return r;}
static V *grid_(int nu,int nv){if(nl==cap){cap=cap?cap*2:4096;L=realloc(L,cap*sizeof(Lam));}while(np+nu*nv>cp){cp=cp?cp*2:1<<18;P=realloc(P,cp*sizeof(V));}
    Lam l={nu,nv,np,0,0,pen.mat,pen.code,0,0,0,0,pen.far,pen.col,pen.em};L[nl++]=l;np+=nu*nv;return P+l.at;}
static void close_(V *p){Lam *l=L+nl-1;for(int i=0;i<l->nu*l->nv;i++)p[i]=ap(p[i]);F a=0,b=0;for(int j=0;j<l->nv;j++)for(int i=1;i<l->nu;i++)a+=len(sub(p[j*l->nu+i],p[j*l->nu+i-1]));for(int j=1;j<l->nv;j++)for(int i=0;i<l->nu;i++)b+=len(sub(p[j*l->nu+i],p[(j-1)*l->nu+i]));l->lu=a/l->nv;l->lv=b/l->nu;}
// la cara mira hacia u×v
static void quad(V o,V u,V w){V *p=grid_(2,2);p[0]=o;p[1]=add(o,u);p[2]=add(o,w);p[3]=add(p[1],w);close_(p);}
static void quad4(V a,V b,V c,V d){V *p=grid_(2,2);p[0]=a;p[1]=b;p[2]=c;p[3]=d;close_(p);}
static void box(V a,V b,F c){   // una caja con los cantos biselados (c)
    V m=mul(add(a,b),.5f),h=mul(sub(b,a),.5f);F e[3]={h.x,h.y,h.z};c=fminf(c,.45f*fminf(e[0],fminf(e[1],e[2])));
    #define AX(q,i,k) (i==0?q.x:i==1?q.y:q.z)
    for(int i=0;i<3;i++)for(int s=-1;s<=1;s+=2){int j=(i+1)%3,k=(i+2)%3;F n[3]={0},u[3]={0},w[3]={0},o[3]={0};o[i]=s*e[i];int A=s>0?j:k,B=s>0?k:j;o[A]=-e[A]+c;o[B]=-e[B]+c;u[A]=2*(e[A]-c);w[B]=2*(e[B]-c);(void)n;if(i==1){F t[3];memcpy(t,u,12);if(s>0){}}
        quad(add(m,v(o[0],o[1],o[2])),v(u[0],u[1],u[2]),v(w[0],w[1],w[2]));}
    if(c<=0)return;
    for(int i=0;i<3;i++){int j=(i+1)%3,k=(i+2)%3;for(int s=-1;s<=1;s+=2)for(int t=-1;t<=1;t+=2){F q[4][3];for(int z=0;z<4;z++){q[z][i]=(z&1?1:-1)*(e[i]-c);int in_=z>>1;q[z][j]=s*(in_?e[j]:e[j]-c);q[z][k]=t*(in_?e[k]-c:e[k]);}
        V a_[4];for(int z=0;z<4;z++)a_[z]=add(m,v(q[z][0],q[z][1],q[z][2]));if(s*t<0)quad4(a_[1],a_[0],a_[3],a_[2]);else quad4(a_[0],a_[1],a_[2],a_[3]);}}
    for(int z=0;z<8;z++){F s=z&1?1:-1,t=z&2?1:-1,r=z&4?1:-1;V A=add(m,v(s*e[0],t*(e[1]-c),r*(e[2]-c))),B=add(m,v(s*(e[0]-c),t*e[1],r*(e[2]-c))),D=add(m,v(s*(e[0]-c),t*(e[1]-c),r*e[2]));if(s*t*r>0)quad4(A,B,D,D);else quad4(B,A,D,D);}
}
// Superficie de revolución: el perfil (r,y) alrededor de Y, de az0 a az1. in_: mira hacia el eje
static void lathe(const F (*pr)[2],int n,F az0,F az1,F step,int in_){int m=2+(int)(fabsf(az1-az0)/rad(step));V *p=grid_(m,n);for(int j=0;j<n;j++)for(int i=0;i<m;i++){F a=mix(az0,az1,i/(m-1.f));if(in_)a=mix(az1,az0,i/(m-1.f));p[j*m+i]=v(pr[j][0]*sinf(a),pr[j][1],pr[j][0]*cosf(a));}
    // (con a creciente, u×v mira: u=(cos,0,-sin), v=(0,1,0) → u×v=(sin,0,cos): hacia afuera)
    close_(p);}
static void ring(F r0,F r1,F y,F az0,F az1,F step,int up){const F q[2][2]={{up?r1:r0,y},{up?r0:r1,y}};lathe(q,2,az0,az1,step,0);}
static void cyl(V a,V b,F r0,F r1,int seg,int caps){V z=norm(sub(b,a)),x=norm(fabsf(z.y)<.9f?cross(v(0,1,0),z):v(1,0,0)),y=cross(z,x);int far=pen.far;(void)far;V *p=grid_(seg+1,2);for(int j=0;j<2;j++)for(int i=0;i<=seg;i++){F t=2*PI*i/seg;p[j*(seg+1)+i]=add(j?b:a,mul(add(mul(x,cosf(t)),mul(y,sinf(t))),j?r1:r0));}close_(p);
    for(int k=0;k<2;k++)if(caps>>k&1){F r=k?r1:r0;V c=k?b:a;p=grid_(seg+1,2);for(int j=0;j<2;j++)for(int i=0;i<=seg;i++){F t=2*PI*(k?i:-i)/seg;p[j*(seg+1)+i]=add(c,mul(add(mul(x,cosf(t)),mul(y,sinf(t))),j?0:r));}close_(p);}}
static void tube(const V *q,int n,F r,int seg){   // un caño que sigue un camino
    V *p=grid_(seg+1,n);V up=v(0,1,0);for(int j=0;j<n;j++){V z=norm(sub(q[j<n-1?j+1:j],q[j?j-1:0])),x;if(fabsf(dot(z,up))>.97f)up=v(1,0,0);x=norm(cross(up,z));V y=cross(z,x);up=y;for(int i=0;i<=seg;i++){F t=2*PI*i/seg;p[j*(seg+1)+i]=add(q[j],mul(add(mul(x,cosf(t)),mul(y,sinf(t))),r));}}close_(p);}
static void arc(V c,F R,F az0,F az1,F r,int n,int seg){V q[80];for(int i=0;i<n;i++){F a=mix(az0,az1,i/(n-1.f));q[i]=add(c,v(R*sinf(a),0,R*cosf(a)));}tube(q,n,r,seg);}
static void bolt(V p,V n){V a=norm(n);cyl(p,add(p,mul(a,.006f)),.008f,.007f,6,2);}
