#pragma once
// La imagen suave de todos los espacios: siempre prendida, al 20 %.
// Lo que tienen en común los espacios nuevos de Meta, medido en capturas (docs/imagen-suave.md): el aire se come lo lejano, las
// texturas casi no tienen detalle chico, y de día la sombra es clara y la luz no llega al blanco. El color no: cada uno tiene el suyo.
// Acá va lo último, igual para todos; el aire y las texturas los usa cada espacio con «suave».
static const char *SOFT_LOOK = R"(
const float suave=.2;   // (fija: el compilador la resuelve, no cuesta una variable)
vec3 soften(vec3 c) {   // (c como se ve en la pantalla) Lo negro sigue negro: de noche no aclara
    float y=dot(c,vec3(.2126,.7152,.0722));
    vec3 k=c+c*(1.-c)*.42*(1.-smoothstep(.08,.62,y));
    return mix(c,k*(1.-.09*smoothstep(.55,.85,y)*(1.-smoothstep(.93,1.,y))),suave);   // (el sol y las lámparas sí llegan)
}
)";
// (para los programas que se escriben enteros: antes de su primera línea «mark»)
static std::string withSoft(const char *source,const char *mark) { std::string s=source; return s.insert(s.find(mark),SOFT_LOOK+1); }
