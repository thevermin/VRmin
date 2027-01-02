#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
// Los sonidos de los espacios. Cada uno sale de su lugar (coordenadas del paisaje, en metros: x a la
// derecha, z al frente): al girar la cabeza se queda donde está, por el tiempo y el volumen con que llega a cada oído. Los
// archivos los hace tools/sonido/ambiente.py. Esta parte no usa nada de Android: tools/test_ambiente.cpp la prueba en la compu.
constexpr int AMB_RATE=48000,AMB_CARS=4,AMB_DROPS=3;
struct AmbienceScene {
    int place=-1; float volume=0,day=1,rain=1,go=1;   // (day: 1 con sol, 0 de noche; rain: cuánto llueve; go: la marcha del tren)
    float at[3]={0,1.6f,0},right[3]={1,0,0},ahead[3]={0,0,1};
    struct { int id=-1; float at[3]={}; } car[AMB_CARS];
    unsigned drop[AMB_DROPS]={};                 // (cuántas gotas cayeron en cada charco)
};
struct AmbienceSource { const char *file; float at[3],reach,gain,day,night,start; int wet=0; float every=0; };   // (reach: hasta qué distancia suena entero; wet: 1 solo con lluvia, -1 solo sin lluvia, 2 solo en marcha; every: si no es 0, suena una vez cada tantos segundos, y start es el primero)
struct AmbienceMix {
    using Sound=std::shared_ptr<const std::vector<int16_t>>;
    static const std::vector<AmbienceSource> &sources(int place) {
        static const std::vector<AmbienceSource> none,aurora={
            {"olas",{.6f,-.2f,3.2f},3,.42f,1,1,0},{"olas",{-2.4f,-.2f,-.5f},3,.34f,1,1,.37f},{"olas",{2.2f,-.2f,-2.f},3,.30f,1,1,.71f},
            {"calma",{-60,30,80},999,.30f,1,1,0},{"calma",{80,30,-20},999,.24f,1,1,.5f},{"viento",{0,30,80},999,.03f,1,1,0}},
        orbit={
            {"estacion",{0,3.4f,-2.5f},4,.40f,1,1,0},{"estacion",{-3,.3f,1},4,.26f,1,1,.37f},{"estacion",{3,.3f,1},4,.26f,1,1,.71f},{"consola",{-2.1f,1.1f,-2.4f},2.5f,.42f,1,1,0},{"calma",{0,20,80},999,.26f,1,1,.2f}},
        studio={
            {"lluvia",{-1.6f,1.6f,2.4f},2.2f,.46f,1,1,0,1},{"lluvia",{1.6f,1.6f,2.4f},2.2f,.46f,1,1,.43f,1},{"lluvia_techo",{-1.4f,3.1f,-.8f},2.2f,.40f,1,1,0,1},{"lluvia_techo",{1.4f,3.1f,-.8f},2.2f,.40f,1,1,.5f,1},
            {"aves",{-9,3,14},14,.20f,1,0,0,-1},{"grillos",{8,0,12},14,.10f,0,1,0,-1},
            {"fuego",{1.05f,.5f,-2.6f},1.6f,.42f,1,1,0},{"viento",{0,6,60},999,.03f,1,1,0}},
        train={
            {"tren",{0,-.6f,.1f},3,.62f,1,1,0,2},{"tren",{-3.8f,-.4f,-.6f},3,.40f,1,1,.41f,2},{"tren",{4.4f,-.6f,.1f},2.5f,.09f,1,1,.7f},{"bocina_tren",{70,4,14},999,.40f,1,1,75,2,290},{"vias",{3.4f,-.7f,.1f},3.2f,.62f,1,1,0,2},{"vias",{-3.4f,-.7f,.1f},3.2f,.52f,1,1,.035f,2},
            {"coche",{-3.9f,.95f,-1.2f},1.8f,.34f,1,1,0,2},{"coche",{2.0f,1.9f,-1.3f},1.8f,.22f,1,1,.52f,2},{"lluvia",{-1.3f,1.5f,1.75f},2.2f,.36f,1,1,0,1},{"lluvia",{1.3f,1.5f,1.75f},2.2f,.36f,1,1,.43f,1},{"lluvia_techo",{0,2.7f,-.3f},2.2f,.32f,1,1,0,1}},
        siroco={
            {"viento",{40,12,70},999,.46f,1,.8f,0},{"viento",{-75,12,15},999,.34f,1,.8f,.36f},{"viento",{20,12,-70},999,.27f,1,.8f,.70f},
            {"arena",{4,0,9},8,.15f,1,.7f,0},{"arena",{-8,0,2},8,.11f,1,.7f,.45f}},
        cave={
            {"cueva",{0,2,9},999,.50f,1,1,0},{"cueva",{-2,2,-9},999,.44f,1,1,.5f},{"gruta",{3,3,-8},999,.40f,1,1,0},{"gruta",{-6,2,3},999,.34f,1,1,.5f},{"arroyo",{2.75f,-.1f,2.55f},1.8f,.46f,1,1,0},
            {"gotas_cueva",{-4.5f,3,-4},6,.50f,1,1,0},{"gotas_cueva",{2.2f,.2f,3.2f},4,.50f,1,1,.55f},
            {"cascada",{22,3,45},999,.42f,1,1,0},{"viento",{-6,6,40},999,.10f,1,1,.2f},{"aves",{-28,14,48},999,.28f,1,0,0},{"grillos",{24,0,40},999,.14f,0,1,0}},
        city={
            {"ciudad",{0,-80,150},999,.50f,1,1,0},{"ciudad",{-140,-80,40},999,.36f,1,1,.27f},{"ciudad",{140,-80,40},999,.38f,1,1,.55f},{"ciudad",{0,40,-150},999,.18f,1,1,.80f},{"bocinas",{-70,-60,110},999,.30f,1,1,0},
            {"ventilador",{-5,1.3f,-.1f},1.5f,.30f,1,1,0},{"neon",{-4.96f,2.1f,2.2f},1.2f,.50f,1,1,0},{"bar",{0,1.6f,-3.5f},2,.55f,.5f,1,0}};
        return place==18?aurora:place==19?orbit:place==29?studio:place==30?train:place==24?siroco:place==23?cave:place==28?city:none;
    }
    bool silent() const { return master<1e-4f; }
    void clear() { voices.clear(); place=-1; master=0; }
    // Suma n cuadros estéreo. load trae un archivo ya en crudo (o nada, si falta).
    void render(float *out,int n,const AmbienceScene &s,const std::function<Sound(const char *)> &load) {
        std::fill_n(out,n*2,0.f);
        if(s.place!=place && silent()) build(s,load);
        const float to=s.place==place?s.volume:0.f,before=master,most=float(n)/AMB_RATE;   // (entra en un segundo y sale en un tercio)
        master+=std::clamp(to-master,-3*most,most);
        for(Voice &v:voices) voice(out,n,s,v);
        for(int i=0;i<n;i++) { const float g=before+(master-before)*float(i)/n; for(int e=0;e<2;e++) out[i*2+e]=tanhf(out[i*2+e]*g); }
    }
private:
    struct Ear { float gain=0,late=0,cut=1,low=0; };   // (cuánto, con cuánta demora en puntos, y el filtro de lo que tapa la cabeza)
    struct Voice { Sound sound; AmbienceSource from; int kind=0,k=0,id=-1; double at=0; unsigned seen=0; float dist=0; bool fresh=true; Ear ear[2]; };   // (kind: 0 fijo, 1 auto, 2 gota)
    std::vector<Voice> voices; int place=-1; float master=0;
    void build(const AmbienceScene &s,const std::function<Sound(const char *)> &load) {
        voices.clear(); place=s.place;
        std::vector<std::pair<std::string,Sound>> have;
        auto get=[&](const char *name) { for(auto &h:have) if(h.first==name) return h.second; have.push_back({name,load(name)}); return have.back().second; };
        auto add=[&](const AmbienceSource &a,int kind,int k) { Voice v; v.sound=get(a.file); if(!v.sound || v.sound->size()<AMB_RATE) return; v.from=a; v.kind=kind; v.k=k; v.at=a.every>0?(a.every-a.start)*AMB_RATE:a.start*v.sound->size(); if(kind==2) { v.at=1e12; v.seen=s.drop[k]; } voices.push_back(std::move(v)); };
        for(const auto &a:sources(place)) add(a,0,0);
        if(place==28) {
            for(int k=0;k<AMB_CARS;k++) add({"vuelo",{},9,.85f,1,1,k*.23f},1,k);
            static const float pond[AMB_DROPS][2]={{-1.7f,2.9f},{1.35f,4.2f},{-.6f,-1.f}};   // (los anillos de CIUDAD_FS)
            for(int k=0;k<AMB_DROPS;k++) add({"gota_charco",{pond[k][0],0,pond[k][1]},1.6f,.55f,1,1,0},2,k);
        }
    }
    void voice(float *out,int n,const AmbienceScene &s,Voice &v) {
        const auto &x=*v.sound; const int64_t len=int64_t(x.size()),turn=v.from.every>0?int64_t(v.from.every*AMB_RATE):len;   // (turn: cada cuánto vuelve a empezar)
        float gain=v.from.gain*(v.from.night+(v.from.day-v.from.night)*s.day)*(v.from.wet>1?s.go:v.from.wet>0?s.rain:v.from.wet<0?1-s.rain:1); const float *p=v.from.at;
        if(v.kind==1) { const auto &c=s.car[v.k]; if(c.id<0) gain=0; else { p=c.at; if(c.id!=v.id) { v.id=c.id; v.fresh=true; } } }
        if(v.kind==2 && v.seen!=s.drop[v.k]) { v.seen=s.drop[v.k]; v.at=0; }
        if(v.kind==2 && v.at>=len) return;
        float d[3]; for(int i=0;i<3;i++) d[i]=p[i]-s.at[i];
        const float dist=std::max(.2f,sqrtf(d[0]*d[0]+d[1]*d[1]+d[2]*d[2])),pan=(d[0]*s.right[0]+d[1]*s.right[1]+d[2]*s.right[2])/dist,front=(d[0]*s.ahead[0]+d[1]*s.ahead[1]+d[2]*s.ahead[2])/dist;
        gain*=std::min(1.f,v.from.reach/dist);
        if(v.kind==1) { const float edge=std::max(0.f,1-dist/110); gain*=edge; }
        const bool jump=v.fresh; v.fresh=false;
        v.dist=jump?dist:v.dist+(dist-v.dist)*.25f;   // (suave: la distancia llega a saltos, y con ella la demora: eso solo ya hace el efecto Doppler)
        const float travel=v.kind==1?v.dist*AMB_RATE/343.f:0.f;
        for(int e=0;e<2;e++) {
            Ear &ear=v.ear[e]; const float away=std::max(0.f,e?-pan:pan);   // (lo que queda del otro lado de la cabeza)
            const float g=gain*(1-.52f*away),late=travel+16*(1+(e?-pan:pan)),hz=15000*(1-.80f*away)*(1-.45f*std::max(0.f,-front)),cut=1-expf(-6.2831853f*hz/AMB_RATE);
            if(jump) { ear.late=late; ear.gain=0; ear.cut=cut; }
            const float g0=ear.gain,g1=g0+(g-g0)*.5f,l0=ear.late,l1=v.kind==1?late:l0+(late-l0)*.35f; ear.cut+=(cut-ear.cut)*.5f;
            double at=v.at-l0; const double step=1-double(l1-l0)/n; float low=ear.low;
            if(g0<1e-5f && g1<1e-5f) { ear.gain=g1; ear.late=l1; ear.low=0; continue; }
            for(int i=0;i<n;i++,at+=step) {
                const double f=floor(at); int64_t a=int64_t(f); float t=float(at-f),y=0;
                if(v.kind==2) { if(a>=0 && a+1<len) y=x[a]+(x[a+1]-x[a])*t; }
                else { a%=turn; if(a<0) a+=turn; const int64_t b=a+1<turn?a+1:0; const float p0=a<len?x[a]:0,p1=b<len?x[b]:0; y=p0+(p1-p0)*t; }
                low+=(y-low)*ear.cut;
                out[i*2+e]+=low*(g0+(g1-g0)*float(i)/n)*(1/32768.f);
            }
            ear.low=low; ear.gain=g1; ear.late=l1;
        }
        v.at+=n; if(v.kind!=2 && v.at>=turn) v.at-=turn;
    }
};
