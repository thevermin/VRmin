#include "host.h"
#include "channel.h"
#include "notes.h"
#include <shlobj.h>
#include <commdlg.h>
#include <bcrypt.h>
#include <chrono>
#include <thread>
#include <cmath>

static std::string uniqueId() {
    unsigned char b[16];
    if (BCryptGenRandom(nullptr,b,sizeof b,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0) return {};
    std::string result;
    for (unsigned char c:b) for(int shift:{4,0}) result+="0123456789abcdef"[(c>>shift)&15];
    return result;
}

void notesRequest(const Json &m) {
    auto file=dataDir()+L"\\notes.json";
    Json db=Json::array();
    if (GetFileAttributesW(file.c_str())!=INVALID_FILE_ATTRIBUTES) db=Json::parse(readFile(file));
    Json r=Json::object().set("type","notes");
    if (db.t!=Json::Arr) r.set("err","leer");
    else if (m["msg"].str()=="list") r.set("list",db);
    else if (m["msg"].str()=="save") {
        using namespace std::chrono;
        auto id=uniqueId();
        r=updateNote(db,m,id.empty()?id:"win-"+id,duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
        if (r.has("saved")) {
            auto content=db.dump();
            if (content.size()>(8u<<20) || !writeFile(file,content))
                r=Json::object().set("type","notes").set("err","guardar").set("lid",m["lid"]).set("token",m["noteToken"]);
        }
    } else return;
    questSendText(r.dump());
}

struct Ticket {
    std::wstring path;
    uint64_t bytes,expires,session;
    bool upload;
};
static std::mutex ticketLock;
static std::map<std::string,Ticket> pending;
static bool offer(const std::string &token,Ticket t) {
    if (token.size()!=32 || token.find_first_not_of("0123456789abcdef")!=std::string::npos || !t.session) return false;
    std::lock_guard<std::mutex> lock(ticketLock);
    for (auto i=pending.begin();i!=pending.end();)
        if (i->second.expires<GetTickCount64() || i->second.session!=t.session) i=pending.erase(i); else ++i;
    return pending.size()<32 && pending.emplace(token,t).second;
}
void receiveFile(const Json &m) {
    auto name=wide(m["fname"].str());
    double size=m["fsize"].num(-1);
    if (m["op"].str()!="put" || name.empty() || name.size()>180 || name.back()==L'.' || name.back()==L' ' ||
        name.find_first_of(L"\\/:*?\"<>|")!=std::wstring::npos || !std::isfinite(size) || size<0 ||
        size>8589934592. || size!=std::floor(size)) return;
    for (auto c:name) if (c<32) return;
    wchar_t *base=nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads,0,nullptr,&base))) return;
    std::wstring dir=std::wstring(base)+L"\\VRmin";
    CoTaskMemFree(base);
    CreateDirectoryW(dir.c_str(),nullptr);
    if (GetFileAttributesW(dir.c_str())&FILE_ATTRIBUTE_REPARSE_POINT) return;
    if (!offer(m["tok"].str(),{dir+L"\\Quest-"+name,(uint64_t)size,GetTickCount64()+60000,questSession(),true}))
        logmsg("[files] Invalid or duplicate upload request");
}
void sendFile() {
    auto session=questSession();
    if (!session) { logmsg("[files] Connect the headset before sending a file"); return; }
    wchar_t file[4096]{};
    OPENFILENAMEW d{}; d.lStructSize=sizeof d; d.lpstrFile=file; d.nMaxFile=4096;
    d.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&d) || session!=questSession()) return;
    if(!sendFiles({file},session)) logmsg("[files] Unable to offer file");
}
bool sendFiles(const std::vector<std::wstring>& files,uint64_t session) {
    if(!session || session!=questSession() || files.empty() || files.size()>16) return false;
    Json list=Json::array();
    std::map<std::string,Ticket> batch;
    for(const auto& file:files) {
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if(file.size()<4 || file[1]!=L':' || file[2]!=L'\\' || file.find(L':',2)!=std::wstring::npos ||
           !GetFileAttributesExW(file.c_str(),GetFileExInfoStandard,&attr) ||
           (attr.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))) return false;
        uint64_t size=(uint64_t(attr.nFileSizeHigh)<<32)|attr.nFileSizeLow;
        auto token=uniqueId();
        if(size>8589934592ull || token.empty() || batch.count(token)) return false;
        batch[token]={file,size,GetTickCount64()+120000,session,false};
        list.push(Json::object().set("tok",token).set("fname",utf8(file.substr(file.find_last_of(L'\\')+1))).set("fsize",(double)size));
    }
    {
        std::lock_guard<std::mutex> lock(ticketLock);
        if(session!=questSession()) return false;
        for(auto it=pending.begin();it!=pending.end();)
            if(it->second.expires<GetTickCount64() || it->second.session!=session) it=pending.erase(it); else ++it;
        if(pending.size()+batch.size()>32) return false;
        for(auto& item:batch) if(pending.count(item.first)) return false;
        pending.merge(batch);
    }
    questSendText(Json::object().set("type","files").set("op","drag").set("port",9102).set("files",list).dump(),session);
    return true;
}
static void transferFile(Channel c) {
    if (!c->acceptTLS()) return;
    std::string h;
    auto deadline=GetTickCount64()+5000;
    while (h.size()<4096) {
        char ch;
        if (GetTickCount64()>=deadline || !readExact(c,&ch,1,5000)) return;
        h+=ch;
        if (h.size()>=4 && h.compare(h.size()-4,4,"\r\n\r\n")==0) break;
    }
    bool put=h.rfind("PUT /f/",0)==0;
    if ((!put && h.rfind("GET /f/",0)!=0) || h.size()<52 || h.compare(39,11," HTTP/1.1\r\n") || h.substr(h.size()-4)!="\r\n\r\n") return;
    Ticket t;
    {
        std::lock_guard<std::mutex> lock(ticketLock);
        auto it=pending.find(h.substr(7,32));
        if (it==pending.end() || it->second.upload!=put || it->second.session!=questSession() || it->second.expires<GetTickCount64()) return;
        t=it->second; pending.erase(it);
    }
    if (put && h.find("\r\nContent-Length: "+std::to_string(t.bytes)+"\r\n")==std::string::npos) return;
    auto staging=t.path+L"."+wide(uniqueId())+L".part";
    HANDLE f=CreateFileW(put?staging.c_str():t.path.c_str(),put?GENERIC_WRITE:GENERIC_READ,0,nullptr,
                         put?CREATE_NEW:OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if (f==INVALID_HANDLE_VALUE) return;
    std::string ok="HTTP/1.1 200 OK\r\nContent-Length: "+std::to_string(put?0:t.bytes)+"\r\nConnection: close\r\n\r\n";
    LARGE_INTEGER length{};
    bool good=put || (GetFileSizeEx(f,&length) && (uint64_t)length.QuadPart==t.bytes && sendAll(c,ok.data(),ok.size()));
    std::vector<unsigned char> buf(65536);
    for (uint64_t left=t.bytes;good && left;) {
        DWORD n=(DWORD)std::min<uint64_t>(buf.size(),left),got=0;
        if (t.session!=questSession()) { good=false; break; }
        good=put?(readExact(c,buf.data(),n,30000) && WriteFile(f,buf.data(),n,&got,nullptr) && got==n):
            (ReadFile(f,buf.data(),n,&got,nullptr) && got==n && sendAll(c,buf.data(),n));
        left-=n;
    }
    CloseHandle(f);
    if (put) {
        if (good && t.session==questSession()) {
            good=MoveFileW(staging.c_str(),t.path.c_str());
            if (!good && (GetLastError()==ERROR_ALREADY_EXISTS || GetLastError()==ERROR_FILE_EXISTS)) {
                auto pos=t.path.find_last_of(L'\\')+1;
                good=MoveFileW(staging.c_str(),t.path.insert(pos,wide(uniqueId().substr(0,8))+L"-").c_str());
            }
        } else good=false;
        if (!good) DeleteFileW(staging.c_str());
        else good=sendAll(c,ok.data(),ok.size());
    }
    logmsg("[files] %s %s",put?"Upload":"Download",good?"complete":"failed");
}
void fileServer() {
    SOCKET s=socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP);
    DWORD off=0;
    sockaddr_in6 a{}; a.sin6_family=AF_INET6; a.sin6_port=htons(9102);
    if (s==INVALID_SOCKET || setsockopt(s,IPPROTO_IPV6,IPV6_V6ONLY,(const char*)&off,sizeof off) ||
        bind(s,(sockaddr*)&a,sizeof a) || listen(s,4)) {
        logmsg("[files] Could not listen on port 9102: %d",WSAGetLastError());
        if (s!=INVALID_SOCKET) closesocket(s);
        return;
    }
    static std::atomic<int> workers{0};
    for (;;) {
        SOCKET fd=accept(s,nullptr,nullptr);
        if (fd==INVALID_SOCKET) break;
        if (workers>=4 || !questSession()) { closesocket(fd); continue; }
        ++workers;
        std::thread([fd]{ transferFile(std::make_shared<QuestChannel>(fd)); --workers; }).detach();
    }
    closesocket(s);
}
