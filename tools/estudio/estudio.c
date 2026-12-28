// El Estudio con lluvia: un altillo a dos aguas con el frente vidriado, sus muebles y sus libros. Hornea dos luces (la del cielo y
// la de las lámparas) y de dónde viene la mayor parte en cada punto. Metros; +z hacia el ventanal, el piso en 0, vos en el medio.
// Uso: estudio CARPETA [borrador]
enum{YESO,METAL,TELA,MADERA,CUERO,FOIL,LUZ,PANTALLA,HOJA,LADRILLO,LIBRO,ALFOMBRA,LOZA,PIEDRA,NEGRO,CUADRO};
#include "../laminas.h"
// La forma del cuarto (la usa también estudio_glsl.h para saber por qué vidrio sale cada mirada)
#define HW 2.60f    // medio ancho
#define FZ 2.40f    // el ventanal
#define BZ -3.20f   // la pared de atrás
#define EAVE 2.05f  // donde arranca el techo
#define TOP 4.10f   // la cumbrera
static F roof(F x){return EAVE+(HW-fabsf(x))*(TOP-EAVE)/HW;}
static const V OAK={.42f,.255f,.135f},WALNUT={.175f,.088f,.045f},PINE={.50f,.335f,.19f},CREAM={.60f,.535f,.445f},IRON={.040f,.040f,.043f},STEEL={.42f,.41f,.40f},BRASS={.62f,.40f,.15f},WARM={1.f,.70f,.40f},PAPER={.70f,.63f,.50f};
static V vary(V c,F k){F a=in(1-k,1+k);return v(c.x*a*in(.97f,1.03f),c.y*a,c.z*a*in(.96f,1.04f));}
static void wood(V c){use(MADERA,vary(c,.12f),0);}
static void beam(V a,V b,V side,F w,F h){   // una viga de a hasta b, con sus cantos; side: hacia dónde va el ancho
    M k=T;V z=norm(sub(b,a)),x=norm(sub(side,mul(z,dot(side,z)))),y=cross(z,x);M m;m.o=ap(a);m.x=sub(ap(add(a,x)),m.o);m.y=sub(ap(add(a,y)),m.o);m.z=sub(ap(add(a,z)),m.o);T=m;box(v(-w/2,-h/2,0),v(w/2,h/2,len(sub(b,a))),.008f);T=k;}
static void leaf(V root,V d,V up,F l,F w,F droop,int n,F fold){   // una hoja que sale hacia d y se dobla
    V X=norm(cross(up,d));V *p=grid_(3,n);for(int j=0;j<n;j++){F q=j/(n-1.f),ww=w*sinf(PI*powf(q*.95f+.025f,.72f));V c=add(root,add(mul(d,l*q*(1-.25f*droop*q)),mul(up,l*(.35f*q-droop*q*q))));for(int i=0;i<3;i++)p[j*3+i]=add(c,add(mul(X,(i-1)*ww),mul(up,fabsf(i-1.f)*ww*fold)));}close_(p);}
static void book(F x,F z0,F w,F h,F d,F y){   // parado, con el lomo hacia +x
    static const V C[14]={{.30f,.055f,.035f},{.055f,.085f,.13f},{.42f,.27f,.10f},{.60f,.52f,.38f},{.075f,.11f,.070f},{.17f,.075f,.040f},{.045f,.043f,.045f},{.48f,.16f,.05f},{.64f,.60f,.52f},{.20f,.16f,.12f},{.12f,.035f,.045f},{.13f,.19f,.20f},{.50f,.36f,.17f},{.28f,.25f,.21f}};
    V c=vary(C[(int)(rnd()*14)],.22f);int style=(int)(rnd()*6);F r=fminf(w*.18f,.006f);use(LIBRO,c,style);pen.em.x=fmaxf(c.x,.01f)*w*400;   // (el shader necesita el ancho del lomo)
   
    V *p=grid_(4,2);for(int j=0;j<2;j++)for(int i=0;i<4;i++){F q=i/3.f;p[j*4+i]=v(x-(i==0||i==3?r:0),y+j*h,z0+w*(1-q));}close_(p);   // el lomo, apenas curvo
    use(LIBRO,c,6);quad(v(x-d,y,z0),v(d-r,0,0),v(0,h,0));quad(v(x-r,y,z0+w),v(-(d-r),0,0),v(0,h,0));   // las tapas
    use(LIBRO,PAPER,7);quad(v(x-d,y+h-.003f,z0+w-.002f),v(d-r,0,0),v(0,0,-(w-.004f)));}
static void lying(V at_,F yaw,F w,F d,F h,V c){M k=T;T=turn(k,at_,yaw,0,0);use(LIBRO,c,6);box(v(-w/2,0,-d/2),v(w/2,.003f,d/2),0);box(v(-w/2,h-.003f,-d/2),v(w/2,h,d/2),0);box(v(-w/2,.003f,-d/2),v(-w/2+.004f,h-.003f,d/2),0);use(LIBRO,PAPER,8);box(v(-w/2+.004f,.003f,-d/2+.004f),v(w/2-.004f,h-.003f,d/2-.004f),0);T=k;}
static void pot(V at_,F r,F h,V c,int mat){M k=T;T=turn(k,at_,0,0,0);use(mat,c,0);const F s[6][2]={{r*.70f,0},{r*.78f,h*.1f},{r*.97f,h*.86f},{r,h*.9f},{r,h},{r*.90f,h}};lathe(s,6,0,2*PI,14,0);const F t[2][2]={{r*.90f,h},{r*.86f,h*.86f}};lathe(t,2,0,2*PI,14,0);use(NEGRO,v(.030f,.020f,.013f),0);ring(.0001f,r*.88f,h*.88f,0,2*PI,20,1);T=k;}
static void shade(V at_,F r0,F r1,F h,V c,F e){   // una pantalla de tela que brilla, y la boca de arriba y de abajo
    M k=T;T=turn(k,at_,0,0,0);for(int i=0;i<4;i++){F a=PI/2*i;light(c,e);const F s[2][2]={{r0,0},{r1,h}};lathe(s,2,a,a+PI/2,11,0);light(c,e*2.2f);const F t[2][2]={{r0-.003f,0},{r1-.003f,h}};lathe(t,2,a,a+PI/2,11,1);}
    use(METAL,BRASS,0);const F u[3][2]={{r0+.002f,.006f},{r0+.002f,-.002f},{r0-.005f,-.002f}};lathe(u,3,0,2*PI,11,0);const F w[3][2]={{r1-.005f,h+.002f},{r1+.002f,h+.002f},{r1+.002f,h-.006f}};lathe(w,3,0,2*PI,11,1);T=k;}
static void cushion(V a,V b,V col,int mat){   // un almohadón de asiento: caja inflada
    V m=mul(add(a,b),.5f),h=mul(sub(b,a),.5f);use(mat,col,0);int n=15;for(int s=-1;s<=1;s+=2){V *p=grid_(n,n);for(int j=0;j<n;j++)for(int i=0;i<n;i++){F u=-cosf(PI*i/(n-1)),w=-cosf(PI*j/(n-1));F e=powf(fmaxf(0,1-powf(fabsf(u),6)),.36f)*powf(fmaxf(0,1-powf(fabsf(w),6)),.36f);F k_=1-.035f*(powf(fabsf(w),2)),k2=1-.035f*u*u;p[j*n+(s>0?i:n-1-i)]=add(m,v(u*h.x*k_,s*h.y*e,-w*h.z*k2));}close_(p);}
    use(mat,mul(col,.6f),0);}
#include "cuarto.h"
#include "horno.h"
