// Las dos luces del Estudio con sus rebotes, y hacia dónde queda la mayor parte de la que llega (para que la veta y las costuras se noten)
#include "../rayos.h"
typedef struct{F e[3],c[3],d[3],ao;} Tex;static Tex *now,*old;static int *lights,nli;static V *lc;   // e: el cielo; c: las lámparas (luz que llega / π); d: el rumbo
static V heaven(V d){   // un cielo cubierto al anochecer; abajo, el jardín
    F k=cl((d.y+.05f)/.6f,0,1);k=k*k*(3-2*k);V lo=v(.050f,.060f,.062f),hi=v(.50f,.62f,.80f);return mul(mixv(lo,hi,k),1.55f);}
static F lum(F r,F g,F b){return .3f*r+.6f*g+.1f*b;}
static void gather(int k){Lam*l=L+k;if(l->mat==LUZ||l->mat==PANTALLA){for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++)memset(now+(size_t)(l->Y+y)*AW+l->X+x,0,sizeof(Tex));return;}
    uint32_t seed=k*7919+31;int R=draft?32:l->W*l->H<600?128:208;int mine[24];F wt[24];
    for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++){Tex*o=now+(size_t)(l->Y+y)*AW+l->X+x;memset(o,0,sizeof *o);V p,n;F s=l->W>1?(F)x/(l->W-1):.5f,t=l->H>1?(F)y/(l->H-1):.5f;at(l,cl(s,.002f,.998f),cl(t,.002f,.998f),&p,&n,0);V g=n;if(smooth_(l))n=nrm(l,s,t);if(dot(n,g)<0)n=g;F off=.0008f+.0002f*len(p);
        V X=norm(fabsf(n.y)>.7f?cross(n,v(1,0,0)):cross(n,v(0,1,0))),Y=cross(n,X),dir=v(0,0,0);Hit h;
        for(int r=0;r<R;r++){F u=(r+uf(&seed))/R,ph=6.2831853f*fmodf(r*.61803399f+uf(&seed)*.3f,1),q=sqrtf(u);V d=norm(add(add(mul(X,q*cosf(ph)),mul(Y,q*sinf(ph))),mul(n,sqrtf(1-u))));
            if(!cast_(add(p,mul(g,off)),d,900,&h,0)){V e=heaven(d);o->e[0]+=e.x;o->e[1]+=e.y;o->e[2]+=e.z;o->ao+=1;dir=add(dir,mul(d,lum(e.x,e.y,e.z)));continue;}
            o->ao+=cl(h.t/.9f,0,1);const Tri*T_=tr+h.k;const Lam*m=L+T_->lam;if(m->mat==LUZ||m->mat==PANTALLA||!old)continue;
            F a=(T_->i+(T_->up?1-h.u:h.u))/(m->nu-1),b=(T_->j+(T_->up?1-h.v:h.v))/(m->nv-1);const Tex*w=old+(size_t)(m->Y+(int)(b*(m->H-1)+.5f))*AW+m->X+(int)(a*(m->W-1)+.5f);V al=m->col;if(m->mat==METAL)al=mul(al,.8f);
            F e[3]={al.x*w->e[0],al.y*w->e[1],al.z*w->e[2]},c[3]={fminf(al.x*w->c[0],2.5f),fminf(al.y*w->c[1],2.f),fminf(al.z*w->c[2],1.5f)};   // (con tope: un punto pegado a una lamparita dejaba manchas)
            for(int i=0;i<3;i++){o->e[i]+=e[i];o->c[i]+=c[i];}dir=add(dir,mul(d,lum(e[0]+c[0],e[1]+c[1],e[2]+c[2])));}
        for(int c=0;c<3;c++){o->e[c]/=R;o->c[c]/=R;}o->ao/=R;dir=mul(dir,1.f/R);
        int nm=0;for(int i=0;i<nli;i++){Lam*e=L+lights[i];V d=sub(lc[i],p);F far=.5f*fmaxf(e->lu,e->lv);if(dot(d,n)<-far)continue;F w=e->lu*e->lv*(e->em.x+e->em.y)/(dot(d,d)+.05f);if(nm==24&&wt[23]>=w)continue;int q=nm<24?nm++:23;while(q>0&&wt[q-1]<w){wt[q]=wt[q-1];mine[q]=mine[q-1];q--;}wt[q]=w;mine[q]=lights[i];}
        for(int i=0;i<nm;i++){Lam*e=L+mine[i];int Q=i<8?(draft?4:12):(draft?1:4);F ar=e->lu*e->lv;for(int q=0;q<Q;q++){V a,m;at(e,(q+uf(&seed))/Q,uf(&seed),&a,&m,0);V d=sub(a,p);F D=dot(d,d),z=sqrtf(D);d=mul(d,1/z);F c1=dot(d,n),c2=-dot(d,m);if(c1<=0||c2<=0)continue;if(cast_(add(p,mul(g,off)),d,z*.996f-.002f,&h,1)&&tr[h.k].lam!=mine[i])continue;F got=c1*c2*ar/(D+ar*.15f+1e-4f)/PI/Q;
            o->c[0]+=e->em.x*got;o->c[1]+=e->em.y*got;o->c[2]+=e->em.z*got;dir=add(dir,mul(d,got*lum(e->em.x,e->em.y,e->em.z)));}}
        o->d[0]=dir.x;o->d[1]=dir.y;o->d[2]=dir.z;}}
static void hidden(void){   // saca lo que nunca se ve: las caras embutidas en las paredes, que miran solo hacia afuera
    int m=0;for(int k=0;k<nl;k++){Lam*l=L+k;int out=0;uint32_t s=k+7;V p,n;for(int i=0;i<64;i++){at(l,uf(&s)*.96f+.02f,uf(&s)*.96f+.02f,&p,&n,0);V d=norm(add(n,v(uf(&s)*1.6f-.8f,uf(&s)*1.6f-.8f,uf(&s)*1.6f-.8f)));Hit h;out+=!cast_(add(p,mul(n,.002f)),d,90,&h,0);}
        at(l,.5f,.5f,&p,&n,0);if(out>=62&&dot(n,sub(v(0,1.5f,0),p))<0)continue;if(out>50&&l->lu*l->lv>.02f&&dot(n,sub(v(0,1.5f,0),p))>0)fprintf(stderr,"¿dada vuelta? material %d en %.2f %.2f %.2f, mira a %.1f %.1f %.1f\n",l->mat,p.x,p.y,p.z,n.x,n.y,n.z);L[m++]=*l;}
    nl=m;nt=0;free(tr);free(nd);tree();}
int main(int c,char**a){draft=c>2;shell();window_();library();reading();desk_();back();
    for(int i=0;i<nl;i++)if(L[i].mat==MADERA&&L[i].code<2)L[i].code=L[i].lv>L[i].lu;   // (la veta, a lo largo)
    tree();hidden();fprintf(stderr,"%d láminas, %d triángulos\n",nl,nt);lights=malloc(nl*4);for(int i=0;i<nl;i++)if(L[i].mat==LUZ||L[i].mat==PANTALLA)lights[nli++]=i;
    lc=malloc((nli+1)*sizeof(V));for(int i=0;i<nli;i++){V n;at(L+lights[i],.5f,.5f,lc+i,&n,0);}
    int*ord=malloc(nl*4);reparto(ord,draft?2.2f:1.f);
    now=calloc((size_t)AW*AH,sizeof(Tex));Tex*other=calloc((size_t)AW*AH,sizeof(Tex));int N=draft?3:5;for(int k=0;k<N;k++){run(gather,nl);fprintf(stderr,"rebote %d\n",k);if(k<N-1){Tex*t=old?old:other;old=now;now=t;}}
    uint8_t*O[3];for(int i=0;i<3;i++)O[i]=calloc((size_t)AW*AH,4);
    for(int k=0;k<nl;k++){Lam*l=L+k;for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++){F s[10]={0},n=0;for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++){int X=x+i,Y=y+j;if(X<0||Y<0||X>=l->W||Y>=l->H)continue;F w=(i?1:2)*(j?1:2);n+=w;const F*q=(const F*)(now+(size_t)(l->Y+Y)*AW+l->X+X);for(int c_=0;c_<10;c_++)s[c_]+=w*q[c_];}
            size_t o=((size_t)(l->Y+y)*AW+l->X+x)*4;F all=0;for(int c_=0;c_<3;c_++){O[0][o+c_]=enc(s[c_]/n);O[1][o+c_]=enc(s[3+c_]/n);}all=lum(s[0]+s[3],s[1]+s[4],s[2]+s[5])+1e-6f;for(int c_=0;c_<3;c_++)O[2][o+c_]=cl(s[6+c_]/all*.5f+.5f,0,1)*255+.5f;O[0][o+3]=255;O[1][o+3]=cl(s[9]/n,0,1)*255+.5f;O[2][o+3]=255;}}
    static const char*name[3]={"cielo","lamparas","rumbo"};char b[512];for(int i=0;i<3;i++){snprintf(b,512,"%s/%s.cruda",a[1],name[i]);FILE*f=fopen(b,"wb");fwrite(O[i],1,(size_t)AW*AH*4,f);fclose(f);}
    snprintf(b,512,"%s/estudio.malla",a[1]);malla(b,ord);return 0;}
