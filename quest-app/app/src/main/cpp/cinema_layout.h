#pragma once
// Freeze the view axis on entry. The desktop moves along its original viewing
// ray, never following later head motion. Saved poses remain in room coordinates.
static void updateTheater(App &app) {
    UiPanel *screen=nullptr;
    for(auto *p:g_ui) if(p->tv && p->placed && !p->dead && !p->closeAt) screen=p;
    if(!screen || g_inGameNow || fixedScreenEnv() || g_env==3 || !app.anchor || !g_deskVisible) {
        resetTheater();
        return;
    }
    const bool on=cinemaActive();
    const double now=nowMs();
    const auto base=undoSnap(screen);
    const auto &origin=base.pose.position;
    const float dx=origin.x-app.headPos[0],dy=origin.y-app.headPos[1],dz=origin.z-app.headPos[2];
    const float len=std::max(.1f,hypotf(dx,dz));
    const float right[]={-dz/len,0,dx/len};
    int slots[2]={};
    for(auto *p:g_ui) {
        auto &t=p->theater;
        if(!windowLike(p) || !p->placed || p->pinned || p->id==WIDGET_BASE_ID) {
            restoreTheater(p);
            continue;
        }
        const auto &v=t.active?t.base.pose.position:p->pose.position;
        float offset=(v.x-origin.x)*right[0]+(v.z-origin.z)*right[2];
        int side=fabsf(offset)<.05f?int(slots[1]<slots[0]):int(offset>0);
        int index=p->tv?0:slots[side]++;
        if(!t.active) {
            if(!on) continue;
            t.base=undoSnap(p); t.target=p->pose; t.time=now;
            t.mpp=p->mpp; t.active=true; p->glue=0; p->follow=false;
            auto &to=t.target.position;
            if(p->tv) {
                // Lejos de verdad, como en una sala: a unos 6 m o más, y enorme (se ve un poco más grande que antes).
                // Sigue la misma línea de tu mirada; si es tan alta que tocaría el piso, sube.
                const float distance=std::max(.3f,hypotf(len,dy));
                const float away=std::clamp(distance*3.5f,6.f,std::max(9.f,distance+3.f));
                const float retreat=away/distance-1.f;
                t.enlarge=(1.f+retreat)*1.22f;
                const float floor=app.stageSpace?0.f:-1.6f;
                float pos[]={origin.x+retreat*dx,
                    std::max(origin.y+retreat*dy,floor+.35f+.5f*base.hm*t.enlarge),origin.z+retreat*dz};
                to={pos[0],pos[1],pos[2]};
                t.target.orientation=facingTilt(pos,app.headPos);
            } else {
                float angle=std::clamp(atan2f(.8f*base.wm+.5f*p->wm,len)+.49f+.37f*(index%3),1.20f,2.40f);
                float radius=std::max(3.2f,len*2.05f)+.32f*index;
                float lateral=(side?1.f:-1.f)*radius*sinf(angle);
                float forward=radius*cosf(angle)/len;
                float pos[]={app.headPos[0]+forward*dx+right[0]*lateral,
                    origin.y-.15f-.55f*(index/3),app.headPos[2]+forward*dz+right[2]*lateral};
                to={pos[0],pos[1],pos[2]};
                t.target.orientation=facingTilt(pos,app.headPos);
            }
        }
        float step=float(std::clamp(now-t.time,0.,60.))/900.f;
        t.time=now;
        t.blend=g_quietMotion.load()?(on?1.f:0.f):std::clamp(t.blend+(on?step:-step),0.f,1.f);
        if(!on && t.blend<=0) {restoreTheater(p);continue;}
        float f=t.blend*t.blend*(3.f-2.f*t.blend);
        auto &a=t.base.pose.position; auto &b=t.target.position;
        p->pose.position={a.x+f*(b.x-a.x),a.y+f*(b.y-a.y),a.z+f*(b.z-a.z)};
        p->pose.orientation=qnlerp(t.base.pose.orientation,t.target.orientation,f);
        float scale=p->tv?1.f+(t.enlarge-1.f)*f:1.f-.20f*f;
        p->wm=t.base.wm*scale; p->hm=t.base.hm*scale; p->mpp=t.mpp*scale;
    }
}
