#pragma once
#include "vrtice_core.h"
#include <atomic>
#include <cstring>
#include <functional>

// De las fotos (cada una con el lugar exacto del ojo que la sacó) a un lugar en 3D: se mide la distancia de cada punto
// comparando fotos sacadas desde lugares distintos, y se arma una malla. Lo que tapaba un objeto desde el centro se
// completa con lo que se vio desde el costado.
// Ejes de la escena: x a la derecha, y arriba, z adelante, según hacia dónde miraste al empezar. El origen: tu cabeza ahí.
namespace vrtice {
// Los lugares desde donde se saca: el del comienzo, y después a la derecha, a la izquierda y adelante (metros)
struct Station { float x,z; };
constexpr Station STATIONS[]={{0,0},{.28f,0},{-.28f,0},{0,.28f}};
constexpr int PLACES=4;
// Desde los costados alcanza con 16 fotos: 8 al horizonte, 4 arriba y 4 abajo
inline const std::vector<Target> &aims(int place){
    static const std::vector<Target> few=[]{
        std::vector<Target> v;
        const struct { float pitch; int n; } rows[]={{0,8},{44,4},{-44,4}};
        for(auto &r:rows)for(int i=0;i<r.n;i++)v.push_back({(i*360.f/r.n)*pi/180,r.pitch*pi/180});
        return v;
    }();
    return place?few:targets();
}
struct Photo {
    View v; float pos[3]; int place;
    const uint8_t *y=nullptr,*uv=nullptr;   // S×S de luz y (S/2)×(S/2)×2 de color, como llega el video
    static constexpr size_t BYTES=size_t(S)*S*3/2;
};
inline void pack(const uint32_t *px,uint8_t *out){
    uint8_t *c=out+size_t(S)*S;
    for(int j=0;j<S;j++)for(int i=0;i<S;i++){
        const uint32_t p=px[j*S+i]; const float r=p&255,g=p>>8&255,b=p>>16&255;
        out[j*S+i]=uint8_t(.299f*r+.587f*g+.114f*b+.5f);
    }
    for(int j=0;j<S;j+=2)for(int i=0;i<S;i+=2){
        float r=0,g=0,b=0;
        for(int k=0;k<4;k++){const uint32_t p=px[(j+k/2)*S+i+k%2];r+=p&255;g+=p>>8&255;b+=p>>16&255;}
        r/=4;g/=4;b/=4; const float y=.299f*r+.587f*g+.114f*b;
        *c++=uint8_t(std::clamp(128+.564f*(b-y),0.f,255.f)+.5f); *c++=uint8_t(std::clamp(128+.713f*(r-y),0.f,255.f)+.5f);
    }
}
// ¿Las dos fotos son del mismo lugar? 1: igual; cerca de 0: nada que ver (el juego se movió entre una tanda y la otra)
inline float alike(const Photo &a,const Photo &b){
    double n=0,x=0,y=0,xx=0,yy=0,xy=0; constexpr int R=20;
    auto mean=[](const uint8_t *q,int i,int j){int s=0,k=0;for(int v=-R;v<=R;v+=5)for(int u=-R;u<=R;u+=5){s+=q[size_t(j+v)*S+i+u];k++;}return double(s)/k;};
    for(int j=R;j<S-R;j+=2*R)for(int i=R;i<S-R;i+=2*R){
        const float u=a.v.l+(i+.5f)/S*(a.v.r-a.v.l),v=a.v.b+(j+.5f)/S*(a.v.t-a.v.b); float d[3],q[3]{};
        for(int k=0;k<3;k++){d[k]=a.v.forward[k]+u*a.v.right[k]+v*a.v.up[k];q[0]+=d[k]*b.v.right[k];q[1]+=d[k]*b.v.up[k];q[2]+=d[k]*b.v.forward[k];}
        if(q[2]<.2f)continue;
        const int I=int((q[0]/q[2]-b.v.l)/(b.v.r-b.v.l)*S),J=int((q[1]/q[2]-b.v.b)/(b.v.t-b.v.b)*S);
        if(I<R || J<R || I>=S-R || J>=S-R)continue;
        const double s=mean(a.y,i,j),t=mean(b.y,I,J); n++;x+=s;y+=t;xx+=s*s;yy+=t*t;xy+=s*t;
    }
    const double p=xx*n-x*x,q=yy*n-y*y;
    return n<100?0.f:p<n*n*4 || q<n*n*4?1.f:float((xy*n-x*y)/sqrt(p*q));   // (una pared lisa no dice nada: se da por buena)
}
struct Vert { float p[3]; uint16_t u,v; uint8_t mid,side,none[2]; };   // side: 0 entero · 1 lo de adelante · 2 lo de atrás
struct Range { float lo[3],hi[3]; uint32_t at,n; };
struct Scene {
    static constexpr int TEX=4096;
    std::vector<uint32_t> tex;                 // abajo, lo visto desde el centro; arriba, los pedazos que estaban tapados
    std::vector<Vert> verts;
    std::vector<uint32_t> index;               // primero lo entero, después los bordes, al final los puentes
    std::vector<Range> parts[3];
};

struct Builder {
    static constexpr int DW=2048,DH=1024,L=128,HS=S/2,CELL=4,GW=W/CELL,GH=H/CELL;
    static constexpr float WMAX=2.5f;          // (1/distancia: hasta 40 cm)
    static float level(float k){k/=L-1;return WMAX*k*k;}
    static float code(float w){return sqrtf(std::clamp(w/WMAX,0.f,1.f))*255;}
    std::vector<Photo> photos;
    std::vector<std::vector<uint8_t>> half;    // la luz a la mitad de tamaño, para comparar
    std::vector<float> gain;
    float home[PLACES][3]{},heading=0;
    bool has[PLACES]{};
    std::atomic<int> *progress=nullptr;        // (suma 40 por cada lugar)
    int threads=4;

    static void ray(float x,float y,int w,int h,float *d){
        const float a=(x/w-.5f)*2*pi,b=(y/h-.5f)*pi,c=cosf(b);
        d[0]=sinf(a)*c;d[1]=sinf(b);d[2]=cosf(a)*c;
    }
    // (work: qué parte, y qué hilo la hace)
    void parallel(int n,const std::function<void(int,int)> &work){
        std::atomic<int> next{0}; std::vector<std::thread> pool;
        auto run=[&](int who){for(int i;(i=next++)<n;)work(i,who);};
        for(int i=1;i<threads;i++)pool.emplace_back(run,i);
        run(0); for(auto &t:pool)t.join();
    }
    // Todo a los ejes de la escena
    void prepare(){
        const float s=sinf(heading),c=cosf(heading);
        auto turn=[&](float *p){const float x=p[0],z=p[2];p[0]=c*x+s*z;p[2]=s*x-c*z;};
        float n[PLACES]{};
        for(auto &p:photos){
            turn(p.pos);turn(p.v.right);turn(p.v.up);turn(p.v.forward);
            for(int k=0;k<3;k++)home[p.place][k]+=p.pos[k];
            n[p.place]++;
        }
        for(int i=0;i<PLACES;i++)if((has[i]=n[i]>0))for(auto &v:home[i])v/=n[i];
        const float o[3]={home[0][0],home[0][1],home[0][2]};
        for(auto &h:home)for(int k=0;k<3;k++)h[k]-=o[k];
        for(auto &p:photos)for(int k=0;k<3;k++)p.pos[k]-=o[k];
        half.resize(photos.size()); gain.assign(photos.size(),1);
        parallel(int(photos.size()),[&](int i,int){
            half[i].resize(HS*HS);
            std::vector<int> sum(size_t(HS+1)*(HS+1),0);   // (sumas acumuladas: el promedio de cualquier cuadrado sale de cuatro valores)
            std::vector<uint8_t> small(HS*HS);
            for(int y=0;y<HS;y++)for(int x=0,line=0;x<HS;x++){
                const uint8_t *q=photos[i].y+y*2*S+x*2; line+=small[y*HS+x]=uint8_t((q[0]+q[1]+q[S]+q[S+1]+2)/4);
                sum[size_t(y+1)*(HS+1)+x+1]=sum[size_t(y)*(HS+1)+x+1]+line;
            }
            // Sin casi toda la luz promedio de alrededor (9×9): dos fotos con distinta exposición se pueden comparar igual
            for(int y=0;y<HS;y++)for(int x=0;x<HS;x++){
                const int x0=std::max(0,x-4),x1=std::min(HS,x+5),y0=std::max(0,y-4),y1=std::min(HS,y+5);
                const float mean=float(sum[size_t(y1)*(HS+1)+x1]-sum[size_t(y0)*(HS+1)+x1]-sum[size_t(y1)*(HS+1)+x0]+sum[size_t(y0)*(HS+1)+x0])/((x1-x0)*(y1-y0));
                half[i][y*HS+x]=uint8_t(std::clamp(110+small[y*HS+x]-.85f*mean,0.f,255.f));
            }
        });
    }
    static float dot(const float *a,const float *b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
    // Dónde cae en esa foto el punto que está en la dirección d desde o, a 1/w metros. Devuelve cuánto le falta para el borde
    static float project(const Photo &p,const float *o,const float *d,float w,float &u,float &v){
        float q[3]; for(int k=0;k<3;k++)q[k]=d[k]+(o[k]-p.pos[k])*w;
        const float f=dot(q,p.v.forward); if(f<.2f)return -1;
        u=(dot(q,p.v.right)/f-p.v.l)/(p.v.r-p.v.l); v=(dot(q,p.v.up)/f-p.v.b)/(p.v.t-p.v.b);
        return std::min({u,v,1-u,1-v});
    }
    // Las fotos que mejor ven una dirección, de un lugar
    std::vector<int> best(int place,const float *o,const float *d,int count,float slack=.02f){
        std::vector<std::pair<float,int>> found;
        for(size_t i=0;i<photos.size();i++)if(photos[i].place==place){
            float u,v; const float e=project(photos[i],o,d,.4f,u,v);
            if(e>slack)found.push_back({-e,int(i)});
        }
        std::sort(found.begin(),found.end());
        std::vector<int> out; for(auto &f:found)if(int(out.size())<count)out.push_back(f.second);
        return out;
    }

    // ---- La distancia: para cada punto se prueban 128 distancias y gana aquella donde todas las fotos coinciden,
    // con los vecinos de acuerdo (semi-global matching). Va por cuadros, para no llenar la memoria.
    static constexpr int TILE=256,RIM=24,TW=TILE+2*RIM;
    struct Work { std::vector<uint8_t> cost; std::vector<uint16_t> sum; };
    void tile(int place,int tx,int ty,std::vector<float> &out,Work &work){
        const float *o=home[place];
        std::vector<float> dir(size_t(TW)*TW*3);
        for(int y=0;y<TW;y++)for(int x=0;x<TW;x++)
            ray(tx*TILE+x-RIM+.5f,std::clamp(ty*TILE+y-RIM,0,DH-1)+.5f,DW,DH,&dir[(y*TW+x)*3]);
        struct Src { int photo,group; std::vector<float> a,b,c; float da,db,dc; };
        std::vector<Src> src;
        auto want=[&](int from,int count,int group){
            // (cada parte del cuadro tiene que verse en tantas fotos como se pide; se eligen las que mejor la ven)
            std::vector<int> all;
            for(int n=0;n<25;n++){
                static const int order[5]={2,0,4,1,3};
                float d[3],u,v; ray((tx-.06f+1.12f*order[n%5]/4)*TILE,std::clamp((ty-.06f+1.12f*order[n/5]/4)*TILE,1.f,DH-1.f),DW,DH,d);
                int see=0; for(int i:all)see+=project(photos[i],o,d,.4f,u,v)>.02f;
                if(see<count)for(int i:best(from,o,d,count+2))if(see<count && std::find(all.begin(),all.end(),i)==all.end()){all.push_back(i);see++;}
            }
            for(int i:all){
                const auto &p=photos[i]; const auto &v=p.v; Src s; s.photo=i;s.group=group;
                s.a.resize(TW*TW);s.b.resize(TW*TW);s.c.resize(TW*TW);
                float delta[3]; for(int k=0;k<3;k++)delta[k]=o[k]-p.pos[k];
                // (u=a/c, v=b/c en puntos de la foto chica; cada distancia suma una constante)
                const float ku=HS/(v.r-v.l),kv=HS/(v.t-v.b); float ra[3],rb[3];
                for(int k=0;k<3;k++){ra[k]=(v.right[k]-v.l*v.forward[k])*ku-.5f*v.forward[k];rb[k]=(v.up[k]-v.b*v.forward[k])*kv-.5f*v.forward[k];}
                for(int j=0;j<TW*TW;j++){s.a[j]=dot(&dir[j*3],ra);s.b[j]=dot(&dir[j*3],rb);s.c[j]=dot(&dir[j*3],v.forward);}
                s.da=dot(delta,ra);s.db=dot(delta,rb);s.dc=dot(delta,v.forward);
                src.push_back(std::move(s));
            }
        };
        want(place,3,0);
        int groups=1;
        for(int i=0;i<PLACES;i++)if(i!=place && has[i])want(i,1,groups++);
        constexpr int PX=TW*TW;
        work.cost.resize(size_t(PX)*L);
        std::vector<int16_t> ref(PX); std::vector<uint8_t> hasRef(PX);
        std::vector<int> total(size_t(PX)*groups),count(size_t(PX)*groups);
        for(int k=0;k<L;k++){
            const float w=level(k);
            std::fill(hasRef.begin(),hasRef.end(),0); std::fill(total.begin(),total.end(),0); std::fill(count.begin(),count.end(),0);
            for(auto &s:src){
                const uint8_t *h=half[s.photo].data(); const float ca=s.da*w,cb=s.db*w,cc=s.dc*w; const int base=s.group*PX;
                for(int j=0;j<PX;j++){
                    const float c=s.c[j]+cc,z=1/std::max(c,.05f),u=(s.a[j]+ca)*z,v=(s.b[j]+cb)*z;
                    if(c<.2f || !(u>=3 && v>=3 && u<HS-4 && v<HS-4)){
                        // (de lejos esta foto lo veía y a esta distancia no: no es una prueba a favor)
                        const float q=1/std::max(s.c[j],.05f),x=s.a[j]*q,y=s.b[j]*q;
                        if(k && s.c[j]>.2f && x>=3 && y>=3 && x<HS-4 && y<HS-4){total[base+j]+=5*16;count[base+j]++;}
                        continue;
                    }
                    const int a=int(u),b=int(v),fu=int((u-a)*32),fv=int((v-b)*32); const uint8_t *q=h+b*HS+a;
                    const int t=((q[0]*(32-fu)+q[1]*fu)*(32-fv)+(q[HS]*(32-fu)+q[HS+1]*fu)*fv)>>6;   // (×16)
                    if(!hasRef[j]){ref[j]=int16_t(t);hasRef[j]=1;if(!s.group)continue;}
                    total[base+j]+=std::min(abs(t-ref[j]),40*16); count[base+j]++;
                }
            }
            uint8_t *cost=&work.cost[k];
            for(int j=0;j<PX;j++){
                float near=-1,others[PLACES]; int n=0;
                if(count[j])near=float(total[j])/count[j];
                for(int g=1;g<groups;g++)if(count[g*PX+j])others[n++]=float(total[g*PX+j])/count[g*PX+j];
                float c;
                if(n){
                    std::sort(others,others+n); const int m=(n+1)/2; float f=0; for(int i=0;i<m;i++)f+=others[i]; f/=m;
                    c=near<0?f:(near+2*f)/3;
                }else c=near<0?20*16:near;
                cost[size_t(j)*L]=uint8_t(std::min(255.f,c*(6.f/16)+k*.04f));   // (en un cielo liso cualquier distancia sirve: gana la más lejana)
            }
        }
        aggregate(work);
        for(int y=0;y<TILE;y++)for(int x=0;x<TILE;x++){
            const int Y=ty*TILE+y; if(Y>=DH)break;
            const uint16_t *s=&work.sum[size_t((y+RIM)*TW+x+RIM)*L];
            int b=0; for(int k=1;k<L;k++)if(s[k]<s[b])b=k;
            float at=b;
            if(b>0 && b<L-1){const float p=s[b-1],q=s[b+1],d=p-2.f*s[b]+q;if(d>1)at+=std::clamp(.5f*(p-q)/d,-.5f,.5f);}
            out[size_t(Y)*DW+tx*TILE+x]=level(at);
        }
    }
    static void aggregate(Work &work){
        constexpr int P1=10,P2=70;
        constexpr int PX=TW*TW;
        work.sum.assign(size_t(PX)*L,0);
        std::vector<uint16_t> prev(size_t(TW+2)*L),next(size_t(TW+2)*L);
        auto step=[&](const uint8_t *c,const uint16_t *from,uint16_t *to,uint16_t *sum){
            uint16_t low=65535; for(int k=0;k<L;k++)low=std::min(low,from[k]);
            const uint16_t jump=uint16_t(low+P2);
            uint16_t t[L+2]; t[0]=t[L+1]=60000; memcpy(t+1,from,L*2);
            for(int k=0;k<L;k++){
                uint16_t m=std::min<uint16_t>(t[k+1],std::min<uint16_t>(uint16_t(t[k]+P1),uint16_t(t[k+2]+P1)));
                m=std::min(m,jump); const uint16_t v=uint16_t(c[k]+m-low); to[k]=v; sum[k]=uint16_t(sum[k]+v);
            }
        };
        for(int back=0;back<2;back++){
            // de costado
            for(int y=0;y<TW;y++){
                std::vector<uint16_t> a(L,0),b(L);
                for(int i=0;i<TW;i++){const int j=y*TW+(back?TW-1-i:i);step(&work.cost[size_t(j)*L],a.data(),b.data(),&work.sum[size_t(j)*L]);a.swap(b);}
            }
            // de arriba abajo, derecho y en diagonal
            for(int dx=-1;dx<=1;dx++){
                std::fill(prev.begin(),prev.end(),0); std::fill(next.begin(),next.end(),0);
                for(int i=0;i<TW;i++){
                    const int y=back?TW-1-i:i;
                    for(int x=0;x<TW;x++){const int j=y*TW+x;step(&work.cost[size_t(j)*L],&prev[size_t(x+1+dx)*L],&next[size_t(x+1)*L],&work.sum[size_t(j)*L]);}
                    prev.swap(next);
                }
            }
        }
    }
    std::vector<float> distances(int place){
        std::vector<float> out(size_t(DW)*DH);
        constexpr int NX=DW/TILE,NY=DH/TILE;
        std::vector<Work> work(threads);
        parallel(NX*NY,[&](int i,int who){tile(place,i%NX,i/NX,out,work[who]);if(progress)++*progress;});
        return out;
    }

    static void spot(const float *p,float &x,float &y,float &w){
        const float l=sqrtf(dot(p,p)); w=1/std::max(l,1e-3f);
        x=(atan2f(p[0],p[2])/(2*pi)+.5f)*DW; y=(asinf(std::clamp(p[1]*w,-1.f,1.f))/pi+.5f)*DH;
    }
    // Lo mal medido: un punto que nadie confirma y que otro lugar atraviesa con la vista no está ahí; una isla de pocos
    // puntos, tampoco. Se tapa con lo que tiene al lado, lo más lejano.
    void clean(std::vector<float> *all){
        std::vector<char> good[PLACES];
        int places=0; for(bool h:has)places+=h;
        for(int i=0;i<PLACES;i++)if(has[i]){
            const auto &d=all[i]; auto &g=good[i]; g.assign(d.size(),1);
            parallel(DH,[&](int y,int){for(int x=0;x<DW;x++){
                const size_t at=size_t(y)*DW+x; float r[3];ray(x+.5f,y+.5f,DW,DH,r); const float q=std::max(d[at],1/300.f);
                int yes=0,no=0;
                for(int k=0;k<PLACES;k++)if(k!=i && has[k]){
                    float p[3],u,v,w; for(int c=0;c<3;c++)p[c]=home[i][c]+r[c]/q-home[k][c]; spot(p,u,v,w);
                    const int U=int(u),V=std::clamp(int(v),1,DH-2); float lo=1e9f,hi=0;
                    for(int b=-1;b<=1;b++)for(int a=-1;a<=1;a++){const float t=all[k][size_t(V+b)*DW+((U+a)&(DW-1))];lo=std::min(lo,t);hi=std::max(hi,t);}
                    const float gap=.008f+.05f*w;
                    if(w>=lo-gap && w<=hi+gap)yes++; else if(w>hi+gap)no++;
                }
                g[at]=places==1 || yes>0 || no==0;
            }});
        }
        std::vector<int> stack,island; std::vector<char> done;
        for(int i=0;i<PLACES;i++)if(has[i]){
            auto &d=all[i]; auto &g=good[i]; done.assign(d.size(),0);
            for(size_t s=0;s<d.size();s++)if(g[s] && !done[s]){
                stack.assign(1,int(s)); island.clear(); done[s]=1;
                while(!stack.empty()){
                    const int c=stack.back(); stack.pop_back(); island.push_back(c); const int x=c%DW,y=c/DW;
                    for(int k=0;k<4;k++){
                        const int X=(x+(k==0)-(k==1))&(DW-1),Y=y+(k==2)-(k==3); if(Y<0 || Y>=DH)continue;
                        const int t=Y*DW+X; if(done[t] || !g[t] || fabsf(d[t]-d[c])>.010f+.05f*std::min(d[t],d[c]))continue;
                        done[t]=1; stack.push_back(t);
                    }
                }
                if(island.size()<220)for(int c:island)g[c]=0;
            }
            std::vector<float> near(d.size(),1e9f);
            auto scan=[&](int n,auto cell){float last=1e9f;for(int k=0;k<n;k++){const size_t c=cell(k);if(g[c])last=d[c];else near[c]=std::min(near[c],last);}};
            for(int y=0;y<DH;y++){scan(DW*2,[&](int k){return size_t(y)*DW+(k&(DW-1));});scan(DW*2,[&](int k){return size_t(y)*DW+((DW*2-1-k)&(DW-1));});}
            for(int x=0;x<DW;x++){scan(DH,[&](int k){return size_t(k)*DW+x;});scan(DH,[&](int k){return size_t(DH-1-k)*DW+x;});}
            for(size_t c=0;c<d.size();c++)if(!g[c] && near[c]<1e8f)d[c]=near[c];
        }
    }

    // ---- El color de cada punto del panorama de un lugar, tomado de la foto que mejor lo ve (con su distancia: por eso
    // las uniones coinciden aunque cada foto se haya sacado con el ojo en otro sitio)
    static float bilinear(const uint8_t *q,int stride,int step,float fu,float fv){
        return (q[0]*(1-fu)+q[step]*fu)*(1-fv)+(q[stride]*(1-fu)+q[stride+step]*fu)*fv;
    }
    bool look(int photo,const float *o,const float *d,float w,float *out,float &edge) const {
        const auto &p=photos[photo]; float u,v; edge=project(p,o,d,w,u,v);
        if(edge<.012f)return false;
        const float a=u*S-.5f,b=v*S-.5f; const int i=int(a),j=int(b);
        const float g=gain[photo],y=bilinear(p.y+size_t(j)*S+i,S,1,a-i,b-j);
        const float ca=std::clamp(u*(S/2)-.5f,0.f,S/2-1.01f),cb=std::clamp(v*(S/2)-.5f,0.f,S/2-1.01f); const int ci=int(ca),cj=int(cb);
        const uint8_t *c=p.uv+(size_t(cj)*(S/2)+ci)*2;
        const float cu=bilinear(c,S,2,ca-ci,cb-cj)-128,cv=bilinear(c+1,S,2,ca-ci,cb-cj)-128;
        out[0]=(y+1.402f*cv)*g;out[1]=(y-.344f*cu-.714f*cv)*g;out[2]=(y+1.772f*cu)*g;
        return true;
    }
    // Un juego que ajusta la exposición al mirar para otro lado da fotos más claras y más oscuras: se emparejan
    void balance(const std::vector<float> &dist){
        const int n=int(photos.size()); std::vector<std::vector<std::pair<int,float>>> seen;
        for(int y=24;y<DH;y+=32)for(int x=16;x<DW;x+=32){
            float d[3];ray(x+.5f,y+.5f,DW,DH,d); std::vector<std::pair<int,float>> v;
            for(int i=0;i<n;i++){float c[3],e;if(look(i,home[0],d,dist[size_t(y)*DW+x],c,e)){const float l=.3f*c[0]+.59f*c[1]+.11f*c[2];if(l>12 && l<240)v.push_back({i,logf(l)});}}
            if(v.size()>2)seen.push_back(std::move(v));
        }
        std::vector<float> g(n,0);
        for(int round=0;round<30;round++){
            std::vector<float> sum(n,0),k(n,0);
            for(auto &v:seen){
                std::vector<float> all; for(auto &q:v)all.push_back(q.second+g[q.first]);
                std::nth_element(all.begin(),all.begin()+all.size()/2,all.end()); const float m=all[all.size()/2];
                for(auto &q:v){const float r=m-q.second-g[q.first];if(fabsf(r)<.35f){sum[q.first]+=r;k[q.first]++;}}
            }
            float mean=0; for(int i=0;i<n;i++){if(k[i]>0)g[i]+=sum[i]/k[i];mean+=g[i]/n;}
            for(auto &v:g)v=std::clamp(v-mean,-.5f,.5f);
        }
        for(int i=0;i<n;i++)gain[i]=expf(g[i]);
    }
    // ¿Se ve desde eye el punto que está en la dirección d, a 1/w de o? near: las distancias vistas desde o
    static bool clear(const float *eye,const float *o,const float *d,float w,const std::vector<float> &near){
        const float reach=1/std::max(w,1/300.f);
        for(int k=1;k<=10;k++){
            const float back=(1/.45f)*k/11+w*(11-k)/11; if(back<=w*1.15f+.01f)continue;   // (de a pasos parejos en 1/distancia)
            const float t=1/back; float p[3],l=0; for(int c=0;c<3;c++){const float x=o[c]+d[c]*reach-eye[c];l+=x*x;} l=sqrtf(l);
            for(int c=0;c<3;c++)p[c]=eye[c]+(o[c]+d[c]*reach-eye[c])*(t/l)-o[c];
            float x,y,q; spot(p,x,y,q); const float seen=near[size_t(std::clamp(int(y*2),0,H-1))*W+(int(x*2)&(W-1))];
            if(seen>q*.85f && seen<q*1.35f && apart(seen,w))return false;
        }
        return true;
    }
    // w: la distancia ya a tamaño completo. A queda en 0 donde nadie vio nada
    std::vector<uint32_t> paint(int place,const std::vector<float> &w){
        std::vector<uint32_t> out(size_t(W)*H,0);
        constexpr int B=64;
        parallel((W/B)*(H/B),[&](int t,int){
            const int bx=t%(W/B)*B,by=t/(W/B)*B;
            float mid[3];ray(bx+B/2,by+B/2,W,H,mid);
            const auto list=best(place,home[place],mid,10,-.35f);
            for(int y=by;y<by+B;y++)for(int x=bx;x<bx+B;x++){
                float d[3];ray(x+.5f,y+.5f,W,H,d);
                const float q=w[size_t(y)*W+x];
                float c[10][3],e[10]; int n=0,top=0,from[10];
                for(int i:list)if(look(i,home[place],d,q,c[n],e[n])){from[n]=i;if(e[n]>e[top])top=n;n++;}
                if(!n)continue;
                bool same=true;
                for(int i=0;i<n;i++)same&=fabsf(c[i][0]-c[top][0])+fabsf(c[i][1]-c[top][1])+fabsf(c[i][2]-c[top][2])<45;
                if(!same){   // (alguna muestra otra cosa: se dejan de lado las fotos a las que algo les tapaba este punto)
                    int m=0,first=-1;
                    for(int i=0;i<n;i++)if(clear(photos[from[i]].pos,home[place],d,q,w)){
                        std::copy_n(c[i],3,c[m]);e[m]=e[i]; if(first<0 || e[m]>e[first])first=m; m++;
                    }
                    if(m){n=m;top=first;}
                }
                float sum[3]{},k=0;
                for(int i=0;i<n;i++){
                    const float differ=fabsf(c[i][0]-c[top][0])+fabsf(c[i][1]-c[top][1])+fabsf(c[i][2]-c[top][2]);
                    float m=powf(e[i]/e[top],6.f); if(i!=top)m*=std::max(0.f,1-differ/60);   // (la que no coincide —algo se movió, o lo tapaba otra cosa— no se mezcla)
                    for(int s=0;s<3;s++)sum[s]+=c[i][s]*m; k+=m;
                }
                uint32_t p=0xff000000; for(int s=0;s<3;s++)p|=uint32_t(std::clamp(sum[s]/k,0.f,255.f)+.5f)<<(s*8);
                out[size_t(y)*W+x]=p;
            }
        });
        return out;
    }
    static std::vector<float> grow(const std::vector<float> &d){
        std::vector<float> w(size_t(W)*H);
        for(int y=0;y<H;y++)for(int x=0;x<W;x++)w[size_t(y)*W+x]=d[size_t(y/2)*DW+x/2];
        return w;
    }
    static bool apart(float a,float b){return a-b>.012f+.10f*b;}   // (a: el de adelante) un salto, no una superficie inclinada
    // Los bordes de los objetos, al punto: cada punto cerca de un salto se queda con la distancia de los vecinos de su color
    std::vector<float> sharpen(const std::vector<float> &d,const std::vector<uint32_t> &color){
        std::vector<float> med(d.size()),w(size_t(W)*H);
        parallel(DH,[&](int y,int){
            for(int x=0;x<DW;x++){
                float v[9]; int n=0;
                for(int j=-1;j<=1;j++)for(int i=-1;i<=1;i++)v[n++]=d[size_t(std::clamp(y+j,0,DH-1))*DW+((x+i)&(DW-1))];
                std::nth_element(v,v+4,v+9); med[size_t(y)*DW+x]=v[4];
            }
        });
        parallel(H,[&](int y,int){
            for(int x=0;x<W;x++){
                const int cx=x/2,cy=y/2; float lo=1e9f,hi=0;
                for(int j=-3;j<=3;j++)for(int i=-3;i<=3;i++){const float v=med[size_t(std::clamp(cy+j,0,DH-1))*DW+((cx+i)&(DW-1))];lo=std::min(lo,v);hi=std::max(hi,v);}
                float &o=w[size_t(y)*W+x];
                if(!apart(hi,lo)){   // (superficie: se interpola)
                    const float fx=(x+.5f)*.5f-.5f+DW,fy=std::clamp((y+.5f)*.5f-.5f,0.f,DH-1.f); const int x0=int(fx),y0=int(fy),y1=std::min(y0+1,DH-1); const float a=fx-x0,b=fy-y0;
                    auto at=[&](int X,int Y){return med[size_t(Y)*DW+(X&(DW-1))];};
                    o=(at(x0,y0)*(1-a)+at(x0+1,y0)*a)*(1-b)+(at(x0,y1)*(1-a)+at(x0+1,y1)*a)*b; continue;
                }
                const float cut=(lo+hi)/2; const uint32_t c=color[size_t(y)*W+x];
                float f=0,b=0,fs=0,bs=0;
                for(int j=-3;j<=3;j++)for(int i=-3;i<=3;i++){
                    const int X=(cx+i)&(DW-1),Y=std::clamp(cy+j,0,DH-1); const float v=med[size_t(Y)*DW+X];
                    const uint32_t q=color[size_t(Y)*2*W+X*2]; int e=0; for(int s=0;s<24;s+=8){const int t=int(c>>s&255)-int(q>>s&255);e+=t*t;}
                    const float k=(1/(1+e*.004f)+.02f)/(1+.12f*(i*i+j*j));
                    if(v>cut){f+=k;fs+=k*v;}else{b+=k;bs+=k*v;}
                }
                o=f>=b?fs/f:bs/b;
            }
        });
        return w;
    }

    // ---- La malla. Un cuadrito que cruza un borde se dibuja dos veces, lo de adelante y lo de atrás, y cada una se
    // recorta punto por punto con la cercanía guardada en A.
    struct Cell { bool cut=false; float mid=0; };
    void mesh(Scene &s,int place,const std::vector<float> &w,const std::vector<char> *only,const std::function<bool(int,int,float&,float&)> &where){
        std::vector<Cell> cell(size_t(GW)*GH);
        std::vector<float> corner(size_t(GW+1)*(GH+1));
        auto at=[&](int x,int y){return w[size_t(std::clamp(y,0,H-1))*W+(x&(W-1))];};
        parallel(GH+1,[&](int j,int){for(int i=0;i<=GW;i++){
            float v=0; for(int b=-2;b<2;b++)for(int a=-2;a<2;a++)v+=at(i*CELL+a,j*CELL+b);
            corner[size_t(j)*(GW+1)+i]=v/16;
            if(i<GW && j<GH){
                float lo=1e9f,hi=0; for(int b=-2;b<CELL+2;b++)for(int a=-2;a<CELL+2;a++){const float t=at(i*CELL+a,j*CELL+b);lo=std::min(lo,t);hi=std::max(hi,t);}
                auto &c=cell[size_t(j)*GW+i]; c.cut=apart(hi,lo); c.mid=(code(lo)+code(hi))/2;
            }
        }});
        const float *o=home[place];
        auto vert=[&](float x,float y,float q,float u,float v,float mid,int side){
            float d[3];ray(x,y,W,H,d); q=std::max(q,1/300.f);
            Vert t{{o[0]+d[0]/q,o[1]+d[1]/q,o[2]+d[2]/q},uint16_t(std::clamp(u/Scene::TEX*65535,0.f,65535.f)),uint16_t(std::clamp(v/Scene::TEX*65535,0.f,65535.f)),uint8_t(std::clamp(mid,1.f,254.f)),uint8_t(side),{}};
            s.verts.push_back(t); return uint32_t(s.verts.size()-1);
        };
        // (las esquinas de lo entero se comparten entre cuadritos vecinos)
        std::vector<uint32_t> shared(place?0:corner.size(),0);
        auto joint=[&](int x,int y,float q,float u,float v){
            if(place)return vert(x*CELL,y*CELL,q,u,v,0,0);
            uint32_t &id=shared[size_t(y)*(GW+1)+x]; if(!id)id=vert(x*CELL,y*CELL,q,u,v,0,0)+1; return id-1;
        };
        auto quad=[&](std::vector<uint32_t> &ix,uint32_t a,uint32_t b,uint32_t c,uint32_t d){for(uint32_t k:{a,b,c,c,b,d})ix.push_back(k);};
        std::vector<uint32_t> ix[3];
        constexpr int REG=32;
        for(int ry=0;ry<GH;ry+=REG)for(int rx=0;rx<GW;rx+=REG){
            for(auto &v:ix)v.clear();
            std::function<void(int,int,int)> solid=[&](int x,int y,int n){
                bool flat=true; const float a=corner[size_t(y)*(GW+1)+x],b=corner[size_t(y)*(GW+1)+x+n],c=corner[size_t(y+n)*(GW+1)+x],d=corner[size_t(y+n)*(GW+1)+x+n];
                float U,V; const bool ok=where(x,y,U,V);
                if(n>1){
                    for(int j=0;j<n && flat;j++)for(int i=0;i<n && flat;i++)flat=!cell[size_t(y+j)*GW+x+i].cut && (!only || (*only)[size_t(y+j)*GW+x+i]);
                    for(int j=0;j<=n && flat;j++)for(int i=0;i<=n && flat;i++){
                        const float p=float(i)/n,q=float(j)/n,e=(a*(1-p)+b*p)*(1-q)+(c*(1-p)+d*p)*q;
                        flat=fabsf(e-corner[size_t(y+j)*(GW+1)+x+i])<.0015f+.01f*e;
                    }
                    if(!flat){const int h=n/2;for(int k=0;k<4;k++)solid(x+(k&1)*h,y+(k>>1)*h,h);return;}
                }
                if(!ok || (only && !(*only)[size_t(y)*GW+x]))return;
                const auto &t=cell[size_t(y)*GW+x]; const float X=x*CELL,Y=y*CELL,N=n*CELL;
                if(!t.cut){quad(ix[0],joint(x,y,a,U,V),joint(x+n,y,b,U+N,V),joint(x,y+n,c,U,V+N),joint(x+n,y+n,d,U+N,V+N));return;}
                // Cada esquina toma la distancia de los puntos de su lado; si no tiene cerca, la del cuadrito
                float near[2][4],sum[2]{},k[2]{}; float bu=0,bv=0;
                auto side=[&](float q){return code(q)>t.mid?0:1;};
                for(int j=-2;j<CELL+2;j++)for(int i=-2;i<CELL+2;i++){const float q=at(int(X)+i,int(Y)+j);const int g=side(q);sum[g]+=q;k[g]++;if(g && i>=0 && j>=0 && i<CELL && j<CELL){bu=i+.5f;bv=j+.5f;}}
                for(int e=0;e<4;e++){
                    float z[2]{},m[2]{}; const int cx=int(X)+(e&1)*CELL,cy=int(Y)+(e>>1)*CELL;
                    for(int j=-3;j<3;j++)for(int i=-3;i<3;i++){const float q=at(cx+i,cy+j);const int g=side(q);z[g]+=q;m[g]++;}
                    for(int g=0;g<2;g++)near[g][e]=m[g]>0?z[g]/m[g]:k[g]>0?sum[g]/k[g]:corner[0];
                }
                for(int g=0;g<2;g++){
                    if(!k[g])continue;
                    uint32_t v[4]; for(int e=0;e<4;e++)v[e]=vert(X+(e&1)*N,Y+(e>>1)*N,near[g][e],U+(e&1)*N,V+(e>>1)*N,t.mid,1+g);
                    quad(ix[1],v[0],v[1],v[2],v[3]);
                }
                if(place==0 && bu>0){   // (el puente: si queda un hueco que nadie vio, se llena con el color de atrás)
                    uint32_t v[4]; for(int e=0;e<4;e++){const float q=at(int(X)+(e&1)*(CELL-1),int(Y)+(e>>1)*(CELL-1));v[e]=vert(X+(e&1)*N,Y+(e>>1)*N,q,U+bu,V+bv,t.mid,3);}
                    quad(ix[2],v[0],v[1],v[2],v[3]);
                }
            };
            for(int y=ry;y<ry+REG;y+=16)for(int x=rx;x<rx+REG;x+=16)solid(x,y,16);
            for(int g=0;g<3;g++)if(!ix[g].empty()){
                Range r{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},uint32_t(pieces[g].size()),uint32_t(ix[g].size())};
                for(uint32_t i:ix[g])for(int k=0;k<3;k++){r.lo[k]=std::min(r.lo[k],s.verts[i].p[k]);r.hi[k]=std::max(r.hi[k],s.verts[i].p[k]);}
                pieces[g].insert(pieces[g].end(),ix[g].begin(),ix[g].end()); s.parts[g].push_back(r);
            }
        }
    }
    std::vector<uint32_t> pieces[3];

    Scene build(){
        prepare();
        Scene s; s.tex.assign(size_t(Scene::TEX)*Scene::TEX,0);
        std::vector<float> full,all[PLACES];
        int slot=0;
        for(int i=0;i<PLACES;i++)if(has[i])all[i]=distances(i);
        clean(all);
        balance(all[0]);
        for(int place=0;place<PLACES;place++){
            if(!has[place])continue;
            auto d=std::move(all[place]);
            auto color=paint(place,grow(d));
            auto w=sharpen(d,color);
            std::vector<float>().swap(d);
            color=paint(place,w);
            auto texel=[&](int x,int y){const size_t i=size_t(y)*W+x;return (color[i]&0xffffff)|uint32_t(code(w[i])+.5f)<<24;};
            if(progress)*progress+=8;
            if(!place){
                for(int y=0;y<H;y++)for(int x=0;x<W;x++)s.tex[size_t(y)*W+x]=texel(x,y);
                holes(s.tex);
                mesh(s,0,w,nullptr,[](int x,int y,float &u,float &v){u=x*CELL;v=y*CELL;return true;});
                full=std::move(w); continue;
            }
            // De los costados solo queda lo que desde el centro estaba tapado
            std::vector<char> keep(size_t(GW)*GH,0),wide(size_t(GW)*GH,0);
            parallel(GH,[&](int j,int){for(int i=0;i<GW;i++){
                int hidden=0;
                for(int b=0;b<CELL;b++)for(int a=0;a<CELL;a++){
                    const int x=i*CELL+a,y=j*CELL+b; const size_t t=size_t(y)*W+x;
                    if(!color[t])continue;
                    float r[3];ray(x+.5f,y+.5f,W,H,r); const float q=std::max(w[t],1/300.f);
                    float p[3]; for(int k=0;k<3;k++)p[k]=home[place][k]+r[k]/q;
                    const float l=sqrtf(dot(p,p)); const int u=int((atan2f(p[0],p[2])/(2*pi)+.5f)*W)&(W-1),v=std::clamp(int((asinf(std::clamp(p[1]/l,-1.f,1.f))/pi+.5f)*H),0,H-1);
                    float seen=1e9f; for(int n=-2;n<=2;n++)for(int m=-2;m<=2;m++)seen=std::min(seen,full[size_t(std::clamp(v+n,0,H-1))*W+((u+m)&(W-1))]);
                    if(apart(seen,1/l))hidden++;
                }
                keep[size_t(j)*GW+i]=hidden>=3;
            }});
            // (dos cuadritos más alrededor, para que no quede una costura)
            for(int j=0;j<GH;j++)for(int i=0;i<GW;i++){
                bool any=false; for(int b=-2;b<=2 && !any;b++)for(int a=-2;a<=2 && !any;a++)any=keep[size_t(std::clamp(j+b,0,GH-1))*GW+((i+a)&(GW-1))];
                wide[size_t(j)*GW+i]=any;
            }
            // Los pedazos se guardan de a cuadros de 64 puntos, con un borde de 2
            constexpr int B=64,PAD=2,Q=B+2*PAD,PER=Scene::TEX/Q,MAX=PER*((Scene::TEX-H)/Q),C=B/CELL;
            struct Chunk { int n,x,y; }; std::vector<Chunk> chunks;
            for(int y=0;y<H/B;y++)for(int x=0;x<W/B;x++){
                int n=0; for(int j=0;j<C;j++)for(int i=0;i<C;i++)n+=keep[size_t(y*C+j)*GW+x*C+i]*8+wide[size_t(y*C+j)*GW+x*C+i];
                if(n)chunks.push_back({n,x,y});
            }
            std::sort(chunks.begin(),chunks.end(),[](const Chunk &a,const Chunk &b){return a.n>b.n;});
            int left=0; for(int i=place+1;i<PLACES;i++)left+=has[i];
            const int room=(MAX-slot)/(left+1);
            if(int(chunks.size())>room)chunks.resize(room);
            std::vector<int> spot(size_t(W/B)*(H/B),-1);
            for(auto &c:chunks){
                spot[size_t(c.y)*(W/B)+c.x]=slot;
                const int ox=slot%PER*Q,oy=H+slot/PER*Q; slot++;
                for(int j=0;j<Q;j++)for(int i=0;i<Q;i++)s.tex[size_t(oy+j)*Scene::TEX+ox+i]=texel((c.x*B+i-PAD)&(W-1),std::clamp(c.y*B+j-PAD,0,H-1));
            }
            mesh(s,place,w,&wide,[&](int x,int y,float &u,float &v){
                const int k=spot[size_t(y/C)*(W/B)+x/C]; if(k<0)return false;
                u=k%PER*Q+PAD+(x%C)*CELL; v=H+k/PER*Q+PAD+(y%C)*CELL; return true;
            });
        }
        s.index.clear();
        for(int g=0;g<3;g++){
            for(auto &r:s.parts[g])r.at+=uint32_t(s.index.size());
            s.index.insert(s.index.end(),pieces[g].begin(),pieces[g].end());
        }
        return s;
    }
    // Lo que nadie vio toma los colores de alrededor
    static void holes(std::vector<uint32_t> &t){
        constexpr int w=Scan::DW,h=Scan::DH; std::vector<float> k(w*h),c[3]; for(auto &v:c)v.assign(w*h,0);
        bool any=false;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int n=0; for(int j=0;j<4;j++)for(int i=0;i<4;i++){const uint32_t p=t[size_t(y*4+j)*W+x*4+i];if(p&0xffffff){n++;for(int s=0;s<3;s++)c[s][y*w+x]+=p>>(s*8)&255;}else any=true;}
            if(n){k[y*w+x]=1;for(auto &v:c)v[y*w+x]/=n;}
        }
        if(!any)return;
        for(auto &v:c)v=Scan::fill(v,k,w,h);
        for(int y=0;y<H;y++)for(int x=0;x<W;x++){uint32_t &p=t[size_t(y)*W+x];if(!(p&0xffffff))for(int s=0;s<3;s++)p|=uint32_t(std::clamp(c[s][(y/4)*w+x/4],0.f,255.f)+.5f)<<(s*8);}
    }
};
}
