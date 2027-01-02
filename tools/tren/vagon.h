// El coche y todo lo que tiene adentro
static const V MAHO={.205f,.075f,.034f},VELVET={.235f,.046f,.024f},OCRE={.44f,.25f,.065f},LINEN={.56f,.50f,.40f},IVORY={.62f,.56f,.46f};
// Un paño con un hueco de esquinas redondas: el centro, hacia dónde van el ancho y el alto (la cara mira a ux×uy), medio ancho y medio
// alto de afuera y del hueco. Del lado de afuera lleva el espesor de la pared, y un marco de bronce
static void pane(V c,V ux,V uy,F Hw,F Hh,F hw,F hh,F r,F thick,V col,int mat,int code){
    V q[2][33];int n=0;
    for(int k=0;k<4;k++)for(int i=0;i<=6;i++){F a=PI/2*(k+i/6.f),x=cosf(a),y=sinf(a);F cx=(k==0||k==3?1:-1)*(hw-r),cy=(k<2?1:-1)*(hh-r);if(fabsf(x)<1e-5f)x=0;if(fabsf(y)<1e-5f)y=0;
        F ex=x?((x>0?Hw:-Hw)-cx)/x:1e9f,ey=y?((y>0?Hh:-Hh)-cy)/y:1e9f,t=fminf(ex,ey);q[0][n]=add(c,add(mul(ux,cx+x*t),mul(uy,cy+y*t)));q[1][n]=add(c,add(mul(ux,cx+x*r),mul(uy,cy+y*r)));n++;}
    q[0][n]=q[0][0];q[1][n]=q[1][0];n++;V N=cross(ux,uy);
    // (por tramos: cada esquina y cada lado, con su luz)
    for(int k=0;k<4;k++){use(mat,col,code);V*p=grid_(7,2);for(int j=0;j<2;j++)for(int i=0;i<7;i++)p[j*7+i]=q[j][k*7+i];close_(p);use(mat,col,code);quad4(q[0][k*7+6],q[0][k*7+7],q[1][k*7+6],q[1][k*7+7]);}
    wood(mul(MAHO,.8f));{V*p=grid_(n,2);for(int j=0;j<2;j++)for(int i=0;i<n;i++)p[j*n+i]=add(q[1][i],mul(N,j?-thick:0));close_(p);}
    use(METAL,BRASS,0);V b[34];for(int i=0;i<n;i++)b[i]=add(q[1][i],mul(N,.006f));b[n]=b[1];tube(b,n,.011f,6);}
static void sconce(V at_,F s){   // un aplique de bronce con su pantallita; s: hacia dónde sale (z)
    use(METAL,BRASS,0);cyl(at_,add(at_,v(0,0,s*.012f)),.030f,.026f,16,2);V h[4]={add(at_,v(0,0,s*.01f)),add(at_,v(0,-.015f,s*.05f)),add(at_,v(0,.0f,s*.085f)),add(at_,v(0,.045f,s*.09f))};tube(h,4,.005f,6);
    V p=add(at_,v(0,.03f,s*.09f));light(WARM,2.5f);const F t[2][2]={{.052f,0},{.032f,.085f}};M k=T;T=turn(k,p,0,0,0);for(int i=0;i<2;i++){light(WARM,2.5f);lathe(t,2,PI*i,PI*(i+1),20,0);light(WARM,5.f);lathe(t,2,PI*i,PI*(i+1),20,1);}light(v(1,.74f,.45f),60.f);const F b[3][2]={{.0001f,.018f},{.012f,.035f},{.0001f,.055f}};lathe(b,3,0,2*PI,60,0);T=k;}
static void curtain(F x,F z,F s,F w){   // una cortina recogida, de la barra al antepecho; w: ancho; s: hacia adentro
    use(TELA,vary(OCRE,.05f),3);V*p=grid_(19,8);for(int j=0;j<8;j++)for(int i=0;i<19;i++){F q=j/7.f,u=i/18.f-.5f,y=2.035f-q*1.30f,tie=expf(-powf((y-1.08f)/.16f,2)),W=w*(1-.42f*tie),a=u*2*PI*3.5f;p[j*19+(s>0?i:18-i)]=v(x+u*W,y,z+s*(.030f+.017f*(1-.5f*tie)*sinf(a+.4f*sinf(q*5))));}close_(p);
    use(METAL,BRASS,0);V t[5]={{x-w*.32f,1.10f,z+s*.02f},{x-w*.20f,1.075f,z+s*.060f},{x,1.065f,z+s*.066f},{x+w*.20f,1.075f,z+s*.060f},{x+w*.32f,1.10f,z+s*.02f}};tube(t,5,.006f,5);}
static void shell(void){
    use(MADERA,mul(OAK,.72f),20);quad(v(-XE,0,ZC+HW),v(2*XE,0,0),v(0,0,-2*HW));   // piso de tablas
    // la alfombra del pasillo, de punta a punta
    use(ALFOMBRA,v(.26f,.060f,.028f),2);{V*p=grid_(25,5);for(int j=0;j<5;j++)for(int i=0;i<25;i++)p[j*25+i]=v(-4.75f+9.5f*i/24,.012f,.78f-1.36f*j/4);close_(p);}
    use(ALFOMBRA,v(.12f,.04f,.025f),0);box(v(-4.755f,.0f,-.585f),v(4.755f,.0105f,.785f),.003f);
    for(int s=-1;s<=1;s+=2){F z=ZC+s*HW;V ux=v(-s,0,0),up=norm(v(0,TOP-EAVE,-s*IN_));F L_=hypotf(TOP-EAVE,IN_);
        for(int i=0;i<5;i++){F x=(i-2)*BW;
            pane(v(x,1.41f,z),ux,v(0,1,0),BW/2,.715f,.865f,.62f,.13f,.075f,MAHO,MADERA,1);   // la pared con su ventana
            V m=add(v(x,EAVE,z),mul(up,L_/2));pane(m,ux,up,BW/2,L_/2,.865f,L_/2-.075f,.10f,.07f,IVORY,YESO,0);   // y el vidrio del techo
            // friso: un tablero con su moldura
            use(MADERA,mul(MAHO,.92f),0);if(s>0)quad(v(x+BW/2,.10f,z),v(-BW,0,0),v(0,.60f,0));else quad(v(x-BW/2,.10f,z),v(BW,0,0),v(0,.60f,0));
            wood(MAHO);box(v(x-.84f,.16f,s>0?z-.014f:z),v(x+.84f,.60f,s>0?z:z+.014f),.010f);
            for(int c=-1;c<=1;c+=2)curtain(x+c*.845f,z-s*.03f,-s,.17f);
            use(METAL,BRASS,0);cyl(v(x-.95f,2.045f,z-s*.060f),v(x+.95f,2.045f,z-s*.060f),.008f,.008f,8,3);}
        wood(mul(MAHO,.8f));box(v(-XE,0,s>0?z-.02f:z),v(XE,.105f,s>0?z:z+.02f),.005f);
        wood(MAHO);box(v(-XE,.655f,s>0?z-.075f:z-.02f),v(XE,.69f,s>0?z+.02f:z+.075f),.008f);   // antepecho
        wood(MAHO);beam(v(-XE,EAVE-.01f,z-s*.02f),v(XE,EAVE-.01f,z-s*.02f),v(0,0,1),.075f,.085f);   // solera
        use(METAL,BRASS,0);cyl(v(-XE,EAVE-.062f,z-s*.052f),v(XE,EAVE-.062f,z-s*.052f),.006f,.006f,8,0);
        for(int i=0;i<4;i++){F x=(i-1.5f)*BW;   // pilastras entre ventanas, con su costilla en el techo y un aplique
            wood(mul(MAHO,.9f));box(v(x-.045f,.69f,s>0?z-.028f:z),v(x+.045f,EAVE-.05f,s>0?z:z+.028f),.008f);
            wood(mul(MAHO,.9f));V a=v(x,EAVE,z),b=add(a,mul(up,L_));V n=norm(cross(ux,up));beam(add(a,mul(n,.014f)),add(b,mul(n,.014f)),v(1,0,0),.075f,.030f);
            sconce(v(x,1.50f,z-s*.030f),-s);}
    }}
static void ceiling_(void){   // el techo del medio, apenas curvo, con tres filetes y las tulipas
    F a=HW-IN_;for(int i=0;i<5;i++){use(YESO,IVORY,0);F x=(i-2)*BW;V*p=grid_(2,13);for(int j=0;j<13;j++){F q=j/12.f*2-1,z=ZC+q*a,y=TOP+.13f*(1-q*q);p[j*2]=v(x-BW/2,y,z);p[j*2+1]=v(x+BW/2,y,z);}close_(p);}
    #define ROOFY(z_) (TOP+.13f*(1-((z_)-ZC)*((z_)-ZC)/(a*a)))
    for(int s=-1;s<=1;s+=2){wood(MAHO);beam(v(-XE,TOP-.005f,ZC+s*(a+.01f)),v(XE,TOP-.005f,ZC+s*(a+.01f)),v(0,0,1),.085f,.050f);use(METAL,BRASS,0);cyl(v(-XE,TOP-.012f,ZC+s*(a-.045f)),v(XE,TOP-.012f,ZC+s*(a-.045f)),.006f,.006f,6,0);}
    for(int i=0;i<4;i++){F x=(i-1.5f)*BW;wood(mul(MAHO,.9f));V q[9];for(int j=0;j<9;j++){F z=ZC-a+2*a*j/8;q[j]=v(x,ROOFY(z)-.008f,z);}for(int j=0;j<8;j++)beam(q[j],add(q[j+1],mul(norm(sub(q[j+1],q[j])),.004f)),v(1,0,0),.075f,.030f);}
    for(int i=0;i<5;i++){M k=T;T=turn(k,v((i-2)*BW,ROOFY(ZC),ZC),0,0,0);use(METAL,BRASS,0);const F r[4][2]={{.150f,.004f},{.150f,-.016f},{.138f,-.024f},{.122f,-.020f}};lathe(r,4,0,2*PI,12,1);const F r2[4][2]={{.122f,-.020f},{.138f,-.024f},{.150f,-.016f},{.150f,.004f}};lathe(r2,4,0,2*PI,12,0);
        light(v(1,.76f,.48f),4.2f);const F b[6][2]={{.0001f,-.085f},{.045f,-.080f},{.085f,-.064f},{.110f,-.042f},{.122f,-.020f},{.122f,.0f}};for(int h=0;h<4;h++){light(v(1,.76f,.48f),4.2f);lathe(b,6,PI/2*h,PI/2*(h+1),15,0);}
        use(METAL,BRASS,0);const F t[4][2]={{.0001f,-.108f},{.008f,-.102f},{.010f,-.092f},{.004f,-.083f}};lathe(t,4,0,2*PI,45,0);T=k;}
}
static void armchair(V at_,F yaw){   // un sillón de terciopelo con patas y brazos de madera, y su pañito en el respaldo
    M k=T;T=turn(k,at_,yaw,0,0);   // (mira a +z)
    for(int s=-1;s<=1;s+=2)for(int t=-1;t<=1;t+=2){wood(WALNUT);cyl(v(s*.24f,.20f,t*.21f),v(s*.25f,0,t*.23f),.022f,.014f,10,0);}
    wood(MAHO);box(v(-.29f,.17f,-.26f),v(.29f,.27f,.27f),.02f);cushion(v(-.235f,.25f,-.20f),v(.235f,.445f,.30f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;
    {M m=T;T=turn(m,v(0,.40f,-.205f),0,PI/2-.14f,0);cushion(v(-.25f,-.075f,-.66f),v(.25f,.075f,.06f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;use(TELA,LINEN,0);V*p=grid_(5,9);for(int j=0;j<9;j++)for(int i=0;i<5;i++){F q=j/8.f,u=(i/4.f-.5f)*.34f;   // (cae sobre el borde)
        F a=q<.45f?0:q<.65f?(q-.45f)/.2f*PI:PI;F zz=q<.45f?-.40f-.235f*q/.45f:q<.65f?-.635f-.045f*sinf(a):-.635f+.12f*(q-.65f)/.35f,yy=q<.45f?.082f-.012f*q:.076f*cosf(a);p[j*5+i]=v(u,yy+(yy>0?.003f:-.003f),zz);}close_(p);T=m;}
    for(int s=-1;s<=1;s+=2){cushion(v(s*.275f-.045f,.24f,-.24f),v(s*.275f+.045f,.585f,.25f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;wood(MAHO);box(v(s*.275f-.042f,.585f,-.20f),v(s*.275f+.042f,.612f,.27f),.010f);}
    T=k;}
static void table_(F x,F z0,F z1,F w,int lamp_){   // la mesita contra la ventana, con canto de bronce y una pata
    const F h=.735f;wood(mul(MAHO,1.15f));box(v(x-w,h-.028f,z0),v(x+w,h,z1),.006f);use(METAL,BRASS,0);box(v(x-w-.003f,h-.020f,z0-.003f),v(x+w+.003f,h-.008f,z0+.004f),0);for(int s=-1;s<=1;s+=2)box(v(x+s*w-.003f,h-.020f,z0),v(x+s*w+.003f,h-.008f,z1),0);
    use(METAL,BRASS,0);cyl(v(x,.012f,(z0+z1)/2),v(x,h-.028f,(z0+z1)/2),.022f,.022f,14,0);const F f[5][2]={{.0f+.15f,.0f},{.15f,.010f},{.06f,.022f},{.026f,.05f},{.022f,.08f}};M k=T;T=turn(k,v(x,0,(z0+z1)/2),0,0,0);lathe(f,5,0,2*PI,15,0);T=k;
    if(lamp_){F s=lamp_;V p=v(x+s*(w-.13f),h,z1-.13f);use(METAL,BRASS,0);const F b[7][2]={{.062f,0},{.060f,.010f},{.030f,.020f},{.010f,.035f},{.009f,.11f},{.014f,.125f},{.006f,.14f}};T=turn(k,p,0,0,0);lathe(b,7,0,2*PI,18,0);cyl(v(0,.14f,0),v(0,.24f,0),.004f,.004f,6,0);T=k;shade(add(p,v(0,.165f,0)),.092f,.058f,.115f,v(1.f,.66f,.36f),2.6f);light(v(1,.74f,.45f),60.f);T=turn(k,add(p,v(0,.215f,0)),0,0,0);const F u[4][2]={{.0001f,-.026f},{.020f,-.008f},{.020f,.012f},{.0001f,.030f}};lathe(u,4,0,2*PI,60,0);T=k;}}
static void glass_tea(V at_){   // té en vaso, con portavasos de metal
    M k=T;T=turn(k,at_,.7f,0,0);use(LOZA,v(.62f,.60f,.55f),0);const F p[4][2]={{.0f+.062f,.004f},{.066f,.010f},{.040f,.006f},{.0001f,.006f}};lathe(p,4,0,2*PI,18,1);const F p2[3][2]={{.045f,0},{.062f,.004f},{.066f,.010f}};lathe(p2,3,0,2*PI,18,0);
    use(METAL,BRASS,0);const F h[6][2]={{.030f,.007f},{.034f,.012f},{.034f,.030f},{.036f,.045f},{.034f,.060f},{.035f,.064f}};lathe(h,6,0,2*PI,18,0);V a[6]={{.034f,.056f,0},{.052f,.060f,0},{.062f,.048f,0},{.060f,.030f,0},{.048f,.020f,0},{.034f,.020f,0}};tube(a,6,.0032f,6);
    use(LOZA,v(.34f,.135f,.028f),0);const F t[3][2]={{.031f,.060f},{.0315f,.105f},{.0305f,.105f}};lathe(t,3,0,2*PI,18,0);use(LOZA,v(.24f,.075f,.014f),0);ring(.0001f,.030f,.092f,0,2*PI,20,1);
    use(METAL,STEEL,0);V c[3]={{-.012f,.09f,.008f},{-.030f,.135f,.012f},{-.034f,.15f,.013f}};tube(c,3,.0018f,5);T=k;}
static void salon(void){   // del lado del ventanal: tu mesa en el medio, y sillones enfrentados a los costados
    F z1=ZC+HW-.075f;table_(0,1.10f,z1,.56f,-1);
    glass_tea(v(.30f,.735f,1.34f));
    {M k=T;T=turn(k,v(.02f,.736f,1.33f),.22f,0,0);use(LIBRO,v(.055f,.085f,.13f),6);box(v(-.165f,0,-.11f),v(.165f,.005f,.11f),.001f);for(int s=-1;s<=1;s+=2){use(LIBRO,PAPER,9);V*p=grid_(7,2);for(int j=0;j<2;j++)for(int i=0;i<7;i++){F q=s>0?i/6.f:1-i/6.f;p[j*7+i]=v(s*q*.155f,.006f+.020f*powf(1-q,.6f)*sinf(PI*fminf(1,q*3+.12f)*.5f)+.004f,.104f-j*.208f);}close_(p);}T=k;}
    // un florero chico contra la ventana
    {V p=v(.42f,.735f,1.60f);M k=T;T=turn(k,p,0,0,0);use(LOZA,v(.62f,.57f,.48f),0);const F s_[7][2]={{.022f,0},{.036f,.012f},{.042f,.040f},{.030f,.070f},{.016f,.092f},{.019f,.108f},{.015f,.106f}};lathe(s_,7,0,2*PI,14,0);for(int i=0;i<9;i++){F a=i*2.39996f,h=in(.12f,.21f);V q[5];for(int j=0;j<5;j++){F t=j/4.f;q[j]=v(sinf(a)*.055f*t*t,.09f+h*t,cosf(a)*.045f*t*t);}use(HOJA,v(.06f,.10f,.03f),0);tube(q,5,.0016f,4);for(int l=0;l<2;l++){use(HOJA,vary(v(.075f,.125f,.040f),.3f),0);leaf(q[2+l],norm(v(sinf(a+l*2),.5f,cosf(a+l*2))),v(0,1,0),.05f,.010f,.6f,5,.25f);}
        for(int f=0;f<7;f++){F b=f*2*PI/7;use(HOJA,vary(i%3?v(.62f,.42f,.10f):v(.60f,.54f,.42f),.15f),0);leaf(q[4],norm(v(sinf(b),.35f,cosf(b))),v(0,1,0),.026f,.007f,.3f,4,.1f);}use(NEGRO,v(.16f,.07f,.02f),0);cyl(add(q[4],v(0,-.002f,0)),add(q[4],v(0,.006f,0)),.0065f,.004f,8,2);}T=k;}
    for(int b=-2;b<=2;b++){if(!b)continue;F x=b*BW;table_(x,1.16f,z1,.27f,b>0?1:-1);armchair(v(x-.655f,0,1.36f),PI/2);armchair(v(x+.655f,0,1.36f),-PI/2);
        if(b==1){glass_tea(v(x-.10f,.735f,1.28f));lying(v(x+.05f,.735f,1.33f),.3f,.13f,.19f,.022f,v(.30f,.055f,.035f));}
        else if(b==-1){lying(v(x,.735f,1.32f),-.2f,.15f,.21f,.028f,v(.075f,.11f,.070f));lying(v(x+.01f,.763f,1.32f),.15f,.13f,.19f,.020f,v(.42f,.27f,.10f));}
        else if(b==2){   // un ajedrez a medio jugar
            V o=v(x,.735f,1.33f);wood(WALNUT);box(add(o,v(-.15f,0,-.15f)),add(o,v(.15f,.014f,.15f)),.003f);for(int j=0;j<8;j++)for(int i=0;i<8;i++)if((i+j)&1){use(MADERA,PINE,0);quad(add(o,v(-.132f+i*.033f,.0146f,-.099f+j*.033f)),v(.033f,0,0),v(0,0,-.033f));}
            for(int i=0;i<19;i++){int c=rnd()*8,r=rnd()*8;V p=add(o,v(-.1155f+c*.033f,.0146f,-.1155f+r*.033f));F h=i%5==0?.048f:.030f;use(MADERA,i&1?v(.10f,.045f,.022f):v(.55f,.38f,.20f),0);M k=T;T=turn(k,p,0,0,0);const F s_[6][2]={{.011f,0},{.010f,.005f},{.0045f,.012f},{.0045f,h*.65f},{.0075f,h*.8f},{.0001f,h}};lathe(s_,6,0,2*PI,45,0);T=k;}}
        else{V o=v(x,.735f,1.34f);use(TELA,LINEN,0);box(add(o,v(-.12f,0,-.09f)),add(o,v(.12f,.004f,.09f)),.001f);glass_tea(add(o,v(-.04f,.004f,.0f)));}}
}
static void lounge(void){   // atrás: un sofá largo, el mueble del bar y una biblioteca baja; arriba, el portaequipaje
    F zb=ZC-HW;wood(MAHO);box(v(-2.86f,.06f,zb+.02f),v(2.86f,.25f,zb+.66f),.012f);use(NEGRO,v(.02f,.015f,.012f),0);quad(v(-2.84f,0,zb+.62f),v(5.68f,0,0),v(0,.06f,0));
    for(int i=0;i<8;i++){F x=-2.80f+i*.70f;cushion(v(x,.24f,zb+.17f),v(x+.70f,.44f,zb+.70f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;M k=T;T=turn(k,v(x+.35f,.40f,zb+.24f),0,PI/2-.14f,0);cushion(v(-.35f,-.085f,-.50f),v(.35f,.085f,.06f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;T=k;}
    for(int s=-1;s<=1;s+=2){cushion(v(s*2.86f-.07f,.22f,zb+.04f),v(s*2.86f+.07f,.62f,zb+.68f),VELVET,TELA);L[nl-1].code=L[nl-2].code=2;wood(MAHO);box(v(s*2.86f-.065f,.62f,zb+.08f),v(s*2.86f+.065f,.65f,zb+.70f),.012f);}
    {struct{F x,r,y;V c;}p[6]={{-2.42f,.10f,.4f,OCRE},{-1.98f,-.14f,-.3f,LINEN},{-.35f,.08f,.2f,{.13f,.17f,.17f}},{.95f,-.10f,-.3f,OCRE},{2.05f,.12f,.3f,{.13f,.17f,.17f}},{2.48f,-.08f,-.4f,LINEN}};for(int i=0;i<6;i++){M k=T;T=turn(k,v(p[i].x,.64f,zb+.40f),p[i].y*.4f,PI/2-.32f,p[i].r);cushion(v(-.20f,-.06f,-.20f),v(.20f,.06f,.20f),p[i].c,TELA);T=k;}}
    // una manta doblada sobre el sofá
    use(TELA,v(.50f,.44f,.33f),0);for(int i=0;i<3;i++)box(v(1.25f,.440f+i*.022f,zb+.36f),v(1.62f,.461f+i*.022f,zb+.68f),.008f);
    // el bar, contra la punta de la izquierda
    {F x0=-4.72f,x1=-3.10f,z1=zb+.46f,h=.66f;wood(mul(MAHO,.95f));box(v(x0,.05f,zb+.02f),v(x1,h,z1),.010f);wood(WALNUT);box(v(x0-.02f,h,zb+.01f),v(x1+.02f,h+.03f,z1+.03f),.008f);for(int i=0;i<3;i++){F x=x0+.03f+i*.527f;wood(MAHO);box(v(x,.10f,z1),v(x+.505f,h-.04f,z1+.014f),.007f);use(METAL,BRASS,0);cyl(v(x+(i==1?.44f:.06f),.42f,z1+.012f),v(x+(i==1?.44f:.06f),.42f,z1+.034f),.007f,.012f,12,2);}
     use(METAL,BRASS,0);{V r[2]={{x0,h+.10f,z1-.02f},{x1,h+.10f,z1-.02f}};tube(r,2,.005f,6);for(int i=0;i<4;i++)cyl(v(x0+.02f+i*(x1-x0-.04f)/3,h+.03f,z1-.02f),v(x0+.02f+i*(x1-x0-.04f)/3,h+.10f,z1-.02f),.004f,.004f,6,0);}
     // el samovar
     M k=T;T=turn(k,v(-4.30f,h+.03f,zb+.24f),0,0,0);use(METAL,BRASS,0);const F s_[14][2]={{.085f,0},{.085f,.015f},{.050f,.030f},{.040f,.055f},{.075f,.085f},{.105f,.130f},{.112f,.200f},{.105f,.260f},{.080f,.285f},{.060f,.292f},{.055f,.320f},{.066f,.330f},{.040f,.350f},{.0001f,.372f}};lathe(s_,14,0,2*PI,11,0);V g[4]={{0,.13f,.10f},{0,.13f,.145f},{0,.120f,.165f},{0,.100f,.168f}};tube(g,4,.009f,8);cyl(v(0,.135f,.135f),v(0,.170f,.135f),.004f,.006f,6,2);for(int s=-1;s<=1;s+=2){V e[5]={{s*.105f,.23f,0},{s*.140f,.245f,0},{s*.150f,.215f,0},{s*.140f,.185f,0},{s*.108f,.175f,0}};tube(e,5,.006f,6);}T=k;
     static const V C[6]={{.10f,.035f,.012f},{.030f,.050f,.022f},{.34f,.16f,.035f},{.055f,.022f,.015f},{.22f,.20f,.16f},{.16f,.055f,.018f}};
     for(int i=0;i<9;i++){F x=-4.05f+i*.098f+in(-.01f,.01f),z=zb+.15f+(i%3)*.075f,r=in(.028f,.036f),b=in(.15f,.20f);T=turn(k,v(x,h+.03f,z),0,0,0);use(LOZA,vary(C[i%6],.2f),0);const F q[8][2]={{r*.95f,0},{r,.008f},{r,b},{r*.72f,b+.025f},{.012f,b+.050f},{.012f,b+.095f},{.014f,b+.096f},{.0001f,b+.112f}};lathe(q,8,0,2*PI,20,0);use(LIBRO,vary(LINEN,.15f),10);{V*p=grid_(7,2);for(int j=0;j<2;j++)for(int a=0;a<7;a++){F t=(a/6.f-.5f)*2.1f;p[j*7+a]=v((r+.0008f)*sinf(t),b*.25f+j*b*.45f,(r+.0008f)*cosf(t));}close_(p);}T=k;}
     glass_tea(v(-3.22f,h+.03f,zb+.26f));}
    // la biblioteca baja, contra la otra punta, con una radio encima
    {F x0=3.10f,x1=4.72f,z1=zb+.34f,h=.66f;wood(WALNUT);box(v(x0,h,zb+.01f),v(x1,h+.03f,z1+.02f),.008f);wood(WALNUT);box(v(x0,.0f,zb+.02f),v(x1,.06f,z1),.005f);use(MADERA,mul(WALNUT,.6f),0);quad(v(x0,.06f,zb+.025f),v(x1-x0,0,0),v(0,h-.06f,0));for(int i=0;i<4;i++){F x=x0+.012f+i*(x1-x0-.024f)/3;wood(WALNUT);box(v(x-.012f,.06f,zb+.02f),v(x+.012f,h,z1),.004f);}wood(WALNUT);box(v(x0,.345f,zb+.02f),v(x1,.365f,z1),.004f);
     M k=T;T=turn(k,v(0,0,0),0,0,0);for(int b=0;b<3;b++)for(int s=0;s<2;s++){F a=x0+.026f+b*(x1-x0-.024f)/3,e=a+(x1-x0-.024f)/3-.028f,y=s?.365f:.06f,q=a;
        // (los libros se arman mirando a +x: acá se giran para que miren a +z)
        while(q<e-.02f){F t=in(.016f,.044f),hh=(s?.28f:.27f)*in(.66f,.96f);if(q+t>e)t=e-q;T=turn(k,v(q,y,z1-in(.02f,.05f)),-PI/2,0,0);book(0,-t,t,hh,in(.15f,.21f),0);q+=t+.0012f;}}
     T=turn(k,v(3.62f,h+.03f,zb+.17f),.10f,0,0);wood(WALNUT);box(v(-.17f,.006f,-.07f),v(.17f,.20f,.07f),.022f);use(TELA,v(.40f,.33f,.21f),0);box(v(-.15f,.028f,.068f),v(.03f,.178f,.074f),.003f);use(METAL,BRASS,0);cyl(v(.10f,.13f,.070f),v(.10f,.13f,.084f),.036f,.034f,22,2);for(int i=0;i<2;i++)cyl(v(.075f+i*.05f,.050f,.070f),v(.075f+i*.05f,.050f,.086f),.013f,.012f,14,2);light(v(1,.55f,.20f),5.f);quad(v(.05f,.178f,.0712f),v(.10f,0,0),v(0,.006f,0));T=k;
     pot(v(4.35f,h+.03f,zb+.17f),.075f,.12f,v(.40f,.16f,.075f),LOZA);for(int l=0;l<30;l++){F a=l*2.39996f,q=l/29.f;use(HOJA,vary(v(.050f,.115f,.030f),.3f),0);V d=v(sinf(a),0,cosf(a)*.8f);leaf(v(4.35f+d.x*.012f,h+.13f,zb+.17f+d.z*.012f),norm(add(d,v(0,1.6f*(1-q),0))),v(0,1,0),in(.16f,.26f),in(.010f,.018f),in(.3f,.7f),7,.35f);}
     for(int i=0;i<4;i++){static const V C[4]={{.13f,.19f,.20f},{.42f,.27f,.10f},{.30f,.055f,.035f},{.64f,.60f,.52f}};lying(v(3.98f,h+.03f+i*.029f,zb+.17f),in(-.2f,.2f),.15f,.20f,.028f,C[i]);}}
    // el portaequipaje de bronce sobre las ventanas de atrás, con valijas
    for(int i=0;i<6;i++){F x=-4.75f+i*1.90f;use(METAL,BRASS,0);V q[4]={{x,2.03f,zb+.03f},{x,1.985f,zb+.10f},{x,1.98f,zb+.30f},{x,2.02f,zb+.34f}};tube(q,4,.007f,6);}
    for(int i=0;i<4;i++){use(METAL,BRASS,0);cyl(v(-4.80f,i==3?2.03f:1.990f,zb+.11f+i*.077f),v(4.80f,i==3?2.03f:1.990f,zb+.11f+i*.077f),.006f,.006f,6,0);}
    {struct{F x,w,h;V c;int m;}q[5]={{-4.05f,.31f,.21f,{.22f,.085f,.032f},CUERO},{-3.35f,.24f,.17f,{.34f,.20f,.085f},CUERO},{1.55f,.29f,.19f,{.10f,.050f,.028f},CUERO},{2.20f,.22f,.16f,{.24f,.21f,.13f},TELA},{4.10f,.30f,.22f,{.28f,.12f,.045f},CUERO}};for(int i=0;i<5;i++){F x=q[i].x,w=q[i].w,y=1.997f,h=q[i].h;use(q[i].m,q[i].c,0);box(v(x-w,y,zb+.07f),v(x+w,y+h,zb+.33f),.022f);for(int s=-1;s<=1;s+=2){use(CUERO,mul(q[i].c,.5f),0);box(v(x+s*w*.55f-.016f,y-.001f,zb+.325f),v(x+s*w*.55f+.016f,y+h+.002f,zb+.334f),.001f);use(METAL,BRASS,0);box(v(x+s*w*.55f-.014f,y+h*.62f,zb+.332f),v(x+s*w*.55f+.014f,y+h*.62f+.026f,zb+.340f),.002f);}use(CUERO,mul(q[i].c,.5f),0);V a[5]={{x-.06f,y+h*.60f,zb+.332f},{x-.055f,y+h*.50f,zb+.350f},{x,y+h*.46f,zb+.356f},{x+.055f,y+h*.50f,zb+.350f},{x+.06f,y+h*.60f,zb+.332f}};tube(a,5,.007f,6);}}
}
static void ends(void){   // las dos puntas: tablero de madera, puerta corrediza con vidrio esmerilado y cuadros
    for(int s=-1;s<=1;s+=2){F x=s*XE;V n=v(-s,0,0);
        // la pared entera hasta el techo, que sigue la forma del coche
        for(int h=0;h<2;h++){use(MADERA,mul(MAHO,.95f),0);V*p=grid_(2,2);F za=ZC+(h?1:-1)*HW,zb=ZC;F ya=EAVE,yb=TOP+.14f;(void)yb;V a=v(x,0,za),b=v(x,0,zb),c=v(x,ya,za),d=v(x,ya,zb);int f=(s>0)==(h==1);p[0]=f?b:a;p[1]=f?a:b;p[2]=f?d:c;p[3]=f?c:d;close_(p);
            use(YESO,IVORY,0);p=grid_(6,2);for(int i=0;i<6;i++){F q=i/5.f,z=ZC+(h?1:-1)*(f?HW*q:HW*(1-q)),r=fabsf(z-ZC),y=r>HW-IN_?EAVE+(TOP-EAVE)*(HW-r)/IN_:TOP+.13f*(1-r*r/((HW-IN_)*(HW-IN_)));p[i]=v(x,EAVE-.001f,z);p[6+i]=v(x,y+.01f,z);}close_(p);}
        wood(mul(MAHO,.8f));box(v(s>0?x-.035f:x,EAVE-.03f,ZC-HW),v(s>0?x:x+.035f,EAVE+.05f,ZC+HW),.008f);
        // la puerta
        #define P_(d_,y_,z_) v(x-s*(d_),y_,ZC+(z_))
        #define B_(d0,y0,z0,d1,y1,z1,c_) {V a_=P_(d0,y0,z0),b_=P_(d1,y1,z1);box(v(fminf(a_.x,b_.x),fminf(a_.y,b_.y),fminf(a_.z,b_.z)),v(fmaxf(a_.x,b_.x),fmaxf(a_.y,b_.y),fmaxf(a_.z,b_.z)),c_);}
        for(int t=-1;t<=1;t+=2){wood(mul(MAHO,.75f));B_(0,0,t*.44f,.05f,2.04f,t*.52f,.008f)}wood(mul(MAHO,.75f));B_(0,2.0f,-.52f,.05f,2.09f,.52f,.008f)
        for(int t=-1;t<=1;t+=2){wood(MAHO);B_(0,.02f,t*.31f,.03f,2.0f,t*.44f,.008f)}wood(MAHO);B_(0,.02f,-.32f,.03f,.95f,.32f,.008f)wood(MAHO);B_(0,1.82f,-.32f,.03f,2.0f,.32f,.008f)wood(mul(MAHO,1.1f));B_(.03f,.16f,-.22f,.042f,.80f,.22f,.010f)
        light(v(1.f,.70f,.42f),1.5f);{V o=P_(.012f,.95f,0),u=v(0,0,-n.x*.62f);quad(sub(o,mul(u,.5f)),u,v(0,.87f,0));}
        use(METAL,BRASS,0);for(int i=0;i<3;i++)B_(.020f,1.13f+i*.25f,-.31f,.030f,1.138f+i*.25f,.31f,0)
        use(METAL,BRASS,0);cyl(P_(.055f,.92f,.375f),P_(.055f,1.24f,.375f),.010f,.010f,10,3);cyl(P_(.03f,.95f,.375f),P_(.055f,.95f,.375f),.007f,.007f,8,0);cyl(P_(.03f,1.21f,.375f),P_(.055f,1.21f,.375f),.007f,.007f,8,0);
        // cuadros a los costados
        for(int t=-1;t<=1;t+=2){F z=t*1.05f,w=.26f,g=.34f,y=1.42f;if(t>0)wood(OAK);else use(METAL,BRASS,0);B_(0,y-g-.016f,z-w-.016f,.020f,y+g+.016f,z-w,.003f)B_(0,y-g-.016f,z+w,.020f,y+g+.016f,z+w+.016f,.003f)B_(0,y+g,z-w,.020f,y+g+.016f,z+w,.003f)B_(0,y-g-.016f,z-w,.020f,y-g,z+w,.003f)
            use(CUADRO,v(.66f,.62f,.54f),(s>0)*2+(t>0)>2?1:(s>0)*2+(t>0));V o=P_(.006f,y-g,z),u=v(0,0,-n.x*2*w);quad(sub(o,mul(u,.5f)),u,v(0,2*g,0));L[nl-1].lu=L[nl-1].lv=1;
            wood(MAHO);B_(0,.16f,z-.36f,.014f,.92f,z+.36f,.010f)}
        for(int t=-1;t<=1;t+=2){M k=T;T=turn(k,P_(0,1.72f,t*.64f),-s*PI/2,0,0);sconce(v(0,0,0),1);T=k;}
    }}
