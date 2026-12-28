// El cuarto y todo lo que tiene adentro
static void shell(void){
    F L_=hypotf(HW,TOP-EAVE);V up=v(-HW/L_,(TOP-EAVE)/L_,0);   // (subiendo por el techo de la derecha)
    use(MADERA,OAK,20);quad(v(-HW,0,FZ),v(2*HW,0,0),v(0,0,BZ-FZ));   // piso de tablas
    // paredes de los costados: friso de madera abajo y revoque arriba
    for(int s=-1;s<=1;s+=2){use(YESO,CREAM,0);if(s>0)quad(v(HW,.92f,BZ),v(0,0,FZ-BZ),v(0,EAVE-.92f,0));else quad(v(-HW,.92f,FZ),v(0,0,BZ-FZ),v(0,EAVE-.92f,0));
        use(MADERA,mul(OAK,.62f),21);if(s>0)quad(v(HW-.012f,.10f,BZ),v(0,0,FZ-BZ),v(0,.78f,0));else quad(v(-HW+.012f,.10f,FZ),v(0,0,BZ-FZ),v(0,.78f,0));
        wood(mul(OAK,.55f));F a=s>0?HW-.035f:-HW,b=s>0?HW:-HW+.035f;box(v(a,.88f,BZ),v(b,.925f,FZ),.006f);box(v(s>0?HW-.022f:-HW,0,BZ),v(s>0?HW:-HW+.022f,.11f,FZ),.005f);}
    // la pared de atrás, de ladrillo, hasta la cumbrera
    use(LADRILLO,v(.44f,.205f,.120f),0);{V *p=grid_(3,2);for(int i=0;i<3;i++){F x=i*HW-HW;p[i]=v(x,0,BZ);p[3+i]=v(x,roof(x),BZ);}close_(p);}
    // el techo de tablas, con un vidrio en cada agua
    F a0=.80f,a1=1.95f,z0=-1.95f,z1=-.95f;
    for(int s=-1;s<=1;s+=2){V o=v(s*HW,EAVE,0),u=v(s*up.x,up.y,0);
        #define SL(d_,z_) add(add(o,mul(u,d_)),v(0,0,z_))
        F za[4]={BZ,z0,z1,FZ},da[4]={0,a0,a1,L_};for(int i=0;i<3;i++)for(int j=0;j<3;j++){if(i==1&&j==1)continue;use(MADERA,PINE,22);V A=SL(da[j],za[i]),B=SL(da[j],za[i+1]),C_=SL(da[j+1],za[i]),D=SL(da[j+1],za[i+1]);if(s>0)quad4(A,B,C_,D);else quad4(B,A,D,C_);}
        // el marco de cada vidrio: el espesor del techo y la moldura
        V n=v(s*(TOP-EAVE)/L_,HW/L_,0);V e=mul(n,.16f);wood(mul(PINE,.95f));V q[4]={SL(a0,z0),SL(a0,z1),SL(a1,z1),SL(a1,z0)};for(int i=0;i<4;i++){V A=q[i],B=q[(i+1)%4];if(s>0)quad(A,sub(B,A),e);else quad(B,sub(A,B),e);}
        V in_=mul(n,-.012f);for(int i=0;i<4;i++){V A=add(q[i],in_),B=add(q[(i+1)%4],in_);V d=norm(sub(B,A));wood(mul(OAK,.8f));beam(sub(A,mul(d,.035f)),add(B,mul(d,.035f)),fabsf(d.z)>.5f?u:v(0,0,1),.07f,.024f);}
        use(METAL,IRON,0);V c0=add(SL((a0+a1)/2,z0),e),c1=add(SL((a0+a1)/2,z1),e);beam(c0,c1,u,.035f,.03f);
        // cabios
        for(int i=0;i<6;i++){F z=BZ+.12f+i*1.03f;if(z>z0-.05f&&z<z1+.05f){for(int h=0;h<2;h++){wood(mul(OAK,.55f));V A=add(SL(h?a1+.08f:0,z),mul(n,-.07f)),B=add(SL(h?L_-.03f:a0-.08f,z),mul(n,-.07f));beam(A,B,v(0,0,1),.075f,.14f);}wood(mul(OAK,.55f));}
            else{wood(mul(OAK,.55f));beam(add(SL(0,z),mul(n,-.07f)),add(SL(L_-.03f,z),mul(n,-.07f)),v(0,0,1),.075f,.14f);}}
        wood(mul(OAK,.55f));beam(add(SL(a0-.075f,z0-.62f),mul(n,-.06f)),add(SL(a0-.075f,z1+.55f),mul(n,-.06f)),u,.07f,.11f);beam(add(SL(a1+.075f,z0-.62f),mul(n,-.06f)),add(SL(a1+.075f,z1+.55f),mul(n,-.06f)),u,.07f,.11f);
        wood(mul(OAK,.50f));beam(v(s*(HW-.05f),EAVE-.02f,BZ),v(s*(HW-.05f),EAVE-.02f,FZ),v(1,0,0),.10f,.13f);
    }
    wood(mul(OAK,.50f));beam(v(0,TOP-.13f,BZ),v(0,TOP-.13f,FZ),v(1,0,0),.12f,.22f);
    // tirantes, con sus péndolas
    for(int i=0;i<2;i++){F z=-.62f-i*1.72f;F y=2.72f,x=HW-(y-EAVE)*HW/(TOP-EAVE)-.02f;wood(mul(OAK,.55f));beam(v(-x,y,z),v(x,y,z),v(0,0,1),.10f,.17f);wood(mul(OAK,.55f));beam(v(0,y+.08f,z),v(0,TOP-.22f,z),v(0,0,1),.09f,.11f);
        for(int s=-1;s<=1;s+=2)for(int k=0;k<2;k++){use(METAL,IRON,0);cyl(v(s*(x-.16f-k*.09f),y,z+.05f),v(s*(x-.16f-k*.09f),y,z+.062f),.016f,.014f,6,2);}}
}
static void window_(void){   // el ventanal: antepecho, banco, montantes y vidrio hasta la cumbrera
    const F S=.56f;use(YESO,CREAM,0);quad(v(-HW,0,FZ-.02f),v(0,S,0),v(2*HW,0,0));
    wood(mul(OAK,.7f));box(v(-HW,S-.02f,FZ-.16f),v(HW,S+.02f,FZ+.02f),.008f);
    V dark=v(.070f,.042f,.026f);
    #define POST(x_,w_) {F y1=roof(x_)-.10f;wood(dark);box(v((x_)-(w_)/2,S+.02f,FZ-.085f),v((x_)+(w_)/2,y1,FZ+.03f),.006f);wood(dark);for(int k_=-1;k_<=1;k_+=2)box(v((x_)+k_*((w_)/2+.006f)-.008f,S+.02f,FZ-.03f),v((x_)+k_*((w_)/2+.006f)+.008f,y1,FZ-.008f),.002f);}
    POST(-.98f,.075f)POST(.98f,.075f)POST(-HW+.045f,.09f)POST(HW-.045f,.09f)POST(-1.80f,.05f)POST(1.80f,.05f)
    wood(dark);box(v(-HW,2.22f,FZ-.08f),v(HW,2.30f,FZ+.03f),.006f);wood(dark);box(v(-HW,S+.018f,FZ-.09f),v(HW,S+.075f,FZ+.03f),.006f);
    for(int s=-1;s<=1;s+=2){F L_=hypotf(HW,TOP-EAVE);V n=v(s*(TOP-EAVE)/L_,HW/L_,0);wood(dark);beam(add(v(s*HW,EAVE,FZ-.03f),mul(n,-.075f)),add(v(0,TOP,FZ-.03f),mul(n,-.075f)),v(0,0,1),.11f,.13f);}
    wood(dark);box(v(-.035f,2.30f,FZ-.07f),v(.035f,TOP-.2f,FZ+.03f),.006f);
    // manijas de las dos hojas del medio
    for(int s=-1;s<=1;s+=2){use(METAL,BRASS,0);box(v(s*.925f-.010f,1.16f,FZ-.095f),v(s*.925f+.010f,1.27f,FZ-.082f),.003f);cyl(v(s*.925f,1.225f,FZ-.095f),v(s*.925f,1.225f,FZ-.125f),.007f,.007f,8,0);V h[4]={{s*.925f,1.225f,FZ-.122f},{s*.925f,1.20f,FZ-.128f},{s*.925f,1.15f,FZ-.128f},{s*.925f,1.12f,FZ-.124f}};tube(h,4,.0075f,8);}
    // el banco, con cajones y almohadones
    wood(mul(OAK,.72f));box(v(-HW+.02f,.385f,FZ-.62f),v(HW-.02f,.42f,FZ-.10f),.008f);use(MADERA,mul(OAK,.60f),0);quad(v(HW,.06f,FZ-.57f),v(-2*HW,0,0),v(0,.33f,0));use(NEGRO,v(.02f,.015f,.012f),0);quad(v(HW,0,FZ-.53f),v(-2*HW,0,0),v(0,.07f,0));
    for(int i=0;i<5;i++){F x=-HW+.04f+i*1.04f;wood(mul(OAK,.72f));box(v(x+.02f,.09f,FZ-.592f),v(x+1.0f,.365f,FZ-.565f),.008f);use(METAL,BRASS,0);V h[4]={{x+.44f,.245f,FZ-.59f},{x+.44f,.240f,FZ-.616f},{x+.58f,.240f,FZ-.616f},{x+.58f,.245f,FZ-.59f}};tube(h,4,.006f,8);}
    V lin=v(.38f,.345f,.29f),rust=v(.36f,.115f,.035f),mus=v(.46f,.27f,.07f),char_=v(.085f,.085f,.092f);
    for(int i=0;i<4;i++){static const F X[4]={-2.02f,-1.0f,1.0f,2.02f};if(i==1||i==2){}cushion(v(X[i]-.50f,.42f,FZ-.61f),v(X[i]+.50f,.515f,FZ-.15f),lin,TELA);}
    struct{F x,r,y;V c;int m;} pl[5]={{-2.26f,.06f,.50f,rust,TELA},{-1.80f,-.16f,-.35f,char_,TELA},{-1.37f,.12f,.30f,mus,TELA},{2.24f,-.08f,-.5f,mus,TELA},{1.79f,.14f,.35f,rust,TELA}};
    for(int i=0;i<5;i++){M k=T;T=turn(k,v(pl[i].x,.72f,FZ-.27f),pl[i].y*.4f,PI/2-.30f,pl[i].r);cushion(v(-.215f,-.065f,-.215f),v(.215f,.065f,.215f),pl[i].c,pl[i].m);T=k;}
    // en el medio: una bandeja con té, un libro abierto, y plantas en el alféizar
    {M k=T;T=turn(k,v(.10f,.42f,FZ-.36f),.12f,0,0);wood(WALNUT);box(v(-.23f,0,-.15f),v(.23f,.012f,.15f),.004f);for(int s=-1;s<=1;s+=2){box(v(s*.226f-.006f,.0f,-.15f),v(s*.226f+.006f,.035f,.15f),.003f);box(v(-.23f,0,s*.146f-.006f),v(.23f,.028f,s*.146f+.006f),.003f);}
     use(LOZA,v(.10f,.115f,.12f),0);T=turn(T,v(-.09f,.012f,0),.5f,0,0);const F t_[9][2]={{.045f,0},{.068f,.012f},{.082f,.045f},{.080f,.080f},{.060f,.105f},{.040f,.113f},{.040f,.118f},{.016f,.126f},{.0001f,.127f}};lathe(t_,9,0,2*PI,10,0);cyl(v(0,.126f,0),v(0,.142f,0),.008f,.011f,12,2);V sp[4]={{.070f,.045f,0},{.105f,.060f,0},{.122f,.090f,0},{.138f,.108f,0}};tube(sp,4,.011f,10);use(METAL,IRON,0);V hh[9];for(int i=0;i<9;i++){F a=PI*i/8;hh[i]=v(0,.085f+.105f*sinf(a),.078f*cosf(a));}tube(hh,9,.004f,8);
     T=turn(k,v(.10f,.42f,FZ-.36f),.12f,0,0);for(int i=0;i<2;i++){M m=T;T=turn(m,v(.13f,.012f,i?.065f:-.065f),i*1.f,0,0);use(LOZA,i?v(.33f,.13f,.05f):v(.10f,.115f,.12f),0);const F c_[5][2]={{.022f,0},{.032f,.010f},{.036f,.055f},{.0335f,.055f},{.030f,.010f}};lathe(c_,5,0,2*PI,14,0);use(LOZA,v(.20f,.065f,.012f),0);ring(.0001f,.0335f,.047f,0,2*PI,20,1);T=m;}T=k;}
    {M k=T;T=turn(k,v(-.42f,.421f,FZ-.38f),-.35f,0,0);use(LIBRO,v(.30f,.055f,.035f),6);box(v(-.165f,0,-.11f),v(.165f,.005f,.11f),.001f);for(int s=-1;s<=1;s+=2){use(LIBRO,PAPER,9);V *p=grid_(7,2);for(int j=0;j<2;j++)for(int i=0;i<7;i++){F q=s>0?i/6.f:1-i/6.f;p[j*7+i]=v(s*q*.155f,.006f+.020f*powf(1-q,.6f)*sinf(PI*fminf(1,q*3+.12f)*.5f)+.004f,.104f-j*.208f);}close_(p);}T=k;}
    {static const F X[4]={-1.40f,.62f,1.32f,2.22f};for(int i=0;i<4;i++){F r=i==1?.045f:.062f;pot(v(X[i],S+.02f,FZ-.125f),r,r*1.7f,i==0?v(.40f,.16f,.075f):i==1?v(.55f,.52f,.46f):i==2?v(.12f,.13f,.135f):v(.40f,.16f,.075f),LOZA);int n=i==1?16:i==2?26:20;for(int l=0;l<n;l++){F a=l*2.39996f,q=l/(n-1.f);V g=i==0?v(.045f,.105f,.030f):i==1?v(.085f,.13f,.060f):i==2?v(.060f,.125f,.035f):v(.105f,.13f,.035f);use(HOJA,vary(g,.3f),0);V d=v(sinf(a),0,cosf(a)*.7f);leaf(v(X[i]+d.x*.012f,S+.02f+r*1.5f,FZ-.125f+d.z*.012f),norm(add(d,v(0,1.5f*(1-q),0))),v(0,1,0),i==1?.09f:in(.13f,.24f),i==1?.012f:i==2?.010f:.022f,i==1?.1f:in(.25f,.65f),7,.35f);}}}
    // una guirnalda de luces que sigue el borde del techo
    for(int s=-1;s<=1;s+=2){V q[40];int n=0;for(int i=0;i<=13;i++){F x=s*(HW-.22f-i*.172f);V b=v(x,roof(x)-.215f-(i%2?.035f:.0f),FZ-.13f);q[n++]=b;}use(NEGRO,v(.03f,.025f,.02f),0);tube(q,n,.0028f,5);for(int i=0;i<n;i++){M k=T;T=turn(k,q[i],0,0,0);use(METAL,BRASS,0);cyl(v(0,0,0),v(0,-.016f,0),.006f,.006f,8,0);light(v(1,.62f,.28f),16.f);const F b_[5][2]={{.0001f,-.052f},{.010f,-.046f},{.0135f,-.034f},{.010f,-.022f},{.005f,-.014f}};lathe(b_,5,0,2*PI,45,0);T=k;}}
}
static void library(void){   // la biblioteca, a lo largo de la pared izquierda
    const F x0=-HW+.02f,x1=-HW+.34f,za=-2.55f,zb=1.42f;const int B=5;static const F Y[8]={.10f,.43f,.77f,1.09f,1.40f,1.70f,1.98f};F bw=(zb-za)/B;
    V w=WALNUT;wood(w);box(v(x0,0,za-.01f),v(x1-.02f,.10f,zb+.01f),.006f);for(int i=0;i<=B;i++){wood(w);F z=za+i*bw;box(v(x0,.0f,z-.014f),v(x1,2.0f,z+.014f),.004f);}
    use(MADERA,mul(w,.6f),0);quad(v(x0+.004f,.1f,zb),v(0,0,za-zb),v(0,1.9f,0));wood(w);box(v(x0,1.98f,za-.03f),v(x1+.02f,2.015f,zb+.03f),.006f);
    for(int b=0;b<B;b++)for(int s=0;s<6;s++){F z=za+b*bw+.016f,z2=z+bw-.032f,y=Y[s],h=Y[s+1]-Y[s]-.03f;wood(w);box(v(x0,y-.022f,z-.004f),v(x1-.006f,y,z2+.004f),.003f);
        if(s>=2){light(WARM,5.5f);quad(v(x1-.045f,y+h+.006f,z+.03f),v(.010f,0,0),v(0,0,z2-z-.06f));use(METAL,BRASS,0);box(v(x1-.034f,y+h-.002f,z+.02f),v(x1-.030f,y+h+.008f,z2-.02f),0);}
        int special=(b*7+s*3)%11;F q=z+.004f;
        if(special==4||special==9){   // un hueco con un objeto y pocos libros
            F stop=z2-.40f;while(q<stop){F t=in(.018f,.046f),hh=h*in(.66f,.93f);book(x1-in(.03f,.06f),q,t,hh,in(.17f,.235f),y);q+=t+.0015f;}
            V c=v(x1-.15f,y,z2-.19f);M k=T;T=turn(k,c,rad(90)+in(-.3f,.3f),0,0);
            if(s%3==0){use(METAL,BRASS,0);cyl(v(0,0,0),v(0,.012f,0),.055f,.045f,22,2);cyl(v(0,.012f,0),v(0,.05f,0),.006f,.006f,8,0);V a_[15];for(int i=0;i<15;i++){F a=-1.35f+i*2.7f/14;a_[i]=v(.092f*cosf(a)*.0f+.094f*cosf(a),.148f+.094f*sinf(a),0);}tube(a_,15,.004f,8);use(CUADRO,v(.25f,.30f,.30f),3);F pr[13][2];for(int i=0;i<13;i++){F a=-PI/2+PI*i/12;pr[i][0]=fmaxf(.0001f,.086f*cosf(a));pr[i][1]=.148f+.086f*sinf(a);}lathe((const F(*)[2])pr,13,0,2*PI,12,0);}
            else if(s%3==1){pot(v(0,0,0),.055f,.10f,v(.55f,.52f,.46f),LOZA);for(int l=0;l<18;l++){F a=l*2.39996f;use(HOJA,vary(v(.055f,.125f,.035f),.3f),0);V d=v(sinf(a),0,cosf(a));leaf(v(0,.09f,0),norm(add(d,v(0,.9f,0))),v(0,1,0),in(.09f,.17f),.016f,in(.5f,1.1f),7,.3f);}}
            else{use(LOZA,v(.33f,.12f,.045f),0);const F t_[8][2]={{.035f,0},{.060f,.03f},{.070f,.075f},{.055f,.120f},{.026f,.150f},{.022f,.175f},{.030f,.188f},{.024f,.186f}};lathe(t_,8,0,2*PI,11,0);T=turn(k,add(c,v(.02f,0,.11f)),.2f,0,0);use(LOZA,v(.10f,.115f,.12f),0);const F u_[6][2]={{.025f,0},{.042f,.02f},{.044f,.05f},{.030f,.075f},{.024f,.082f},{.020f,.080f}};lathe(u_,6,0,2*PI,14,0);}
            T=k;
        }else{int stack=special==2||special==7;F stop=stack?z2-.27f:z2-.012f;
            while(q<stop-.012f){F t=in(.014f,.050f);if(rnd()<.25f){int n=3+rnd()*4;t=in(.022f,.034f);F hh=h*in(.70f,.94f),d=in(.18f,.24f);uint32_t s0=rs;for(int i=0;i<n&&q+t<stop;i++){uint32_t s1=rs;rs=s0;book(x1-.04f,q,t,hh,d,y);rs=s1;q+=t+.0012f;}continue;}   // (una colección)
                if(q+t>stop)t=stop-q;book(x1-in(.025f,.065f),q,t,h*in(.62f,.95f),in(.16f,.24f),y);q+=t+in(.0008f,.002f);}
            if(stack){F yy=y;int n=3+rnd()*4;for(int i=0;i<n&&yy<y+h-.07f;i++){F t=in(.022f,.045f);static const V C[5]={{.30f,.055f,.035f},{.055f,.085f,.13f},{.42f,.27f,.10f},{.13f,.19f,.20f},{.20f,.16f,.12f}};lying(v(x1-.14f+in(-.01f,.01f),yy,z2-.135f),PI+in(-.06f,.06f),in(.17f,.21f),in(.20f,.24f),t,vary(C[(int)(rnd()*5)],.2f));yy+=t+.0008f;}}
        }}
    // arriba: cajas, una planta que cae y una valija
    use(TELA,v(.20f,.165f,.12f),0);box(v(x0+.02f,2.017f,-2.35f),v(x1-.03f,2.19f,-1.93f),.008f);box(v(x0+.02f,2.017f,-1.88f),v(x1-.04f,2.16f,-1.50f),.008f);
    use(CUERO,v(.22f,.085f,.032f),0);box(v(x0+.03f,2.017f,-1.15f),v(x1-.03f,2.20f,-.60f),.022f);use(METAL,BRASS,0);for(int s=-1;s<=1;s+=2)box(v(x1-.031f,2.09f,-.875f+s*.16f-.018f),v(x1-.022f,2.13f,-.875f+s*.16f+.018f),.002f);
    for(int pp=0;pp<2;pp++){F z=pp?1.12f:.08f;pot(v(x1-.13f,2.016f,z),.085f,.14f,pp?v(.40f,.16f,.075f):v(.55f,.52f,.46f),LOZA);for(int l=0;l<9;l++){F a=rad(-10+l*25),L_=in(.35f,.95f);V q[14];for(int i=0;i<14;i++){F t=i/13.f;F out=.11f+.05f*sinf(a*3+l);q[i]=v(x1-.13f+fminf(1,t*4)*(.17f+.02f*(l%3)),2.15f+.05f*sinf(PI*fminf(1,t*4))-L_*fmaxf(0,t-.22f),z+cosf(a)*out*fminf(1,t*3)+.02f*sinf(t*9+l));}use(HOJA,v(.05f,.075f,.025f),0);tube(q,14,.0018f,4);for(int i=2;i<14;i++){use(HOJA,vary(v(.060f,.135f,.035f),.35f),0);F s=i&1?1:-1;leaf(q[i],norm(v(.55f,-.15f,s*.8f)),v(0,1,0),in(.045f,.075f),in(.016f,.024f),.5f,5,.25f);}}}
}
static void reading(void){   // el sillón de cuero, su lámpara de pie, la mesita y la alfombra
    {use(ALFOMBRA,v(.36f,.30f,.22f),1);const F w=1.42f,d=1.05f,z=-.12f;V *p=grid_(9,9);for(int j=0;j<9;j++)for(int i=0;i<9;i++)p[j*9+i]=v(-w+2*w*i/8,.014f,z+d-2*d*j/8);close_(p);use(ALFOMBRA,v(.30f,.25f,.18f),0);box(v(-w-.004f,.001f,z-d-.004f),v(w+.004f,.0125f,z+d+.004f),.004f);
     use(TELA,v(.55f,.50f,.40f),0);for(int s=-1;s<=1;s+=2)for(int i=0;i<84;i++){F x=s*(w+.002f),zz=z-d+.012f+i*(2*d-.024f)/83;quad(v(x,.010f,zz-.004f),v(s*.045f,-.007f,in(-.006f,.006f)),v(0,0,s>0?-.008f:.008f));}}
    M k=T;T=turn(k,v(-1.52f,0,.98f),rad(118),0,0);V lea=v(.235f,.082f,.028f);   // (mira en diagonal hacia el medio)
    for(int s=-1;s<=1;s+=2)for(int t=-1;t<=1;t+=2){wood(WALNUT);cyl(v(s*.30f,.18f,t*.28f),v(s*.33f,0,t*.32f),.022f,.013f,14,0);}
    use(CUERO,mul(lea,.8f),0);box(v(-.36f,.17f,-.36f),v(.36f,.31f,.34f),.03f);cushion(v(-.29f,.30f,-.26f),v(.29f,.47f,.38f),lea,CUERO);
    for(int s=-1;s<=1;s+=2){cushion(v(s*.37f-.085f,.28f,-.36f),v(s*.37f+.085f,.62f,.36f),lea,CUERO);}
    {M m=T;T=turn(m,v(0,.42f,-.30f),0,PI/2+.24f,0);T=turn(T,v(0,0,0),0,0,0);cushion(v(-.31f,-.10f,-.58f),v(.31f,.10f,.10f),lea,CUERO);T=m;}
    {M m=T;use(TELA,v(.46f,.27f,.07f),0);V *p=grid_(9,17);for(int j=0;j<17;j++)for(int i=0;i<9;i++){F u=(i/8.f-.5f)*.34f,q=j/16.f*1.15f,x,y,z=.0f;z=u+.02f*sinf(q*9+i);if(q<.42f){x=.262f;y=.23f+q;}else if(q<.66f){F a=(q-.42f)/.24f*PI;x=.37f-.108f*cosf(a);y=.64f+.035f*sinf(a);}else{x=.478f+.012f*sinf(q*14);y=.64f-(q-.66f);}p[j*9+i]=v(x+.006f*sinf(i*2.1f+q*5),y+.003f*cosf(i*1.7f),z);}close_(p);T=m;}
    T=k;
    // la lámpara de pie, entre el sillón y el vidrio
    {V p=v(-2.02f,0,1.60f);use(METAL,BRASS,0);cyl(add(p,v(0,0,0)),add(p,v(0,.018f,0)),.135f,.130f,30,2);cyl(add(p,v(0,.018f,0)),add(p,v(0,1.36f,0)),.0085f,.0085f,12,0);shade(add(p,v(0,1.30f,0)),.205f,.150f,.25f,WARM,2.6f);light(v(1,.74f,.45f),60.f);M m=T;T=turn(m,add(p,v(0,1.40f,0)),0,0,0);const F b_[4][2]={{.0001f,-.035f},{.030f,-.012f},{.030f,.014f},{.0001f,.036f}};lathe(b_,4,0,2*PI,60,0);T=m;}
    // la mesita
    {M m=T;T=turn(m,v(-1.12f,0,1.44f),.3f,0,0);wood(WALNUT);cyl(v(0,.44f,0),v(0,.465f,0),.21f,.21f,40,3);for(int i=0;i<3;i++){F a=rad(120*i);wood(WALNUT);cyl(v(.10f*sinf(a),.44f,.10f*cosf(a)),v(.19f*sinf(a),0,.19f*cosf(a)),.015f,.010f,12,0);}lying(v(-.05f,.465f,.02f),.4f,.15f,.21f,.026f,v(.055f,.085f,.13f));lying(v(-.045f,.4915f,.015f),.15f,.14f,.19f,.020f,v(.42f,.27f,.10f));
     T=turn(T,v(.10f,.465f,-.05f),.8f,0,0);use(LOZA,v(.55f,.52f,.46f),0);const F c_[6][2]={{.030f,0},{.038f,.008f},{.040f,.085f},{.0370f,.086f},{.034f,.080f},{.033f,.02f}};lathe(c_,6,0,2*PI,13,0);use(LOZA,v(.035f,.016f,.008f),0);ring(.0001f,.0345f,.074f,0,2*PI,20,1);use(LOZA,v(.55f,.52f,.46f),0);V h[7]={{.038f,.068f,0},{.056f,.070f,0},{.067f,.058f,0},{.067f,.042f,0},{.060f,.028f,0},{.050f,.022f,0},{.037f,.022f,0}};tube(h,7,.0055f,8);
     // los anteojos sobre los libros
     T=turn(m,v(-1.12f,0,1.44f),.3f,0,0);T=turn(T,v(-.05f,.5125f,.03f),.5f,0,0);use(METAL,BRASS,0);for(int s=-1;s<=1;s+=2){V r[17];for(int i=0;i<17;i++){F a=2*PI*i/16;r[i]=v(s*.031f+.023f*cosf(a),.002f+.0f,.020f*sinf(a));r[i].y+=.012f+.010f*sinf(a);}tube(r,17,.0014f,5);V t_[3]={{s*.054f,.013f,.0f},{s*.056f,.012f,-.05f},{s*.055f,.002f,-.10f}};tube(t_,3,.0013f,5);}T=m;}
}
static void desk_(void){   // el escritorio, con su lámpara, sobre la pared derecha
    const F x0=1.90f,x1=HW-.03f,z0=-.55f,z1=1.25f,h=.75f;wood(mul(OAK,.85f));box(v(x0,h-.035f,z0),v(x1,h,z1),.006f);
    for(int i=0;i<4;i++){F x=i&1?x1-.05f:x0+.05f,z=i&2?z1-.06f:z0+.06f;wood(mul(OAK,.8f));box(v(x-.024f,0,z-.024f),v(x+.024f,h-.035f,z+.024f),.005f);}wood(mul(OAK,.8f));box(v(x0+.03f,h-.15f,z0+.05f),v(x0+.05f,h-.035f,z1-.05f),.004f);
    for(int i=0;i<2;i++){F z=z0+.14f+i*.80f;wood(mul(OAK,.92f));box(v(x0+.012f,h-.142f,z),v(x0+.032f,h-.042f,z+.70f),.004f);use(METAL,BRASS,0);cyl(v(x0+.012f,h-.09f,z+.35f),v(x0-.012f,h-.09f,z+.35f),.008f,.013f,14,2);}
    // la lámpara articulada
    {V b=v(2.40f,h,1.02f);use(METAL,IRON,0);cyl(b,add(b,v(0,.022f,0)),.085f,.078f,28,2);V a=add(b,v(0,.022f,0)),c=v(2.44f,1.12f,1.12f),d=v(2.18f,1.32f,.80f);for(int s=-1;s<=1;s+=2){V o=v(.0f,0,s*.011f);cyl(add(a,o),add(c,o),.0045f,.0045f,8,0);cyl(add(c,o),add(d,o),.0045f,.0045f,8,0);}use(METAL,BRASS,0);cyl(add(c,v(0,0,-.022f)),add(c,v(0,0,.022f)),.014f,.014f,14,3);cyl(add(d,v(0,0,-.022f)),add(d,v(0,0,.022f)),.012f,.012f,14,3);
     M k=T;T=turn(k,d,.35f,.30f,.18f);use(METAL,v(.16f,.055f,.020f),0);const F s_[5][2]={{.095f,-.150f},{.088f,-.110f},{.055f,-.050f},{.024f,-.020f},{.018f,.012f}};lathe(s_,5,0,2*PI,10,0);use(YESO,v(.75f,.72f,.66f),0);const F t_[4][2]={{.093f,-.150f},{.086f,-.110f},{.053f,-.050f},{.020f,-.022f}};lathe(t_,4,0,2*PI,10,1);light(v(1,.76f,.48f),95.f);const F b_[4][2]={{.0001f,-.115f},{.024f,-.098f},{.026f,-.075f},{.010f,-.045f}};lathe(b_,4,0,2*PI,60,0);T=k;}
    // cuaderno, papeles, lápices, una radio y libros
    {M k=T;T=turn(k,v(2.16f,h+.001f,.42f),rad(90)+.08f,0,0);use(CUERO,v(.05f,.03f,.022f),0);box(v(-.30f,0,-.20f),v(.30f,.003f,.20f),.001f);for(int s=-1;s<=1;s+=2){use(LIBRO,PAPER,9);quad(v(s*.082f-.078f,.007f,.10f),v(.156f,0,0),v(0,0,-.21f));use(LIBRO,PAPER,8);box(v(s*.082f-.078f,.003f,-.11f),v(s*.082f+.078f,.0068f,.10f),0);}wood(v(.55f,.30f,.06f));cyl(v(.09f,.012f,.05f),v(.20f,.012f,-.07f),.0035f,.0035f,6,3);T=k;
     for(int i=0;i<5;i++){M m=T;T=turn(m,v(2.36f+in(-.03f,.03f),h+.001f+i*.0008f,-.02f+in(-.03f,.03f)),rad(90)+in(-.35f,.35f),0,0);use(LIBRO,mul(PAPER,in(.9f,1.1f)),i==4?10:11);quad(v(-.105f,0,.148f),v(.21f,0,0),v(0,0,-.297f));T=m;}
     T=turn(k,v(2.47f,h,.42f),0,0,0);use(LOZA,v(.33f,.13f,.05f),0);const F c_[5][2]={{.036f,0},{.040f,.006f},{.041f,.095f},{.037f,.095f},{.036f,.01f}};lathe(c_,5,0,2*PI,14,0);for(int i=0;i<9;i++){F a=i*2.4f;static const V C[4]={{.55f,.30f,.06f},{.30f,.055f,.035f},{.045f,.043f,.045f},{.055f,.085f,.13f}};wood(C[i%4]);cyl(v(.012f*sinf(a),.01f,.012f*cosf(a)),v(.036f*sinf(a+.4f),in(.15f,.19f),.036f*cosf(a+.4f)),.0036f,.0036f,6,2);}
     T=turn(k,v(2.43f,h,-.34f),rad(-90)+.12f,0,0);wood(WALNUT);box(v(-.15f,.008f,-.065f),v(.15f,.185f,.06f),.018f);use(TELA,v(.36f,.31f,.22f),0);box(v(-.135f,.025f,.058f),v(.03f,.168f,.064f),.003f);use(METAL,BRASS,0);cyl(v(.09f,.125f,.060f),v(.09f,.125f,.074f),.034f,.032f,24,2);for(int i=0;i<2;i++)cyl(v(.065f+i*.05f,.050f,.060f),v(.065f+i*.05f,.050f,.076f),.013f,.012f,16,2);light(v(1,.55f,.20f),5.f);quad(v(.045f,.168f,.0612f),v(.09f,0,0),v(0,.006f,0));T=k;
     F yy=h;for(int i=0;i<5;i++){static const V C[5]={{.13f,.19f,.20f},{.42f,.27f,.10f},{.30f,.055f,.035f},{.64f,.60f,.52f},{.075f,.11f,.070f}};F t=in(.022f,.040f);lying(v(2.44f,yy,.80f-.02f*i*0),PI/2*0+in(-.2f,.2f),in(.16f,.19f),in(.21f,.25f),t,C[i]);yy+=t+.0008f;}}
    // la silla de madera, corrida
    {M k=T;T=turn(k,v(1.60f,0,.28f),rad(74),0,0);wood(WALNUT);cushion(v(-.21f,.43f,-.20f),v(.21f,.485f,.21f),v(.18f,.075f,.030f),CUERO);wood(WALNUT);box(v(-.215f,.405f,-.205f),v(.215f,.435f,.215f),.010f);for(int i=0;i<4;i++){F x=i&1?.18f:-.18f,z=i&2?.18f:-.18f;wood(WALNUT);cyl(v(x,.41f,z),v(x*1.18f,0,z*1.22f),.018f,.012f,12,0);}for(int s=-1;s<=1;s+=2){wood(WALNUT);cyl(v(s*.18f,.42f,-.18f),v(s*.19f,.86f,-.27f),.017f,.013f,12,2);}
     for(int i=0;i<3;i++){F y=.60f+i*.095f;wood(WALNUT);V *p=grid_(9,2);V *q;for(int s=0;s<2;s++){if(s)p=grid_(9,2);for(int j=0;j<2;j++)for(int a=0;a<9;a++){F t=(s?8-a:a)/4.f-1,yy=y+j*.055f;p[j*9+a]=v(t*.187f,yy,-.185f-(yy-.42f)*.2f-.030f*(1-t*t)+(s?-.006f:.006f));}close_(p);}(void)q;}T=k;}
    // cuadros sobre el escritorio
    {static const F R[5][4]={{-.10f,1.42f,.44f,.58f},{.42f,1.30f,.34f,.26f},{.42f,1.62f,.34f,.26f},{.86f,1.46f,.30f,.42f},{-.52f,1.50f,.26f,.34f}};for(int i=0;i<5;i++){F z=R[i][0],y=R[i][1],w=R[i][2]/2,g=R[i][3]/2;V c=i%2?v(.045f,.030f,.022f):BRASS;if(i%2)wood(c);else wood(OAK);F x=HW-.022f,t=.012f;box(v(x,y-g-t,z-w-t),v(HW,y+g+t,z-w),.003f);box(v(x,y-g-t,z+w),v(HW,y+g+t,z+w+t),.003f);box(v(x,y+g,z-w),v(HW,y+g+t,z+w),.003f);box(v(x,y-g-t,z-w),v(HW,y-g,z+w),.003f);use(CUADRO,v(.66f,.62f,.54f),i%3);quad(v(HW-.008f,y-g,z-w),v(0,0,2*w),v(0,2*g,0));L[nl-1].lu=L[nl-1].lv=1;}}
}
static void back(void){   // la salamandra, la leña, la puerta, el piloto con las botas y una planta grande
    use(PIEDRA,v(.105f,.105f,.110f),0);box(v(.38f,0,-3.19f),v(1.72f,.035f,-2.10f),.010f);
    {M k=T;T=turn(k,v(1.05f,.035f,-2.72f),-.10f,0,0);for(int i=0;i<4;i++){F x=i&1?.21f:-.21f,z=i&2?.16f:-.16f;use(METAL,IRON,0);cyl(v(x,.16f,z),v(x*1.12f,0,z*1.12f),.020f,.013f,10,0);}
     use(METAL,IRON,1);box(v(-.29f,.15f,-.23f),v(.29f,.80f,.23f),.018f);use(METAL,IRON,0);box(v(-.32f,.80f,-.26f),v(.32f,.83f,.27f),.010f);box(v(-.31f,.135f,-.25f),v(.31f,.165f,.29f),.010f);
     box(v(-.235f,.27f,.23f),v(-.185f,.74f,.25f),.006f);box(v(.185f,.27f,.23f),v(.235f,.74f,.25f),.006f);box(v(-.235f,.69f,.23f),v(.235f,.74f,.25f),.006f);box(v(-.235f,.27f,.23f),v(.235f,.32f,.25f),.006f);pen.mat=PANTALLA;pen.code=1;pen.col=v(1.f,.42f,.10f);pen.em=v(20.f,7.6f,1.7f);quad(v(-.185f,.32f,.236f),v(.37f,0,0),v(0,.37f,0));
     use(METAL,BRASS,0);cyl(v(.21f,.50f,.25f),v(.21f,.50f,.275f),.006f,.006f,8,0);cyl(v(.21f,.46f,.275f),v(.21f,.54f,.275f),.008f,.008f,10,3);use(METAL,IRON,0);cyl(v(0,.83f,-.06f),v(0,2.9f,-.06f),.072f,.072f,28,0);for(int i=0;i<3;i++)cyl(v(0,.86f+i*.78f,-.06f),v(0,.885f+i*.78f,-.06f),.078f,.078f,28,3);
     // una pava arriba
     T=turn(T,v(.17f,.83f,.02f),.7f,0,0);use(METAL,STEEL,0);const F t_[8][2]={{.075f,0},{.088f,.015f},{.085f,.06f},{.066f,.095f},{.040f,.108f},{.040f,.112f},{.012f,.120f},{.0001f,.121f}};lathe(t_,8,0,2*PI,10,0);V sp[4]={{.075f,.04f,0},{.105f,.058f,0},{.120f,.085f,0},{.135f,.098f,0}};tube(sp,4,.012f,10);use(NEGRO,v(.03f,.022f,.018f),0);V hh[9];for(int i=0;i<9;i++){F a=PI*i/8;hh[i]=v(.078f*cosf(a),.085f+.10f*sinf(a),0);}tube(hh,9,.007f,8);cyl(v(0,.12f,0),v(0,.138f,0),.008f,.012f,10,2);T=k;}
    for(int r=0,n=0;r<6;r++)for(int i=0;i<5-(r>3?r-3:0);i++,n++){F x=1.90f+i*.115f+(r&1?.055f:0)+(r>3?(r-3)*.05f:0),y=.062f+r*.098f,a=in(.044f,.058f);if(x>2.50f)continue;use(MADERA,vary(v(.20f,.13f,.085f),.25f),0);cyl(v(x,y,-3.17f),v(x+in(-.008f,.008f),y+in(-.006f,.006f),-2.84f+in(-.03f,.03f)),a,a,11,0);F z=-2.84f;use(MADERA,vary(v(.52f,.36f,.20f),.15f),24);cyl(v(x,y,z-.03f),v(x,y,z+.028f),a*.9f,a*.9f,11,2);}
    use(METAL,IRON,0);for(int s=0;s<2;s++){box(v(s?2.545f:1.815f,0,-3.18f),v(s?2.565f:1.835f,.72f,-3.16f),.002f);box(v(s?2.545f:1.815f,0,-2.87f),v(s?2.565f:1.835f,.72f,-2.85f),.002f);}
    // la puerta
    {const F x=-1.02f,w=.44f,h=2.03f,z=BZ;wood(mul(OAK,.55f));box(v(x-w-.09f,0,z),v(x-w,h+.09f,z+.045f),.008f);box(v(x+w,0,z),v(x+w+.09f,h+.09f,z+.045f),.008f);box(v(x-w,h,z),v(x+w,h+.09f,z+.045f),.008f);use(MADERA,v(.095f,.115f,.110f),23);quad(v(x-w,.0f,z+.018f),v(2*w,0,0),v(0,h,0));for(int i=0;i<3;i++){use(MADERA,vary(v(.095f,.115f,.110f),.05f),0);F y=.16f+i*.80f;box(v(x-w+.03f,y,z+.018f),v(x+w-.03f,y+.13f,z+.036f),.005f);}
     use(METAL,IRON,0);box(v(x+w-.085f,.96f,z+.018f),v(x+w-.045f,1.14f,z+.026f),.004f);V hh[4]={{x+w-.065f,1.08f,z+.026f},{x+w-.065f,1.08f,z+.07f},{x+w-.09f,1.08f,z+.076f},{x+w-.17f,1.075f,z+.076f}};tube(hh,4,.0085f,8);use(TELA,v(.16f,.10f,.06f),0);box(v(x-.36f,.001f,z+.10f),v(x+.36f,.014f,z+.56f),.004f);}
    // el perchero, el piloto amarillo y las botas de goma
    {const F z=BZ+.02f;wood(WALNUT);box(v(-.40f,1.66f,BZ),v(.28f,1.76f,z+.005f),.006f);for(int i=0;i<4;i++){F x=-.32f+i*.175f;use(METAL,BRASS,0);V h[5]={{x,1.71f,z},{x,1.70f,z+.045f},{x,1.71f,z+.065f},{x,1.74f,z+.070f},{x,1.755f,z+.066f}};tube(h,5,.006f,8);}
     use(TELA,v(.58f,.335f,.045f),1);{const F X=-.145f;V *p=grid_(41,20);for(int j=0;j<20;j++)for(int i=0;i<41;i++){F q=j/19.f,a=-2*PI*i/40,y=1.70f-q*1.05f,wd=.035f+.155f*powf(fminf(1,q*3.2f),.6f)+.050f*q,dp=.020f+.050f*powf(fminf(1,q*2.5f),.7f)+.025f*q,f=1+(.07f*sinf(a*7+1)+.05f*sinf(a*11+q*2))*fminf(1,q*1.6f);p[j*41+i]=v(X+wd*f*sinf(a),y-.02f*sinf(a)*sinf(a)*(1-q),z+.012f+dp+dp*f*cosf(a)*(cosf(a)<0?.75f:1));}close_(p);
      for(int s=-1;s<=1;s+=2){use(TELA,v(.56f,.32f,.043f),1);V q[7]={{X+s*.13f,1.55f,z+.06f},{X+s*.19f,1.44f,z+.075f},{X+s*.215f,1.30f,z+.082f},{X+s*.225f,1.15f,z+.09f},{X+s*.225f,1.04f,z+.10f},{X+s*.222f,.97f,z+.105f},{X+s*.220f,.94f,z+.106f}};tube(q,7,.050f,14);}use(NEGRO,v(.03f,.025f,.02f),0);for(int i=0;i<4;i++)cyl(v(X,1.42f-i*.17f,z+.150f+i*.012f),v(X,1.42f-i*.17f,z+.162f+i*.012f),.012f,.011f,14,2);}
     for(int s=0;s<2;s++){M k=T;T=turn(k,v(-.28f+s*.16f,0,-2.95f+s*.03f),s?.15f:-.10f,0,0);use(LOZA,v(.060f,.085f,.070f),0);V *p=grid_(25,12);for(int j=0;j<12;j++)for(int i=0;i<25;i++){static const F Q[12][4]={{.0001f,.0001f,.03f,.002f},{.047f,.120f,.035f,.002f},{.050f,.125f,.035f,.018f},{.047f,.118f,.034f,.045f},{.046f,.092f,.018f,.075f},{.045f,.065f,-.005f,.105f},{.046f,.052f,-.015f,.14f},{.052f,.058f,-.016f,.22f},{.055f,.062f,-.016f,.30f},{.056f,.063f,-.016f,.32f},{.050f,.057f,-.016f,.32f},{.046f,.052f,-.016f,.24f}};F a=2*PI*i/24;p[j*25+i]=v(Q[j][0]*sinf(a),Q[j][3],Q[j][2]+Q[j][1]*cosf(a));}close_(p);T=k;}
     // el paraguas, en su balde
     {M k=T;T=turn(k,v(.48f-.24f,0,-3.0f),0,0,0);use(METAL,v(.30f,.29f,.28f),0);const F c_[4][2]={{.085f,0},{.105f,.36f},{.110f,.365f},{.100f,.36f}};lathe(c_,4,0,2*PI,14,0);use(NEGRO,v(.03f,.03f,.03f),0);ring(.0001f,.09f,.05f,0,2*PI,20,1);T=turn(T,v(.0f,.03f,0),.4f,.10f,.05f);use(TELA,v(.055f,.060f,.085f),0);const F u_[6][2]={{.006f,.0f},{.022f,.05f},{.036f,.30f},{.040f,.52f},{.018f,.60f},{.008f,.61f}};lathe(u_,6,0,2*PI,24,0);wood(WALNUT);V h[9]={{0,.60f,0},{0,.72f,0},{0,.77f,0},{.008f,.80f,0},{.028f,.822f,0},{.050f,.815f,0},{.062f,.795f,0},{.063f,.775f,0},{.063f,.765f,0}};tube(h,9,.0095f,9);T=k;}}
    // la planta grande, junto al escritorio
    {V p=v(2.22f,0,-1.10f);use(ALFOMBRA,v(.40f,.29f,.15f),0);M k=T;T=turn(k,p,0,0,0);const F s[6][2]={{.15f,0},{.185f,.06f},{.20f,.20f},{.19f,.30f},{.195f,.33f},{.175f,.33f}};lathe(s,6,0,2*PI,10,0);use(NEGRO,v(.030f,.020f,.013f),0);ring(.0001f,.18f,.30f,0,2*PI,20,1);
     for(int st=0;st<4;st++){F a=st*1.7f+.4f,H=.62f+.24f*st;V q[8];for(int i=0;i<8;i++){F t=i/7.f;q[i]=v(sinf(a)*(.03f+.16f*t*t)-.05f*t,.30f+H*t,cosf(a)*(.03f+.16f*t*t));}wood(v(.17f,.12f,.075f));tube(q,8,.010f,8);for(int l=0;l<13;l++){int i=2+l*5/12;F b=l*2.39996f+st;use(HOJA,vary(v(.040f,.105f,.028f),.35f),0);V d=norm(v(sinf(b)-.25f,.55f,cosf(b)));leaf(q[i>7?7:i],d,v(0,1,0),in(.19f,.32f),in(.048f,.075f),in(.35f,.85f),9,.22f);}}T=k;}
    // el tocadiscos sobre un mueble bajo, entre la planta y la leña
    {const F x0=2.10f,x1=HW-.03f,z0=-2.62f,z1=-1.52f;wood(WALNUT);box(v(x0,.12f,z0),v(x1,.60f,z1),.008f);for(int i=0;i<4;i++){wood(WALNUT);F x=i&1?x1-.05f:x0+.05f,z=i&2?z1-.07f:z0+.07f;cyl(v(x,.12f,z),v(x,0,z),.018f,.012f,10,0);}for(int i=0;i<2;i++){wood(mul(WALNUT,1.25f));F z=z0+.03f+i*.53f;box(v(x0-.014f,.145f,z),v(x0+.002f,.575f,z+.51f),.005f);use(METAL,BRASS,0);cyl(v(x0-.014f,.36f,i?z+.05f:z+.46f),v(x0-.034f,.36f,i?z+.05f:z+.46f),.007f,.012f,12,2);}
     M k=T;T=turn(k,v(2.34f,.60f,-2.02f),rad(-90),0,0);wood(mul(OAK,.8f));box(v(-.21f,.012f,-.17f),v(.21f,.075f,.17f),.008f);use(METAL,STEEL,0);cyl(v(-.04f,.075f,0),v(-.04f,.088f,0),.150f,.150f,44,2);use(NEGRO,v(.014f,.014f,.015f),1);cyl(v(-.04f,.088f,0),v(-.04f,.091f,0),.146f,.146f,44,2);use(LIBRO,v(.42f,.13f,.04f),6);cyl(v(-.04f,.091f,0),v(-.04f,.0915f,0),.050f,.050f,24,2);use(METAL,STEEL,0);cyl(v(.155f,.075f,-.11f),v(.155f,.125f,-.11f),.016f,.014f,14,2);V h[4]={{.155f,.118f,-.12f},{.150f,.120f,-.03f},{.125f,.112f,.055f},{.075f,.098f,.085f}};tube(h,4,.0045f,7);T=k;}
    // una lámpara colgante atrás, sobre el sillón de nadie
    {V p=v(-.85f,2.02f,-1.55f);use(NEGRO,v(.03f,.025f,.02f),0);cyl(add(p,v(0,.24f,0)),v(p.x,roof(p.x)-.05f,p.z),.0035f,.0035f,6,0);shade(p,.21f,.075f,.24f,v(1.f,.74f,.46f),2.4f);light(v(1,.74f,.45f),85.f);M k=T;T=turn(k,add(p,v(0,.09f,0)),0,0,0);const F b_[4][2]={{.0001f,-.035f},{.030f,-.012f},{.030f,.014f},{.0001f,.036f}};lathe(b_,4,0,2*PI,60,0);T=k;}
}
