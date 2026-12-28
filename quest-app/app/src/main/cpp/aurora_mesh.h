#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <cmath>

// Se comparan los 16 bytes completos, incluida la pintura. No se unen costuras
// ni se reordenan triángulos. El prefijo de ahorro conserva el mismo límite.
struct AuroraMesh {
    struct Vertex { uint32_t w[4]; };
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    /// De a 128 triángulos seguidos, con la caja que los contiene: lo que queda fuera de la vista no se manda a dibujar
    struct Part { float lo[3],hi[3]; uint32_t at,n; };
    static std::vector<Part> split(const unsigned char *bytes,uint32_t count) {
        std::vector<Part> out;
        for(uint32_t at=0;at<count;at+=384) {
            Part p{{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f},at,std::min(384u,count-at)};
            for(uint32_t i=0;i<p.n;i++) {
                float v[3]; memcpy(v,bytes+(at+i)*16,12);
                for(int k=0;k<3;k++) { p.lo[k]=std::min(p.lo[k],v[k]-.08f); p.hi[k]=std::max(p.hi[k],v[k]+.08f); }   // (8 cm: lo que ondula el reflejo)
            }
            out.push_back(p);
        }
        return out;
    }
    /// Ordena los triángulos de lo más cercano a lo más lejano, vistos desde donde estás: la placa descarta sin pintar lo que queda
    /// tapado. Sin esto la Ciudad pintaba 1,7 veces cada punto (lo de atrás de la terraza, y las torres de atrás de otras), y el
    /// Estudio 1,4; así, 1,1. Por gajos de 60°, para que los tramos (Part) sigan sirviendo. get(i,p): el lugar del punto i
    template<class G> static void nearFirst(uint32_t *ix,size_t count,G get) {
        struct Pair { double key; uint32_t v[6]; };   // (de a dos: casi siempre son una cara, y comparten puntos)
        std::vector<Pair> all(count/6);
        for(size_t i=0;i<all.size();i++) {
            float c[3]{},away=0; memcpy(all[i].v,ix+i*6,24);
            for(uint32_t k:all[i].v) { float p[3]; get(k,p); p[1]-=1.6f; for(int a=0;a<3;a++) c[a]+=p[a]; away+=sqrtf(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]); }
            const int slice=int(floorf(atan2f(c[0],c[2])*(3/float(M_PI))+.5f)+6)%6;
            all[i].key=slice*1e6+away;
        }
        std::stable_sort(all.begin(),all.end(),[](const Pair &a,const Pair &b) { return a.key<b.key; });
        for(size_t i=0;i<all.size();i++) memcpy(ix+i*6,all[i].v,24);
    }
    /// Llama a draw(desde, cuántos) por cada tramo de los primeros «limit» que toca la vista (m: de la malla al recorte)
    template<class F> static void visible(const std::vector<Part> &parts,const float *m,uint32_t limit,F draw) {
        uint32_t from=0,n=0;
        for(const auto &p:parts) {
            if(p.at>=limit) break;
            bool in=true;
            for(int side=0;in && side<4;side++) {   // (izquierda, derecha, abajo, arriba)
                const int row=side/2; const float s=side%2?-1.f:1.f;
                float d=m[15]+s*m[12+row];
                for(int k=0;k<3;k++) { const float c=m[k*4+3]+s*m[k*4+row]; d+=c*(c>0?p.hi[k]:p.lo[k]); }
                in=d>=0;
            }
            if(!in) continue;
            const uint32_t len=std::min(p.n,limit-p.at);
            if(n && from+n==p.at) n+=len;
            else { if(n) draw(from,n); from=p.at; n=len; }
        }
        if(n) draw(from,n);
    }
    bool build(const unsigned char *bytes,uint32_t count) {
        if(!count || count>100000) return false;
        std::vector<uint32_t> slots(1u<<17,0);
        vertices.reserve(count);indices.reserve(count);
        for(uint32_t i=0;i<count;i++) {
            Vertex v;
            memcpy(&v,bytes+i*16,16);
            uint32_t h=2166136261u;
            for(auto word:v.w) h=(h^word)*16777619u;
            h^=h>>16;
            auto slot=h&(slots.size()-1);
            while(slots[slot] && memcmp(&v,&vertices[slots[slot]-1],16))
                slot=(slot+1)&(slots.size()-1);
            if(!slots[slot]) {
                if(vertices.size()>=65536) return false;
                vertices.push_back(v);
                slots[slot]=uint32_t(vertices.size());
            }
            indices.push_back(uint16_t(slots[slot]-1));
        }
        return vertices.size()*16+indices.size()*2<count*16;
    }
};
