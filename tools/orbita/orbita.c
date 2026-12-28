// Órbita: levanta la cúpula de la estación con láminas curvas (cada una con su lugar en el mapa de luz) y hornea dos luces: la de
// afuera (el sol y el planeta, con sus rebotes) y la de la cabina. Metros; +z hacia la ventana, el piso en 0.
// Uso: orbita CARPETA [borrador]
enum{PINTURA,METAL,TELA,PISO,FOIL,SOLAR,LUZ,PANTALLA,HOJA,NEGRO};
#include "../laminas.h"
// ---- La cúpula
static const V C={0,0,-.65f};
static const F PRO[9][2]={{3.20f,.46f},{3.27f,.95f},{3.26f,1.50f},{3.14f,2.05f},{2.90f,2.55f},{2.55f,2.98f},{2.12f,3.33f},{1.66f,3.58f},{1.30f,3.72f}};
#define NP 25
static F prof[NP][2];
static void profile(void){for(int i=0;i<NP;i++){F s=i/(NP-1.f)*8;int k=cl(floorf(s),0,7);F t=s-k;for(int c=0;c<2;c++){F a=PRO[k?k-1:0][c],b=PRO[k][c],d=PRO[k+1][c],e=PRO[k<7?k+2:8][c];if(!k)a=2*b-d;if(k==7)e=2*d-b;prof[i][c]=b+.5f*t*(d-a+t*(2*a-5*b+4*d-e+t*(3*(b-d)+e-a)));}}}
static void inset(F d,F (*o)[2]){for(int i=0;i<NP;i++){int a=i?i-1:0,b=i<NP-1?i+1:i;F x=prof[b][0]-prof[a][0],y=prof[b][1]-prof[a][1],l=hypotf(x,y);o[i][0]=prof[i][0]-y/l*d;o[i][1]=prof[i][1]+x/l*d*1.f;o[i][1]=prof[i][1]-(-x/l)*d*0+ -(x/l)*0;o[i][0]=prof[i][0]-y/l*d;o[i][1]=prof[i][1]+x/l*d;}}
#define WIN 112.f
static const V WHITE={.60f,.585f,.555f},GRAY={.23f,.235f,.245f},DARK={.055f,.057f,.062f},AMBER={1.f,.56f,.20f},WARM={1.f,.85f,.68f};
static void rib(F az,F w,F depth){   // un montante que sigue la curva: cara de adentro, dos costados y sus cantos
    F a[NP][2];const F S[6][2]={{-1,0},{-1,.82f},{-.72f,1},{.72f,1},{1,.82f},{1,0}};V X=v(cosf(az),0,-sinf(az)),R=v(sinf(az),0,cosf(az));
    for(int k=0;k<5;k++){V *p=grid_(2,NP);for(int e=0;e<2;e++){inset(depth*S[k+e][1],a);for(int j=0;j<NP;j++)p[j*2+(1-e)]=add(add(mul(R,a[j][0]),v(0,a[j][1],0)),mul(X,S[k+e][0]*w*.5f));}close_(p);}
}

static void station(void){
    M base=T;T.o=C;F q[NP][2];
    // piso: el disco, la canaleta con luz y el borde
    use(PISO,v(.115f,.117f,.122f),1);{V *p=grid_(41,41);for(int j=0;j<=40;j++)for(int i=0;i<=40;i++){F a=i/20.f-1,b=1-j/20.f;p[j*41+i]=v(2.62f*a*sqrtf(1-b*b/2),0,2.62f*b*sqrtf(1-a*a/2));}close_(p);}   // (una grilla pareja: con gajos, el sol se veía dentado)
    use(METAL,v(.30f,.29f,.27f),0);ring(2.62f,2.66f,.004f,0,2*PI,4,1);{const F s[2][2]={{2.62f,0},{2.62f,.004f}};(void)s;}
    use(NEGRO,DARK,0);{const F s[2][2]={{2.66f,.004f},{2.66f,-.05f}};lathe(s,2,0,2*PI,4,0);const F t[2][2]={{2.74f,-.05f},{2.74f,.0f}};lathe(t,2,0,2*PI,4,1);}ring(2.66f,2.74f,-.05f,0,2*PI,4,1);
    light(AMBER,9.0f);for(int i=0;i<40;i++)ring(2.688f,2.712f,-.046f,2*PI*i/40,2*PI*(i+1)/40,4.6f,1);
    // el banco que da la vuelta debajo de la ventana: zócalo, frente y tapa
    use(PINTURA,GRAY,2);{const F s[4][2]={{2.74f,0},{2.76f,.06f},{2.70f,.12f},{2.70f,.37f}};lathe(s,4,rad(-150),rad(150),4,1);}
    use(METAL,v(.27f,.265f,.255f),0);{const F s[3][2]={{2.70f,.37f},{2.705f,.40f},{2.72f,.41f}};lathe(s,3,rad(-150),rad(150),4,1);}
    use(PINTURA,mul(WHITE,.8f),3);ring(2.72f,3.12f,.41f,rad(-150),rad(150),1.5f,1);{const F s[2][2]={{3.12f,.41f},{3.20f,.46f}};lathe(s,2,rad(-150),rad(150),4,1);}
    // almohadones a los dos costados
    for(int s=-1;s<=1;s+=2)for(int k=0;k<4;k++){F a0=rad(s*(42+k*15.5f)),a1=rad(s*(42+k*15.5f+14.6f));if(s<0){F t=a0;a0=a1;a1=t;}use(TELA,k%4==1?v(.42f,.19f,.065f):v(.150f,.150f,.158f),0);
        const F c_[7][2]={{2.715f,.412f},{2.695f,.44f},{2.70f,.49f},{2.735f,.515f},{2.90f,.522f},{3.06f,.512f},{3.10f,.47f}};lathe(c_,7,a0,a1,2.5f,1);
        for(int e=0;e<2;e++){F a=e?a1:a0;V *p=grid_(2,7);for(int j=0;j<7;j++)for(int i=0;i<2;i++){F r=c_[j][0],y=i==(e?1:0)?.41f:c_[j][1];p[j*2+i]=v(r*sinf(a),y,r*cosf(a));}close_(p);}}
    // marcos de la ventana
    use(PINTURA,v(.36f,.36f,.365f),0);for(int i=0;i<=9;i++)rib(rad(-WIN+i*2*WIN/9),i==0||i==9?.20f:.085f,i==0||i==9?.16f:.13f);
    for(int i=0;i<=9;i++)for(int j=1;j<12;j++)for(int s=-1;s<=1;s+=2){F az=rad(-WIN+i*2*WIN/9);inset(i==0||i==9?.16f:.13f,q);F t=j*2;int k=t;F *A=q[k],*B=q[k+1];V n=v(-(B[1]-A[1])*sinf(az),(B[0]-A[0]),-(B[1]-A[1])*cosf(az));n=norm(n);if(dot(n,v(sinf(az),0,cosf(az)))>0)n=mul(n,-1);use(METAL,v(.5f,.49f,.47f),0);bolt(add(v(A[0]*sinf(az),A[1],A[0]*cosf(az)),mul(v(cosf(az),0,-sinf(az)),s*(i==0||i==9?.05f:.020f))),n);}
    use(PINTURA,v(.36f,.36f,.365f),0);{F a[5][2];F i0[NP][2],i1[NP][2];inset(0,i0);inset(.105f,i1);int k=16;F dx=prof[k+1][0]-prof[k][0],dy=prof[k+1][1]-prof[k][1],l=hypotf(dx,dy);dx=dx/l*.036f;dy=dy/l*.036f;a[0][0]=i0[k][0]-dx;a[0][1]=i0[k][1]-dy;a[1][0]=i1[k][0]-dx;a[1][1]=i1[k][1]-dy;a[2][0]=i1[k][0]+dx;a[2][1]=i1[k][1]+dy;a[3][0]=i0[k][0]+dx;a[3][1]=i0[k][1]+dy;
        for(int f=0;f<3;f++)lathe((const F(*)[2])(a+f),2,rad(-WIN),rad(WIN),3,1);}
    // el labio de arriba y el de abajo de la ventana, con burlete
    use(NEGRO,DARK,0);{const F s[2][2]={{3.115f,.475f},{3.20f,.463f}};lathe(s,2,rad(-WIN),rad(WIN),4,1);}
    use(METAL,v(.33f,.325f,.31f),0);{const F s[4][2]={{3.205f,.462f},{3.10f,.44f},{3.09f,.475f},{3.115f,.49f}};(void)s;const F t[3][2]={{3.085f,.405f},{3.085f,.47f},{3.115f,.475f}};lathe(t,3,rad(-WIN),rad(WIN),4,1);}
    // techo: el anillo y el centro, con luz escondida
    use(PINTURA,v(.40f,.395f,.385f),0);{const F s[6][2]={{1.46f,3.70f},{1.42f,3.60f},{1.30f,3.555f},{1.12f,3.56f},{1.08f,3.60f},{1.08f,3.66f}};F t[6][2];for(int i=0;i<6;i++){t[i][0]=s[i][0];t[i][1]=s[i][1];}lathe((const F(*)[2])t,6,0,2*PI,4,1);}
    light(WARM,24.f);for(int i=0;i<10;i++)ring(.98f,1.07f,3.655f,2*PI*i/10,2*PI*(i+1)/10,5,0);use(PINTURA,mul(WHITE,.9f),4);{const F s[4][2]={{.98f,3.66f},{.95f,3.58f},{.55f,3.545f},{.0001f,3.54f}};lathe(s,4,0,2*PI,5,1);}
    use(NEGRO,DARK,0);ring(.9f,1.5f,3.70f,0,2*PI,6,0);
    use(METAL,v(.42f,.41f,.39f),0);for(int i=0;i<6;i++){F a=rad(i*60+30);V p=v(.76f*sinf(a),3.553f,.76f*cosf(a));cyl(p,add(p,v(0,-.02f,0)),.05f,.045f,14,2);light(WARM,75.f);cyl(add(p,v(0,-.0205f,0)),add(p,v(0,-.022f,0)),.033f,.033f,14,2);use(METAL,v(.42f,.41f,.39f),0);}
    arc(v(0,3.36f,0),.62f,0,2*PI,.014f,33,8);for(int i=0;i<4;i++){F a=rad(i*90+45);cyl(v(.62f*sinf(a),3.36f,.62f*cosf(a)),v(.62f*sinf(a),3.55f,.62f*cosf(a)),.010f,.010f,8,0);}
    // pasamanos frente a la ventana
    use(METAL,v(.46f,.44f,.41f),0);arc(v(0,.98f,0),2.98f,rad(-WIN+2),rad(WIN-2),.017f,60,10);for(int i=0;i<=9;i++){F a=rad(-WIN+i*2*WIN/9);V d=v(sinf(a),0,cosf(a));V p0=add(mul(d,2.98f),v(0,.98f,0)),p1=add(mul(d,3.16f),v(0,.955f,0));if(i&&i<9)cyl(p0,p1,.010f,.012f,8,0);}
    // la pared de atrás: la misma curva, en paneles, con la puerta en el medio
    {const F D=rad(17);for(int s=-1;s<=1;s+=2)for(int k=0;k<3;k++){F a0=rad(180)-s*(D+k*(rad(180-WIN)-D)/3),a1=rad(180)-s*(D+(k+1)*(rad(180-WIN)-D)/3);if(a0>a1){F t=a0;a0=a1;a1=t;}
        for(int h=0;h<3;h++){int j0=h*8,j1=j0+8;use(PINTURA,h==1?mul(WHITE,.92f):mul(WHITE,h?.62f:.78f),5+h);F t[9][2];inset(h==1?.05f:.02f,q);for(int j=0;j<9;j++){t[j][0]=q[j0+j][0];t[j][1]=q[j0+j][1];}(void)j1;lathe((const F(*)[2])t,9,a0+.008f,a1-.008f,3,1);}
        use(NEGRO,DARK,0);inset(-.01f,q);lathe((const F(*)[2])q,NP,a0,a1,5,1);}
     {use(PINTURA,mul(WHITE,.8f),2);const F s[2][2]={{3.2f,0},{3.2f,.47f}};lathe(s,2,rad(150),rad(180)-D,5,1);lathe(s,2,rad(180)+D,rad(210),5,1);}
     use(PINTURA,mul(WHITE,.7f),7);inset(.0f,q);lathe((const F(*)[2])(q+13),NP-13,rad(180)-D,rad(180)+D,4,1);}
    // luces verticales entre los paneles
    for(int s=-1;s<=1;s+=2){F a=rad(180)-s*rad(17+ (180-WIN-17)/3);inset(.045f,q);V *p;light(WARM,20.f);p=grid_(2,12);for(int j=0;j<12;j++)for(int i=0;i<2;i++){F b=a+(i?-1:1)*.0045f;p[j*2+i]=v(q[j+3][0]*sinf(b),q[j+3][1],q[j+3][0]*cosf(b));}close_(p);}
    // la puerta: un túnel redondo con aros, y un pasillo iluminado detrás
    {M k=T;T=turn(k,v(0,1.12f,-3.02f),PI,0,0);use(PINTURA,mul(WHITE,.85f),0);
     {V *p=grid_(41,2);for(int i=0;i<=40;i++){F t=2*PI*i/40,c=cosf(t),s=sinf(t);p[i]=v(-1.04f*c,1.04f*s,-.06f);p[41+i]=v(-.86f*c,.86f*s,-.09f);}close_(p);p=grid_(41,2);for(int i=0;i<=40;i++){F t=2*PI*i/40,c=cosf(t),s=sinf(t);p[i]=v(-1.06f*c,1.06f*s,.22f);p[41+i]=v(-1.04f*c,1.04f*s,-.06f);}close_(p);}
     use(PINTURA,mul(WHITE,.7f),0);{V *p=grid_(61,2);for(int i=0;i<=60;i++){F t=2*PI*i/60,c=cosf(t),s=sinf(t),k_=1.12f/fmaxf(fabsf(c),1e-3f),h_=1.12f/fmaxf(fabsf(s),1e-3f),r=fminf(k_,h_);r=fmaxf(r,1.0f);p[i]=v(-r*c,r*s,.06f);p[61+i]=v(-1.0f*c,1.0f*s,.05f);}close_(p);}use(PINTURA,mul(WHITE,.7f),7);quad(v(1.12f,1.10f,.05f),v(-2.24f,0,0),v(0,.72f,0));
     light(AMBER,6.f);for(int k_=0;k_<8;k_++){V *p=grid_(6,2);for(int i=0;i<6;i++){F t=2*PI*(k_*5+i)/40,c=cosf(t),s=sinf(t);p[i]=v(-.858f*c,.858f*s,-.088f);p[6+i]=v(-.842f*c,.842f*s,-.080f);}close_(p);}
     for(int r=0;r<5;r++){F z=-.08f+r*.95f;use(PINTURA,mul(WHITE,.72f),8);V *p=grid_(41,2);for(int i=0;i<=40;i++){F t=2*PI*i/40,c=cosf(t),s=sinf(t);p[i]=v(-.84f*c,.84f*s,z);p[41+i]=v(-.84f*c,.84f*s,z+.95f);}close_(p);
        use(METAL,v(.34f,.33f,.32f),0);p=grid_(41,4);for(int i=0;i<=40;i++){F t=2*PI*i/40,c=cosf(t),s=sinf(t);const F g[4][2]={{.842f,.86f},{.78f,.87f},{.78f,.93f},{.842f,.94f}};for(int j=0;j<4;j++)p[j*41+i]=v(-g[j][0]*c,g[j][0]*s,z+g[j][1]);}close_(p);
        light(WARM,9.f);quad(v(-.13f,.825f,z+.2f),v(.26f,0,0),v(0,0,.5f));use(PISO,v(.10f,.10f,.105f),1);quad(v(-.52f,-.66f,z+.95f),v(1.04f,0,0),v(0,0,-.95f));}
     use(PINTURA,mul(WHITE,.6f),4);{V *p=grid_(33,2);for(int i=0;i<=32;i++){F t=2*PI*i/32;p[i]=v(-.84f*cosf(t),.84f*sinf(t),4.67f);p[33+i]=v(0,0,4.67f);}close_(p);}light(AMBER,1.6f);{V q_[33];for(int i=0;i<33;i++){F t=2*PI*i/32;q_[i]=v(.42f*cosf(t),.42f*sinf(t),4.64f);}tube(q_,33,.015f,6);}
     // manijas y panel de la puerta
     T=k;use(METAL,v(.45f,.43f,.40f),0);for(int s=-1;s<=1;s+=2){V h[6]={{s*1.16f,.85f,-3.0f},{s*1.16f,.86f,-2.93f},{s*1.16f,.95f,-2.915f},{s*1.16f,1.25f,-2.91f},{s*1.16f,1.36f,-2.93f},{s*1.16f,1.37f,-3.0f}};tube(h,6,.013f,8);}
     // el piso que llega hasta la puerta, y un escalón
     use(PISO,v(.115f,.117f,.122f),1);quad(v(-.75f,.002f,-2.55f),v(1.5f,0,0),v(0,0,-.55f));use(METAL,v(.33f,.32f,.30f),0);box(v(-.62f,.0f,-3.08f),v(.62f,.20f,-2.86f),.012f);light(AMBER,5.f);quad(v(-.55f,.175f,-2.858f),v(1.1f,0,0),v(0,.012f,0));}
    use(PISO,v(.115f,.117f,.122f),1);ring(2.60f,3.24f,.001f,rad(149),rad(211),4,1);
    // rejillas de aire y tomas en el frente del banco; agarraderas en los montantes
    for(int i=0;i<9;i++){F az=rad(-112+i*28);M k=T;T=turn(k,v(2.70f*sinf(az),.245f,2.70f*cosf(az)),az+PI,0,0);if(i%2==0){use(NEGRO,mul(DARK,.6f),0);box(v(-.20f,-.075f,-.02f),v(.20f,.075f,.006f),.004f);use(METAL,v(.36f,.35f,.33f),0);for(int j=0;j<7;j++){M m=T;T=turn(m,v(0,-.060f+j*.020f,.008f),0,.55f,0);box(v(-.19f,-.0015f,-.009f),v(.19f,.0015f,.009f),0);T=m;}box(v(-.215f,.075f,-.01f),v(.215f,.088f,.014f),.004f);box(v(-.215f,-.088f,-.01f),v(.215f,-.075f,.014f),.004f);box(v(-.215f,-.075f,-.01f),v(-.20f,.075f,.014f),.004f);box(v(.20f,-.075f,-.01f),v(.215f,.075f,.014f),.004f);}
        else{use(PINTURA,v(.30f,.30f,.305f),0);box(v(-.11f,-.05f,-.01f),v(.11f,.05f,.012f),.006f);for(int j=0;j<3;j++){use(METAL,v(.42f,.41f,.39f),0);cyl(v(-.065f+j*.065f,0,.012f),v(-.065f+j*.065f,0,.020f),.021f,.020f,16,2);use(NEGRO,DARK,0);cyl(v(-.065f+j*.065f,0,.0201f),v(-.065f+j*.065f,0,.0206f),.013f,.013f,16,2);}light(AMBER,5.f);box(v(.085f,.030f,.012f),v(.095f,.036f,.014f),0);}T=k;}
    for(int s=-1;s<=1;s+=2)for(int i=0;i<3;i++){F az=rad(s*(37.33f+24.89f*i));use(PINTURA,v(.62f,.27f,.045f),0);inset(.115f,q);F B[2]={q[5][0],q[5][1]},E_[2]={q[8][0],q[8][1]};V d=v(sinf(az),0,cosf(az));V h[6];F r_[6]={0,.055f,.07f,.07f,.055f,0},t_[6]={0,.0f,.10f,.90f,1,1};for(int j=0;j<6;j++){F r=mix(B[0],E_[0],t_[j])-r_[j];h[j]=add(mul(d,r),v(0,mix(B[1],E_[1],t_[j]),0));}tube(h,6,.013f,8);}
    // cosas de alguien que vive acá: una planta, una tableta y unos libros en el alféizar
    {M k=T;F az=rad(29);T=turn(k,v(2.90f*sinf(az),.41f,2.90f*cosf(az)),az+PI,0,0);use(PINTURA,mul(WHITE,.85f),0);cyl(v(0,0,0),v(0,.11f,0),.055f,.072f,26,0);cyl(v(0,.11f,0),v(0,.095f,0),.072f,.064f,26,0);use(NEGRO,v(.035f,.025f,.018f),0);cyl(v(0,.095f,0),v(0,.096f,0),.065f,.065f,20,2);
     for(int l=0;l<22;l++){F a=l*2.4f,w=.017f,e=.09f+.004f*l,t=.25f+.03f*(22-l);use(HOJA,mul(v(.070f,.150f,.045f),in(.7f,1.3f)),0);V d=v(sinf(a),0,cosf(a)),X=v(d.z,0,-d.x);V *p=grid_(2,6);for(int j=0;j<6;j++){F u=j/5.f,ww=w*sinf(PI*powf(u*.94f+.03f,.62f));V c=add(add(v(0,.095f,0),mul(d,e*t*1.4f*u)),v(0,e*(u-.30f*t*u*u),0));p[j*2]=sub(c,mul(X,ww));p[j*2+1]=add(c,mul(X,ww));}close_(p);}
     az=rad(-27);T=turn(k,v(2.90f*sinf(az),.411f,2.90f*cosf(az)),az+PI+.3f,0,0);use(NEGRO,DARK,0);box(v(-.13f,0,-.09f),v(.13f,.009f,.09f),.003f);T=turn(k,v(2.92f*sinf(rad(-35)),.411f,2.92f*cosf(rad(-35))),rad(-35)+PI-.2f,0,0);use(TELA,v(.30f,.12f,.04f),0);box(v(-.11f,0,-.08f),v(.11f,.024f,.08f),.003f);use(TELA,v(.10f,.105f,.115f),0);box(v(-.10f,.024f,-.075f),v(.105f,.044f,.075f),.003f);T=k;}
    // caños y cables por arriba de la pared de atrás
    {const F r[5]={.035f,.022f,.022f,.05f,.016f},y[5]={3.02f,2.93f,2.875f,2.76f,2.69f},R[5]={2.40f,2.50f,2.545f,2.60f,2.69f};const V c[5]={{.46f,.45f,.43f},{.50f,.22f,.06f},{.09f,.09f,.095f},{.40f,.395f,.385f},{.09f,.09f,.095f}};for(int i=0;i<5;i++){use(i==2||i==4?NEGRO:METAL,c[i],0);arc(v(0,y[i],0),R[i],rad(WIN+3),rad(360-WIN-3),r[i],40,10);}
     use(METAL,v(.30f,.29f,.28f),0);for(int i=0;i<9;i++){F a=rad(WIN+8+i*(360-2*WIN-16)/8);M k=T;T=turn(k,v(2.62f*sinf(a),2.86f,2.62f*cosf(a)),a,-.70f,0);box(v(-.018f,-.26f,-.10f),v(.018f,.27f,.02f),.004f);T=k;}}
    // consola de la izquierda: dos pantallas inclinadas, teclado, botones y un brazo
    for(int s=-1;s<=1;s+=2){M k=T;F az=rad(s*131);T=turn(k,v(2.42f*sinf(az),0,2.42f*cosf(az)),az+PI,0,0);
        if(s<0){
            use(PINTURA,v(.30f,.30f,.305f),2);box(v(-.72f,.10f,-.44f),v(.72f,.72f,.0f),.02f);use(NEGRO,DARK,0);box(v(-.68f,0,-.40f),v(.68f,.10f,-.06f),.01f);use(METAL,v(.34f,.33f,.32f),0);box(v(-.76f,.72f,-.47f),v(.76f,.755f,.10f),.010f);
            light(AMBER,6.0f);quad(v(-.70f,.712f,.004f),v(1.4f,0,0),v(0,.008f,0));
            for(int i=0;i<2;i++){M m=T;T=turn(m,v(i?.37f:-.37f,.80f,-.30f),i?-.16f:.16f,-.16f,0);use(NEGRO,DARK,0);box(v(-.335f,0,-.035f),v(.335f,.43f,0),.012f);pen.mat=PANTALLA;pen.code=i;pen.col=AMBER;pen.em=mul(AMBER,.33f);quad(v(-.315f,.022f,.0015f),v(.63f,0,0),v(0,.386f,0));T=m;use(METAL,v(.3f,.3f,.3f),0);cyl(v(i?.37f:-.37f,.75f,-.33f),v(i?.37f:-.37f,.86f,-.34f),.022f,.022f,10,0);}
            use(NEGRO,mul(DARK,1.3f),0);for(int r=0;r<4;r++)for(int c=0;c<12;c++)box(v(-.30f+c*.036f,.755f,-.10f+r*.036f),v(-.30f+c*.036f+.031f,.768f,-.10f+r*.036f+.031f),.003f);
            for(int i=0;i<10;i++){V p=v(.24f+.055f*(i%5),.755f,-.05f+.06f*(i/5));if(i==3||i==6){light(AMBER,2.6f);}else use(METAL,v(.42f,.41f,.4f),0);cyl(p,add(p,v(0,.012f,0)),.013f,.012f,12,2);}
            use(METAL,v(.45f,.43f,.40f),0);cyl(v(.60f,.755f,-.02f),v(.60f,.84f,-.045f),.010f,.008f,10,0);use(NEGRO,DARK,0);cyl(v(.60f,.835f,-.044f),v(.60f,.88f,-.056f),.017f,.013f,12,3);
            use(PINTURA,mul(WHITE,.9f),0);cyl(v(-.58f,.756f,.0f),v(-.58f,.85f,.0f),.036f,.040f,22,1);use(NEGRO,v(.03f,.016f,.008f),0);cyl(v(-.58f,.834f,0),v(-.58f,.835f,0),.037f,.037f,22,2);{V h[7]={{-.619f,.775f,0},{-.645f,.780f,0},{-.655f,.80f,0},{-.655f,.815f,0},{-.645f,.832f,0},{-.622f,.837f,0},{-.615f,.837f,0}};use(PINTURA,mul(WHITE,.9f),0);tube(h,7,.006f,8);}
        }else{   // la huerta: estante de vidrio y metal con plantas y su luz
            use(PINTURA,v(.30f,.30f,.305f),2);box(v(-.72f,.10f,-.42f),v(.72f,.56f,.0f),.02f);use(NEGRO,DARK,0);box(v(-.68f,0,-.38f),v(.68f,.10f,-.06f),.01f);use(NEGRO,v(.035f,.025f,.018f),0);quad(v(-.68f,.565f,-.04f),v(1.36f,0,0),v(0,0,-.34f));
            use(METAL,v(.36f,.35f,.33f),0);for(int i=0;i<4;i++){F x=i&1?.70f:-.70f,z=i&2?-.40f:-.02f;box(v(x-.014f,.56f,z-.014f),v(x+.014f,1.62f,z+.014f),.004f);}for(int i=0;i<2;i++)box(v(-.715f,i?1.60f:1.08f,-.415f),v(.715f,i?1.64f:1.10f,-.005f),.004f);
            use(NEGRO,v(.035f,.025f,.018f),0);quad(v(-.66f,1.102f,-.05f),v(1.32f,0,0),v(0,0,-.32f));light(v(1.f,.86f,.72f),12.f);for(int i=0;i<2;i++)quad(v(-.62f,i?1.598f:1.078f,-.24f),v(1.24f,0,0),v(0,0,.035f));
            for(int sh=0;sh<2;sh++)for(int i=0;i<11;i++){F x=-.60f+.12f*i+in(-.03f,.03f),z=-.21f+in(-.10f,.10f),y=sh?1.10f:.565f;int kind=rnd()*3;V g=kind==0?v(.055f,.150f,.030f):kind==1?v(.095f,.185f,.045f):v(.120f,.075f,.040f);int n=kind==1?15:9;F h=in(.18f,.36f);
                for(int l=0;l<n;l++){F a=in(0,2*PI),t=in(.25f,1.1f),e=h*in(.55f,1.05f),w=kind==1?.010f:in(.020f,.038f);use(HOJA,mul(g,in(.7f,1.3f)),0);V d=v(sinf(a),0,cosf(a)),X=v(d.z,0,-d.x);V *p=grid_(2,6);for(int j=0;j<6;j++){F q_=j/5.f,ww=w*sinf(PI*powf(q_*.94f+.03f,.62f));V c=add(v(x,y,z),add(mul(d,e*t*q_*q_*.75f),v(0,e*(q_-.30f*t*q_*q_),0)));p[j*2]=sub(c,mul(X,ww));p[j*2+1]=add(c,mul(X,ww));}close_(p);}}
        }
        T=k;}
    // el telescopio, a la derecha, junto al vidrio
    {M k=T;F az=rad(66);T=turn(k,v(2.18f*sinf(az),0,2.18f*cosf(az)),rad(38),0,0);use(METAL,v(.16f,.16f,.165f),0);for(int i=0;i<3;i++){F a=rad(i*120+20);cyl(v(.34f*sinf(a),.0f,.34f*cosf(a)),v(.05f*sinf(a),.82f,.05f*cosf(a)),.013f,.020f,10,1);use(NEGRO,DARK,0);cyl(v(.34f*sinf(a),0,.34f*cosf(a)),v(.34f*sinf(a),.02f,.34f*cosf(a)),.026f,.018f,10,2);use(METAL,v(.16f,.16f,.165f),0);}
     use(METAL,v(.40f,.39f,.37f),0);cyl(v(0,.80f,0),v(0,.92f,0),.052f,.040f,18,3);box(v(-.032f,.90f,-.045f),v(.032f,1.06f,.045f),.008f);cyl(v(-.07f,1.03f,0),v(.10f,1.03f,0),.028f,.028f,14,3);
     T=turn(T,v(.0f,1.14f,.0f),0,-rad(20),0);use(PINTURA,mul(WHITE,1.05f),0);cyl(v(0,0,-.34f),v(0,0,.42f),.066f,.066f,28,0);use(NEGRO,DARK,0);cyl(v(0,0,.42f),v(0,0,.56f),.078f,.080f,28,0);cyl(v(0,0,.56f),v(0,0,.43f),.074f,.066f,28,0);{V *p=grid_(29,2);for(int i=0;i<=28;i++){F t=2*PI*i/28;p[i]=v(.080f*cosf(t),.080f*sinf(t),.56f);p[29+i]=v(.074f*cosf(t),.074f*sinf(t),.56f);}close_(p);}
     use(METAL,v(.55f,.36f,.13f),0);for(int i=0;i<3;i++)cyl(v(0,0,-.30f+i*.34f),v(0,0,-.275f+i*.34f),.070f,.070f,28,3);use(METAL,v(.25f,.25f,.25f),0);cyl(v(0,0,-.46f),v(0,0,-.34f),.032f,.045f,18,1);use(NEGRO,DARK,0);cyl(v(0,0,-.46f),v(0,.055f,-.475f),.020f,.018f,14,2);cyl(v(.052f,.072f,-.16f),v(.052f,.072f,.10f),.016f,.016f,14,3);use(METAL,v(.42f,.41f,.4f),0);for(int i=0;i<2;i++)cyl(v(i?.06f:-.06f,-.02f,-.30f),v(i?.095f:-.095f,-.02f,-.30f),.018f,.018f,12,3);T=k;}
    // un sillón a la derecha atrás y una mesita
    {M k=T;T=turn(k,v(1.42f,0,-1.12f),rad(-38),0,0);use(METAL,v(.30f,.29f,.27f),0);cyl(v(0,0,0),v(0,.018f,0),.25f,.24f,30,2);cyl(v(0,.018f,0),v(0,.27f,0),.032f,.032f,16,0);use(NEGRO,DARK,0);box(v(-.31f,.27f,-.30f),v(.31f,.32f,.32f),.02f);
     use(TELA,v(.40f,.175f,.060f),0);box(v(-.31f,.32f,-.27f),v(.31f,.45f,.36f),.045f);T=turn(T,v(0,.42f,-.27f),0,rad(14),0);box(v(-.31f,0,-.13f),v(.31f,.66f,.0f),.045f);use(NEGRO,DARK,0);box(v(-.32f,-.08f,-.155f),v(.32f,.60f,-.125f),.012f);
     T=turn(k,v(1.42f,0,-1.12f),rad(-38),0,0);for(int s=-1;s<=1;s+=2){use(METAL,v(.34f,.33f,.31f),0);box(v(s*.36f-.022f,.30f,-.20f),v(s*.36f+.022f,.60f,-.15f),.006f);box(v(s*.36f-.022f,.30f,.20f),v(s*.36f+.022f,.60f,.25f),.006f);use(TELA,v(.13f,.13f,.135f),0);box(v(s*.36f-.040f,.595f,-.24f),v(s*.36f+.040f,.635f,.30f),.014f);}
     T=turn(k,v(.62f,0,-1.62f),rad(-20),0,0);use(METAL,v(.30f,.29f,.27f),0);cyl(v(0,0,0),v(0,.014f,0),.17f,.165f,28,2);cyl(v(0,.014f,0),v(0,.42f,0),.018f,.018f,12,0);use(PINTURA,v(.13f,.13f,.135f),0);cyl(v(0,.42f,0),v(0,.442f,0),.25f,.25f,40,3);use(TELA,v(.30f,.055f,.035f),0);box(v(-.13f,.442f,-.09f),v(.03f,.462f,.13f),.003f);use(TELA,v(.10f,.16f,.20f),0);box(v(-.12f,.462f,-.08f),v(.035f,.480f,.125f),.003f);T=k;}
    // armarios bajos y cajones a los lados de la puerta
    for(int s=-1;s<=1;s+=2)for(int i=0;i<2;i++){M k=T;F az=rad(180-s*(27.5f+i*13.6f));T=turn(k,v(2.80f*sinf(az),0,2.80f*cosf(az)),az+PI,0,0);if(i==0||1){use(PINTURA,mul(WHITE,i?.75f:.95f),9);box(v(-.30f,.06f,-.28f),v(.30f,.94f,.0f),.014f);use(NEGRO,DARK,0);box(v(-.28f,0,-.26f),v(.28f,.06f,-.03f),.004f);use(METAL,v(.42f,.41f,.39f),0);for(int h=0;h<3;h++){V g[4]={{-.09f,.21f+.29f*h,.0f},{-.09f,.21f+.29f*h,.024f},{.09f,.21f+.29f*h,.024f},{.09f,.21f+.29f*h,.0f}};tube(g,4,.006f,8);}}T=k;}
    T=base;
}
static void truss(F len_,F w,int n){for(int i=0;i<4;i++){F x=(i&1?1:-1)*w,y=(i&2?1:-1)*w;cyl(v(x,y,0),v(x,y,len_),w*.09f,w*.09f,6,0);}for(int i=0;i<=n;i++){F z=len_*i/n;for(int k=0;k<4;k++){V a=v(k==0||k==3?-w:w,k<2?-w:w,z),b=v(k<2?w:-w,k==0||k==3?-w:w,z);if(k==0)a=v(-w,-w,z),b=v(w,-w,z);if(k==1)a=v(w,-w,z),b=v(w,w,z);if(k==2)a=v(w,w,z),b=v(-w,w,z);if(k==3)a=v(-w,w,z),b=v(-w,-w,z);cyl(a,b,w*.055f,w*.055f,5,0);if(i<n){V c=b;c.z=len_*(i+1)/n;cyl(a,c,w*.05f,w*.05f,5,0);}}}}
static void outside(void){
    pen.far=1;M base=T;
    // la cubierta de la estación, debajo de la ventana, con sus paneles
    T.o=C;use(PINTURA,mul(WHITE,1.05f),10);{const F s[5][2]={{3.36f,.36f},{4.6f,-.10f},{6.6f,-1.1f},{8.4f,-2.7f},{9.2f,-4.9f}};lathe(s,5,rad(-140),rad(140),4,0);}use(METAL,v(.4f,.39f,.37f),0);{const F s[4][2]={{3.36f,.36f},{3.30f,.36f},{3.30f,.47f},{3.36f,.47f}};F t[2][2]={{3.40f,.34f},{3.34f,.46f}};lathe((const F(*)[2])t,2,rad(-140),rad(140),4,0);(void)s;}
    for(int i=0;i<13;i++){F a=rad(-126+i*21);use(METAL,v(.5f,.49f,.46f),0);V d=v(sinf(a),0,cosf(a));V g[4]={add(mul(d,4.9f),v(0,-.22f,0)),add(mul(d,4.95f),v(0,-.10f,0)),add(mul(d,5.6f),v(0,-.42f,0)),add(mul(d,5.65f),v(0,-.60f,0))};tube(g,4,.022f,6);
        if(i%3==1){M k=T;T=turn(k,add(mul(d,5.9f),v(0,-.75f,0)),a,-.50f,0);use(FOIL,v(.62f,.40f,.13f),0);box(v(-.42f,0,-.35f),v(.42f,.34f,.35f),.04f);use(METAL,v(.4f,.4f,.4f),0);cyl(v(.1f,.34f,0),v(.1f,.62f,0),.03f,.03f,8,0);use(PINTURA,WHITE,0);cyl(v(.1f,.62f,0),v(.1f,.74f,0),.02f,.20f,18,0);T=k;}}
    T=base;
    // el brazo de la izquierda, con los paneles solares
    M arm=turn(T,v(-7.5f,-2.6f,5.5f),rad(-52),rad(4),0);T=arm;use(METAL,v(.42f,.41f,.39f),0);truss(46,.62f,19);
    for(int g=0;g<2;g++)for(int s=-1;s<=1;s+=2){F z=17+g*19;T=arm;use(METAL,v(.36f,.35f,.34f),0);cyl(v(0,0,z),v(s*2.4f,0,z),.20f,.16f,12,2);T=turn(arm,v(s*2.4f,0,z),0,rad(-34),0);use(METAL,v(.45f,.44f,.42f),0);cyl(v(0,0,0),v(s*21,0,0),.075f,.05f,8,0);
        for(int h=-1;h<=1;h+=2){for(int c=0;c<6;c++){use(SOLAR,v(.055f,.075f,.16f),0);V a=v(s>0?.8f+c*3.35f:-.8f-c*3.35f-3.2f,0,h>0?.22f:-3.9f);quad(add(a,v(0,.012f,3.68f)),v(3.2f,0,0),v(0,0,-3.68f));use(FOIL,v(.50f,.33f,.12f),0);quad(add(a,v(0,-.012f,0)),v(3.2f,0,0),v(0,0,3.68f));}}}
    T=turn(arm,v(0,0,11),0,0,0);use(PINTURA,mul(WHITE,1.1f),11);for(int i=0;i<4;i++)quad(v(-.4f+0*i,-1.2f-i*2.05f,1.6f),v(0,0,-3.2f),v(0,-1.95f,0)),quad(v(-.44f,-1.2f-i*2.05f,-1.6f),v(0,0,3.2f),v(0,-1.95f,0));
    // módulos: un cilindro largo abajo a la derecha, y el de acople con la cápsula
    T=turn(base,v(6.5f,-6.2f,8.f),rad(38),rad(3),0);use(PINTURA,mul(WHITE,1.08f),12);cyl(v(0,0,0),v(0,0,9),2.1f,2.1f,40,0);cyl(v(0,0,9),v(0,0,10.2f),2.1f,1.25f,40,0);cyl(v(0,0,-1.2f),v(0,0,0),1.2f,2.1f,40,0);use(METAL,v(.36f,.35f,.34f),0);for(int i=0;i<4;i++)cyl(v(0,0,.2f+i*2.85f),v(0,0,.42f+i*2.85f),2.16f,2.16f,40,3);cyl(v(0,0,10.2f),v(0,0,11.f),1.05f,1.05f,30,2);
    for(int i=0;i<7;i++){F a=rad(20+i*47),z=1.2f+i*1.1f;V d=v(sinf(a),cosf(a),0);use(i%2?FOIL:PINTURA,i%2?v(.62f,.40f,.13f):mul(WHITE,.8f),0);M k=T;T=turn(k,add(mul(d,2.1f),v(0,0,z)),0,0,-a);box(v(-.3f,-.05f,-.4f),v(.3f,.28f,.4f),.03f);T=k;}
    use(METAL,v(.5f,.49f,.46f),0);for(int k=0;k<3;k++){F a=rad(-30+k*30);cyl(v(2.2f*sinf(a),2.2f*cosf(a),.4f),v(2.2f*sinf(a),2.2f*cosf(a),8.6f),.022f,.022f,6,0);}light(v(1,.80f,.55f),2.2f);for(int i=0;i<3;i++){F a=rad(8);V p=v(2.108f*sinf(a),2.108f*cosf(a),2.2f+i*2.4f);M k=T;T=turn(k,p,0,0,-a);cyl(v(0,-.01f,0),v(0,.004f,0),.19f,.19f,20,2);use(METAL,v(.3f,.3f,.3f),0);cyl(v(0,-.02f,0),v(0,.03f,0),.26f,.24f,20,0);light(v(1,.80f,.55f),2.2f);T=k;}
    // la cápsula acoplada
    {M k=T;T=turn(k,v(0,0,11.f),0,0,.3f);use(PINTURA,mul(WHITE,1.12f),0);cyl(v(0,0,.35f),v(0,0,2.9f),.85f,1.75f,40,0);cyl(v(0,0,0),v(0,0,.35f),.80f,.85f,30,0);use(FOIL,v(.55f,.36f,.12f),0);cyl(v(0,0,2.9f),v(0,0,4.5f),1.75f,1.75f,40,0);use(METAL,v(.25f,.25f,.25f),0);cyl(v(0,0,4.5f),v(0,0,4.9f),1.75f,1.2f,40,2);cyl(v(0,0,4.9f),v(0,0,5.7f),.35f,.62f,24,0);use(NEGRO,DARK,0);for(int i=0;i<4;i++){F a=rad(i*90+20);V d=v(sinf(a),cosf(a),0);M m=T;T=turn(m,add(mul(d,1.18f),v(0,0,1.25f)),0,0,-a);T=turn(T,v(0,0,0),0,-.34f,0);box(v(-.17f,-.02f,-.14f),v(.17f,.02f,.14f),.015f);T=m;}
     for(int s=-1;s<=1;s+=2){use(SOLAR,v(.055f,.075f,.16f),0);quad(v(s>0?1.9f:-5.9f,0,4.2f),v(4,0,0),v(0,0,-1.2f));use(FOIL,v(.5f,.33f,.12f),0);quad(v(s>0?1.9f:-5.9f,-.01f,3.f),v(4,0,0),v(0,0,1.2f));}T=k;}
    // una antena, a la derecha
    T=turn(base,v(8.5f,-4.3f,10.5f),rad(100),rad(-50),0);use(METAL,v(.42f,.41f,.39f),0);truss(6,.22f,9);{const F s[7][2]={{.05f,0},{.4f,.04f},{.8f,.15f},{1.2f,.34f},{1.6f,.60f},{1.9f,.86f},{2.05f,1.0f}};T=turn(T,v(0,0,6.1f),0,rad(-62),0);use(PINTURA,mul(WHITE,1.1f),0);lathe(s,7,0,2*PI,9,1);use(PINTURA,mul(WHITE,.8f),0);T=turn(T,v(0,-.035f,0),0,0,0);lathe(s,7,0,2*PI,9,0);T=turn(T,v(0,.035f,0),0,0,0);use(METAL,v(.4f,.4f,.4f),0);for(int i=0;i<3;i++){F a=rad(i*120);cyl(v(1.4f*sinf(a),.45f,1.4f*cosf(a)),v(0,1.7f,0),.025f,.025f,6,0);}cyl(v(0,1.6f,0),v(0,1.85f,0),.14f,.10f,12,3);}
    T=base;pen.far=0;
}
#include "horno.h"
