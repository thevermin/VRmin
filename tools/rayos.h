#pragma once
// Los rayos (un árbol de cajas sobre triángulos), el reparto del mapa de luz y el archivo de la malla. Va después de laminas.h
#include <pthread.h>
#define AW 2048
static int AH=2048,draft;
typedef struct{V a,e1,e2;int lam;uint16_t i,j;uint8_t up;} Tri;static Tri *tr;static int nt;
typedef struct{V lo,hi;int l,n;} Node;static Node *nd;static int nn;
static V lo_(V a,V b){return v(fminf(a.x,b.x),fminf(a.y,b.y),fminf(a.z,b.z));}static V hi_(V a,V b){return v(fmaxf(a.x,b.x),fmaxf(a.y,b.y),fmaxf(a.z,b.z));}
static int axis_;static F cen(const Tri *t){V c=add(t->a,mul(add(t->e1,t->e2),1/3.f));return axis_==0?c.x:axis_==1?c.y:c.z;}static int bycen(const void*a,const void*b){F x=cen(a),y=cen(b);return x<y?-1:x>y;}
static void split(int k,int a,int n){V lo=v(1e9f,1e9f,1e9f),hi=v(-1e9f,-1e9f,-1e9f);for(int i=a;i<a+n;i++){V p=tr[i].a,q=add(p,tr[i].e1),r=add(p,tr[i].e2);lo=lo_(lo,lo_(p,lo_(q,r)));hi=hi_(hi,hi_(p,hi_(q,r)));}nd[k].lo=lo;nd[k].hi=hi;
    if(n<=4){nd[k].l=a;nd[k].n=n;return;}
    // corte por superficie (SAH) entre 12 cortes de cada eje
    F best=1e30f;int ba=0,bm=n/2;for(axis_=0;axis_<3;axis_++){qsort(tr+a,n,sizeof(Tri),bycen);V *R=malloc(n*2*sizeof(V));V l=v(1e9f,1e9f,1e9f),h=v(-1e9f,-1e9f,-1e9f);for(int i=n-1;i>=0;i--){Tri*t=tr+a+i;V p=t->a,q=add(p,t->e1),r=add(p,t->e2);l=lo_(l,lo_(p,lo_(q,r)));h=hi_(h,hi_(p,hi_(q,r)));R[i*2]=l;R[i*2+1]=h;}l=v(1e9f,1e9f,1e9f);h=v(-1e9f,-1e9f,-1e9f);
        for(int i=0;i<n-1;i++){Tri*t=tr+a+i;V p=t->a,q=add(p,t->e1),r=add(p,t->e2);l=lo_(l,lo_(p,lo_(q,r)));h=hi_(h,hi_(p,hi_(q,r)));V d=sub(h,l),e=sub(R[i*2+3],R[i*2+2]);F c=(d.x*d.y+d.y*d.z+d.z*d.x)*(i+1)+(e.x*e.y+e.y*e.z+e.z*e.x)*(n-i-1);if(c<best){best=c;ba=axis_;bm=i+1;}}free(R);}
    axis_=ba;qsort(tr+a,n,sizeof(Tri),bycen);int c=nn;nn+=2;nd[k].l=c;nd[k].n=0;split(c,a,bm);split(c+1,a+bm,n-bm);}
static void tree(void){int m=0;for(int i=0;i<nl;i++)m+=2*(L[i].nu-1)*(L[i].nv-1);tr=malloc(m*sizeof(Tri));
    for(int i=0;i<nl;i++){Lam*l=L+i;if(l->mat==HOJA&&0)continue;for(int y=0;y<l->nv-1;y++)for(int x=0;x<l->nu-1;x++){V a=P[l->at+y*l->nu+x],b=P[l->at+y*l->nu+x+1],c=P[l->at+(y+1)*l->nu+x],d=P[l->at+(y+1)*l->nu+x+1];Tri t={a,sub(b,a),sub(c,a),i,x,y,0},u={d,sub(c,d),sub(b,d),i,x,y,1};if(len(cross(t.e1,t.e2))>1e-12f)tr[nt++]=t;if(len(cross(u.e1,u.e2))>1e-12f)tr[nt++]=u;}}
    nd=malloc((2*nt+4)*sizeof(Node));nn=1;split(0,0,nt);}
typedef struct{F t,u,v;int k;} Hit;
static int cast_(V o,V d,F tmax,Hit *h,int any){V iv=v(1/(fabsf(d.x)<1e-9f?1e-9f:d.x),1/(fabsf(d.y)<1e-9f?1e-9f:d.y),1/(fabsf(d.z)<1e-9f?1e-9f:d.z));int st[64],s=0;st[s++]=0;h->t=tmax;h->k=-1;
    #define BOX(q,near_) {V A_=v((nd[q].lo.x-o.x)*iv.x,(nd[q].lo.y-o.y)*iv.y,(nd[q].lo.z-o.z)*iv.z),B_=v((nd[q].hi.x-o.x)*iv.x,(nd[q].hi.y-o.y)*iv.y,(nd[q].hi.z-o.z)*iv.z);F n_=fmaxf(fminf(A_.x,B_.x),fmaxf(fminf(A_.y,B_.y),fminf(A_.z,B_.z))),f_=fminf(fmaxf(A_.x,B_.x),fminf(fmaxf(A_.y,B_.y),fmaxf(A_.z,B_.z)));near_=n_<=f_&&f_>0&&n_<h->t?n_:1e30f;}
    while(s){Node*q=nd+st[--s];if(q->n){for(int i=q->l;i<q->l+q->n;i++){const Tri*t=tr+i;V p=cross(d,t->e2);F det=dot(t->e1,p);if(fabsf(det)<1e-14f)continue;det=1/det;V w=sub(o,t->a);F u=dot(w,p)*det;if(u<-1e-5f||u>1.00001f)continue;V r=cross(w,t->e1);F k=dot(d,r)*det;if(k<-1e-5f||u+k>1.00001f)continue;F T_=dot(t->e2,r)*det;if(T_>1e-4f&&T_<h->t){h->t=T_;h->u=u;h->v=k;h->k=i;if(any)return 1;}}}
        else{F a,b;BOX(q->l,a);BOX(q->l+1,b);if(a<b){if(b<1e29f)st[s++]=q->l+1;st[s++]=q->l;}else{if(a<1e29f)st[s++]=q->l;if(b<1e29f)st[s++]=q->l+1;}}}
    return h->k>=0;}
static int next,total;static void(*job)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void *worker(void *u){(void)u;for(;;){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);if(j>=total)return 0;job(j);}}
static void run(void(*f)(int),int n){job=f;total=n;next=0;pthread_t t[2];for(int i=0;i<2;i++)pthread_create(t+i,0,worker,0);for(int i=0;i<2;i++)pthread_join(t[i],0);}
static uint32_t xs(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}static F uf(uint32_t *s){return (xs(s)>>8)/16777216.f;}
static void at(const Lam *l,F s,F t,V *p,V *n,V *tg){F x=s*(l->nu-1),y=t*(l->nv-1);int i=cl(floorf(x),0,l->nu-2),j=cl(floorf(y),0,l->nv-2);x-=i;y-=j;const V*q=P+l->at+j*l->nu+i;V a=q[0],b=q[1],c=q[l->nu],d=q[l->nu+1];*p=add(add(mul(a,(1-x)*(1-y)),mul(b,x*(1-y))),add(mul(c,(1-x)*y),mul(d,x*y)));V u=add(mul(sub(b,a),1-y),mul(sub(d,c),y)),w=add(mul(sub(c,a),1-x),mul(sub(d,b),x));if(len(w)<1e-7f)w=sub(c,a);if(len(u)<1e-7f)u=sub(b,a);*n=norm(cross(u,w));if(tg)*tg=norm(u);}
static int smooth_(const Lam *l){return l->nu>2||l->nv>2;}
static V nor(const Lam *l,int i,int j){   // la normal en un punto de la grilla, promediada si es curva
    const V*q=P+l->at;int nu=l->nu,nv=l->nv;V s=v(0,0,0);for(int b=-1;b<=0;b++)for(int a=-1;a<=0;a++){int x=i+a,y=j+b;if(nu>2&&len(sub(q[(j)*nu],q[(j)*nu+nu-1]))<1e-4f){if(x<0)x=nu-2;if(x>nu-2)x=0;}if(x<0||y<0||x>nu-2||y>nv-2)continue;V A=q[y*nu+x],B=q[y*nu+x+1],D=q[(y+1)*nu+x],E=q[(y+1)*nu+x+1];V n=add(cross(sub(B,A),sub(D,A)),cross(sub(D,E),sub(B,E)));if(len(n)>1e-14f)s=add(s,norm(n));}return norm(s);}
static V nrm(const Lam *l,F s,F t){F x=s*(l->nu-1),y=t*(l->nv-1);int i=cl(floorf(x),0,l->nu-2),j=cl(floorf(y),0,l->nv-2);x-=i;y-=j;return norm(mixv(mixv(nor(l,i,j),nor(l,i+1,j),x),mixv(nor(l,i,j+1),nor(l,i+1,j+1),x),y));}
static int tall(const void *a,const void *b){return L[*(const int*)b].H-L[*(const int*)a].H;}
static uint8_t enc(F e){return cl(sqrtf(e/(e+1)),0,1)*255+.5f;}
static int8_t s8(F x){return (int8_t)(int)roundf(cl(x,-1,1)*127);}
static int farther(const void*a,const void*b){const Lam*x=L+*(const int*)a,*y=L+*(const int*)b;if(x->far!=y->far)return x->far-y->far;V p,q,n;at(x,.5f,.5f,&p,&n,0);at(y,.5f,.5f,&q,&n,0);int s=(int)((atan2f(p.x,p.z)/6.2832f+.5f)*11.99f)-(int)((atan2f(q.x,q.z)/6.2832f+.5f)*11.99f);if(s)return s;F d=len(p)-len(q);return d<0?-1:d>0;}
static void reparto(int *ord,F fine){   // a cada lámina, su rectángulo: fino cerca de donde uno se sienta
    for(;;){double area=0;for(int i=0;i<nl;i++){Lam*l=L+i;ord[i]=i;V p,n;at(l,.5f,.5f,&p,&n,0);F d=fmaxf(1,len(sub(p,v(0,1.4f,0)))-.35f*fmaxf(l->lu,l->lv)),t=fine*(l->far?cl(d*.0055f,.03f,2):cl(.0052f*d,.0065f,.03f));if(l->mat==LUZ||l->mat==PANTALLA)t=1e9f;if(l->mat==HOJA)t=.05f;
            l->W=cl(ceilf(l->lu/t)+1,2,1500);l->H=cl(ceilf(l->lv/t)+1,2,900);if(l->W>4)l->W=(l->W+3)&~3;if(l->H>4)l->H=(l->H+3)&~3;area+=l->W*l->H;}
        qsort(ord,nl,4,tall);int x=0,y=0,h=0;for(int i=0;i<nl;i++){Lam*l=L+ord[i];if(x+l->W>AW){x=0;y+=h;h=0;}if(!h)h=(l->H+3)&~3;l->X=x;l->Y=y;x+=l->W;}if(y+h<=AH){fprintf(stderr,"mapa de luz: %.2f M de %.2f M, alto %d, paso ×%.2f\n",area/1e6,AW*AH/1e6,y+h,fine);break;}fine*=1.04f;}
}
static void malla(const char *to,int *ord){
    // 36 bytes por punto: lugar (float ×3), uv en metros (float ×2), lugar en el mapa de luz (u16 ×2), normal y material, tangente y detalle, color y brillo
    qsort(ord,nl,4,farther);int nv=0,ni=0,ns=0;for(int i=0;i<nl;i++){nv+=L[i].nu*L[i].nv;ni+=6*(L[i].nu-1)*(L[i].nv-1);if(!L[i].far)ns+=6*(L[i].nu-1)*(L[i].nv-1);}
    uint8_t*o=calloc(nv,36);uint32_t*ix=malloc(ni*4);int q=0,w=0;for(int k=0;k<nl;k++){Lam*l=L+ord[k];int from=q;for(int j=0;j<l->nv;j++)for(int i=0;i<l->nu;i++,q++){uint8_t*z=o+(size_t)q*36;V p=P[l->at+j*l->nu+i],g,tg,n;F s=i/(l->nu-1.f),t=j/(l->nv-1.f);V pp;at(l,cl(s,.001f,.999f),cl(t,.001f,.999f),&pp,&g,&tg);n=smooth_(l)?nor(l,i,j):g;if(len(n)<.5f)n=g;tg=norm(sub(tg,mul(n,dot(tg,n))));
            F uv[2]={s*l->lu,t*l->lv};memcpy(z,&p,12);memcpy(z+12,uv,8);uint16_t lm[2]={(l->X+.5f+s*(l->W-1))/AW*65535+.5f,(l->Y+.5f+t*(l->H-1))/AH*65535+.5f};memcpy(z+20,lm,4);z[24]=s8(n.x);z[25]=s8(n.y);z[26]=s8(n.z);z[27]=l->mat;z[28]=s8(tg.x);z[29]=s8(tg.y);z[30]=s8(tg.z);z[31]=l->code;
            z[32]=cl(sqrtf(l->col.x),0,1)*255;z[33]=cl(sqrtf(l->col.y),0,1)*255;z[34]=cl(sqrtf(l->col.z),0,1)*255;z[35]=cl((l->em.x/fmaxf(l->col.x,.01f))*8,0,255);}
        for(int j=0;j<l->nv-1;j++)for(int i=0;i<l->nu-1;i++){int p=from+j*l->nu+i;ix[w++]=p;ix[w++]=p+1;ix[w++]=p+l->nu;ix[w++]=p+l->nu+1;ix[w++]=p+l->nu;ix[w++]=p+1;}}
    FILE*f=fopen(to,"wb");uint32_t m[8]={nv,ni,ns};fwrite(m,4,8,f);fwrite(o,36,nv,f);fwrite(ix,4,ni,f);fclose(f);fprintf(stderr,"total: %d puntos, %d triángulos (%d adentro)\n",nv,ni/3,ns/3);}
