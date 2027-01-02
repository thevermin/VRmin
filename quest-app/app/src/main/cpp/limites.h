#pragma once
// Hasta dónde puede llegar tu cabeza en cada lugar: no se atraviesa una pared, un vidrio ni una baranda. Si la pasás de verdad, el lugar
// se corre con vos lo que te hayas pasado; al volver, vuelve. Y los asientos del Tren. Metros del lugar: x a la derecha, z al frente
#include <algorithm>
#include <cmath>
constexpr float HEAD_ROOM=.09f;   // (de los ojos a la pared: ahí ya la tocarías con la nariz, y te quedás pegado)
// Deja p en el punto permitido más cercano. false: ahí no hay paredes
static bool keepInside(int env,float height,float &x,float &z) {
    auto box=[&](float x0,float x1,float z0,float z1) { x=std::clamp(x,x0+HEAD_ROOM,x1-HEAD_ROOM); z=std::clamp(z,z0+HEAD_ROOM,z1-HEAD_ROOM); return true; };
    auto disc=[&](float cz,float r) { const float d=hypotf(x,z-cz),m=r-HEAD_ROOM; if(d>m) { x*=m/d; z=cz+(z-cz)*m/d; } return true; };
    switch(env) {
    case 30: {   // el Tren: arriba del ventanal el techo se inclina (TILT, en tren_glsl.h)
        const float half=std::min(1.65f,(2.6831f-height*.8214964f)/.5702136f);
        return box(-4.95f,4.95f,.10f-half,.10f+half); }
    case 29: return box(-2.60f,2.60f,-3.20f,2.40f);   // el Estudio
    case 28: return box(-4.70f,5.30f,-3.45f,5.05f);   // la Ciudad: la terraza, entre los equipos de aire, la baranda y el salón
    case 23: return disc(0,3.5f);                     // la Cueva: la roca más cercana a la altura de la cabeza
    case 24: return disc(0,6.6f);                     // Siroco: lo mismo
    case 19: return disc(-.65f,2.98f);                // Órbita: el pasamanos de la cúpula
    }
    return false;
}
// Los asientos del Tren: dónde quedás, hacia dónde mirás (grados desde el ventanal, hacia la derecha) y a qué altura va su círculo
struct TrainSeat { float x,z,yaw,y; };
static constexpr TrainSeat TRAIN_SEATS[]={{0,0,0,.02f},{-4.615f,1.36f,90,.47f},{-3.305f,1.36f,-90,.47f},{-2.635f,1.36f,90,.47f},{-1.325f,1.36f,-90,.47f},{1.325f,1.36f,90,.47f},{2.635f,1.36f,-90,.47f},{3.305f,1.36f,90,.47f},{4.615f,1.36f,-90,.47f},{-2.45f,-1.08f,0,.47f},{-1.75f,-1.08f,0,.47f},{-1.05f,-1.08f,0,.47f},{-0.35f,-1.08f,0,.47f},{0.35f,-1.08f,0,.47f},{1.05f,-1.08f,0,.47f},{1.75f,-1.08f,0,.47f},{2.45f,-1.08f,0,.47f}};   // (tu mesa, los ocho sillones y el sofá)
constexpr int TRAIN_SEAT_COUNT=sizeof TRAIN_SEATS/sizeof *TRAIN_SEATS;
// Dónde queda el lugar en tu cuarto (origen y frente) para que ese asiento quede donde estás. x, z y fx, fz: tu lugar y tu frente
static void seatPlace(const TrainSeat &s,float &x,float &z,float &fx,float &fz) {
    const float a=s.yaw*float(M_PI/180),c=cosf(a),n=sinf(a),rx=-fz,rz=fx,gx=c*fx-n*rx,gz=c*fz-n*rz;
    x-=-gz*s.x+gx*s.z; z-=gx*s.x+gz*s.z; fx=gx; fz=gz;
}
