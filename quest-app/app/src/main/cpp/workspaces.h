#pragma once
// Invocado con g_uiLock. Las coordenadas guardadas son relativas al usuario.
namespace workspace {
static XrVector3f origin{};
static float yaw=0;
static int command=0;
static double commitAt=0;
static float remainingYaw=0;
static bool movable(UiPanel *p) {
    return windowLike(p) && p->placed && !p->pinned &&
        !(p->tv && fixedScreenEnv()) && p->id!=WIDGET_BASE_ID+0x9A;
}
static void turn(XrPosef &pose,float a) {
    float x=pose.position.x,z=pose.position.z,c=cosf(a),s=sinf(a);
    pose.position.x=x*c-z*s; pose.position.z=x*s+z*c;
    pose.orientation=qmulq({0,-sinf(a*.5f),0,cosf(a*.5f)},pose.orientation);
}
static void relative(XrPosef &pose) {
    pose.position.x-=origin.x; pose.position.y-=origin.y; pose.position.z-=origin.z;
    turn(pose,-yaw);
}
static void world(XrPosef &pose) {
    turn(pose,yaw);
    pose.position.x+=origin.x; pose.position.y+=origin.y; pose.position.z+=origin.z;
}
static void update(App &app,const float *eye,float dx) {
    origin={eye[0],eye[1],eye[2]};
    yaw=atan2f(app.headFwd[0],-app.headFwd[2]);
    if(g_inGameNow || g_inputLock || g_loadingNow || g_winsAway || windowArc::engaged ||
       app.hp[0].grab>=0 || app.hp[1].grab>=0 || app.hp[0].resize>=0 || app.hp[1].resize>=0) {
        remainingYaw=0; command=0; return;
    }
    // El trackpad puede agrupar varios eventos en un solo cuadro. Repartir el
    // ángulo sin perder distancia al cambiar la frecuencia de actualización.
    remainingYaw=command?0.f:std::clamp(remainingYaw+dx*.003f,-1.2f,1.2f);
    float angle=std::clamp(remainingYaw,-.12f,.12f);
    remainingYaw-=angle;
    if(commitAt && nowMs()>=commitAt) {
        commitAt=0;
        for(auto *p:g_ui) if(movable(p) || p->id==WIDGET_BASE_ID+0x9A) saveLayout(p);
    }
    if(!command && !angle) return;
    std::vector<UiPanel*> panels;
    std::vector<UndoPanel> before;
    // (Rendimiento gira con las demás, pero no entra en «Ordenar» ni en los espacios guardados)
    auto turns=[](UiPanel *p){ return p->id==WIDGET_BASE_ID+0x9A && windowLike(p) && p->placed && !p->pinned; };
    for(auto *p:g_ui) if((movable(p) || (!command && turns(p))) && panelShown(p)) {
        panels.push_back(p);
        if(!commitAt || command) before.push_back(undoSnap(p));
    }
    undoPush(0,std::move(before));
    if(command) {
        float span=0;
        for(auto *p:panels) span+=p->wm+.08f;
        float distance=std::max(1.35f,span/2.8f);
        float left=-span*.5f;
        for(auto *p:panels) {
            float a=yaw+(left+(p->wm+.08f)*.5f)/distance;
            left+=p->wm+.08f;
            float pos[3]={eye[0]+distance*sinf(a),eye[1],eye[2]-distance*cosf(a)};
            p->pose={{0,-sinf(a*.5f),0,cosf(a*.5f)},{pos[0],pos[1],pos[2]}};
            p->glue=0; p->follow=false; saveLayout(p);
        }
        command=0; commitAt=0;
    } else {
        for(auto *p:panels) {
            relative(p->pose); turn(p->pose,angle); world(p->pose);
        }
        commitAt=nowMs()+240;
    }
}
}
extern "C" JNIEXPORT jstring JNICALL
Java_org_questvrbridge_client_VrActivity_nativeLayoutSlot(JNIEnv *env,jclass,jint op,jint id,jstring value) {
    std::lock_guard<std::mutex> lock(g_uiLock);
    std::string result;
    static std::map<int,int> groups;
    if(op==1) workspace::command=1;
    if(op==5) {
        workspace::remainingYaw=0;workspace::commitAt=0;workspace::command=0;
        return env->NewStringUTF(!g_undo.empty() && g_undo.back().kind==0?"1":"0");
    }
    if(op==6) {
        groups.clear();workspace::remainingYaw=0;workspace::commitAt=0;workspace::command=0;
        std::vector<UndoPanel> before;
        for(auto *p:g_ui) if(workspace::movable(p)) before.push_back(undoSnap(p));
        undoPush(0,std::move(before));
    }
    for(auto *p:g_ui) if(!p->dead && p->id==id && !p->closeAt) {
        if(op==2 || op==3) {
            if(op==3 && !p->glue) {
                p->pinned=!p->pinned;
                if(p->pinned) p->follow=false;
            }
            result=p->glue?"group":p->pinned?"1":"0";
        }
        if(op==0 && windowLike(p) && p->placed) {
            auto base=undoSnap(p); auto q=base.pose; workspace::relative(q);
            char buf[320];
            snprintf(buf,sizeof buf,"%.6f %.6f %.6f %.7f %.7f %.7f %.7f %.5f %.5f %.4f %d %.5f %.5f %.5f",
                q.position.x,q.position.y,q.position.z,q.orientation.x,q.orientation.y,q.orientation.z,
                q.orientation.w,base.wm,base.hm,base.curve,base.glue,base.gx,base.gy,base.glue?g_groupR[base.glue]:0.f);
            result=buf;
        }
        if(op==4 && value && !p->pinned && !(p->tv && fixedScreenEnv())) {
            const char *v=env->GetStringUTFChars(value,nullptr);
            if(!v) return nullptr;
            auto u=undoSnap(p); auto &q=u.pose;
            int group=0; float radius=0;
            int n=sscanf(v,"%f %f %f %f %f %f %f %f %f %f %d %f %f %f",&q.position.x,&q.position.y,&q.position.z,
                &q.orientation.x,&q.orientation.y,&q.orientation.z,&q.orientation.w,&u.wm,&u.hm,&u.curve,&group,&u.gx,&u.gy,&radius);
            env->ReleaseStringUTFChars(value,v);
            if((n==10 || n==14) && u.wm>0 && u.hm>0) {
                workspace::world(q); u.glue=0; u.follow=false;
                if(group>0) {
                    if(!groups.count(group)) groups[group]=g_glueNext++;
                    u.glue=groups[group]; g_groupR[u.glue]=radius;
                }
                g_undoRestore[id]=u;
                result="1";
            }
        }
    }
    return env->NewStringUTF(result.c_str());
}
