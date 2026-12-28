#include "../quest-app/app/src/main/cpp/overlay_area.h"
#include <cassert>
// Proyección simple (90°, ojo en el origen mirando a −Z), por columnas
static const float VP[16]={1,0,0,0, 0,1,0,0, 0,0,-1,-1, 0,0,-.1f,0};
int main() {
    int px[4];
    OverlayArea none; none.pixels(2000,2000,px); assert(px[2]==32 && px[3]==32);
    // Una barrita a 1,8 m, abajo al medio: entra entera y ocupa muy poco
    OverlayArea a; const float bar[]={0,-.6f,-1.8f}; a.add(VP,bar,.08f); a.pixels(2000,2000,px);
    const float x=1000, y=(1-.6f/1.8f)*1000, r=.08f/1.8f*1000;
    assert(px[0]<=x-r && px[0]+px[2]>=x+r && px[1]<=y-r && px[1]+px[3]>=y+r);
    assert(px[2]*px[3]<2000*2000*.04f && px[0]%32==0 && px[1]%32==0);
    // Dos cosas lejos una de otra: las dos adentro. Algo atrás no agranda.
    const float dot[]={1.2f,.9f,-1.5f}, back[]={0,0,2}; a.add(VP,dot,.01f); a.add(VP,back,.1f); a.pixels(2000,2000,px);
    assert(px[0]+px[2]>=1800 && px[1]+px[3]>=1600 && px[1]<=y-r && !a.full);
    // En el borde no se pasa de la imagen; pegado al ojo, entera
    const float edge[]={1.79f,0,-1.8f}; a.add(VP,edge,.05f); a.pixels(2000,2000,px); assert(px[0]+px[2]<=2000 && px[2]>0);
    const float near[]={0,0,-.02f}; a.add(VP,near,.01f); a.pixels(2000,2000,px); assert(px[2]==2000 && px[3]==2000);
    // Todo afuera de la vista
    OverlayArea o; const float out[]={9,0,-1}; o.add(VP,out,.05f); o.pixels(2000,2000,px); assert(px[2]==32);
}
