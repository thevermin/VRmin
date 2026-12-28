// Lo que hay en la gruta además de la roca: el farol, los helechos y las lianas de la boca
static V lampBase;
static V lampPlace(void){F x=-1.95f,z=2.5f,y=1.6f;while(look(v(x,y,z))>.004f)y-=.004f;lampBase=v(x,y,z);return v(x,y+.12f,z);}
static void lit(Vx *q){uint32_t s=(uint32_t)(q->p.x*7919)^(uint32_t)(q->p.z*104729)^(uint32_t)(q->p.y*1299721)|1;F u;V o=q->p;(void)u;
    spans(o,v(0,0,0),&q->a0,&q->a1,&q->b0,&q->b1);int k=PATHS;gather(q->p,q->n,&s,&q->sky,&q->lamp,q->gi);q->lamp+=lampAt(q->p,v(0,0,0));PATHS=k;}
static void lathe(const F (*p)[2],int n,int seg,V c,int kind){
    for(int i=0;i<n-1;i++){int b=nv;F dr=p[i+1][0]-p[i][0],dy=p[i+1][1]-p[i][1];
        for(int e=0;e<2;e++)for(int k=0;k<seg;k++){F t=k*2*PI/seg;Vx q;memset(&q,0,sizeof q);q.p=add(c,v(p[i+e][0]*cosf(t),p[i+e][1],p[i+e][0]*sinf(t)));q.n=norm(v(dy*cosf(t),-dr,dy*sinf(t)));q.kind=kind;q.sky=.12f;q.tone=.5f;q.a0=.52f;q.a1=.40f;q.b0=.89f;q.b1=.77f;q.lamp=.6f;push(q);}
        for(int k=0;k<seg;k++){int m=(k+1)%seg;tri(b+k,b+seg+k,b+m);tri(b+m,b+seg+k,b+seg+m);}}
}
static void leaf(V a,V d,V side,F L,F w,F sway0,F sway1,const Vx *l,F tone){   // una hoja en punta: dos triángulos por lado
    V n=norm(cross(d,side));int b=nv;V m=add(a,mul(d,L*.42f)),t=add(add(a,mul(d,L)),mul(n,-L*.22f));
    V P[4]={a,add(m,mul(side,w)),sub(m,mul(side,w)),t};
    for(int k=0;k<4;k++){Vx q=*l;q.p=P[k];q.n=n;q.kind=3;q.tone=cl(tone+(k==3?.12f:0),0,1);q.sway=k==3?sway1:k?mix(sway0,sway1,.4f):sway0;push(q);}
    tri(b,b+1,b+2);tri(b+1,b+3,b+2);
}
static void fern(V p,V up,F size){
    Vx l;memset(&l,0,sizeof l);l.p=add(p,mul(up,.12f*size+.05f));l.n=norm(add(up,v(0,.6f,.5f)));lit(&l);
    int n=7+4*rnd();F turn=rnd()*6.28f;
    for(int i=0;i<n;i++){F a=turn+i*6.2831853f/n+(rnd()-.5f)*.5f,rise=.75f+.5f*rnd(),L=size*(.7f+.5f*rnd());
        V out=v(cosf(a),0,sinf(a)),pos=p,dir=norm(add(mul(out,.55f),v(0,rise,0)));int S=11;F st=L/S;
        for(int k=0;k<S;k++){F t=(k+1.f)/S;V side=norm(cross(dir,v(0,1,0)));V q=add(pos,mul(dir,st));
            F w=L*.24f*sinf(PI*fminf(1,t*.93f+.10f))*(1.05f-.5f*t),s0=t*t*size,to=.35f+.35f*rnd();
            V fw=mul(dir,.55f);
            leaf(q,norm(add(add(side,fw),v(0,-.12f,0))),dir,w,st*.42f,s0*.55f,s0*.65f,&l,to);leaf(q,norm(add(add(mul(side,-1),fw),v(0,-.12f,0))),dir,w,st*.42f,s0*.55f,s0*.65f,&l,to);
            pos=q;dir=norm(add(dir,v(out.x*.10f,-.155f-.05f*t,out.z*.10f)));}
        leaf(pos,dir,norm(cross(dir,v(0,1,0))),st*1.4f,st*.3f,size*.6f,size*.7f,&l,.6f);}
}
static void vine(F x,F z,F y,F L){   // cuelga del borde de la boca, con hojas a los lados
    Vx l;memset(&l,0,sizeof l);V p=v(x,y,z);l.p=v(x,y-L*.5f,z);l.n=norm(v(0,.5f,1));lit(&l);
    F st=.07f,ph=rnd()*9;int n=L/st;
    for(int k=0;k<n;k++){F t=(F)k/n,s=cl(k*st*.32f,0,1);V q=add(p,v(.028f*sinf(k*.31f+ph),-st,.024f*cosf(k*.27f+ph)));
        // el tallo: una cinta angosta
        int b=nv;for(int e=0;e<4;e++){Vx u=l;u.p=add(e>>1?q:p,v((e&1?1:-1)*.0045f*(1-.6f*t),0,0));u.n=v(0,0,1);u.kind=3;u.tone=.12f;u.sway=cl(s+(e>>1)*st*.32f,0,1);push(u);}tri(b,b+1,b+2);tri(b+1,b+3,b+2);
        for(int e=0;e<2;e++)if(rnd()<.80f){F a=rnd()*6.28f,w=.035f+.045f*rnd()*(1-.4f*t);V o=norm(v(cosf(a),-.55f-.5f*rnd(),sinf(a)));leaf(q,o,norm(cross(o,v(sinf(a),.3f,-cosf(a)))),w*1.5f,w*.55f,s,cl(s+.03f,0,1),&l,.25f+.6f*rnd());}
        p=q;}
}
static void things(void){
    // farol de bronce, sobre la piedra de la izquierda
    static const F A[][2]={{0,0},{.092f,0},{.096f,.012f},{.078f,.030f},{.070f,.036f}},B[][2]={{.058f,.036f},{.066f,.085f},{.066f,.165f},{.056f,.205f}},C[][2]={{.074f,.205f},{.080f,.214f},{.050f,.250f},{.026f,.268f},{.026f,.285f},{0,.292f}},R[][2]={{.0035f,.034f},{.0035f,.208f}};
    lathe(A,5,24,lampBase,1);lathe(B,4,14,lampBase,2);lathe(C,6,24,lampBase,1);
    for(int k=0;k<6;k++)lathe(R,2,5,add(lampBase,v(.071f*cosf(k*PI/3),0,.071f*sinf(k*PI/3))),1);
    int rock=nv,left=64;
    // helechos: en el musgo, lejos de tus pies
    static V at_[64];int n=0;
    for(int tries=0;tries<200000&&left;tries++){int i=rnd()*rock;Vx q=vx[i];if(q.kind||q.moss<.34f||q.n.y<.1f||hypotf(q.p.x,q.p.z)<2.3f||q.p.y>4.5f||q.p.z>7.3f)continue;
        if(q.p.y<LEVEL+.05f||pool(q.p.x,q.p.z)<.22f)continue;int ok=1;for(int k=0;k<n;k++)if(len(sub(at_[k],q.p))<.42f)ok=0;if(!ok)continue;
        at_[n++]=q.p;left--;fern(q.p,q.n,(fabsf(q.p.x)<2?.24f:.34f)+.40f*rnd()*rnd());}
    // lianas: del techo, justo adentro de la boca, más hacia los costados
    int m=0;for(int tries=0;tries<4000&&m<60;tries++){F x=-6.2f+12.4f*rnd(),z=4.6f+2.6f*rnd();if(rnd()>.12f+.88f*ss(1.2f,4.2f,fabsf(x)))continue;if(noise(x*1.3f,33,z)<-.15f)continue;
        F y=ceilingAt(x,z);if(y>7.5f||y<1.7f)continue;while(look(v(x,y,z))>0&&y<8)y+=.01f;F L=.35f+2.2f*rnd()*rnd()+.6f*ss(2,5,fabsf(x));if(fabsf(x)<2.6f)L*=.5f;if(y-L<.4f)L=y-.4f;if(L<.3f)continue;vine(x,z,y+.02f,L);m++;}
    fprintf(stderr,"%d helechos, %d lianas; farol en vec3(%.3f,%.3f,%.3f)\n",n,m,LAMP.x,LAMP.y,LAMP.z);
}
typedef struct{uint32_t key,a,b,c;} Tri;
static int cmp(const void *a,const void *b){uint32_t x=((const Tri*)a)->key,y=((const Tri*)b)->key;return x<y?-1:x>y;}
static void sortZones(void){int n=ni/3;Tri *t=malloc(n*sizeof(Tri));
    for(int i=0;i<n;i++){V p=mul(add(add(vx[ix[i*3]].p,vx[ix[i*3+1]].p),vx[ix[i*3+2]].p),1/3.f);uint32_t x=(p.x-LO.x)/1.6f,y=(p.y-LO.y)/1.6f,z=(p.z-LO.z)/1.6f,k=0;for(int b=0;b<5;b++)k|=(x>>b&1)<<(3*b)|(y>>b&1)<<(3*b+1)|(z>>b&1)<<(3*b+2);
        // (de cerca a lejos: lo tapado se descarta sin pintarlo)
        uint32_t d=fminf(15,len(sub(p,v(0,1.6f,0))));t[i]=(Tri){d<<16|k,ix[i*3],ix[i*3+1],ix[i*3+2]};}
    qsort(t,n,sizeof(Tri),cmp);for(int i=0;i<n;i++){ix[i*3]=t[i].a;ix[i*3+1]=t[i].b;ix[i*3+2]=t[i].c;}free(t);}
static void water(void){   // la pileta: solo donde el piso queda debajo del agua
    const F e=.07f;int W=80,D=80;int *id=malloc(W*D*4);memset(id,255,W*D*4);
    for(int j=0;j<D-1;j++)for(int i=0;i<W-1;i++){F x=.2f+i*e,z=.7f+j*e;if(pool(x+e/2,z+e/2)>.13f)continue;int k[4];
        for(int c=0;c<4;c++){int a=(j+(c>>1))*W+i+(c&1);if(id[a]<0){Vx q;memset(&q,0,sizeof q);q.p=v(x+(c&1)*e,LEVEL,z+(c>>1)*e);q.n=v(0,1,0);q.kind=4;lit(&q);id[a]=push(q);}k[c]=id[a];}
        tri(k[0],k[1],k[2]);tri(k[1],k[3],k[2]);}
    free(id);}
