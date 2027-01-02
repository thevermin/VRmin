#include "../quest-app/app/src/main/cpp/aurora_budget.h"
#include <cassert>
int main(){
    AuroraBudget b;
    assert(b.scale(.9f)==.9f && b.desktopScale()==1.f);
    b.sample(180,50);
    assert(b.steps==0);
    b.sample(210,50);
    assert(b.steps==1);
    b.sample(0,0);
    assert(b.steps==1);
    for(int i=0;i<50;i++) b.sample(200,120);
    assert(b.steps==5 && b.scale(.43f)==.40f && b.scale(.9f)>.64f);
    assert(b.desktopScale()>.849f && b.desktopScale()<.851f);
    b.sample(160,35);
    assert(b.steps==5);
    for(int i=0;i<50;i++) b.sample(112,20);
    assert(b.steps==0);
    for(int i=0;i<50;i++) b.sample(520,10);
    assert(b.steps==7 && b.desktopScale()>.789f);
    { AuroraBudget cave; cave.most=9; cave.steps=9; cave.sample(520,10); assert(cave.steps==9 && cave.desktopScale()>.729f); cave.sample(300,10); assert(cave.steps==8); }
    for(int i=0;i<9;i++) b.sample(300,10);
    assert(b.steps==5);
    { AuroraBudget t; t.most=9; t.steps=7; t.sample(320,10,true); assert(t.steps==8 && t.hold==6); for(int i=0;i<5;i++) { t.sample(320,10); assert(t.steps==8); } t.sample(320,10); assert(t.steps==7); }   // faltan cuadros: baja, y espera un minuto
}
