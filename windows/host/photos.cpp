#include "host.h"
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <algorithm>
#include <deque>
#include <thread>
#include <condition_variable>
#include <memory>

using namespace Gdiplus;
struct PhotoJob { uint64_t session; Json msg; };
static std::mutex photoLock;
static std::condition_variable wake;
static std::deque<PhotoJob> requests;
static std::wstring folder() {
    auto path=dataDir()+L"\\Photos";
    CreateDirectoryW(path.c_str(),nullptr);
    return path;
}
void photosFolder() { ShellExecuteW(nullptr,L"open",folder().c_str(),nullptr,nullptr,SW_SHOW); }
static std::map<std::string,std::wstring> catalog;
static std::wstring favorites() { return dataDir()+L"\\favorites.json"; }

static void listPhotos(bool fav,uint64_t session) {
    auto marks=Json::parse(readFile(favorites()));
    catalog.clear();
    Json items=Json::array();
    WIN32_FIND_DATAW f{};
    auto dir=folder()+L"\\";
    HANDLE h=FindFirstFileW((dir+L"*").c_str(),&f);
    if (h!=INVALID_HANDLE_VALUE) {
        do {
            if (f.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_HIDDEN)) continue;
            const wchar_t *ext=wcsrchr(f.cFileName,L'.');
            if (!ext || (_wcsicmp(ext,L".jpg") && _wcsicmp(ext,L".jpeg") && _wcsicmp(ext,L".png"))) continue;
            std::string key=utf8(f.cFileName);
            bool star=marks[key].boolean();
            if (fav && !star) continue;
            catalog.emplace(key,dir+f.cFileName);
            auto ft=f.ftLastWriteTime;
            double seconds=double((uint64_t(ft.dwHighDateTime)<<32)|ft.dwLowDateTime)/1e7-11644473600.;
            items.push(Json::object().set("id",key).set("fav",star).set("t",(long long)seconds));
        } while (FindNextFileW(h,&f));
        FindClose(h);
    }
    auto &a=items.a;
    std::sort(a.begin(),a.end(),[](const Json &x,const Json &y){return x["t"].num()>y["t"].num();});
    if (a.size()>600) a.resize(600);
    questSendText(Json::object().set("type","photos").set("op","list").set("fav",fav).set("items",items).dump(),session);
}

static std::unique_ptr<Bitmap> scaled(Bitmap &src, int limit) {
    unsigned w=src.GetWidth(),h=src.GetHeight();
    if (!w || !h || uint64_t(w)*h>80000000) return {};
    UINT n=src.GetPropertyItemSize(PropertyTagOrientation);
    if (n && n<1024) {
        std::vector<unsigned char> bytes(n);
        auto *p=(PropertyItem*)bytes.data();
        if (src.GetPropertyItem(PropertyTagOrientation,n,p)==Ok && p->length>=2) {
            unsigned orientation=*(USHORT*)p->value;
            const RotateFlipType rotations[]={RotateNoneFlipNone,RotateNoneFlipNone,RotateNoneFlipX,Rotate180FlipNone,
                Rotate180FlipX,Rotate90FlipX,Rotate90FlipNone,Rotate270FlipX,Rotate270FlipNone};
            if (orientation<=8) src.RotateFlip(rotations[orientation]);
        }
    }
    w=src.GetWidth(); h=src.GetHeight();
    double factor=std::min(1.,double(limit)/std::max(w,h));
    int width=std::max(1,int(w*factor)),height=std::max(1,int(h*factor));
    auto output=std::make_unique<Bitmap>(width,height,PixelFormat32bppARGB);
    Graphics draw(output.get());
    draw.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    if (draw.DrawImage(&src,0,0,width,height)!=Ok) return {};
    return output;
}
static bool image(const std::string &id,int kind,uint64_t session,const std::string &data="") {
    if (id.empty() || id.size()>2048 || session!=questSession()) return false;
    std::unique_ptr<Bitmap> pic;
    if (!data.empty() && kind==3) {
        std::vector<BYTE> raw(data.size());
        DWORD count=(DWORD)raw.size();
        if (!CryptStringToBinaryA(data.data(),(DWORD)data.size(),CRYPT_STRING_BASE64,raw.data(),&count,nullptr,nullptr)) return false;
        IStream *stream=SHCreateMemStream(raw.data(),count);
        if (!stream) return false;
        { Bitmap src(stream); pic=scaled(src,768); }
        stream->Release();
    } else {
        auto i=catalog.find(id);
        if (i==catalog.end() || (GetFileAttributesW(i->second.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        Bitmap src(i->second.c_str());
        pic=scaled(src,kind==1?320:kind==3?768:3072);
    }
    if (!pic) return false;
    if (kind==3) {
        int w=pic->GetWidth(),h=pic->GetHeight();
        BitmapData b{};
        Rect rc(0,0,w,h);
        if (w<16 || h<16 || pic->LockBits(&rc,ImageLockModeRead,PixelFormat32bppARGB,&b)!=Ok) return false;
        std::vector<uint8_t> pixels(size_t(w)*h*4);
        for(int y=0;y<h;y++) memcpy(pixels.data()+size_t(y)*w*4,(BYTE*)b.Scan0+y*b.Stride,w*4);
        pic->UnlockBits(&b);
        std::vector<uint8_t> gray;
        int ow=0,oh=0;
        if (!photoDepth(pixels,w,h,gray,ow,oh,session)) return false;
        pic=std::make_unique<Bitmap>(ow,oh,PixelFormat32bppARGB);
        for(int y=0;y<oh;y++) for(int x=0;x<ow;x++) {
            auto v=gray[y*ow+x]; pic->SetPixel(x,y,Color(255,v,v,v));
        }
    }
    const CLSID jpeg={0x557cf401,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    IStream *stream=nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))) return false;
    STATSTG st{};
    bool ok=pic->Save(stream,kind==3?&png:&jpeg,nullptr)==Ok && SUCCEEDED(stream->Stat(&st,STATFLAG_NONAME)) && st.cbSize.QuadPart<16000000;
    if (ok) {
        std::vector<uint8_t> packet={10,(uint8_t)kind,(uint8_t)(id.size()>>8),(uint8_t)id.size()};
        packet.insert(packet.end(),id.begin(),id.end());
        packet.resize(4+id.size()+st.cbSize.LowPart);
        ULONG n=0;
        ok=SUCCEEDED(stream->Seek({},STREAM_SEEK_SET,nullptr)) && SUCCEEDED(stream->Read(packet.data()+4+id.size(),st.cbSize.LowPart,&n)) && n==st.cbSize.LowPart;
        if (ok) questSend(std::move(packet),session);
    }
    stream->Release();
    return ok;
}
static void photoWorker() {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ULONG_PTR token;
    GdiplusStartupInput options;
    if (GdiplusStartup(&token,&options,nullptr)!=Ok) { logmsg("[photos] GDI+ failed"); return; }
    for (;;) {
        PhotoJob job;
        {
            std::unique_lock<std::mutex> lock(photoLock);
            wake.wait(lock,[]{return !requests.empty();});
            job=std::move(requests.front()); requests.pop_front();
        }
        auto session=job.session;
        if (session!=questSession()) continue;
        const auto &m=job.msg;
        auto op=m["op"].str(),id=m["pid"].str();
        if (op=="list") listPhotos(m["mode"].str()=="fav",session);
        else if (op=="fav" && catalog.count(id)) {
            auto marks=Json::parse(readFile(favorites()));
            if (!writeFile(favorites(),marks.set(id,m["on"].boolean()).dump())) logmsg("[photos] Failed to store favorites");
        } else if (op=="thumbs") {
            for (auto &key:m["ids"].a) {
                if (session!=questSession() || gameActive()) break;
                image(key.str(),1,session);
            }
        } else if ((op=="full" || op=="depth") && !image(id,op=="full"?2:3,session,m["data"].str()))
            questSendText(Json::object().set("type","photos").set("op",op).set("pid",id).set("err","image").dump(),session);
    }
}
void photosRequest(const Json &m) {
    static std::once_flag init;
    std::call_once(init,[]{std::thread(photoWorker).detach();});
    std::lock_guard<std::mutex> lock(photoLock);
    if (requests.size()>=32 || m["ids"].a.size()>600) return;
    requests.push_back({questSession(),m});
    wake.notify_one();
}
