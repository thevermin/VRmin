// Las dos luces de Órbita con sus rebotes
#include "../rayos.h"
static const F SUN_AZ=-98,SUN_EL=33;static V SUN,PLAN;static const F PR=.4226f;   // (el planeta: seno de su medio ancho)
typedef struct{F e[3],c[3],sun,ao;} Tex;static Tex *now,*old;static int *lights,nli;static V *lc;   // e: lo de afuera; c: la cabina (luz que llega / π)
static V SUNC={2.6f,2.35f,2.05f};
static V sunAt(V d){return dot(d,SUN)>0?SUNC:v(0,0,0);}
static V heaven(V d){   // lo que alumbra el cielo: el planeta y sus anillos
    F k=dot(d,PLAN);if(k<=0)return v(.004f,.0045f,.006f);V q=sub(d,mul(PLAN,k));F s=len(q);if(s>PR)return v(.004f,.0045f,.006f);F z=sqrtf(fmaxf(0,1-s*s/(PR*PR)));V n=add(mul(q,1/PR),mul(PLAN,-z));F l=fmaxf(0,dot(n,SUN));return mul(v(.62f,.47f,.31f),l*4.2f);}
static void gather(int k){Lam*l=L+k;if(l->mat==LUZ||l->mat==PANTALLA){for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++)memset(now+(size_t)(l->Y+y)*AW+l->X+x,0,sizeof(Tex));return;}
    uint32_t seed=k*7919+31;int R=draft?24:l->far?64:176;
    int mine[24];F wt[24];int nm=0;
    for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++){Tex*o=now+(size_t)(l->Y+y)*AW+l->X+x;memset(o,0,sizeof *o);V p,n;F s=l->W>1?(F)x/(l->W-1):.5f,t=l->H>1?(F)y/(l->H-1):.5f;at(l,cl(s,.002f,.998f),cl(t,.002f,.998f),&p,&n,0);V g=n;if(smooth_(l))n=nrm(l,s,t);if(dot(n,g)<0)n=g;F off=.0008f+.0002f*len(p);
        V X=norm(fabsf(n.y)>.7f?cross(n,v(1,0,0)):cross(n,v(0,1,0))),Y=cross(n,X);Hit h;
        // el sol, de frente (con lo que mide su disco) y repartido en el tamaño del punto
        int S=draft?8:24;for(int i=0;i<S;i++){V q,m;at(l,cl(s+(uf(&seed)-.5f)/(l->W-1),.002f,.998f),cl(t+(uf(&seed)-.5f)/(l->H-1),.002f,.998f),&q,&m,0);F a=6.2832f*uf(&seed),b=.0065f*sqrtf(uf(&seed));V sx=norm(cross(SUN,v(0,1,0))),sy=cross(SUN,sx),d=norm(add(SUN,add(mul(sx,b*cosf(a)),mul(sy,b*sinf(a)))));if(l->mat!=HOJA&&dot(g,d)<=0)continue;if(!cast_(add(q,mul(m,off)),d,900,&h,1))o->sun+=1.f/S;}
        for(int r=0;r<R;r++){F u=(r+uf(&seed))/R,ph=6.2831853f*fmodf(r*.61803399f+uf(&seed)*.3f,1),q=sqrtf(u);V d=norm(add(add(mul(X,q*cosf(ph)),mul(Y,q*sinf(ph))),mul(n,sqrtf(1-u))));
            if(!cast_(add(p,mul(g,off)),d,900,&h,0)){V e=heaven(d);o->e[0]+=e.x;o->e[1]+=e.y;o->e[2]+=e.z;o->ao+=1;continue;}
            o->ao+=cl(h.t/1.1f,0,1);const Tri*T_=tr+h.k;const Lam*m=L+T_->lam;if(m->mat==LUZ||m->mat==PANTALLA){if(l->far||m->far){o->c[0]+=m->em.x;o->c[1]+=m->em.y;o->c[2]+=m->em.z;}continue;}
            if(!old)continue;F a=(T_->i+(T_->up?1-h.u:h.u))/(m->nu-1),b=(T_->j+(T_->up?1-h.v:h.v))/(m->nv-1);const Tex*w=old+(size_t)(m->Y+(int)(b*(m->H-1)+.5f))*AW+m->X+(int)(a*(m->W-1)+.5f);V al=m->col;if(m->mat==METAL||m->mat==FOIL)al=mul(al,.8f);
            F sn=0;if(w->sun>0){V N=norm(cross(T_->e1,T_->e2));sn=fabsf(dot(N,SUN))*w->sun;}o->e[0]+=al.x*(w->e[0]+sn*SUNC.x);o->e[1]+=al.y*(w->e[1]+sn*SUNC.y);o->e[2]+=al.z*(w->e[2]+sn*SUNC.z);o->c[0]+=al.x*w->c[0];o->c[1]+=al.y*w->c[1];o->c[2]+=al.z*w->c[2];}
        for(int c=0;c<3;c++){o->e[c]/=R;o->c[c]/=R;}o->ao/=R;
        nm=0;if(!l->far)for(int i=0;i<nli;i++){Lam*e=L+lights[i];if(e->far)continue;V d=sub(lc[i],p);if(dot(d,n)<-.6f)continue;F w=e->lu*e->lv*(e->em.x+e->em.y)/(dot(d,d)+.05f);if(nm==24&&wt[23]>=w)continue;int q=nm<24?nm++:23;while(q>0&&wt[q-1]<w){wt[q]=wt[q-1];mine[q]=mine[q-1];q--;}wt[q]=w;mine[q]=lights[i];}
        for(int i=0;i<nm;i++){Lam*e=L+mine[i];int Q=i<6?(draft?3:8):(draft?1:3);F ar=e->lu*e->lv,got=0;for(int q=0;q<Q;q++){V a,m;at(e,(q+uf(&seed))/Q,uf(&seed),&a,&m,0);V d=sub(a,p);F D=dot(d,d),z=sqrtf(D);d=mul(d,1/z);F c1=dot(d,n),c2=-dot(d,m);if(e->mat==LUZ&&ar<.02f)c2=fmaxf(c2,.25f);if(c1<=0||c2<=0)continue;if(cast_(add(p,mul(g,off)),d,z*.995f-.003f,&h,1)&&tr[h.k].lam!=mine[i])continue;got+=c1*c2*ar/(D+ar*.15f+1e-4f)/PI/Q;}
            o->c[0]+=e->em.x*got;o->c[1]+=e->em.y*got;o->c[2]+=e->em.z*got;}}}
int main(int c,char**a){draft=c>2;SUN=v(sinf(rad(SUN_AZ))*cosf(rad(SUN_EL)),sinf(rad(SUN_EL)),cosf(rad(SUN_AZ))*cosf(rad(SUN_EL)));PLAN=v(sinf(rad(17))*cosf(rad(9)),sinf(rad(9)),cosf(rad(17))*cosf(rad(9)));
    profile();station();int inside=nl;outside();(void)inside;tree();fprintf(stderr,"%d láminas, %d triángulos\n",nl,nt);
    lights=malloc(nl*4);for(int i=0;i<nl;i++)if(L[i].mat==LUZ||L[i].mat==PANTALLA)lights[nli++]=i;
    lc=malloc((nli+1)*sizeof(V));for(int i=0;i<nli;i++){V n;at(L+lights[i],.5f,.5f,lc+i,&n,0);}
    int*ord=malloc(nl*4);F fine=draft?2.2f:1.f;
    reparto(ord,fine);
    now=calloc((size_t)AW*AH,sizeof(Tex));Tex*other=calloc((size_t)AW*AH,sizeof(Tex));int N=draft?2:4;for(int k=0;k<N;k++){run(gather,nl);fprintf(stderr,"rebote %d\n",k);if(k<N-1){Tex*t=old?old:other;old=now;now=t;}}
    uint8_t*A=calloc((size_t)AW*AH,4),*B=calloc((size_t)AW*AH,4);
    for(int k=0;k<nl;k++){Lam*l=L+k;for(int y=0;y<l->H;y++)for(int x=0;x<l->W;x++){F s[8]={0},n=0;for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++){int X=x+i,Y=y+j;if(X<0||Y<0||X>=l->W||Y>=l->H)continue;F w=(i?1:2)*(j?1:2);n+=w;const F*q=(const F*)(now+(size_t)(l->Y+Y)*AW+l->X+X);for(int c_=0;c_<8;c_++)s[c_]+=w*q[c_];}
            size_t o=((size_t)(l->Y+y)*AW+l->X+x)*4;for(int c_=0;c_<3;c_++){A[o+c_]=enc(s[c_]/n);B[o+c_]=enc(s[3+c_]/n);}A[o+3]=cl(now[o/4].sun,0,1)*255+.5f;B[o+3]=cl(s[7]/n,0,1)*255+.5f;}}
    char b[512];snprintf(b,512,"%s/afuera.cruda",a[1]);FILE*f=fopen(b,"wb");fwrite(A,1,(size_t)AW*AH*4,f);fclose(f);snprintf(b,512,"%s/cabina.cruda",a[1]);f=fopen(b,"wb");fwrite(B,1,(size_t)AW*AH*4,f);fclose(f);
    snprintf(b,512,"%s/orbita.malla",a[1]);malla(b,ord);return 0;}
