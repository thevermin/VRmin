// El sonido de los paisajes: están todos los archivos, no satura, sale del lado que corresponde, y se calla
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include "../quest-app/app/src/main/cpp/stb/stb_vorbis.c"
#undef L
#undef C
#undef R
#include "../quest-app/app/src/main/cpp/ambiente.h"
static int missing=0;
static AmbienceMix::Sound load(const char *name) {
    int c=0,rate=0; short *o=nullptr; const int n=stb_vorbis_decode_filename((std::string("quest-app/app/src/main/assets/sonidos/")+name+".ogg").c_str(),&c,&rate,&o);
    if(n<=0 || c!=1 || rate!=AMB_RATE) { missing++; printf("falta %s\n",name); return {}; }
    auto s=std::make_shared<std::vector<int16_t>>(o,o+n); free(o); return s;
}
static AmbienceScene scene(int place,float turn) {   // (la cabeza girada hacia la derecha, en radianes)
    AmbienceScene s; s.place=place; s.volume=1; s.right[0]=cosf(turn); s.right[2]=-sinf(turn); s.ahead[0]=sinf(turn); s.ahead[2]=cosf(turn); return s;
}
int main() {
    float out[1920]; double e[2];
    auto play=[&](AmbienceMix &m,const AmbienceScene &s,int blocks) { e[0]=e[1]=0; for(int k=0;k<blocks;k++) { m.render(out,960,s,load); for(int i=0;i<1920;i++) { assert(fabsf(out[i])<=1); e[i&1]+=out[i]*out[i]; } } };
    for(int place:{18,19,29,30,24,23,28}) {
        AmbienceMix m; const auto s=scene(place,0); assert(!AmbienceMix::sources(place).empty());
        play(m,s,100); play(m,s,500); const double level=10*log10((e[0]+e[1])/(500*1920.));
        printf("%d: %.1f dB\n",place,level); assert(level>-40 && level<-20);
        auto off=s; off.volume=0; play(m,off,40); assert(m.silent());
        play(m,s,60); auto gone=s; gone.place=3; play(m,gone,60); play(m,gone,5); assert(e[0]+e[1]==0);   // (en otro lugar, nada)
    }
    assert(!missing);
    {   // el Estudio: sin lluvia no suena la lluvia, y queda más callado
        AmbienceMix m; auto s=scene(29,0); s.rain=1; play(m,s,150); play(m,s,300); const double wet=e[0]+e[1]; s.rain=0; play(m,s,60); play(m,s,300); printf("Estudio seco: %.1f dB menos\n",10*log10(wet/(e[0]+e[1]))); assert(e[0]+e[1]>0 && wet>4*(e[0]+e[1]));
    }
    {   // el Tren: parado, no suenan las ruedas
        AmbienceMix m; auto s=scene(30,0); s.rain=0; play(m,s,150); play(m,s,300); const double run=e[0]+e[1]; s.go=0; play(m,s,60); play(m,s,300); assert(run>20*(e[0]+e[1]));
    }
    {   // la bocina: sola, a los 75 s y no antes; y no otra vez en los cuatro minutos siguientes
        AmbienceMix m; auto s=scene(30,0); s.rain=0; const auto only=[](const char *n) { return std::string(n)=="bocina_tren"?load(n):AmbienceMix::Sound{}; };
        double first=-1,last=-1; int times=0; for(int k=0;k<500*50;k++) { m.render(out,960,s,only); double w=0; for(float v:out) w+=v*v; if(w>1e-3) { const double at=k/50.; if(at-last>20) { times++; if(first<0) first=at; } last=at; } }
        printf("bocina: a los %.0f s, %d veces en 500 s\n",first,times); assert(first>=74 && first<=77 && times==2);
    }
    // un auto que pasa de izquierda a derecha: primero se oye de un lado y después del otro
    double was[2]; AmbienceMix m; auto s=scene(28,0); s.car[0].id=7;
    s.car[0].at[0]=-12; s.car[0].at[1]=2; s.car[0].at[2]=1; play(m,s,60); play(m,s,100); was[0]=e[0]/e[1];
    s.car[0].at[0]=12; play(m,s,60); play(m,s,100); was[1]=e[0]/e[1];
    printf("auto: %.1f y %.1f dB\n",10*log10(was[0]),10*log10(was[1])); assert(was[0]>1.3 && was[1]<was[0]*.6);
}
