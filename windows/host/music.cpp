// Windows.Media.Control (Windows 10 1809+). MinGW lacks the generated control header.
// Prefixes of the WinRT interfaces in SDK order, including unused methods before the last call.
#include "host.h"
#include <roapi.h>
#include <winstring.h>
#include <asyncinfo.h>
#include <wrl/client.h>
#include <deque>
#include <condition_variable>
#include <thread>
#include <cmath>

namespace {
using Microsoft::WRL::ComPtr;
template<class T> struct Operation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE putCompleted(IUnknown*)=0;
    virtual HRESULT STDMETHODCALLTYPE getCompleted(IUnknown**)=0;
    virtual HRESULT STDMETHODCALLTYPE results(T*)=0;
};
struct Properties : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE title(HSTRING*)=0;
    virtual HRESULT STDMETHODCALLTYPE subtitle(HSTRING*)=0;
    virtual HRESULT STDMETHODCALLTYPE albumArtist(HSTRING*)=0;
    virtual HRESULT STDMETHODCALLTYPE artist(HSTRING*)=0;
    virtual HRESULT STDMETHODCALLTYPE album(HSTRING*)=0;
};
struct Timeline : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE start(INT64*)=0;
    virtual HRESULT STDMETHODCALLTYPE end(INT64*)=0;
    virtual HRESULT STDMETHODCALLTYPE minSeek(INT64*)=0;
    virtual HRESULT STDMETHODCALLTYPE maxSeek(INT64*)=0;
    virtual HRESULT STDMETHODCALLTYPE position(INT64*)=0;
    virtual HRESULT STDMETHODCALLTYPE updated(INT64*)=0;
};
struct Playback : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE controls(IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE status(int*)=0;
};
using Command=Operation<boolean>;
struct MediaSession : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE source(HSTRING*)=0;
    virtual HRESULT STDMETHODCALLTYPE properties(Operation<Properties*>**)=0;
    virtual HRESULT STDMETHODCALLTYPE timeline(Timeline**)=0;
    virtual HRESULT STDMETHODCALLTYPE playback(Playback**)=0;
    virtual HRESULT STDMETHODCALLTYPE play(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE pause(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE stop(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE record(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE fastForward(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE rewind(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE next(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE previous(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE up(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE down(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE toggle(Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE repeat(int,Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE rate(double,Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE shuffle(boolean,Command**)=0;
    virtual HRESULT STDMETHODCALLTYPE seek(INT64,Command**)=0;
};
struct Manager : IInspectable { virtual HRESULT STDMETHODCALLTYPE current(MediaSession**)=0; };
struct Factory : IInspectable { virtual HRESULT STDMETHODCALLTYPE request(Operation<Manager*>**)=0; };
template<class T> bool awaitResult(Operation<T>* op,T* result) {
    ComPtr<IAsyncInfo> info;
    if (!op || FAILED(op->QueryInterface(IID_PPV_ARGS(&info)))) return false;
    for(int i=0;i<250;i++) {
        AsyncStatus status{};
        if (FAILED(info->get_Status(&status))) return false;
        if (int(status)==1) return SUCCEEDED(op->results(result));
        if (int(status)!=0) return false;
        Sleep(10);
    }
    info->Cancel();
    return false;
}
static ComPtr<Manager> openManager() {
    const GUID iid={0x2050c4ee,0x11a0,0x57de,{0xae,0xd7,0xc9,0x7c,0x70,0x33,0x82,0x45}};
    constexpr wchar_t name[]=L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    HSTRING cls=nullptr;
    ComPtr<Manager> manager;
    ComPtr<Factory> factory;
    ComPtr<Operation<Manager*>> op;
    if (SUCCEEDED(WindowsCreateString(name,ARRAYSIZE(name)-1,&cls)) &&
        SUCCEEDED(RoGetActivationFactory(cls,iid,(void**)factory.GetAddressOf())) &&
        SUCCEEDED(factory->request(&op))) awaitResult(op.Get(),manager.GetAddressOf());
    WindowsDeleteString(cls);
    return manager;
}
template<class T> std::string readString(T* obj,HRESULT (STDMETHODCALLTYPE T::*fn)(HSTRING*)) {
    HSTRING h=nullptr;
    if (FAILED((obj->*fn)(&h))) return {};
    UINT32 length=0;
    auto raw=WindowsGetStringRawBuffer(h,&length);
    auto s=utf8(std::wstring(raw,length));
    WindowsDeleteString(h);
    return s;
}
static Json control(Manager* manager,const Json &request) {
    Json r=Json::object().set("type","music").set("state","none").set("os","windows");
    if (!manager) return r.set("err","media");
    ComPtr<MediaSession> active;
    if (FAILED(manager->current(&active)) || !active) return r;
    auto cmd=request["msg"].str();
    if (cmd!="status" && !cmd.empty()) {
        ComPtr<Command> op;
        HRESULT hr=E_INVALIDARG;
        if (cmd=="playpause") hr=active->toggle(&op);
        else if (cmd=="next") hr=active->next(&op);
        else if (cmd=="prev") hr=active->previous(&op);
        else if (cmd=="seek") {
            double pos=request["off"].num(-1);
            if (pos>=0 && pos<1e8) hr=active->seek((INT64)(pos*1e7),&op);
        }
        boolean ok=false;
        if (FAILED(hr) || !awaitResult(op.Get(),&ok) || !ok) {
            logmsg("[music] Player rejected %s",cmd.c_str());
            r.set("err","command");
        }
    }
    ComPtr<Playback> playback;
    int state=0;
    if (FAILED(active->playback(&playback)) || !playback || FAILED(playback->status(&state)) || (state!=4 && state!=5)) return r;
    auto app=readString(active.Get(),&MediaSession::source);
    if (app.find("Spotify")!=std::string::npos) app="Spotify";
    if (app.size()>48 || app.find('\\')!=std::string::npos) app="Windows";
    r.set("state",state==4?"playing":"paused").set("app",app);
    ComPtr<Operation<Properties*>> op;
    ComPtr<Properties> meta;
    if (SUCCEEDED(active->properties(&op)) && awaitResult(op.Get(),meta.GetAddressOf()) && meta)
        r.set("title",readString(meta.Get(),&Properties::title)).set("artist",readString(meta.Get(),&Properties::artist))
         .set("album",readString(meta.Get(),&Properties::album));
    ComPtr<Timeline> line;
    if (SUCCEEDED(active->timeline(&line)) && line) {
        INT64 end=0,pos=0,updated=0;
        if (SUCCEEDED(line->end(&end)) && SUCCEEDED(line->position(&pos)) && end>0) {
            if (state==4 && SUCCEEDED(line->updated(&updated)) && updated>0) {
                FILETIME ft; GetSystemTimeAsFileTime(&ft);
                INT64 delta=((INT64(ft.dwHighDateTime)<<32)|ft.dwLowDateTime)-updated;
                if (delta>0 && delta<end && pos>=0 && pos<=end-delta) pos+=delta;
            }
            r.set("dur",end/1e7).set("pos",pos/1e7);
        }
    }
    return r;
}
static std::mutex queueLock;
static std::condition_variable signal;
static std::deque<std::pair<uint64_t,Json>> queue;
static void musicLoop() {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) { logmsg("[music] WinRT initialization failed"); return; }
    ComPtr<Manager> manager;
    for (;;) {
        std::unique_lock<std::mutex> guard(queueLock);
        signal.wait(guard,[]{return !queue.empty();});
        auto job=std::move(queue.front()); queue.pop_front();
        guard.unlock();
        if (!manager) manager=openManager();
        if (job.first!=questSession()) continue;
        questSendText(control(manager.Get(),job.second).dump(),job.first);
    }
}
}
void musicRequest(const Json &m) {
    static std::once_flag start;
    std::call_once(start,[]{std::thread(musicLoop).detach();});
    std::lock_guard<std::mutex> guard(queueLock);
    if (queue.size()>=16 || (!queue.empty() && m["msg"].str()=="status")) return;
    queue.emplace_back(questSession(),m); signal.notify_one();
}
