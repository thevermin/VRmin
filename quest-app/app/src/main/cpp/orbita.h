#pragma once
#include "orbita_glsl.h"
// Órbita: la cúpula de una estación frente a un planeta con anillos. tools/orbita/ la arma y le hornea dos luces: la de afuera
// (el sol y lo que devuelve el planeta) y la de la cabina. El planeta, las lunas y las estrellas se calculan al dibujar, así
// que se ven nítidos a cualquier distancia.
static const Lugar ORBITA{ORBIT_ENV,"Órbita","orbita",ORBITA_COMMON,ORBITA_SKY_VS,ORBITA_SKY_FS,ORBITA_VS,ORBITA_FS,true,
    {"sunMap","cabinMap","planetMap","skyMap","moonMap","ringMap","envMap","materiaMap"},{0,1.4f,.2f}};
static void orbitaTextures(SalaFiles &f) {
    f.image(0,"orbita_sol",2048,2048,1); f.image(1,"orbita_cabina",2048,2048,1);
    f.image(2,"orbita_planeta",4096,2048,10); f.image(3,"orbita_cielo",2048,1024,9); f.image(4,"orbita_luna",2048,1024,9);
    f.file("orbita_anillos",4096*4,[&](const uint8_t *d,size_t) {
        glBindTexture(GL_TEXTURE_2D,f.s.tex[5]); glTexStorage2D(GL_TEXTURE_2D,13,GL_RGBA8,4096,1);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,4096,1,GL_RGBA,GL_UNSIGNED_BYTE,d); glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        for(GLenum wrap:{GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D,wrap,GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D,0);
    });
    f.materials("orbita_materia",6);
}
