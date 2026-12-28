#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

// Panorámica equirectangular de abajo hacia arriba, ojo izquierdo y después el derecho; A es la confianza. Sirve para saber
// cuánto falta mirar y para la miniatura. El lugar en 3D lo arma vrtice_scene.h con las fotos originales.
namespace vrtice {
constexpr int W=4096,H=2048,S=1280,N=W*H;
constexpr float pi=3.14159265358979323846f;
struct View {
    float right[3],up[3],forward[3],l,r,b,t;
    bool valid() const {
        return l<0 && r>0 && b<0 && t>0 && r-l<12 && t-b<12 &&
            std::isfinite(forward[0]+forward[1]+forward[2]+right[0]+right[1]+right[2]+up[0]+up[1]+up[2]);
    }
};
struct Pair {
    View eye[2];
    std::array<std::vector<uint32_t>,2> pixels;
    Pair(){ for(auto &p:pixels)p.resize(S*S); }
};
// Los puntos a mirar, desde donde empezaste: 12 al horizonte, 9 un poco arriba y 9 un poco abajo, 4 bien arriba y 4 bien abajo
struct Target { float yaw,pitch; };
inline const std::vector<Target> &targets(){
    static const std::vector<Target> all=[]{
        std::vector<Target> v;
        const struct { float pitch; int n; } rows[]={{0,12},{38,9},{-38,9},{72,4},{-72,4}};
        for(auto &r:rows)for(int i=0;i<r.n;i++)v.push_back({(i*360.f/r.n)*pi/180,r.pitch*pi/180});
        return v;
    }();
    return all;
}
inline std::array<float,3> direction(const Target &t,float heading){
    const float a=t.yaw+heading,c=cosf(t.pitch);
    return {sinf(a)*c,sinf(t.pitch),-cosf(a)*c};
}
struct Scan {
    std::vector<uint32_t> map;
    std::array<float,W> xs,zs;
    int pairs=0,coverage=0;
    std::array<int,3> gaps{};
    float heading=0;
    Scan():map(size_t(N)*2,0) {}
    static uint32_t mix(uint32_t a,uint32_t b,float k){
        uint32_t out=0;
        for(int s=0;s<24;s+=8)out|=uint32_t(((a>>s)&255)*(1-k)+((b>>s)&255)*k+.5f)<<s;
        return out;
    }
    void addEye(const Pair &frame,int e){
        const auto &v=frame.eye[e];
        const float flat=hypotf(v.forward[0],v.forward[2]);
        for(int y=0;y<H;y++){
            float lat=((y+.5f)/H-.5f)*pi,cy=cosf(lat),sy=sinf(lat);
            if(flat*cy+v.forward[1]*sy<.49f)continue;   // (ninguna de la fila entra)
            for(int x=0;x<W;x++){
                auto dot=[&](const float *p){return (p[0]*xs[x]+p[2]*zs[x])*cy+p[1]*sy;};
                float depth=dot(v.forward);
                if(depth<.49f)continue;
                float u=(dot(v.right)/depth-v.l)/(v.r-v.l);
                float w=(dot(v.up)/depth-v.b)/(v.t-v.b);
                float edge=std::min({u,w,1-u,1-w});
                if(!(edge>.054f))continue;
                uint32_t &dst=map[size_t(e)*N+y*W+x];
                const int score=int(edge*480)+1,had=int(dst>>24);
                // (las uniones se funden: donde dos fotos valen parecido, se mezclan)
                const float keep=had?std::clamp(.5f+(score-had)/24.f,0.f,1.f):1.f;
                if(keep<=0)continue;
                float a=u*S-.5f,b=w*S-.5f;
                int i=int(a),j=int(b);
                auto src=&frame.pixels[e][j*S+i];
                a-=i; b-=j;
                const uint32_t px=mix(mix(src[0],src[1],a),mix(src[S],src[S+1],a),b);
                dst=(keep<1?mix(dst,px,keep):px)|uint32_t(std::max(score,had))<<24;
            }
        }
    }
    void add(const Pair &frame){
        if(!frame.eye[0].valid() || !frame.eye[1].valid())return;
        if(!pairs){
            const auto &v=frame.eye[0];
            heading=atan2f(v.forward[0],-v.forward[2]);
            for(int i=0;i<W;i++){
                float a=((i+.5f)/W-.5f)*2*pi+heading;
                xs[i]=sinf(a); zs[i]=-cosf(a);
            }
        }
        std::thread other([&]{addEye(frame,1);});
        addEye(frame,0);
        other.join();
        pairs++;
        // Only count binocular coverage. Weight by solid angle, not pixel count.
        float total=0,seen=0;
        gaps.fill(0);
        for(int y=4;y<H;y+=8){
            float weight=sinf(pi*(y+.5f)/H);
            for(int x=4;x<W;x+=8){
                int i=y*W+x;
                total+=weight;
                if(map[i] && map[N+i])seen+=weight;
                else gaps[y*3/H]++;
            }
        }
        coverage=std::min(100,int(100*seen/total+.5f));
    }

    static constexpr int DW=W/4,DH=H/4;
    // Promedio pesado que se va ensanchando hasta encontrar algo (pirámide): completa lo que falta sin inventar bordes
    static std::vector<float> fill(std::vector<float> v,std::vector<float> k,int w,int h){
        if(w>4 && h>2){
            const int w2=w/2,h2=h/2;
            std::vector<float> v2(w2*h2),k2(w2*h2);
            for(int y=0;y<h2;y++)for(int x=0;x<w2;x++){
                float a=0,b=0;
                for(int j=0;j<2;j++)for(int i=0;i<2;i++){a+=v[(y*2+j)*w+x*2+i];b+=k[(y*2+j)*w+x*2+i];}
                v2[y*w2+x]=a; k2[y*w2+x]=b;
            }
            // (sin pasar de 1: así un nivel grueso no pesa más que el detalle de este)
            for(size_t i=0;i<k2.size();i++)if(k2[i]>1){v2[i]/=k2[i];k2[i]=1;}
            const auto wide=fill(std::move(v2),std::move(k2),w2,h2);
            for(int y=0;y<h;y++)for(int x=0;x<w;x++){
                const float fy=std::clamp((y+.5f)*.5f-.5f,0.f,h2-1.f),fx=(x+.5f)*.5f-.5f+w2;
                const int y0=int(fy),y1=std::min(y0+1,h2-1),x0=int(fx)%w2,x1=(x0+1)%w2;
                const float a=fx-int(fx),b=fy-y0;
                const float up=(wide[y0*w2+x0]*(1-a)+wide[y0*w2+x1]*a)*(1-b)+(wide[y1*w2+x0]*(1-a)+wide[y1*w2+x1]*a)*b;
                float &o=v[y*w+x]; const float s=std::min(1.f,k[y*w+x]);
                o=(k[y*w+x]>1?o/k[y*w+x]:o)+up*(1-s);
            }
            return v;
        }
        float a=0,b=0;
        for(size_t i=0;i<v.size();i++){a+=v[i];b+=k[i];}
        const float m=b>0?a/b:0;
        for(auto &x:v)x=m;
        return v;
    }
};
}
