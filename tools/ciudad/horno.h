// Las caras que se ven, su lugar en el mapa de luz, y la luz de cada una
typedef struct{V o,u,w,n;int b,ax,W,H,X,Y;F u0,u1,v0,v1;} Face;
static Face *face;static int nf;static uint8_t *keep;static V EYES[9];
static V corner(const Box *b,int ax,int side,int k){V lo=b->lo,hi=b->hi;F q[3],l[3]={lo.x,lo.y,lo.z},h[3]={hi.x,hi.y,hi.z};(void)k;q[ax]=side?h[ax]:l[ax];int U=ax==0?2:0,W=ax==1?2:1;q[U]=l[U];q[W]=l[W];return v(q[0],q[1],q[2]);}
static void faces(void){
    face=malloc(sizeof(Face)*nb*6);
    for(int i=0;i<nb;i++){Box *b=box+i;F e[3]={b->hi.x-b->lo.x,b->hi.y-b->lo.y,b->hi.z-b->lo.z};
        for(int ax=0;ax<3;ax++)for(int s=0;s<2;s++){int U=ax==0?2:0,W=ax==1?2:1;
            if(b->kind==STREET&&!(ax==1&&s))continue;
            if(b->kind==RAIL&&(e[ax]>.02f||s))continue;   // (el vidrio, una sola lámina)
            Face f={corner(b,ax,s,0),v(U==0?e[0]:0,0,U==2?e[2]:0),v(0,W==1?e[1]:0,W==2?e[2]:0),v(ax==0?(s?1:-1):0,ax==1?(s?1:-1):0,ax==2?(s?1:-1):0),i,ax*2+s,0,0,0,0,0,e[U],0,e[W]};
            int any=0;for(int k=0;k<9;k++)any|=dot(sub(EYES[k],f.o),f.n)>.0f;if(!any)continue;
            // de la izquierda a la derecha según se la mira, para que los carteles se lean
            int k=b->kind,flip=k==FLOOR||k==CONCRETE||k==METAL?0:ax==0?s==0:ax==2?s==1:0;   // (en los materiales la uv son metros desde la esquina)
            if((k==GLASS||k==WALL||k==FLATS)&&ax!=1){F bay=k==GLASS?1.7f:k==WALL?3.1f:4.4f;f.u1=fmaxf(1,roundf(e[U]/bay));f.v0=(b->lo.y-Y0)/3.6f;f.v1=(b->hi.y-Y0)/3.6f;}
            if(k==SIGN||k==LED||k==LOUNGE){f.u1=f.v1=1;}
            if(flip){F t=f.u0;f.u0=f.u1;f.u1=t;}
            face[nf++]=f;}}
}
static int next,total;static void(*job)(int);static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static void *worker(void *u){(void)u;for(;;){pthread_mutex_lock(&mu);int j=next++;pthread_mutex_unlock(&mu);if(j>=total)return 0;job(j);}}
static void run(void(*f)(int),int n){job=f;total=n;next=0;pthread_t t[THREADS];for(int i=0;i<THREADS;i++)pthread_create(t+i,0,worker,0);for(int i=0;i<THREADS;i++)pthread_join(t[i],0);}
static void seen(int j){for(int i=j*64;i<nf&&i<(j+1)*64;i++){Face *f=face+i;int near=box[f->b].kind>=FLOOR||fmaxf(len(f->u),len(f->w))<1.f;F d=len(sub(add(f->o,mul(add(f->u,f->w),.5f)),v(0,1.6f,0)));
    if(box[f->b].kind==STREET||box[f->b].kind==RAIL||(near&&d<14)){keep[i]=1;continue;}
    if(fminf(len(f->u),len(f->w))<d*.00055f&&box[f->b].kind==DARK)continue;   // (más fino que medio punto del visor)
    int A=cl(len(f->u)/(d*.012f),2,14),B=cl(len(f->w)/(d*.012f),2,22);
    for(int k=0;k<9&&!keep[i];k++)for(int a=0;a<A&&!keep[i];a++)for(int b=0;b<B;b++){V p=add(f->o,add(mul(f->u,(a+.5f+.36f*(k%3-1))/A),mul(f->w,(b+.5f+.36f*(k/3-1))/B))),D=sub(p,EYES[k]);if(dot(D,f->n)>=0)break;F l=len(D),t;int ax;
        int h=cast_(EYES[k],mul(D,1/l),l*1.01f+.05f,&t,&ax);if(h==f->b||t>l*.9995f-.02f){keep[i]=1;break;}}}}
// ---- El sol se pone al fondo de la avenida, apenas a la derecha
#define AZ .10
#define NT 96
static V SUN[NT];static V sunDir(double s){double t=s*PI,e=58*PI/180,c=-cos(t),k=sin(t);return v(c*sin(AZ)+k*cos(e)*cos(AZ),k*sin(e),c*cos(AZ)-k*cos(e)*sin(AZ));}
static int RAYS_=40;static int near_(const Face *f){return len(add(f->o,mul(add(f->u,f->w),.5f)))<16;}static int AW=4096,AH;static uint32_t *lmSun;static uint8_t *lmNeon;static int *lights,nl;
static uint32_t xs(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}static F uf(uint32_t *s){return (xs(s)>>8)/16777216.f;}
static V emitted(int h,V p){   // lo que brilla ahí, de noche
    if(h==-2){F a=fabsf(p.x)<30?1.f:.42f,n=noise(p.x*.013f+5,p.z*.011f);V c=v(mix(1.f,.95f,n),mix(.52f,.20f,n),mix(.18f,.45f,n));return mul(c,.85f*a);}
    const Box *b=box+h;switch(b->kind){case GLASS:return v(.075f,.078f,.095f);case WALL:return v(.085f,.062f,.040f);case FLATS:return v(.10f,.070f,.045f);case SIGN:return mul(b->col,b->em*.35f);case LED:return mul(b->col,b->em*.6f);case STRIP:case BEACON:return mul(b->col,b->em);case LOUNGE:return mul(b->col,.9f);default:return v(0,0,0);}}
static void bake(int i){Face *f=face+i;const Box *me=box+f->b;int k=me->kind;uint32_t seed=i*7919+31;int RAYS=near_(f)?RAYS_*4:RAYS_;F su=len(f->u),sw=len(f->w);int flat=k==SIGN||k==LED||k==STRIP||k==BEACON||k==RAIL;
    F *acc=calloc(f->W*f->H*4,4);
    // los carteles que le pueden llegar a esta cara, los 36 que más pesan
    int mine[36],nm=0;F wt[36];if(!flat){V m=add(f->o,mul(add(f->u,f->w),.5f));F R=.5f*len(add(f->u,f->w));for(int l=0;l<nl;l++){if(lights[l]==f->b)continue;const Box *b=box+lights[l];V D=sub(mul(add(b->lo,b->hi),.5f),m);F ex=b->hi.x-b->lo.x,ey=b->hi.y-b->lo.y,ez=b->hi.z-b->lo.z,ar=fmaxf(ex*ey,fmaxf(ey*ez,ex*ez)),lr=.5f*fmaxf(ex,fmaxf(ey,ez)),d=len(D);
        if(dot(D,f->n)<-lr-R*.0f)continue;d=fmaxf(1,d-R*.7f);if(d>200)continue;F w=ar*b->em/(d*d+ar);if(w<4e-4f)continue;int q=nm<36?nm++:35;if(q==35&&nm==36&&w<=wt[35]&&wt[35]>0&&nm>35){if(w<=wt[35])continue;}while(q>0&&wt[q-1]<w){wt[q]=wt[q-1];mine[q]=mine[q-1];q--;}wt[q]=w;mine[q]=lights[l];}}
    for(int y=0;y<f->H;y++)for(int x=0;x<f->W;x++){V p=add(add(f->o,add(mul(f->u,cl((F)x/(f->W-1),.004f,.996f)),mul(f->w,cl((F)y/(f->H-1),.004f,.996f)))),mul(f->n,.012f+.0006f*len(f->o)));F t;int ax;
        F rise=.62f,set=.38f,*a=acc+(y*f->W+x)*4;
        if(!flat){
            int best=0,at=0,run_=0;for(int q=0;q<=NT;q++){int on=q<NT&&dot(f->n,SUN[q])>0&&cast_(p,SUN[q],9000,&t,&ax)==-1;if(on)run_++;else{if(run_>best){best=run_;at=q-run_;}run_=0;}}
            if(best){rise=(F)at/NT;set=(F)(at+best)/NT;if(!at)rise=-.05f;if(at+best==NT)set=1.05f;}
            V X=fabsf(f->n.y)>.5f?v(1,0,0):v(0,1,0),Y=v(f->n.y*X.z-f->n.z*X.y,f->n.z*X.x-f->n.x*X.z,f->n.x*X.y-f->n.y*X.x);
            for(int r=0;r<RAYS;r++){F u1=(r+uf(&seed))/RAYS,ph=6.2831853f*fmodf(r*.61803f+uf(&seed)*.2f,1),q=sqrtf(u1);V d=add(add(mul(X,q*cosf(ph)),mul(Y,q*sinf(ph))),mul(f->n,sqrtf(1-u1)));int h=cast_(p,d,4000,&t,&ax);
                if(h==-1)a[3]+=d.y>0?1:.3f;else if(h==-2||(box[h].kind!=SIGN&&box[h].kind!=LED&&box[h].kind!=STRIP)){V e=emitted(h,add(p,mul(d,t)));F fog=expf(-t/900);a[0]+=e.x*fog;a[1]+=e.y*fog;a[2]+=e.z*fog;}}
            for(int c=0;c<4;c++)a[c]/=RAYS;
            // los carteles, apuntando a cada uno
            for(int l=0;l<nm;l++){const Box *b=box+mine[l];V m=mul(add(b->lo,b->hi),.5f),D=sub(m,p);F d2=dot(D,D);if(d2>200*200)continue;F e[3]={b->hi.x-b->lo.x,b->hi.y-b->lo.y,b->hi.z-b->lo.z},area=fmaxf(e[0]*e[1],fmaxf(e[1]*e[2],e[0]*e[2]));
                if(area/d2<2e-4f)continue;int near=d2<144,S=near?6:2;F got=0;
                for(int q=0;q<S;q++){V g=v(mix(b->lo.x,b->hi.x,uf(&seed)),mix(b->lo.y,b->hi.y,(q+uf(&seed))/S),mix(b->lo.z,b->hi.z,uf(&seed))),dd=sub(g,p);F l2=dot(dd,dd),L=sqrtf(l2);dd=mul(dd,1/L);F c=dot(dd,f->n);if(c<=0)continue;
                    int thin=e[0]<e[2]?0:2;F cs_=b->kind==STRIP?.6f:fabsf(thin?dd.z:dd.x);int h=cast_(p,dd,L*1.02f+.02f,&t,&ax);if(h!=mine[l]&&t<L*.97f-.04f)continue;got+=c*cs_*area/(3.14159f*l2+area)/S;}
                F w=got*b->em*(b->kind==SIGN?.55f:b->kind==LED?.8f:1.3f);a[0]+=b->col.x*w;a[1]+=b->col.y*w;a[2]+=b->col.z*w;}
        }
        size_t o=(size_t)(f->Y+y)*AW+f->X+x;uint32_t A=cl(.05f+.9f*rise,0,1)*1023+.5f,B=cl(.05f+.9f*set,0,1)*1023+.5f;lmSun[o]=A|B<<10|3u<<30;}
    // un poco de promedio entre vecinos, y se guarda
    for(int y=0;y<f->H;y++)for(int x=0;x<f->W;x++){F s[4]={0},n=0;for(int j=-1;j<=1;j++)for(int q=-1;q<=1;q++){int X=x+q,Y=y+j;if(X<0||Y<0||X>=f->W||Y>=f->H)continue;F w=(q?1:2)*(j?1:2);n+=w;for(int c=0;c<4;c++)s[c]+=w*acc[(Y*f->W+X)*4+c];}
        size_t o=(size_t)(f->Y+y)*AW+f->X+x;lmSun[o]|=(uint32_t)(cl(s[3]/n,0,1)*1023+.5f)<<20;for(int c=0;c<3;c++){F e=s[c]/n;lmNeon[o*4+c]=cl(sqrtf(e/(e+1)),0,1)*255+.5f;}lmNeon[o*4+3]=255;}
    free(acc);(void)su;(void)sw;}
static int tall(const void *a,const void *b){return ((const Face*)b)->H-((const Face*)a)->H;}
// De cerca a lejos, y en cada distancia por gajos: así el visor saltea de a tramos lo que queda fuera de la vista
static int zone(const Face *f){V m=add(f->o,mul(add(f->u,f->w),.5f));F d=len(m);return (int)(1.7f*log2f(d+1))*64+(int)((atan2f(m.x,m.z)/6.2832f+.5f)*(d<12?3.99f:23.99f));}
// Primero la terraza (tiene su propio shader), después la ciudad, y al final el vidrio de la baranda
static int group(const Face *f){int k=box[f->b].kind;return k==RAIL?2:(k>=FLOOR&&k<=METAL)||k==LOUNGE?0:1;}
static int nearer(const void *a,const void *b){const Face *x=a,*y=b;int g=group(x)-group(y);if(g)return g;int p=zone(x),q=zone(y);return p-q;}
static void save(const char *d,const char *n,const void *p,size_t s){char b[512];snprintf(b,512,"%s/%s",d,n);FILE *f=fopen(b,"wb");fwrite(p,1,s,f);fclose(f);}
#include "plantas.h"
int main(int c,char **a){int draft=c>2;if(draft)RAYS_=16;
    const V E[9]={{0,1.6f,0},{-3.5f,1.6f,4.6f},{3.5f,1.6f,4.6f},{0,1.75f,5.1f},{-4.6f,1.5f,-1.f},{4.8f,1.5f,-1.f},{0,2.1f,4.9f},{-2,1.2f,2},{2,1.7f,2}};memcpy(EYES,E,sizeof E);
    for(int k=0;k<NT;k++)SUN[k]=sunDir((k+.5)/NT);
    build();grid();faces();fprintf(stderr,"%d cajas, %d caras\n",nb,nf);keep=calloc(nf,1);run(seen,(nf+63)/64);
    int n=0;for(int i=0;i<nf;i++)if(keep[i])face[n++]=face[i];nf=n;fprintf(stderr,"a la vista: %d caras\n",nf);
    for(int i=0;i<nb;i++){int k=box[i].kind;nl+=k==SIGN||k==LED||k==STRIP;}lights=malloc(nl*4);nl=0;for(int i=0;i<nb;i++){int k=box[i].kind;if(k==SIGN||k==LED||k==STRIP)lights[nl++]=i;}
    double area=0;for(int i=0;i<nf;i++){Face *f=face+i;int k=box[f->b].kind;V m=add(f->o,mul(add(f->u,f->w),.5f));F u=len(f->u),w=len(f->w),d=fmaxf(1,len(m)-.5f*fmaxf(u,w)),t=k==STREET?9:cl(d/(d<16?draft?26:45:90),d<16&&!draft?.032f:.075f,9);if(k==SIGN||k==LED||k==STRIP||k==BEACON||k==RAIL)t=1e9f;
        f->W=cl(ceilf(u/t)+1,2,640);f->H=cl(ceilf(w/t)+1,2,900);area+=f->W*f->H;}
    qsort(face,nf,sizeof(Face),tall);int x=0,y=0,h=0;for(int i=0;i<nf;i++){Face *f=face+i;if(x+f->W>AW){x=0;y+=h;h=0;}if(!h)h=f->H;f->X=x;f->Y=y;x+=f->W;}AH=(y+h+3)&~3;
    fprintf(stderr,"mapa de luz %dx%d (%.1f M)\n",AW,AH,area/1e6);if(AH>4096)return 1;
    lmSun=calloc((size_t)AW*AH,4);lmNeon=calloc((size_t)AW*AH,4);run(bake,nf);
    qsort(face,nf,sizeof(Face),nearer);
    // 32 bytes por punto: lugar, uv, lugar en el mapa de luz, (clase, semilla, eje, carta), color y brillo
    int opaque=0,here=0;for(int i=0;i<nf;i++){opaque+=group(face+i)<2;here+=group(face+i)==0;}
    plants();int leaf=npi;halos();int nv=nf*4+npv,ni=nf*6+npi;uint8_t *o=calloc(nv,32);uint32_t *ix=malloc(ni*4);int at=0;
    for(int i=0;i<nf;i++){Face *f=face+i;const Box *b=box+f->b;for(int k=0;k<4;k++){int A=k&1,B=k>>1;V p=add(f->o,add(mul(f->u,A),mul(f->w,B)));uint8_t *q=o+(i*4+k)*32;F uv[2]={A?f->u1:f->u0,B?f->v1:f->v0};
            memcpy(q,&p,12);memcpy(q+12,uv,8);uint16_t lm[2]={(f->X+.5f+A*(f->W-1))/AW*65535+.5f,(f->Y+.5f+B*(f->H-1))/AH*65535+.5f};memcpy(q+20,lm,4);q[24]=b->kind;q[25]=b->seed;q[26]=f->ax;q[27]=b->cell;q[28]=cl(b->col.x,0,1)*255;q[29]=cl(b->col.y,0,1)*255;q[30]=cl(b->col.z,0,1)*255;q[31]=cl(b->em*50,0,255);}
        if(i==here)for(int k=0;k<leaf;k++)ix[at++]=nf*4+pix[k];
        const int T[6]={0,1,3,2,0,3};for(int k=0;k<6;k++)ix[at++]=i*4+T[k];}   // (los dos terminan en la esquina de más: el shader saca de ahí el tamaño de la cara)
    for(int k=leaf;k<npi;k++)ix[at++]=nf*4+pix[k];
    memcpy(o+(size_t)nf*4*32,pvx,(size_t)npv*32);
    char s[512];snprintf(s,512,"%s/ciudad.malla",a[1]);FILE *g=fopen(s,"wb");uint32_t m[8]={nv,opaque*6+leaf,(nf-opaque)*6+npi-leaf,AH,here*6+leaf};fwrite(m,4,8,g);fwrite(o,32,nv,g);fwrite(ix,4,ni,g);fclose(g);
    save(a[1],"ciudad_sol",lmSun,(size_t)AW*AH*4);save(a[1],"ciudad_neon",lmNeon,(size_t)AW*AH*4);fprintf(stderr,"total: %d puntos, %d triángulos\n",nv,ni/3);return 0;}
