// El Estudio con lluvia: un altillo a dos aguas con el frente vidriado, sus muebles y sus libros. Hornea dos luces (la del cielo y
// la de las lámparas) y de dónde viene la mayor parte en cada punto. Metros; +z hacia el ventanal, el piso en 0, vos en el medio.
// Uso: estudio CARPETA [borrador]
#include "../muebles.h"
// La forma del cuarto (la usa también estudio_glsl.h para saber por qué vidrio sale cada mirada)
#define HW 2.60f    // medio ancho
#define FZ 2.40f    // el ventanal
#define BZ -3.20f   // la pared de atrás
#define EAVE 2.05f  // donde arranca el techo
#define TOP 4.10f   // la cumbrera
static F roof(F x){return EAVE+(HW-fabsf(x))*(TOP-EAVE)/HW;}
#include "cuarto.h"
static void build(void){shell();window_();library();reading();desk_();back();}
static V heaven(V d){   // un cielo cubierto al anochecer; abajo, el jardín
    F k=cl((d.y+.05f)/.6f,0,1);k=k*k*(3-2*k);V lo=v(.050f,.060f,.062f),hi=v(.50f,.62f,.80f);return mul(mixv(lo,hi,k),1.55f);}
#include "../horno.h"
int main(int c,char**a){draft=c>2;return bake(a[1],"estudio");}
