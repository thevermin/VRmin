#include "vrtice_calle.h"
#include <cassert>
#include <cstdio>
#include <memory>
using namespace vrtice;
// Una sala de mentira: paredes con dibujo a 6 m y una columna a 1 m adelante. Cada ojo, desde su lugar.
static uint32_t scene(const float *o,const float *d){
    // columna: cilindro vertical de 25 cm en (0,-1)
    float best=1e9f; uint32_t c=0;
    float ox=o[0],oz=o[2]+1,a=d[0]*d[0]+d[2]*d[2],b=ox*d[0]+oz*d[2],q=ox*ox+oz*oz-.0625f,k=b*b-a*q;
    auto paint=[&](float t,int s,float u,float v){
        best=t; unsigned h=unsigned(int(floorf(u))*73856093)^unsigned(int(floorf(v))*19349663)^unsigned(s*83492791);
        h=(h^(h>>13))*1274126177u; c=(h>>8)&0xffffff;
    };
    if(k>0){float t=(-b-sqrtf(k))/a;if(t>0)paint(t,1,atan2f(ox+t*d[0],oz+t*d[2])*8,(o[1]+t*d[1])*14);}
    q=o[0]*o[0]+o[2]*o[2]-36; b=o[0]*d[0]+o[2]*d[2]; k=b*b-a*q;
    float t=(-b+sqrtf(k))/std::max(a,1e-6f);
    if(t>0 && t<best)paint(t,2,atan2f(o[0]+t*d[0],o[2]+t*d[2])*22,(o[1]+t*d[1])*3.4f);
    return c;
}
int main(){
    auto scan=std::make_unique<Scan>(); auto pair=std::make_unique<Pair>();
    auto &a=*scan; auto &p=*pair;
    auto look=[&](float yaw,float pitch){
        float x=sinf(yaw),z=cosf(yaw),s=sinf(pitch),c=cosf(pitch);
        for(int e=0;e<2;e++){
            auto &v=p.eye[e]; v={{z,0,x},{-x*s,c,z*s},{x*c,s,-z*c},-1,1,-1,1};
            const float side=(e-.5f)*.063f,o[]={side*v.right[0],0,side*v.right[2]};
            for(int j=0;j<S;j++)for(int i=0;i<S;i++){
                float u=(i+.5f)/S*2-1,w=(j+.5f)/S*2-1,d[3];
                for(int k=0;k<3;k++)d[k]=v.forward[k]+u*v.right[k]+w*v.up[k];
                p.pixels[e][j*S+i]=scene(o,d);
            }
        }
        a.add(p);
    };
    look(0,0);
    assert(a.coverage>8 && a.coverage<22);
    const View good=p.eye[1];
    p.eye[1].l=1; a.add(p); assert(a.pairs==1); p.eye[1]=good;
    // Con todos los puntos de la guía no queda nada sin ver.
    a=Scan{};
    for(auto &t:targets())look(t.yaw,t.pitch);
    printf("cobertura %d con %d puntos\n",a.coverage,a.pairs);
    assert(a.coverage>=99);
    // El lugar en 3D: con fotos desde tres lugares, la distancia sale bien en la calle de mentira (vrtice_calle.h)
    std::vector<uint32_t> px(S*S); std::vector<std::vector<uint8_t>> kept; Builder b; b.threads=2;
    auto shoot=[&](float x,float yaw,float pitch,int place,float street=0){
        for(int e=0;e<2;e++){
            const float neck[3]={x+street,0,-.09f}; Photo f; f.place=place; f.v=calle::eye(yaw,pitch,e,neck,f.pos);
            calle::shoot(f.v,f.pos,S,S,px.data(),1+.1f*sinf(yaw*3)); f.pos[0]-=street;
            // (de los ejes de la escena a los del visor, que mira hacia -z)
            f.pos[2]*=-1; f.v.right[2]*=-1; f.v.up[2]*=-1; f.v.forward[2]*=-1;
            kept.emplace_back(Photo::BYTES); pack(px.data(),kept.back().data()); f.y=kept.back().data(); f.uv=f.y+size_t(S)*S; b.photos.push_back(f);
        }
    };
    for(float yaw:{-.5f,0.f,.5f})for(float pitch:{0.f,.65f,-.65f})shoot(0,yaw,pitch,0);
    for(float yaw:{-.4f,.4f})for(float pitch:{0.f,-.75f}){shoot(.28f,yaw,pitch,1);shoot(-.28f,yaw,pitch,2);}
    // Al continuar: el mismo frente con la cabeza un poco corrida encaja; con el personaje 4 m más allá, no
    shoot(.04f,.05f,.03f,0); shoot(0,0,0,0,4);
    const size_t n=b.photos.size();
    const float same=alike(b.photos[6],b.photos[n-4]),moved=alike(b.photos[6],b.photos[n-2]);
    printf("continuar: mismo lugar %.2f, se movió %.2f\n",same,moved);
    assert(same>.6f && moved<.4f);
    b.photos.resize(n-4);
    b.prepare();
    std::vector<float> d(size_t(Builder::DW)*Builder::DH); Builder::Work work;
    b.tile(0,3,1,d,work); b.tile(0,4,1,d,work);
    int bad=0,all=0;
    for(int y=260;y<508;y+=3)for(int x=780;x<1270;x+=3){
        float r[3],c[3],q; Builder::ray(x+.5f,y+.5f,Builder::DW,Builder::DH,r); const float o[3]={0,.07f,0};
        calle::shade(o,r,c,&q); const float w=1/q,m=d[size_t(y)*Builder::DW+x]; all++; bad+=fabsf(m-w)>.015f+.1f*w;
    }
    printf("distancias mal medidas: %.1f %%\n",100.*bad/all);
    assert(bad<all*.08);
}
