// Conexión con la app del Quest: aviso en la red (UDP 9101), emparejado y conexión TCP (9100)
// PC -> Quest: [largo u32][1 video | 2 sonido | 3 texto JSON | 7 escritorio]
// Quest -> PC: [largo u32][JSON] (pose, key, log, menú…)
#include "host.h"
#include "adaptive.h"
#include "channel.h"
#include <iphlpapi.h>
#include <bcrypt.h>
#include <condition_variable>
#include <deque>
#include <thread>

static const uint16_t NATIVE_PORT = 9100, BEACON_PORT = 9101;

std::atomic<int> g_pairCode{-1};
std::atomic<bool> g_questWifi{false};
std::string g_questName;

static std::mutex qLock;
static Channel qSock;
static uint64_t generation=0;
uint64_t questSession() { std::lock_guard<std::mutex> lock(qLock); return qSock?generation:0; }
static std::mutex sessionLock;
static size_t qPending = 0;
static bool qNeedKey = true;
static std::deque<std::vector<uint8_t>> qQueue;
static std::condition_variable qCv;
static std::atomic<bool> g_keyWanted{true};
static std::atomic<int> target{0},maximum{0},queueKiB{0},queueMs{0},skips{0},sendMs{0};
static std::atomic<bool> congested{false};
static std::atomic<uint64_t> sentAt{0};
uint64_t latestSentFrame() { return sentAt.load(); }
static int stalls=0,slowest=0;
static size_t peak=0;
int gameBitrate(int cap) {
    int b=target.load();
    return maximum==cap && b>0 ? std::min(b,cap) : cap;
}
void addLinkStats(Json &o) {
    o.set("networkBusy",congested?1:0).set("networkSkips",skips.load()).set("queueKiB",queueKiB.load())
     .set("queueMs",queueMs.load()).set("sendMs",sendMs.load()).set("targetKbps",gameBitrate(currentStream().bitrate)/1000);
}
static int statSent = 0, statDropped = 0, statWaitKey = 0;

bool questConnected() { std::lock_guard<std::mutex> g(qLock); return bool(qSock); }
void questRequestKey() { g_keyWanted = true; }
bool questTakeKey() { return g_keyWanted.exchange(false); }

/// Nunca bloquea: si el Wi-Fi no da abasto, se descarta video y se pide un cuadro completo
void questSend(std::vector<uint8_t> &&p,uint64_t session) {
    if (p.empty()) return;
    uint8_t t = p[0];
    std::lock_guard<std::mutex> g(qLock);
    if (!qSock || (session && generation!=session)) return;
    if (t==75 && qPending>1000000) return;
    if (t == 1) {
        bool key = p.size() > 5 && p[5] == 1;
        if (qNeedKey && !key) { statWaitKey++; return; }
        peak=std::max(peak,qPending);
        if (qPending > 4000000) { statDropped++; qNeedKey = true; g_keyWanted = true; return; }
        qNeedKey = false;
        statSent++;
    } else if (t == 2 && qPending > 1000000) {
        return;
    } else if ((t == 7 || t == 8) && qPending > 3000000) {
        deskRequestKey();
        return;
    }
    qPending += p.size() + 4;
    qQueue.push_back(std::move(p));
    qCv.notify_one();
}
void questSendText(const std::string &json,uint64_t session) {
    std::vector<uint8_t> p(1 + json.size());
    p[0] = 3;
    memcpy(p.data() + 1, json.data(), json.size());
    questSend(std::move(p),session);
}

static void senderThread() {
    while (true) {
        std::vector<uint8_t> p;
        Channel s;
        {
            std::unique_lock<std::mutex> g(qLock);
            qCv.wait(g, [] { return !qQueue.empty(); });
            p = std::move(qQueue.front());
            qQueue.pop_front();
            s = qSock;
        }
        auto began=nowNs();
        bool ok = bool(s);
        if (ok) {
            uint8_t len[4] = {(uint8_t)(p.size() >> 24), (uint8_t)(p.size() >> 16), (uint8_t)(p.size() >> 8), (uint8_t)p.size()};
            ok = sendAll(s, len, 4) && sendAll(s, p.data(), p.size());
        }
        std::lock_guard<std::mutex> g(qLock);
        if (s==qSock && p[0]==1) {
            if(ok) sentAt=began;
            int elapsed=int((nowNs()-began)/1000000);
            slowest=std::max(slowest,elapsed);
            if (elapsed>=35) ++stalls;
        }
        if (s == qSock) qPending -= std::min(qPending, p.size() + 4);
        if (!ok && s && s == qSock) shutdown(s->socket, SD_BOTH);
    }
}

// ---------------- Emparejar ----------------
// La primera vez, la PC muestra un código de 6 números que hay que escribir en el Quest; después el Quest guarda una clave.
static std::mutex pairLock;
static std::string pairCodeStr, pairFor;
static uint64_t pairUntil = 0;
static int pairTries = 0;
static bool randomBytes(uint8_t *b, size_t n) {
    return BCryptGenRandom(nullptr, b, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}
static bool ctEq(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    uint8_t d = 0;
    for (size_t i = 0; i < a.size(); i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}
enum class Auth { Ok, NeedCode, WrongCode };
static Auth pairCheck(const Json &m, const std::string &ip, std::string &newToken) {
    std::lock_guard<std::mutex> g(pairLock);
    std::string id = m["id"].str();
    if (id.size() < 8 || id.size() > 80) return Auth::NeedCode;
    std::string name = m["device"].str("Quest");
    std::wstring file = dataDir() + L"\\paired.json";
    Json all = Json::parse(readFile(file));
    if (all.t != Json::Obj) all = Json::object();
    std::string tok = m["token"].str();
    if (!tok.empty() && all[id].has("token") && ctEq(tok, all[id]["token"].str())) return Auth::Ok;
    uint64_t now = nowNs();
    if (m.has("code") && !pairCodeStr.empty() && now < pairUntil && pairFor == id) {
        if (ctEq(m["code"].str(), pairCodeStr)) {
            uint8_t r[32];
            if (!randomBytes(r, sizeof r)) return Auth::NeedCode;
            char hex[65];
            for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", r[i]);
            newToken = hex;
            SYSTEMTIME t;
            GetSystemTime(&t);
            char since[40];
            snprintf(since, sizeof since, "%04d-%02d-%02dT%02d:%02d:%02dZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            all.set(id, Json::object().set("token", newToken).set("name", name).set("since", since));
            if (!writeFile(file, all.dump())) {
                logmsg("[pairing] Cannot save the paired device");
                newToken.clear();
                return Auth::NeedCode;
            }
            pairCodeStr.clear();
            g_pairCode = -1;
            logmsg("[pairing] DONE %s (%s)", name.c_str(), ip.c_str());
            uiRefresh();
            return Auth::Ok;
        }
        if (++pairTries >= 5) { pairCodeStr.clear(); logmsg("[pairing] EXPIRED"); }
        else return Auth::WrongCode;
    }
    if (pairCodeStr.empty() || now >= pairUntil || pairFor != id) {
        uint8_t r[4];
        if (!randomBytes(r, 4)) return Auth::NeedCode;
        uint32_t n = ((uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3]) % 1000000;
        char c[8];
        snprintf(c, sizeof c, "%06u", n);
        pairCodeStr = c;
        pairFor = id;
        pairUntil = now + 300ull * 1000000000ull;
        pairTries = 0;
        g_pairCode = (int)n;
        g_questName = name;
        logmsg("[pairing] CODE %s %s", c, name.c_str());
        uiRefresh();
    }
    return m.has("code") ? Auth::WrongCode : Auth::NeedCode;
}

// ---------------- Direcciones de la PC ----------------
struct Addrs { std::vector<uint32_t> bcast; std::vector<std::string> ll; };
static Addrs localAddrs() {
    Addrs a;
    ULONG sz = 32768;
    std::vector<uint8_t> buf(sz);
    if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST, nullptr,
                             (IP_ADAPTER_ADDRESSES *)buf.data(), &sz) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(sz);
        if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST, nullptr,
                                 (IP_ADAPTER_ADDRESSES *)buf.data(), &sz) != NO_ERROR) return a;
    }
    for (auto *ad = (IP_ADAPTER_ADDRESSES *)buf.data(); ad; ad = ad->Next) {
        if (ad->OperStatus != IfOperStatusUp || ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK || ad->IfType == IF_TYPE_TUNNEL) continue;
        for (auto *u = ad->FirstUnicastAddress; u; u = u->Next) {
            sockaddr *sa = u->Address.lpSockaddr;
            if (sa->sa_family == AF_INET) {
                uint32_t ip = ntohl(((sockaddr_in *)sa)->sin_addr.s_addr);
                int pl = u->OnLinkPrefixLength;
                if (pl <= 0 || pl >= 31) continue;
                uint32_t mask = pl == 0 ? 0 : 0xFFFFFFFFu << (32 - pl);
                a.bcast.push_back(htonl(ip | ~mask));
            } else if (sa->sa_family == AF_INET6 && ad->IfType == IF_TYPE_ETHERNET_CSMACD) {
                // (el cable USB-C del Quest aparece como una red cableada: el Quest se conecta por su dirección fe80::)
                char s[INET6_ADDRSTRLEN] = "";
                inet_ntop(AF_INET6, &((sockaddr_in6 *)sa)->sin6_addr, s, sizeof s);
                std::string v = s;
                size_t pc = v.find('%');
                if (pc != std::string::npos) v = v.substr(0, pc);
                if (v.rfind("fe80", 0) == 0) a.ll.push_back(v);
            }
        }
    }
    return a;
}

static std::string pcName() {
    wchar_t b[256];
    DWORD n = 256;
    if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, b, &n)) return "PC";
    std::string s = utf8(std::wstring(b, n)), out;
    for (char c : s) if (c != '"' && c != '\\') out += c;
    return out.empty() ? "PC" : out;
}

std::string questPcName() { return pcName(); }   // (el nombre con que el Quest encuentra a esta PC)

static void beaconThread() {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    BOOL one = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
    std::string name = pcName();
    bool announced = false, warned = false;
    while (true) {
        if (!questConnected()) {
            Addrs a = localAddrs();
            Json ll = Json::array();
            for (auto &x : a.ll) ll.push(x);
            std::string msg = "{\"qvb\":1,\"tls\":1,\"port\":9100,\"name\": " + Json::esc(name) + ",\"ll\":" + ll.dump() + "}";
            std::vector<uint32_t> targets = {0xFFFFFFFFu};
            for (auto b : a.bcast) targets.push_back(b);
            if (!announced) { announced = true; logmsg("[quest] Announcing on the local network for the Quest app (%d networks)", (int)a.bcast.size()); }
            for (uint32_t t : targets) {
                sockaddr_in to{};
                to.sin_family = AF_INET;
                to.sin_port = htons(BEACON_PORT);
                to.sin_addr.s_addr = t;
                if (sendto(s, msg.data(), (int)msg.size(), 0, (sockaddr *)&to, sizeof to) < 0 && !warned) {
                    warned = true;
                    logmsg("[quest] Couldn't announce on the local network (error %d): check Windows Firewall", WSAGetLastError());
                }
            }
        } else announced = false;
        Sleep(1000);
    }
}

void handleQuestMessage(const std::string &line);
void questOnConnect();
void questOnDisconnect();

static void readerThread(Channel c) {
    std::vector<uint8_t> body;
    while (true) {
        uint8_t h[4];
        if (!readExact(c, h, 4)) break;
        uint32_t n = (uint32_t)h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
        if (n == 0 || n > (1u << 20)) break;
        body.resize(n);
        if (!readExact(c, body.data(), n)) break;
        std::lock_guard<std::mutex> session(sessionLock);
        { std::lock_guard<std::mutex> lock(qLock); if (c!=qSock) break; }
        if (body[0] == 0x0B) { micPush(body.data() + 1, n - 1); continue; }   // (lo que graba el micrófono del visor)
        handleQuestMessage(std::string((const char *)body.data(), n));
    }
    std::lock_guard<std::mutex> session(sessionLock);
    bool gone;
    {
        std::lock_guard<std::mutex> g(qLock);
        gone = qSock == c;
        if (gone) { qSock.reset(); qQueue.clear(); qPending=0; }
    }
    shutdown(c->socket, SD_BOTH);
    if (gone) { questOnDisconnect(); logmsg("[quest] Quest app disconnected"); uiRefresh(); }
}

static void listenThread() {
    // IPv6 y IPv4 en el mismo puerto: por Wi-Fi llega por IPv4; por el cable USB-C, por IPv6 (fe80::)
    SOCKET ls = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    bool v6 = ls != INVALID_SOCKET;
    int r;
    if (v6) {
        DWORD zero = 0;
        setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&zero, sizeof zero);
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(NATIVE_PORT);
        a.sin6_addr = in6addr_any;
        r = bind(ls, (sockaddr *)&a, sizeof a);
    } else {
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);   // (Windows sin IPv6: solo por Wi-Fi)
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(NATIVE_PORT);
        r = bind(ls, (sockaddr *)&a, sizeof a);
    }
    if (r != 0 || listen(ls, 4) != 0) {
        logmsg("[quest] Couldn't open port %d for the Quest app (error %d)", NATIVE_PORT, WSAGetLastError());
        return;
    }
    while (true) {
        sockaddr_storage peer{};
        int plen = sizeof peer;
        SOCKET c = accept(ls, (sockaddr *)&peer, &plen);
        if (c == INVALID_SOCKET) continue;
        BOOL one = TRUE;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        int big = 4 << 20;
        setsockopt(c, SOL_SOCKET, SO_SNDBUF, (const char *)&big, sizeof big);
        char ipb[INET6_ADDRSTRLEN] = "";
        if (peer.ss_family == AF_INET6) inet_ntop(AF_INET6, &((sockaddr_in6 *)&peer)->sin6_addr, ipb, sizeof ipb);
        else inet_ntop(AF_INET, &((sockaddr_in *)&peer)->sin_addr, ipb, sizeof ipb);
        std::string ip = ipb;
        if (ip.rfind("::ffff:", 0) == 0) ip = ip.substr(7);
        bool cable = ip.rfind("fe80", 0) == 0;
        if (cable) logmsg("[quest] Connection over the USB-C cable");
        // Emparejado: el primer mensaje del Quest trae su clave (o el código que le mostramos)
        auto channel = std::make_shared<QuestChannel>(c);
        if (!channel->acceptTLS()) { logmsg("[quest] TLS handshake failed. Check headset version."); continue; }
        bool ok = false;
        std::string newToken;
        uint8_t h[4];
        if (readExact(channel, h, 4, 5000)) {
            uint32_t n = (uint32_t)h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
            std::vector<uint8_t> body(n < 4096 ? n : 0);
            if (n > 0 && n < 4096 && readExact(channel, body.data(), n, 5000)) {
                Json o = Json::parse(std::string((const char *)body.data(), n));
                if (o["type"].str() == "auth") {
                    Auth r = pairCheck(o, ip, newToken);
                    if (r == Auth::Ok) { configureHeadset(o["device"].str()); ok = true; }
                    else {
                        std::string m = std::string("\x03") + "{\"type\":\"auth\",\"ok\":false,\"need\":\"code\",\"wrong\":" + (r == Auth::WrongCode ? "true" : "false") + "}";
                        uint8_t len[4] = {(uint8_t)(m.size() >> 24), (uint8_t)(m.size() >> 16), (uint8_t)(m.size() >> 8), (uint8_t)m.size()};
                        sendAll(channel, len, 4);
                        sendAll(channel, (const uint8_t *)m.data(), m.size());
                    }
                }
            }
        }
        if (!ok) { logmsg("[quest] Unpaired connection from %s: asked for the code", ip.c_str()); Sleep(200); continue; }
        // Finish authentication before exposing the connection to the lobby, video or audio producers.
        auto auth=Json::object().set("type","auth").set("ok",true);
        if (!newToken.empty()) auth.set("token",newToken);
        auto reply=std::string("\x03")+auth.dump();
        uint32_t replySize=htonl((uint32_t)reply.size());
        if (!sendAll(channel,&replySize,sizeof replySize) || !sendAll(channel,reply.data(),reply.size())) continue;
        std::lock_guard<std::mutex> session(sessionLock);
        {
            std::lock_guard<std::mutex> g(qLock);
            if (bool(qSock)) shutdown(qSock->socket, SD_BOTH);   // una sola app a la vez: la nueva reemplaza a la anterior
            ++generation; qSock = channel; qNeedKey = true; qPending = 0; qQueue.clear();
        }
        g_questWifi = !cable;
        logmsg("[quest] Quest app connected from %s", ip.c_str());

        Stream st = currentStream();
        Json cfg = Json::object();
        cfg.set("type", "config").set("eye", st.eye).set("fps", st.fps).set("vw", st.W).set("vh", st.H)
           .set("fov", st.fov.on() ? st.fov.text() : std::string("0")).set("codec", st.hevc ? "hevc" : "h264");
        questSendText(cfg.dump());
        questRequestKey();
        questOnConnect();
        syncSteamVR();
        gameConfigChanged();
        uiRefresh();
        std::thread(readerThread, channel).detach();
    }
}

static void statsThread() {
    LinkBudget budget;
    uint64_t session=0;
    int ticks=0;
    while (true) {
        Sleep(1000);
        int frames,drops,blocked;
        size_t bytes;
        uint64_t current;
        {
            std::lock_guard<std::mutex> g(qLock);
            current=qSock?generation:0;
            frames=statSent; drops=statDropped; blocked=stalls; bytes=peak;
            sendMs=slowest; peak=0;
            statSent=statDropped=statWaitKey=stalls=slowest=0;
        }
        if (current!=session) { session=current; budget={}; }
        auto st=currentStream();
        bool adaptive;
        { std::lock_guard<std::mutex> guard(g_setLock); adaptive=g_set.adaptive; }
        const bool active=current && gameActive() && !sentinelOn();
        int delay=int(8000ull*bytes/std::max(1,budget.rate?budget.rate:st.bitrate));
        queueKiB=int(bytes/1024); queueMs=delay; skips=drops;
        int old=budget.rate;
        target=budget.tick(st.bitrate,delay,drops,blocked,active,adaptive);
        maximum=st.bitrate;
        congested=budget.busy || drops || blocked>=2 || delay>90;
        if (active && old && old!=budget.rate)
            logmsg("[network] %d -> %d kbps, queue %d ms, %d stalls, %d dropped",old/1000,budget.rate/1000,delay,blocked,drops);
        if (!active || !frames || nowNs()-latestRealFrame()>500000000ull) {
            sampleGame(0,0,0,true);
            continue;
        }
        auto perf=perfSnapshot();
        sampleGame((int)perf["inputFps"].num(),(int)perf["saltados"].num(),perf["video"].num(),congested);
        if (++ticks%5==0) logmsg("[performance] %s",perf.dump().c_str());
    }
}

void questStart() {
    char fingerprint[RED_HUELLA];
    if (red_identidad((dataDir()+L"\\identity.pem").c_str(), fingerprint) != 0) {
        logmsg("[quest] Cannot load TLS identity in VRmin data folder");
        return;
    }
    std::thread(fileServer).detach();
    std::thread(senderThread).detach();
    std::thread(beaconThread).detach();
    std::thread(listenThread).detach();
    std::thread(statsThread).detach();
}
