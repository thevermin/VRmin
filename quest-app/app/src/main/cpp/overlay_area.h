#pragma once
#include <algorithm>
#include <cmath>

// La capa de encima (barritas y punteros) cubría toda la vista de los dos ojos, a más resolución que el lugar, para mostrar
// unas líneas. El visor la mezclaba entera en cada cuadro aunque estuviera vacía. Acá se calcula el rectángulo que de
// verdad tiene algo, y solo ese se dibuja y se manda.
struct OverlayArea {
    float x0=1,y0=1,x1=-1,y1=-1;   // (de −1 a 1)
    bool full=false;
    // vp: matriz de vista y proyección (por columnas) · p: el punto · r: su radio, en metros
    void add(const float *vp,const float *p,float r) {
        const float w=vp[3]*p[0]+vp[7]*p[1]+vp[11]*p[2]+vp[15];
        if(w<r+.03f) { if(w>-r-.03f) full=true; return; }   // (pegado al ojo: entera; atrás: no se ve)
        const float x=(vp[0]*p[0]+vp[4]*p[1]+vp[8]*p[2]+vp[12])/w, y=(vp[1]*p[0]+vp[5]*p[1]+vp[9]*p[2]+vp[13])/w;
        const float k=3.2f*r/(w-r);   // (3,2: más que lo que agranda el campo de visión más angosto y los bordes de la vista)
        x0=std::min(x0,x-k); x1=std::max(x1,x+k); y0=std::min(y0,y-k); y1=std::max(y1,y+k);
    }
    // En píxeles, de a 32 y con un margen (x, y, ancho, alto). Sin nada a la vista: un rincón de 32
    void pixels(int w,int h,int *out) const {
        if(full) { out[0]=out[1]=0; out[2]=w; out[3]=h; return; }
        auto side=[](float a,float b,int n,int &at,int &size) {
            const int lo=std::clamp(int(floorf((a*.5f+.5f)*n))-8,0,n), hi=std::clamp(int(ceilf((b*.5f+.5f)*n))+8,0,n);
            at=lo/32*32; size=std::min(n,(hi+31)/32*32)-at;
            if(a>b || size<=0) { at=0; size=std::min(32,n); }
        };
        side(x0,x1,w,out[0],out[2]); side(y0,y1,h,out[1],out[3]);
        if(x0>=1 || x1<=-1 || y0>=1 || y1<=-1) { out[0]=out[1]=0; out[2]=std::min(32,w); out[3]=std::min(32,h); }
    }
};
