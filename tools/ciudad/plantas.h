// Las plantas de los maceteros: hojas largas en arco; y el resplandor de los carteles en el aire húmedo
static uint8_t *pvx;static uint32_t *pix;static int npv,npi;
static void plants(void){pvx=calloc(90000,32);pix=malloc(200000*4);
    for(int g=0;g<46;g++){int left=g<26;F x=left?in(-4.72f,-4.08f):in(3.6f,4.6f),z=left?in(3.1f,4.4f):in(4.22f,4.6f),y=left?.47f:.39f;V base=v(x,y,z);uint32_t seed=g*977+5;F t;int ax;
        // la luz de la mata, una sola para todas sus hojas
        F sky=0;V e=v(0,0,0);V q=v(x,y+.5f,z);for(int r=0;r<160;r++){F cy=2*uf(&seed)-1,ph=6.2831853f*uf(&seed),s=sqrtf(1-cy*cy);V d=v(s*cosf(ph),cy,s*sinf(ph));int h=cast_(q,d,3000,&t,&ax);if(h==-1)sky+=1/160.f;else{V m=emitted(h,add(q,mul(d,t)));e=add(e,mul(m,1/160.f));}}
        int n=9+6*rnd();for(int l=0;l<n;l++){F a=rnd()*6.2832f,L=in(.45f,1.05f),w=in(.012f,.026f),up=in(.65f,1.25f);V out=v(cosf(a),0,sinf(a)),sd=v(-out.z,0,out.x),p=base;const int S=7;
            for(int k=0;k<=S;k++){F u=(F)k/S,b=w*(1-u*u*.96f);V c=add(base,add(mul(out,L*.62f*u*u+.03f),v(0,L*up*(u-.45f*u*u),0)));V N=v(out.x*u,1.2f-u,out.z*u);N=mul(N,1/len(N));
                for(int s=0;s<2;s++){uint8_t *o=pvx+(npv++)*32;p=add(c,mul(sd,s?b:-b));F uv[2]={u,(F)s};memcpy(o,&p,12);memcpy(o+12,uv,8);uint16_t lm[2]={cl(sky,0,1)*65535,0};memcpy(o+20,lm,4);o[24]=LEAF;o[25]=l*17+g*31;o[26]=(uint8_t)(N.x*60+64);o[27]=(uint8_t)(N.z*60+64);
                    o[28]=cl(sqrtf(e.x/(e.x+1)),0,1)*255;o[29]=cl(sqrtf(e.y/(e.y+1)),0,1)*255;o[30]=cl(sqrtf(e.z/(e.z+1)),0,1)*255;o[31]=0;}
                if(k){int b0=npv-4;const int T[6]={0,1,2,2,1,3};for(int j=0;j<6;j++)pix[npi++]=b0+T[j];}}}}
}
// Delante de cada cartel y cada pantalla, una lámina más grande que se suma, brillante en el medio y apagada en los bordes
static void halos(void){for(int i=0;i<nf;i++){Face *f=face+i;const Box *b=box+f->b;F W=len(f->u),H=len(f->w);if((b->kind!=SIGN&&b->kind!=LED)||fminf(W,H)<.3f)continue;
    F M=fminf(W,H)*(b->kind==LED?.55f:1.1f),d=len(f->o);V U=mul(f->u,1/W),N=mul(f->w,1/H),m=add(add(f->o,mul(add(f->u,f->w),.5f)),mul(f->n,d<14?.02f:.3f+d*.002f));
    for(int k=0;k<4;k++){F a=k&1?1:-1,c=k&2?1:-1;V p=add(m,add(mul(U,a*(W*.5f+M)),mul(N,c*(H*.5f+M))));uint8_t *o=pvx+(npv++)*32;F uv[2]={a,c};memcpy(o,&p,12);memcpy(o+12,uv,8);o[24]=HALO;o[25]=b->seed;o[26]=W/(W+2*M)*255;o[27]=H/(H+2*M)*255;o[28]=cl(b->col.x,0,1)*255;o[29]=cl(b->col.y,0,1)*255;o[30]=cl(b->col.z,0,1)*255;o[31]=cl(b->em*50,0,255);}
    const int T[6]={0,1,2,2,1,3};for(int j=0;j<6;j++)pix[npi++]=npv-4+T[j];}}
