#pragma once
#include <cmath>
#include <algorithm>

// El agua del lago está 22 cm por debajo del piso del bote: la misma altura donde se apoyan la orilla, los árboles y las
// islas (aurora.h, aurora_mesh.h, tools/blender/aurora.py). El reflejo de una ventana es un espejo exacto en ese plano.
constexpr float LAKE_WATER=-.22f;

// ¿Asoma algo de ese reflejo por encima del borde del bote? (coordenadas del bote; la ventana, por su borde de abajo, que
// en el espejo es lo que queda más cerca del horizonte). Si el bote lo tapa entero no hace falta copiar la ventana.
inline bool lakeEchoSeen(float ex,float ey,float ez,const float *center,const float *right,const float *up,float w,float h) {
    for(int i=0;i<=8;i++) {
        const float s=(i/8.f-.5f)*w;
        float best=-1e9f, dx=0, dz=0;
        for(int j=-1;j<=1;j+=2) {   // (los dos bordes: una ventana muy inclinada puede tener más cerca del agua el otro)
            const float x=center[0]+right[0]*s+up[0]*h*.5f*j-ex, z=center[2]+right[2]*s+up[2]*h*.5f*j-ez;
            const float y=2*LAKE_WATER-(center[1]+right[1]*s+up[1]*h*.5f*j)-ey, d=std::max(.05f,hypotf(x,z));
            if(y/d>best) { best=y/d; dx=x/d; dz=z/d; }
        }
        // El borde del bote en esa dirección: una elipse, más alta en la punta
        const float ax=.92f,az=2.05f, vx=dx/ax,vz=dz/az, ox=ex/ax,oz=ez/az;
        const float a=vx*vx+vz*vz, b=ox*vx+oz*vz, c=ox*ox+oz*oz-1.f;
        if(c>=0 || a<1e-6f) return true;   // (parado afuera del bote)
        const float wall=(-b+sqrtf(b*b-a*c))/a, along=(ez+wall*dz)/az;
        const float rim=.44f+.28f*along*along*along*along;   // (un poco más bajo que el de verdad: ante la duda, se dibuja)
        if(best>(rim-ey)/wall) return true;
    }
    return false;
}
