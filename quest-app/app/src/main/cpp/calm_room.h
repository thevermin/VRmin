#pragma once
#include <cmath>
// Leyendo o trabajando la cabeza casi no se mueve, y el paisaje se redibujaba 90 veces por segundo igual que antes: en los
// registros del 25/12 la placa del visor estaba al 80–95 % y eso calienta. Si desde su último dibujo un ojo se movió menos de
// medio milímetro y giró menos de un cuarto de grado, se muestra otra vez el mismo: el visor corrige el giro, y lo que
// falta por el movimiento es menos de un punto a 1 m. Las ventanas son capas aparte y siguen a pleno.
// Los ojos se turnan, uno por cuadro. Antes se dibujaban los dos juntos cada dos cuadros: el promedio era el mismo, pero el
// cuadro lleno no llegaba a tiempo y el otro sobraba. Cada ojo se dibuja con la hora de su propio cuadro, así que lo que se
// mueve sigue parejo.
struct CalmRoom {
    XrCompositionLayerProjectionView pv[2];
    int pct=0;
    int age[2]={9,9},turn=0;   // (hace cuántos cuadros se dibujó cada ojo: ninguno se repite dos veces seguidas)
    XrPosef at[2];
    static bool close(const XrPosef &a,const XrPosef &b){
        const float x=a.position.x-b.position.x,y=a.position.y-b.position.y,z=a.position.z-b.position.z;
        const auto &p=a.orientation,&q=b.orientation;
        // (por la parte vectorial de la diferencia: con el producto escalar, un ángulo tan chico se pierde en el redondeo)
        const float u=p.w*q.x-p.x*q.w-p.y*q.z+p.z*q.y,v=p.w*q.y-p.y*q.w-p.z*q.x+p.x*q.z,w=p.w*q.z-p.z*q.w-p.x*q.y+p.y*q.x;
        const float k=g_calmSlack;   // (1, o hasta 3 si el lugar no llega a los cuadros: ver applyRefreshRate)
        return x*x+y*y+z*z<.0005f*.0005f*k*k && u*u+v*v+w*w<.0022f*.0022f*k*k;   // (seno de medio ángulo: 0,25°)
    }
    int reuse(const XrView *views,bool allowed){   // qué ojos se muestran otra vez: 1 el izquierdo, 2 el derecho
        int keep=0;
        if(allowed) for(int e=0;e<2;e++) if(!age[e] && close(views[e].pose,at[e])) keep|=1<<e;
        if(keep==3) keep=1<<(turn^=1);
        for(int e=0;e<2;e++){
            const bool same=keep>>e&1;
            age[e]=!allowed?9:same?1:0;
            if(!same)at[e]=views[e].pose;
            if(allowed)(same?g_roomRepeated:g_roomDrawn)++;
        }
        return keep;
    }
};
