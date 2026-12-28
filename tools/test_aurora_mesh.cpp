#include "../quest-app/app/src/main/cpp/aurora_mesh.h"
#include <fstream>
#include <cassert>
#include <cstdio>
#include <cmath>
int main() {
    std::ifstream f("quest-app/app/src/main/assets/panos/aurora_boat.mesh",std::ios::binary);
    uint32_t count[2]={};
    f.read(reinterpret_cast<char*>(count),8);
    assert(f && count[1]>0 && count[0]<=count[1]);
    std::vector<unsigned char> bytes(count[1]*16);
    f.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
    assert(f);
    AuroraMesh mesh;
    assert(mesh.build(bytes.data(),count[1]));
    for(uint32_t i=0;i<count[1];i++)
        assert(!memcmp(&mesh.vertices[mesh.indices[i]],bytes.data()+16*i,16));
    printf("Aurora: %u vertices -> %zu unique, %zu -> %zu bytes, lossless\n",
        count[1],mesh.vertices.size(),bytes.size(),mesh.vertices.size()*16+mesh.indices.size()*2);
    // Lo que queda fuera de la vista no se dibuja, pero nunca falta un triángulo que se vea
    const auto parts=AuroraMesh::split(bytes.data(),count[1]);
    double drawn=0; int views=0; size_t calls=0;
    for(int yaw=0;yaw<360;yaw+=15) for(int pitch=-75;pitch<=60;pitch+=15) for(uint32_t limit:{count[0],count[1]}) {
        const float a=yaw*M_PI/180,b=pitch*M_PI/180,eye[3]={.1f,1.1f,-.2f};
        const float r[3]={cosf(a),0,-sinf(a)},back[3]={sinf(a)*cosf(b),-sinf(b),cosf(a)*cosf(b)};
        const float u[3]={back[1]*r[2]-back[2]*r[1],back[2]*r[0]-back[0]*r[2],back[0]*r[1]-back[1]*r[0]};
        const float l=tanf(-.94f),q=tanf(.70f),d=tanf(-.94f),t=tanf(.77f);
        float m[16];
        for(int c=0;c<4;c++) {
            auto col=[&](const float *x){ return c<3?x[c]:-(x[0]*eye[0]+x[1]*eye[1]+x[2]*eye[2]); };
            const float X=col(r),Y=col(u),Z=col(back);
            m[c*4]=2/(q-l)*X+(q+l)/(q-l)*Z; m[c*4+1]=2/(t-d)*Y+(t+d)/(t-d)*Z; m[c*4+2]=-Z; m[c*4+3]=-Z;
        }
        std::vector<char> on(count[1],0);
        uint32_t last=0;
        AuroraMesh::visible(parts,m,limit,[&](uint32_t at,uint32_t n) {
            assert(at>=last && at%3==0 && n%3==0 && at+n<=limit); last=at+n;
            memset(on.data()+at,1,n); drawn+=n/double(limit); calls++;
        });
        for(uint32_t i=0;i<limit;i++) {
            float v[3]; memcpy(v,bytes.data()+i*16,12);
            float c[4]; for(int k=0;k<4;k++) c[k]=m[k]*v[0]+m[4+k]*v[1]+m[8+k]*v[2]+m[12+k];
            if(c[3]>0 && fabsf(c[0])<=c[3] && fabsf(c[1])<=c[3]) assert(on[i]);
        }
        views++;
    }
    printf("Aurora: se dibuja en promedio el %.0f %% de los triangulos, en %.1f tramos\n",100*drawn/views,double(calls)/views);
    // De cerca a lejos: son los mismos triángulos, y adentro de cada gajo la distancia no baja
    std::vector<uint32_t> ix(count[1]/6*6); for(uint32_t i=0;i<ix.size();i++) ix[i]=i;
    const auto place=[&](uint32_t i,float *p) { memcpy(p,bytes.data()+i*16,12); };
    AuroraMesh::nearFirst(ix.data(),ix.size(),place);
    std::vector<char> seen(ix.size(),0); double before=0; int slice=-1;
    for(size_t i=0;i<ix.size();i+=6) {
        float c[3]={}; double away=0;
        for(int k=0;k<6;k++) { assert(ix[i+k]==ix[i]+k && !seen[ix[i+k]]); seen[ix[i+k]]=1; float p[3]; place(ix[i+k],p); p[1]-=1.6f; for(int a=0;a<3;a++) c[a]+=p[a]; away+=sqrtf(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]); }
        const int now=(int(floorf(atan2f(c[0],c[2])*(3/float(M_PI))+.5f))+6)%6;
        if(now!=slice) { assert(now>slice); slice=now; } else assert(away>=before-1e-3);
        before=away;
    }
}
