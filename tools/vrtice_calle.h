// Una calle de mentira para probar VRtice: edificios, un poste cerca, un árbol, un cartel y cielo con nubes.
#pragma once
#include "../quest-app/app/src/main/cpp/vrtice_scene.h"
namespace calle {
using namespace vrtice;
inline float hash(int a,int b,int c){unsigned h=unsigned(a)*73856093u^unsigned(b)*19349663u^unsigned(c)*83492791u;h=(h^h>>13)*1274126177u;return float((h^h>>16)&0xffff)/65535;}
inline float noise(float x,float y,int s){const int i=int(floorf(x)),j=int(floorf(y));float a=x-i,b=y-j;a=a*a*(3-2*a);b=b*b*(3-2*b);
    return (hash(i,j,s)*(1-a)+hash(i+1,j,s)*a)*(1-b)+(hash(i,j+1,s)*(1-a)+hash(i+1,j+1,s)*a)*b;}
struct Box { float lo[3],hi[3]; int kind; };
inline const std::vector<Box> &boxes(){
    static const std::vector<Box> all={
        {{-14,-1.6f,4},{-6,9,14},0},{{-13,-1.6f,17},{-5,6,30},1},{{5,-1.6f,3},{13,7,11},2},{{6,-1.6f,14},{15,12,26},0},
        {{-3,-1.6f,34},{6,14,40},1},{{-12,-1.6f,-20},{-4,8,-6},2},{{4,-1.6f,-18},{12,6,-5},1},{{-4,-1.6f,-40},{5,10,-32},0},
        {{.55f,-1.6f,1.5f},{.70f,2.2f,1.65f},3},                    // un poste a 1,6 m
        {{-1.7f,-1.6f,2.2f},{-.7f,-.7f,2.8f},4},                    // un cajón
        {{-2.6f,-.3f,-2.4f},{-1.4f,.9f,-2.3f},5},                   // un cartel detrás tuyo
        {{2.f,-1.6f,-.6f},{3.2f,-.5f,.8f},4}};
    return all;
}
inline void shade(const float *o,const float *d,float *rgb,float *dist=nullptr){
    float best=1e9f; int hit=-1,axis=0;
    if(d[1]<-1e-4f){best=(-1.6f-o[1])/d[1];hit=100;}
    const auto &bs=boxes();
    for(size_t b=0;b<bs.size();b++){
        float t0=0,t1=1e9f; int ax=0;
        for(int k=0;k<3;k++){const float inv=1/(fabsf(d[k])<1e-9f?1e-9f:d[k]);float a=(bs[b].lo[k]-o[k])*inv,c=(bs[b].hi[k]-o[k])*inv;if(a>c)std::swap(a,c);if(a>t0){t0=a;ax=k;}t1=std::min(t1,c);}
        if(t0<t1 && t0>.01f && t0<best){best=t0;hit=int(b);axis=ax;}
    }
    {   // la copa de un árbol: una esfera a 5 m
        const float c[3]={-2.4f,2.f,5.5f}; float oc[3],B=0,C=-1.3f*1.3f; for(int k=0;k<3;k++){oc[k]=o[k]-c[k];B+=oc[k]*d[k];C+=oc[k]*oc[k];}
        const float q=B*B-C; if(q>0){const float t=-B-sqrtf(q);if(t>.01f && t<best){best=t;hit=101;}}
    }
    if(dist)*dist=best;
    float p[3]; for(int k=0;k<3;k++)p[k]=o[k]+d[k]*best;
    if(hit<0){
        const float v=std::max(0.f,d[1]),n=noise(d[0]/(v+.15f)*2,d[2]/(v+.15f)*2,7)*.6f+noise(d[0]/(v+.15f)*5,d[2]/(v+.15f)*5,8)*.4f,c=std::clamp((n-.45f)*3,0.f,1.f);
        rgb[0]=110+90*(1-v)+60*c;rgb[1]=150+60*(1-v)+40*c;rgb[2]=205+35*(1-v)+10*c; return;
    }
    if(hit==100){
        const bool road=fabsf(p[0])<2.6f; const float g=noise(p[0]*3,p[2]*3,1)*.5f+noise(p[0]*14,p[2]*14,2)*.5f;
        const float b=road?70+40*g:120+50*g; rgb[0]=b;rgb[1]=b;rgb[2]=b+4;
        if(road && fabsf(p[0])<.08f && fmodf(fabsf(p[2]),3)<1.5f)rgb[0]=rgb[1]=rgb[2]=215;
        if(!road && (fmodf(fabsf(p[0]),1)<.03f || fmodf(fabsf(p[2]),1)<.03f))for(int k=0;k<3;k++)rgb[k]*=.7f;
        return;
    }
    if(hit==101){const float g=noise(p[0]*6+p[2]*3,p[1]*6,3)*.5f+noise(p[0]*18,p[1]*18+p[2]*9,4)*.5f;rgb[0]=30+70*g;rgb[1]=60+110*g;rgb[2]=25+40*g;return;}
    const auto &b=bs[hit]; const float u=axis==0?p[2]:p[0],v=axis==1?p[2]:p[1],lit=axis==0?.72f:axis==1?1.1f:1.f;
    float c[3]={150,140,130};
    if(b.kind<3){
        const float g=noise(u*2,v*2,10+hit)*.6f+noise(u*9,v*9,11)*.4f; const float base[3][3]={{165,95,75},{190,175,140},{120,130,145}};
        for(int k=0;k<3;k++)c[k]=base[b.kind][k]*(.75f+.4f*g);
        const float wu=fmodf(fabsf(u),1.6f),wv=fmodf(v+20,1.9f); if(wu>.4f && wu<1.2f && wv>.6f && wv<1.6f){const float r=hash(int(u/1.6f),int((v+20)/1.9f),hit);c[0]=40+60*r;c[1]=55+60*r;c[2]=75+60*r;}
    }else if(b.kind==3){const bool s=fmodf(v+10,.5f)<.25f;c[0]=s?200:60;c[1]=s?170:60;c[2]=s?40:60;}
    else if(b.kind==4){const float g=noise(u*20,v*3,12);c[0]=130+60*g;c[1]=85+45*g;c[2]=45+25*g;if(fmodf(v+10,.3f)<.02f)c[0]=c[1]=c[2]=40;}
    else {const float g=noise(u*7,v*7,13);c[0]=230*g;c[1]=60;c[2]=200*(1-g);}
    for(int k=0;k<3;k++)rgb[k]=std::min(255.f,c[k]*lit);
}
// El ojo e (0 izquierdo) con la cabeza girada, el cuello en n
inline View eye(float yaw,float pitch,int e,const float *neck,float *pos){
    const float x=sinf(yaw),z=cosf(yaw),s=sinf(pitch),c=cosf(pitch);
    View v={{z,0,-x},{-x*s,c,-z*s},{x*c,s,z*c},e?-.84f:-1.3f,e?1.3f:.84f,-1.15f,1.f};
    for(int k=0;k<3;k++)pos[k]=neck[k]+v.right[k]*(e-.5f)*.064f+v.up[k]*.07f+v.forward[k]*.09f;
    return v;
}
inline void shoot(const View &v,const float *pos,int w,int h,uint32_t *out,float gain=1,int aa=1){
    std::vector<std::thread> pool; std::atomic<int> next{0};
    auto run=[&]{for(int j;(j=next++)<h;)for(int i=0;i<w;i++){
        float sum[3]{};
        for(int q=0;q<aa*aa;q++){
            const float a=v.l+(i+(q%aa+.5f)/aa)/w*(v.r-v.l),b=v.b+(j+(q/aa+.5f)/aa)/h*(v.t-v.b); float d[3],n=0;
            for(int k=0;k<3;k++){d[k]=v.forward[k]+a*v.right[k]+b*v.up[k];n+=d[k]*d[k];} n=1/sqrtf(n); for(auto &k:d)k*=n;
            float c[3];shade(pos,d,c);for(int k=0;k<3;k++)sum[k]+=c[k];
        }
        uint32_t p=0xff000000; for(int k=0;k<3;k++)p|=uint32_t(std::clamp(sum[k]/(aa*aa)*gain,0.f,255.f))<<(k*8); out[j*w+i]=p;
    }};
    for(int i=1;i<2;i++)pool.emplace_back(run); run(); for(auto &t:pool)t.join();
}
}
