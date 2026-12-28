// VRtice de punta a punta sin el visor: saca las fotos de una calle de mentira (con ruido, como el video de un juego), arma el
// lugar en 3D y lo guarda para vrtice_vista.py. Tarda unos 3 minutos.
//   g++ -O3 -march=native -std=c++17 -pthread tools/vrtice_prueba.cpp -o /tmp/vrtice && /tmp/vrtice /tmp/escena [lugares]
//   /tmp/vrtice verdad SALIDA giro inclinación campo x y z     (lo que de verdad se vería, 960×720)
#include "vrtice_calle.h"
#include <cstdio>
#include <chrono>
using namespace vrtice;
int main(int argc,char **a){
    if(argc==9){
        const float yaw=atof(a[3])*pi/180,pitch=atof(a[4])*pi/180,t=tanf(atof(a[5])*pi/360);
        float o[3],skip[3]; const float none[3]{}; View v=calle::eye(yaw,pitch,0,none,skip); v.l=-t;v.r=t;v.b=-t*.75f;v.t=t*.75f;
        for(int k=0;k<3;k++)o[k]=atof(a[6+k]);
        std::vector<uint32_t> px(960*720); calle::shoot(v,o,960,720,px.data(),1,2);
        FILE *f=fopen(a[2],"wb"); fwrite(px.data(),4,px.size(),f); return fclose(f);
    }
    if(argc<2)return 1;
    const int places=argc>2?atoi(a[2]):PLACES;
    unsigned seed=1; auto rnd=[&]{seed=seed*1103515245+12345;return ((seed>>16)&1023)/1023.f-.5f;};
    std::vector<std::vector<uint8_t>> kept; std::vector<uint32_t> px(S*S);
    Builder b; b.threads=2; float home[3]{}; int n=0;
    for(int p=0;p<places;p++)for(auto &t:aims(p)){
        const float neck[3]={STATIONS[p].x+rnd()*.06f,rnd()*.04f,STATIONS[p].z-.09f+rnd()*.06f},yaw=t.yaw+rnd()*.1f,pitch=t.pitch+rnd()*.1f;
        for(int e=0;e<2;e++){
            Photo f; f.place=p; f.v=calle::eye(yaw,pitch,e,neck,f.pos);
            calle::shoot(f.v,f.pos,S,S,px.data(),1+.12f*sinf(yaw*1.3f+pitch));
            for(auto &q:px)for(int s=0;s<24;s+=8){const int v=std::clamp(int(q>>s&255)+int(rnd()*8),0,255);q=(q&~(255u<<s))|unsigned(v)<<s;}
            if(!p){for(int k=0;k<3;k++)home[k]+=f.pos[k];n++;}
            for(auto &k:f.pos)k+=rnd()*.003f;
            f.pos[2]*=-1; f.v.right[2]*=-1; f.v.up[2]*=-1; f.v.forward[2]*=-1;   // (a los ejes del visor: el frente es -z)
            kept.emplace_back(Photo::BYTES); pack(px.data(),kept.back().data()); f.y=kept.back().data(); f.uv=f.y+size_t(S)*S; b.photos.push_back(f);
        }
    }
    const auto t0=std::chrono::steady_clock::now();
    const Scene s=b.build();
    printf("%zu fotos, %.0f s, %zu puntos, %zu triángulos\n",b.photos.size(),std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count(),s.verts.size(),s.index.size()/3);
    FILE *f=fopen(a[1],"wb");
    uint32_t c[4]={uint32_t(s.verts.size())}; for(int g=0;g<3;g++)for(auto &p:s.parts[g])c[1+g]+=p.n;
    for(auto &h:home)h/=n;
    fwrite(c,4,4,f); fwrite(home,4,3,f); fwrite(s.verts.data(),sizeof(Vert),s.verts.size(),f); fwrite(s.index.data(),4,s.index.size(),f); fwrite(s.tex.data(),4,s.tex.size(),f);
    return fclose(f);
}
