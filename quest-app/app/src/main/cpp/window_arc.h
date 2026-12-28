#pragma once
// Geometría de presentación transitoria. Render e interacción comparten las
// mismas tarjetas. Ningún puntero a un panel sobrevive al cuadro.
namespace windowArc {
struct Tile { int id; XrPosef pose; float w,h; };
static Tile tiles[6];
static double wheelAt=0;
static int count=0, offset=0, hover=-1;
static float origin[3], forward[3];
static bool engaged=false, stickHeld=false, closing=false;
static std::vector<int> ids;

static const Tile *find(int id) {
    if(engaged) for(int i=0;i<count;i++) if(tiles[i].id==id) return &tiles[i];
    return nullptr;
}
static void exitView(){
    if(!closing) javaClose(ARC_ID);
    closing=true;
}
static bool eligible(const UiPanel *p){
    return windowLike(p) && p->id!=WIDGET_BASE_ID && p->ready && p->placed &&
        panelShown(p) && (!p->tv || (g_deskVisible && !fixedScreenEnv()));
}
static void prepare(App &app,bool allowed,int budget) {
    engaged=false;
    if(!arcRequested){ closing=false; return; }
    if(!allowed || g_loadingNow || g_winsAway || g_inGameNow || g_inputLock){ exitView(); return; }
    UiPanel *dock=nullptr;
    ids.clear();
    for(auto *p:g_ui){
        if(p->dead || p->closeAt) continue;
        if(p->id==ARC_ID) dock=p;
        if(p->id==WIDGET_BASE_ID+0x85){ exitView(); return; }
        if(eligible(p)) ids.push_back(p->id);
    }
    if(!dock || !dock->ready || !dock->placed) return;
    for(const auto &hand:app.hp) if(hand.down>=0 || hand.grab>=0 || hand.resize>=0) return;
    if(!dock->arcInitialized){
        float len=hypotf(app.headFwd[0],app.headFwd[2]);
        if(len<.01f) return;
        for(int i=0;i<3;i++) origin[i]=app.headPos[i];
        forward[0]=app.headFwd[0]/len; forward[1]=0; forward[2]=app.headFwd[2]/len;
        offset=0; hover=-1; stickHeld=closing=false; dock->arcInitialized=true;
    }
    const int n=int(ids.size());
    if(n==0 || budget<2){ exitView(); return; }
    offset=(offset%n+n)%n;
    engaged=true; count=0;
    const int visible=std::min({5,n,budget-1});
    auto add=[&](int id,float angle,float height,float distance,float width,float tall){
        float x=forward[0]*cosf(angle)-forward[2]*sinf(angle);
        float z=forward[2]*cosf(angle)+forward[0]*sinf(angle);
        float pos[]={origin[0]+distance*x,origin[1]+height,origin[2]+distance*z};
        tiles[count++]={id,{facingTilt(pos,origin),{pos[0],pos[1],pos[2]}},width,tall};
    };
    add(ARC_ID,0,-.365f,1.16f,dock->wm,dock->hm);
    for(int i=0;i<visible;i++){
        int id=ids[(i+offset)%n];
        for(auto *p:g_ui) if(p->id==id && !p->dead && !p->closeAt){
            float ratio=std::clamp(p->wm/std::max(.01f,p->hm),.08f,12.f);
            float w=std::min(.607f,.60f*ratio);
            add(id,(i-.5f*(visible-1))*.46f,.015f,1.46f,w,w/ratio);
            break;
        }
    }
}
static int raycast(Ray &r,float &u,float &v){
    int id=-1; float best=100;
    for(int i=0;i<count;i++){
        const auto &a=tiles[i];
        float delta[]={r.o[0]-a.pose.position.x,r.o[1]-a.pose.position.y,r.o[2]-a.pose.position.z};
        float o[3],d[3]; auto inv=qconj(a.pose.orientation);
        rotate(inv,delta,o); rotate(inv,r.d,d);
        if(d[2]>=-.001f) continue;
        float t=-o[2]/d[2];
        if(t<=0 || t>=best) continue;
        float x=.5f+(o[0]+d[0]*t)/a.w,y=.5f-(o[1]+d[1]*t)/a.h;
        if(x<0 || x>1 || y<0 || y>1) continue;
        best=t; id=a.id; u=x; v=y;
    }
    r.hit=id!=-1;
    if(r.hit) r.len=best;
    return id;
}
static void choose(App &app,int id){
    for(auto *p:g_ui) if(p->id==id && windowLike(p)){
        if(p->pinned || (p->tv && fixedScreenEnv())) break;
        // Mover el grupo rígidamente para conservar su curva y sus separaciones.
        std::vector<UndoPanel> before;
        for(auto *q:g_ui) if(q==p || (p->glue && q->glue==p->glue && windowLike(q))){
            if(q->pinned || (q->tv && fixedScreenEnv())) return;
            before.push_back(undoSnap(q));
        }
        undoPush(0,before);
        float distance=std::clamp(std::max(p->wm*.83f,p->hm*1.15f),1.1f,2.7f);
        float target[]={origin[0]+forward[0]*distance,origin[1]-.045f,origin[2]+forward[2]*distance};
        XrPosef destination{facingTilt(target,origin),{target[0],target[1],target[2]}};
        auto change=poseMul(destination,roomPins::inverse(p->pose));
        for(auto *q:g_ui) if(q==p || (p->glue && q->glue==p->glue && windowLike(q))){
            q->pose=poseMul(change,q->pose);
            if(!p->glue && !p->tv) bringToFront(app,p);
            saveLayout(q);
        }
        markHot(id);
        break;
    }
}
}
extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_VrActivity_nativeArcStep(JNIEnv *,jclass,jint direction){
    std::lock_guard<std::mutex> lk(g_uiLock);
    if(windowArc::engaged) windowArc::offset+=direction>0?1:-1;
}
extern "C" JNIEXPORT jint JNICALL
Java_org_questvrbridge_client_VrActivity_nativeArcCount(JNIEnv *,jclass){
    std::lock_guard<std::mutex> lock(g_uiLock);
    return jint(std::count_if(g_ui.begin(),g_ui.end(),windowArc::eligible));
}
