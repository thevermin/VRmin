// La cabeza no sale de ningún lugar, y los asientos del Tren (limites.h)
#undef NDEBUG
#include "../quest-app/app/src/main/cpp/limites.h"
#include <cassert>
#include <cstdio>
int main() {
    for(int env:{19,23,24,28,29,30}) for(float a=0;a<6.3f;a+=.05f) {
        float x=20*sinf(a),z=20*cosf(a); assert(keepInside(env,1.2f,x,z)); assert(hypotf(x,z)<7.3f);
        const float u=x,v=z; keepInside(env,1.2f,x,z); assert(fabsf(x-u)+fabsf(z-v)<1e-4f);   // (ya adentro, no se mueve)
        x=z=0; keepInside(env,1.7f,x,z); assert(x==0 && z==0);                                // (y en tu lugar, nunca)
    }
    { float x=0,z=3; keepInside(30,1.2f,x,z); assert(z<1.75f-.08f); x=0; z=3; keepInside(30,2.2f,x,z); assert(z<1.55f); }   // parado contra el techo inclinado, más adentro
    { float x=50,z=50; assert(!keepInside(18,1.2f,x,z) && x==50); }
    for(const TrainSeat &s:TRAIN_SEATS) {
        float x=s.x,z=s.z; keepInside(30,1.2f,x,z); assert(fabsf(x-s.x)+fabsf(z-s.z)<1e-4f);   // cada asiento, adentro y sin corrimiento
        for(float t=0;t<6;t+=.7f) {   // con el lugar puesto así, quien está en (2, -1) mirando a t queda en el asiento, mirando adonde el asiento mira
            float ax=2,az=-1,fx=sinf(t),fz=-cosf(t); const float ux=fx,uz=fz; seatPlace(s,ax,az,fx,fz);
            const float dx=2-ax,dz=-1-az; assert(fabsf(-fz*dx+fx*dz-s.x)<1e-4f && fabsf(fx*dx+fz*dz-s.z)<1e-4f);
            const float a=s.yaw*float(M_PI/180); assert(fabsf(-fz*ux+fx*uz-sinf(a))<1e-4f && fabsf(fx*ux+fz*uz-cosf(a))<1e-4f);
        }
    }
    puts("Límites y asientos OK");
}
