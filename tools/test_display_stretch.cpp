#include "../quest-app/app/src/main/cpp/display_stretch.h"
#include <cassert>
int main() {
    DisplayStretch d;
    d.begin(0,1.55f,0,3.56f,1);
    float mid=d.aspect(400);
    assert(mid>1.55f && mid<3.56f);
    d.confirm(400,3.55f,.91f);
    assert(d.aspect(400)==mid);
    d.tick(820,3.55f,.91f,false);
    assert(!d.ms && d.aspect(820)==3.55f);
    // La imagen vieja se va antes de que el vidrio llegue; la nueva entra cuando ya está en su forma.
    assert(d.active() && d.picture(820)==0.f);
    d.tick(900,3.55f,.91f,false); assert(d.picture(900)==0.f);
    d.tick(1000,3.55f,.91f); assert(d.picture(1000)==0.f && d.picture(1140)>.4f);
    d.tick(1290,3.55f,.91f); assert(!d.active() && d.picture(1200)==1.f);
    d.begin(1300,3.55f,.91f,0,1);
    assert(d.to==1.55f && d.picture(1300)==1.f && d.picture(1500)==0.f);
    float during=d.aspect(1500);
    d.begin(1500,3.55f,.91f,2.33f,1);
    assert(d.aspect(1500)==during && d.picture(1500)==0.f);
    d.confirm(2600,2.32f,.8f);
    assert(d.ms==180);
    d.tick(2800,2.32f,.8f);
    assert(!d.ms);
    d.begin(3600,2.32f,.8f,0,1);
    // La Mac tarda más de 4 s y vuelve a avisar la forma vieja: el vidrio no vuelve atrás.
    d.confirm(5000,2.32f,.8f);
    d.tick(7700,2.32f,.8f);
    assert(d.pending && d.aspect(7700)==1.55f && d.picture(7700)==0.f);
    DisplayStretch e=d;
    e.confirm(8000,1.54f,0);
    e.tick(8200,1.54f,0); e.tick(8210,1.54f,0); e.tick(8500,1.54f,0);
    assert(!e.pending && !e.active() && e.to==1.54f);
    // Si nunca cambió, vuelve a la de antes.
    d.tick(13700,2.32f,.8f);
    d.tick(13900,2.32f,.8f);
    assert(!d.pending && !d.ms && d.to==2.32f);
}
