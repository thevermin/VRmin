#pragma once
// El hilo XR es el único dueño de los espacios. Java solo envía intenciones.
namespace roomPins {
constexpr int WALL=3, COUNT=4;
struct Slot {
    XrSpace space=XR_NULL_HANDLE;
    XrUuidEXT uuid{};
    XrPosef pose{};
    XrAsyncRequestIdFB creating=0, saving=0;
    int attempts=0;
    bool stored=false, remove=false, valid=false, needsSave=false;
};
static Slot slots[COUNT];
static std::atomic<int> desk{-1}, action{0}, wallAction{0};
static std::atomic<bool> wallOn{false};
static bool started=false;
static std::atomic<bool> hasRoom{true};
static double nextLocate=0;
static XrAsyncRequestIdFB query=0;
static PFN_xrCreateSpatialAnchorFB createAnchor;
static PFN_xrSaveSpaceFB save;
static PFN_xrEraseSpaceFB erase;
static PFN_xrQuerySpacesFB search;
static PFN_xrRetrieveSpaceQueryResultsFB results;
static PFN_xrSetSpaceComponentStatusFB enable;
static PFN_xrGetSpaceComponentStatusFB status;
static std::string root;
static std::string path(int i) { return root+"/vrmin-pin-"+std::to_string(i); }
// El acceso elegido no cambia al caminar con una pantalla abierta.
// Todos los accesos a estos perfiles se protegen con g_uiLock.
struct Station { int id=-1; XrPosef origin{}; std::string file; };
struct Layout { XrPosef relative{}; float height=0,curve=0,aspect=0; };
static Station nearby, active;
static Layout layout;
static XrPosef transform(const XrPosef &base,const XrPosef &local) {
    float src[]={local.position.x,local.position.y,local.position.z}, dst[3];
    rotate(base.orientation,src,dst);
    return {qmulq(base.orientation,local.orientation),
        {base.position.x+dst[0],base.position.y+dst[1],base.position.z+dst[2]}};
}
static XrPosef inverse(const XrPosef &p) {
    XrQuaternionf q{-p.orientation.x,-p.orientation.y,-p.orientation.z,p.orientation.w};
    return transform({q,{0,0,0}},{{0,0,0,1},{-p.position.x,-p.position.y,-p.position.z}});
}
static void select(bool start){
    std::lock_guard<std::mutex> lock(g_uiLock);
    active=start?nearby:Station{}; layout={};
    if(active.file.empty()) return;
    FILE *f=fopen(active.file.c_str(),"rb");
    if(!f) return;
    Layout l{};
    if(fread(&l,sizeof l,1,f)==1 && l.height>=.3f && l.height<=3.f &&
        l.curve>=0 && l.curve<=1 && l.aspect>.2f && l.aspect<10.f) layout=l;
    fclose(f);
}
static void remember(bool closing){
    std::lock_guard<std::mutex> lock(g_uiLock);
    if(active.id<0) return;
    for(auto *p:g_ui) if(p->tv && !p->dead && !p->closeAt && p->placed &&
            !fixedScreenEnv() && p->hm>=.3f && p->hm<=3.f){
        layout={transform(inverse(active.origin),p->pose),p->hm,p->curveAmt,p->wm/p->hm};
        if(!active.file.empty()){
            auto temp=active.file+".tmp";
            if(FILE *f=fopen(temp.c_str(),"wb")){
                bool ok=fwrite(&layout,sizeof layout,1,f)==1;
                if(fclose(f)==0 && ok) rename(temp.c_str(),active.file.c_str());
            }
        }
        break;
    }
    if(closing){ active={}; layout={}; }
}
static void discard(App &app,int i) {
    Slot &s=slots[i];
    s.remove=true; s.valid=false;
    if(s.saving || s.creating) return;
    if(s.stored && s.space) {
        XrSpaceEraseInfoFB info{XR_TYPE_SPACE_ERASE_INFO_FB,nullptr,s.space,XR_SPACE_STORAGE_LOCATION_LOCAL_FB};
        XrAsyncRequestIdFB request{};
        if(XR_FAILED(erase(app.session,&info,&request))) LOGI("No se pudo borrar el ancla local %d",i);
    }
    if(s.space) xrDestroySpace(s.space);
    if(!root.empty()){
        std::remove(path(i).c_str());
        std::remove((path(i)+".layout").c_str());
    }
    s=Slot{};
}
static bool component(XrSpace space,XrSpaceComponentTypeFB type) {
    XrSpaceComponentStatusFB st{XR_TYPE_SPACE_COMPONENT_STATUS_FB};
    if(XR_FAILED(status(space,type,&st))) return false;
    if(st.enabled) return true;
    if(!st.changePending){
        XrSpaceComponentStatusSetInfoFB info{XR_TYPE_SPACE_COMPONENT_STATUS_SET_INFO_FB,nullptr,type,XR_TRUE,0};
        XrAsyncRequestIdFB id{};
        enable(space,&info,&id);
    }
    return false;
}
static void init(App &app) {
    started=true;
    auto load=[&](const char *name,auto &fn){
        return XR_SUCCEEDED(xrGetInstanceProcAddr(app.instance,name,reinterpret_cast<PFN_xrVoidFunction*>(&fn))) && fn;
    };
    if(!app.android->activity->internalDataPath ||
       !load("xrCreateSpatialAnchorFB",createAnchor) || !load("xrSaveSpaceFB",save) ||
       !load("xrEraseSpaceFB",erase) || !load("xrQuerySpacesFB",search) ||
       !load("xrRetrieveSpaceQueryResultsFB",results) || !load("xrSetSpaceComponentStatusFB",enable) ||
       !load("xrGetSpaceComponentStatusFB",status)) { roomPinExt=false; return; }
    root=app.android->activity->internalDataPath;
    XrUuidEXT ids[COUNT]; uint32_t count=0;
    for(int i=0;i<COUNT;i++){
        FILE *f=fopen(path(i).c_str(),"rb");
        if(!f) continue;
        Slot &s=slots[i];
        s.stored=fread(&s.uuid,sizeof s.uuid,1,f)==1;
        fclose(f);
        if(s.stored) ids[count++]=s.uuid;
    }
    wallOn=slots[WALL].stored;
    if(!count) return;
    XrSpaceStorageLocationFilterInfoFB local{XR_TYPE_SPACE_STORAGE_LOCATION_FILTER_INFO_FB,nullptr,XR_SPACE_STORAGE_LOCATION_LOCAL_FB};
    XrSpaceUuidFilterInfoFB filter{XR_TYPE_SPACE_UUID_FILTER_INFO_FB,&local,count,ids};
    XrSpaceQueryInfoFB info{XR_TYPE_SPACE_QUERY_INFO_FB,nullptr,XR_SPACE_QUERY_ACTION_LOAD_FB,count,XR_NO_DURATION,
        reinterpret_cast<XrSpaceFilterInfoBaseHeaderFB*>(&filter),nullptr};
    if(XR_FAILED(search(app.session,reinterpret_cast<XrSpaceQueryInfoBaseHeaderFB*>(&info),&query))) query=0;
}
static bool event(App &app,const XrEventDataBuffer &ev) {
    if(!started || !roomPinExt) return false;
    if(query && ev.type==XR_TYPE_EVENT_DATA_SPACE_QUERY_RESULTS_AVAILABLE_FB &&
       reinterpret_cast<const XrEventDataSpaceQueryResultsAvailableFB*>(&ev)->requestId==query) {
        XrSpaceQueryResultFB list[COUNT]{};
        XrSpaceQueryResultsFB out{XR_TYPE_SPACE_QUERY_RESULTS_FB};
        out.results=list; out.resultCapacityInput=COUNT;
        if(XR_SUCCEEDED(results(app.session,query,&out))) for(uint32_t k=0;k<out.resultCountOutput;k++){
            auto &r=list[k]; bool used=false;
            for(auto &s:slots) if(s.stored && !memcmp(&s.uuid,&r.uuid,sizeof r.uuid)){
                if(!s.space) s.space=r.space;
                used=s.space==r.space; break;
            }
            if(!used) xrDestroySpace(r.space);
        }
        return true;
    }
    if(query && ev.type==XR_TYPE_EVENT_DATA_SPACE_QUERY_COMPLETE_FB &&
       reinterpret_cast<const XrEventDataSpaceQueryCompleteFB*>(&ev)->requestId==query) {
        query=0; return true;
    }
    for(int i=0;i<COUNT;i++){
        Slot &s=slots[i];
        if(s.creating && ev.type==XR_TYPE_EVENT_DATA_SPATIAL_ANCHOR_CREATE_COMPLETE_FB){
            auto &r=*reinterpret_cast<const XrEventDataSpatialAnchorCreateCompleteFB*>(&ev);
            if(s.creating!=r.requestId) continue;
            s.creating=0;
            if(XR_SUCCEEDED(r.result)){ s.space=r.space; s.uuid=r.uuid; s.needsSave=true; }
            else LOGI("Ancla %d solo disponible en la sesión",i);
            if(s.remove) discard(app,i);
            return true;
        }
        if(s.saving && ev.type==XR_TYPE_EVENT_DATA_SPACE_SAVE_COMPLETE_FB){
            auto &r=*reinterpret_cast<const XrEventDataSpaceSaveCompleteFB*>(&ev);
            if(s.saving!=r.requestId) continue;
            s.saving=0;
            if(XR_SUCCEEDED(r.result)){
                s.stored=true;
                if(!s.remove){
                    FILE *f=fopen(path(i).c_str(),"wb");
                    if(f){ if(fwrite(&s.uuid,sizeof s.uuid,1,f)!=1) LOGI("Error al guardar UUID"); fclose(f); }
                }
            } else LOGI("No se guardó el ancla %d",i);
            if(s.remove) discard(app,i);
            return true;
        }
    }
    return false;
}
static void pin(App &app,XrTime time,int i,XrPosef pose) {
    auto &s=slots[i]; s.pose=pose; s.valid=true;
    if(!roomPinExt) return;
    XrSpatialAnchorCreateInfoFB info{XR_TYPE_SPATIAL_ANCHOR_CREATE_INFO_FB,nullptr,app.space,pose,time};
    if(XR_FAILED(createAnchor(app.session,&info,&s.creating))) s.creating=0;
}
static void tick(App &app,XrTime time) {
    if(g_inGameNow || !app.sessionRunning) return;
    if(!started && roomPinExt) init(app);
    int op=action.exchange(0), wall=wallAction.exchange(0);
    if(op<0 && desk>=0) { discard(app,desk); desk=-1; }
    if(op>0 && desk<0){
        for(int i=0;i<WALL;i++){
            auto &s=slots[i];
            if(s.space || s.stored || s.creating || s.valid) continue;
            XrPosef pose{{0,0,0,1},{g_macBtnPos[0],g_macBtnPos[1],g_macBtnPos[2]}};
            pin(app,time,i,pose); desk=i; break;
        }
    }
    if(wall<0){ discard(app,WALL); wallOn=false; }
    if(wall>0 && !wallOn && !slots[WALL].remove){
        XrPosef pose{}; bool placed=false;
        { std::lock_guard<std::mutex> lock(g_uiLock);
          for(auto *p:g_ui) if(p->id==WIDGET_BASE_ID && !p->dead && p->placed){ pose=p->pose; placed=true; } }
        if(placed){ pin(app,time,WALL,pose); wallOn=true; }
    }
    double now=nowMs();
    if(!op && !wall && now<nextLocate) return;
    nextLocate=now+350;
    bool any=false;
    for(auto &s:slots) if(s.space || s.stored || s.valid || s.creating) any=true;
    if(!any && !op && !wall && desk<0 && !macPinned.load() && hasRoom.load()) return;
    int nearest=-1; float best=3.0f*3.0f;
    for(int i=0;i<COUNT;i++){
        auto &s=slots[i]; if(s.remove) continue;
        if(s.space){
            if(s.needsSave && ++s.attempts>30) {
                s.needsSave=false;
                LOGI("Sin componente de guardado para el ancla %d",i);
            }
            if(s.needsSave && component(s.space,XR_SPACE_COMPONENT_TYPE_STORABLE_FB)){
                XrSpaceSaveInfoFB info{XR_TYPE_SPACE_SAVE_INFO_FB,nullptr,s.space,XR_SPACE_STORAGE_LOCATION_LOCAL_FB,XR_SPACE_PERSISTENCE_MODE_INDEFINITE_FB};
                s.needsSave=false;
                if(XR_FAILED(save(app.session,&info,&s.saving))) s.saving=0;
            }
            XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
            constexpr auto flags=XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            s.valid=component(s.space,XR_SPACE_COMPONENT_TYPE_LOCATABLE_FB) &&
                XR_SUCCEEDED(xrLocateSpace(s.space,app.space,time,&loc)) && (loc.locationFlags&flags)==flags;
            if(s.valid) s.pose=loc.pose;
        }
        if(!s.valid || i==WALL) continue;
        auto &p=s.pose.position;
        float x=p.x-app.headPos[0],y=p.y-app.headPos[1],z=p.z-app.headPos[2];
        float dist=x*x+y*y+z*z;
        if(i==desk) dist*=.85f;
        if(dist<best){ nearest=i; best=dist; }
    }
    bool freeSlot=false;
    for(int i=0;i<WALL;i++){
        const auto &s=slots[i];
        if(!s.space && !s.stored && !s.creating && !s.valid) freeSlot=true;
    }
    hasRoom=freeSlot;
    {
        std::lock_guard<std::mutex> lock(g_uiLock);
        if(nearest<0) nearby={};
        else {
            if(nearby.id!=nearest && !root.empty()) nearby.file=path(nearest)+".layout";
            nearby.id=nearest;
            nearby.origin=slots[nearest].pose;
        }
        if(active.id>=0 && slots[active.id].valid) active.origin=slots[active.id].pose;
    }
    desk=nearest;
    bool before=macPinned.exchange(nearest>=0);
    if(nearest>=0){
        auto p=slots[nearest].pose.position;
        g_macBtnPos[0]=p.x; g_macBtnPos[1]=p.y; g_macBtnPos[2]=p.z;
    }
    if(before!=macPinned.load() && g_macBtnShown){ g_macBtnShown=false; javaMacButton(false); }
}
static void stop(){
    for(auto &s:slots){ if(s.space) xrDestroySpace(s.space); s=Slot{}; }
    select(false);
    { std::lock_guard<std::mutex> lock(g_uiLock); nearby={}; }
    started=false; hasRoom=true; query=0; desk=-1; wallOn=false; action=0; wallAction=0;
    macPinned=false; g_macBtnShown=false; nextLocate=0; root.clear();
}
}
