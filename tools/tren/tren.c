// El Tren: un coche salón con ventanales y techo panorámico, que va cruzando un valle. Hornea dos luces (la de afuera y la de las
// lámparas) y de dónde viene la mayor parte en cada punto. Metros; el tren va hacia +x, vos mirás hacia +z (el ventanal), el piso en 0.
// Uso: tren CARPETA [borrador]
#include "../muebles.h"
// La forma del coche (la usa también tren_glsl.h para saber por qué vidrio sale cada mirada)
#define XE 4.95f    // medio largo: cinco módulos
#define BW 1.98f    // lo que mide cada módulo
#define ZC .10f     // el medio, a lo ancho
#define HW 1.65f    // medio ancho
#define EAVE 2.12f  // donde se inclina el techo
#define TOP 2.62f   // donde vuelve a ser plano
#define IN_ .72f    // cuánto entra la parte inclinada
#include "vagon.h"
static void build(void){fluff=11;shell();ceiling_();salon();lounge();ends();}
static V heaven(V d){   // un día parejo: el cielo arriba, y abajo el campo, que devuelve un poco
    F k=cl((d.y+.04f)/.5f,0,1);k=k*k*(3-2*k);return mul(mixv(v(.13f,.14f,.075f),v(.62f,.66f,.72f),k),1.5f);}
#include "../horno.h"
int main(int c,char**a){draft=c>2;return bake(a[1],"tren");}
