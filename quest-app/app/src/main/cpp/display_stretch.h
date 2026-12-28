#pragma once
#include <cmath>
#include <algorithm>

// Ratios are independent of current distance, scale and Cinema. The decoder
// can confirm the actual pixel aspect at any point in the animation.
// Al cambiar de ancho se estira solo el vidrio: la imagen se desvanece, el vidrio llega a su forma y ahí aparece la nueva.
struct DisplayStretch {
    float from=0,to=0,normal=1.6f,curveFrom=0,curveTo=0;
    float oldAspect=1.6f,oldCurve=0;   // (cómo era la imagen que se va: no se deforma mientras se desvanece)
    double start=0,ms=0,began=0,done=-1;
    bool pending=false,waiting=false;
    static constexpr double fadeOut=200, fadeIn=280;
    static float smooth(double x) {
        float t=float(std::clamp(x,0.,1.));
        return t*t*(3.f-2.f*t);
    }
    float blend(double now) const {return ms>0?smooth((now-start)/ms):1.f;}
    float aspect(double now) const {return from+(to-from)*blend(now);}
    float curve(double now) const {return curveFrom+(curveTo-curveFrom)*blend(now);}
    bool active() const {return ms>0 || done>=0;}   // (hay vidrio debajo de la imagen)
    float picture(double now) const {
        if(ms>0) return 1.f-smooth((now-began)/fadeOut);
        return done<0?1.f:smooth((now-done)/fadeIn);
    }
    void begin(double now,float current,float bend,float target,float height) {
        if(current<1.9f) normal=current;
        if(ms<=0) {began=now-(1.f-picture(now))*fadeOut; oldAspect=current; oldCurve=bend;}
        from=ms>0?aspect(now):current;
        curveFrom=ms>0?curve(now):bend;
        to=target>0?target:normal;
        curveTo=to<1.9f?0.f:std::min(1.f,height*to/3.15f);
        start=now; ms=820; pending=true; done=-1;
    }
    void confirm(double now,float actual,float bend) {
        // (la forma de antes no es la nueva: la Mac puede volver a avisar el tamaño viejo mientras cambia de pantalla)
        if(!pending || fabsf(logf(actual/to))>=fabsf(logf(actual/oldAspect))) return;
        settle(now,actual,bend);
    }
    void settle(double now,float actual,float bend) {
        const float current=aspect(now), k=curve(now);
        ms=std::clamp(start+ms-now,180.,820.);
        start=now; from=current; to=actual; curveFrom=k; curveTo=bend; pending=false;
    }
    // ready: ya está la imagen nueva
    void tick(double now,float actual,float bend,bool ready=true) {
        // Hasta que llega la imagen nueva el vidrio espera en su forma nueva. Si la Mac no pudo cambiar, vuelve a la de antes.
        if(pending && now-start>10000) settle(now,actual,bend);
        if(!pending && ms>0 && now>=start+ms) {ms=0; done=now; waiting=true;}
        if(ms<=0 && done>=0) {
            if(waiting && !ready && now-start<6000) done=now;
            else if(waiting) {waiting=false; done=now;}
            else if(now>=done+fadeIn) done=-1;
        }
    }
};
