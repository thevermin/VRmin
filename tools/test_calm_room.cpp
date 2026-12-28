// Con la cabeza casi quieta los ojos se turnan, ninguno se repite dos veces seguidas, y nunca si algo está cambiando
#include <cassert>
#include <atomic>
struct XrVector3f{float x,y,z;}; struct XrQuaternionf{float x,y,z,w;}; struct XrPosef{XrQuaternionf orientation;XrVector3f position;};
struct XrView{XrPosef pose;}; struct XrCompositionLayerProjectionView{int x;};
static std::atomic<unsigned> g_roomDrawn{0},g_roomRepeated{0};
static std::atomic<float> g_calmSlack{1.f};
#include "../quest-app/app/src/main/cpp/calm_room.h"
int main(){
    auto run=[](float degrees,float mm,bool allowed=true){   // (cuántos de 90 cuadros llevan un ojo repetido, moviéndose eso por cuadro)
        CalmRoom c; int n=0,before=0;
        for(int i=0;i<90;i++){
            const float a=(40+degrees*i)*.01745329f/2; XrView v[2];
            for(int e=0;e<2;e++)v[e].pose={{0,sinf(a),0,cosf(a)},{e*.063f+mm*i*.001f,1.6f,0}};
            const int keep=c.reuse(v,allowed); assert(keep!=3 && !(keep&before)); before=keep; n+=keep>0;
        }
        return n;
    };
    assert(run(0,0)==89 && run(.1f,.1f)==89);   // quieto, o con el temblor normal (9° por segundo, 9 mm por segundo)
    assert(run(.4f,0)==0 && run(0,.8f)==0);     // girando a 36° por segundo, o moviéndose a 7 cm por segundo
    assert(run(0,0,false)==0);
}
