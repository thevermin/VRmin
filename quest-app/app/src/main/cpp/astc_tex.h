#pragma once
// Texturas ASTC 4×4 de 1024 con sus copias chicas, como las escribe tools/astc.py: la placa lee la cuarta parte de datos.
constexpr size_t astcBytes(int layers) { size_t n=0; for(int s=1024;s>=4;s/=2) n+=size_t(s)*s; return n*layers; }
static void astcTexture(GLuint tex,int layers,const uint8_t *d) {
    constexpr GLenum FORMAT=0x93B0;   // COMPRESSED_RGBA_ASTC_4x4_KHR
    const GLenum kind=layers>1?GL_TEXTURE_2D_ARRAY:GL_TEXTURE_2D;
    glBindTexture(kind,tex);
    if(layers>1) glTexStorage3D(kind,9,FORMAT,1024,1024,layers); else glTexStorage2D(kind,9,FORMAT,1024,1024);
    for(int l=0,s=1024;l<9;l++,s/=2) {
        const GLsizei n=s*s*layers;
        if(layers>1) glCompressedTexSubImage3D(kind,l,0,0,0,s,s,layers,FORMAT,n,d); else glCompressedTexSubImage2D(kind,l,0,0,s,s,FORMAT,n,d);
        d+=n;
    }
    glTexParameteri(kind,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(kind,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glBindTexture(kind,0);
}
/// Una imagen sola de w×h, con «levels» copias (las de tools/orbita/materia.py)
constexpr size_t astcImageBytes(int w,int h,int levels) { size_t n=0; for(int l=0;l<levels;l++) n+=size_t(w>>l)*(h>>l); return n; }
static void astcImage(GLuint tex,int w,int h,int levels,const uint8_t *d) {
    constexpr GLenum FORMAT=0x93B0;
    glBindTexture(GL_TEXTURE_2D,tex); glTexStorage2D(GL_TEXTURE_2D,levels,FORMAT,w,h);
    for(int l=0;l<levels;l++) { const GLsizei n=(w>>l)*(h>>l); glCompressedTexSubImage2D(GL_TEXTURE_2D,l,0,0,w>>l,h>>l,FORMAT,n,d); d+=n; }
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,levels>1?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,levels>1?GL_REPEAT:GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D,0);
}
