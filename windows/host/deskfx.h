#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

struct ScreenFX {
    std::array<float,8> v{1,1,1,0,0,0,0,0};
    bool active=false;
    int dw=0,dh=0;
    uint64_t depthAt=0;
    std::vector<uint8_t> depth;

    uint64_t interval() const { return v[6]>=2?62000000:v[6]>0?200000000:850000000; }
    bool needsPreview() const { return active && (v[6]>0 || v[7]>=2); }
    static std::vector<uint8_t> preview(const uint8_t *src,int w,int h) {
        std::vector<uint8_t> p(1+96*64*4);
        p[0]=75;
        for(int y=0;y<64;y++) for(int x=0;x<96;x++) {
            int i=1+(y*96+x)*4;
            int j=((h-1-(2*y+1)*h/128)*w+(2*x+1)*w/192)*4;
            p[i]=src[j+2]; p[i+1]=src[j+1]; p[i+2]=src[j]; p[i+3]=255;
        }
        return p;
    }
    bool apply(const uint8_t *&src,int w,int h,uint64_t now,std::vector<uint8_t> &dst) const {
        if (!active) return false;
        bool stereo=v[7]==1 && v[5]>0 && depthAt && now-depthAt<2000000000ull &&
            dw>0 && dh>0 && depth.size()==size_t(dw)*dh;
        bool filter=v[0]!=1 || v[1]!=1 || v[2]!=1 || v[3]!=0 || v[4]!=0;
        if (!stereo && !filter) return false;
        dst.resize(size_t(w)*h*4);
        float gain[3]={(1-v[4]*.10f)*v[0],(1+v[4]*.01f)*v[0],(1+v[4]*.08f)*v[0]};
        for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
            int sx=x;
            if (stereo) {
                float u=(x%(w/2)+.5f)/(w/2);
                float edge=std::min(1.f,std::min(u,1-u)/std::max(.001f,v[5]*1.6f));
                float shift=(x<w/2?v[5]:-v[5])*edge*edge*(3-2*edge);
                float q=u;
                for(int k=0;k<3;k++) q=u-shift*(depth[(y*dh/h)*dw+std::clamp(int(q*dw),0,dw-1)]/255.f-.3f);
                sx=std::clamp(int(q*w),0,w-1);
            }
            auto in=src+4*(y*w+sx);
            auto out=dst.data()+4*(y*w+x);
            if (!filter) { std::copy_n(in,4,out); continue; }
            float lum=.0722f*in[0]+.7152f*in[1]+.2126f*in[2];
            for(int c=0;c<3;c++) {
                float value=in[c];
                if (v[3]>0 && sx && y && sx<w-1 && y<h-1)
                    value+=(value-.25f*(in[c-4]+in[c+4]+in[c-4*w]+in[c+4*w]))*v[3];
                value=((value-lum)*v[2]+lum-127.5f)*v[1]+127.5f;
                out[c]=(uint8_t)std::clamp(value*gain[c],0.f,255.f);
            }
            out[3]=255;
        }
        src=dst.data();
        return stereo;
    }
};
