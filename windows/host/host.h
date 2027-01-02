// VRmin Host para Windows: lo que comparten las partes del programa
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <memory>
#include <string>
#include <vector>
#include "json.h"

#define VRMIN_WIN_VERSION "0.6"
#ifdef VRMIN_LAB
#define VRMIN_ANDROID_ID L"com.vrmin.app.lab"
#else
#define VRMIN_ANDROID_ID L"com.vrmin.app"
#endif

// ---------- Textos y registro ----------
extern bool IDIOMA_ES;
inline const char *tr(const char *es, const char *en) { return IDIOMA_ES ? es : en; }
void logmsg(const char *fmt, ...);
std::string utf8(const std::wstring &w);
std::wstring wide(const std::string &s);
std::wstring dataDir();                 // %LOCALAPPDATA%\VRmin
std::wstring exeDir();                  // carpeta de VRmin Host.exe
std::string readFile(const std::wstring &path);
bool writeFile(const std::wstring &path, const std::string &data);
uint64_t nowNs();

// ---------- Ajustes (los elige el Quest, quedan en settings.json) ----------
struct Settings {
    int eye = 1536, fps = 72, mbps = 40;
    bool hevc = true;
    std::string fov = "0";              // foveated encoding: "nivel,centro,cx izq,cx der,cy"
    std::string audio = "quest";        // juegos: "quest", "both" o "mac" (acá: la PC)
    int deskMaxW = 2560, deskFps = 60, deskMbps = 20;
    std::string deskAudio = "mac";
    std::string mic = "pc";             // micrófono de los juegos: "pc" (el de Windows) o "quest" (el del visor, por VB-CABLE)
    std::string lang;                   // idioma de la ventana: "es", "en" o "" (el de Windows)
    Json liveVR=Json::object();
    bool adaptive=true;
    bool keepAwake = true;              // no suspender la PC mientras el Quest la usa
    bool beta = false;                  // recibir también las versiones beta
    bool recQuest = true;               // al grabar, también el visor (si está por cable con adb)
    bool vmonOurs = false;              // el monitor virtual está en el escritorio porque VRmin lo puso
};
extern Settings g_set;
extern std::mutex g_setLock;
void loadSettings();
void saveSettings();

// ---------- Foveated encoding (la misma cuenta que la Mac y el Quest) ----------
struct Fovea {
    int level = 0, size = 1;
    double cx[2] = {0.5, 0.5}, cy = 0.5;
    explicit Fovea(const std::string &s);
    bool on() const { return level > 0; }
    std::string text() const;
    void params(double &m, double &r0, double &r1) const;
    std::vector<double> cumulative(double c) const;
    double ratio(double c) const;
    std::vector<float> forward(double c) const;   // del codificado (0..1) a la imagen del juego (0..1), 1024 valores
};

// Lo que corre ahora (se recalcula al cambiar los ajustes)
struct Stream {
    int eye = 1536, fps = 72, bitrate = 40000000;
    bool hevc = true;
    Fovea fov{"0"};
    int W = 3072, H = 1536;             // lo que se codifica y se manda
};
extern Stream g_run;
extern std::mutex g_runLock;
Stream currentStream();
void applySettings();                   // recalcula g_run, rearma el codificador y avisa al Quest y al juego

// ---------- Conexión con el Quest ----------
void questStart();
bool questConnected();
uint64_t questSession();
void fileServer();
void sendFile();
bool sendFiles(const std::vector<std::wstring>& files,uint64_t session);
void receiveFile(const Json &m);
void musicRequest(const Json &m);
void photosRequest(const Json &m);
void photosFolder();
bool photoDepth(const std::vector<uint8_t>&,int,int,std::vector<uint8_t>&,int&,int&,uint64_t);
void notesRequest(const Json &m);
void questSend(std::vector<uint8_t> &&p,uint64_t session=0);       // [tipo][...] (el largo lo agrega)
void questSendText(const std::string &json,uint64_t session=0);
void questRequestKey();                         // pedir un cuadro completo del juego
extern std::atomic<int> g_pairCode;             // código para emparejar que se muestra en la ventana (-1: ninguno)
extern std::atomic<bool> g_questWifi;
extern std::string g_questName;

// ---------- Conexión con el juego (el runtime de OpenXR) ----------
int gameBitrate(int cap);
void sampleGame(int fps,int drops,double encodeMs,bool congested);
void addLinkStats(Json &o);
void gameStart();
void gameSendLine(const std::string &line);
bool steamDriverConnected();
uint64_t latestRealFrame();
uint64_t latestEncodedFrame();
uint64_t latestSentFrame();
bool gameActive();                               // llegó un cuadro del juego hace menos de medio segundo
void gameConfigChanged();                        // mandar la línea config nueva al juego
void gameQualityChanged();                       // rearmar lo que procesa los cuadros
extern std::atomic<bool> g_halfRate;

// ---------- Perfiles de juegos (Ajustes › Avanzado del Quest) ----------
std::string profilesConfigLine(int fps, bool hello);
void profilesBegin(const std::string &app);
void profilesEnd();
Json profilesState();
void profilesApply(const Json &m);
std::string profilesCurrent();
void perfSetRuntime(const std::string &json);
void perfAddMac(double ms);
void perfAddEnc(double ms);
void perfAddDrop();
Json perfSnapshot();

// ---------- Video ----------
class VideoEncoder {
public:
    using Out = std::function<void(const uint8_t *data, size_t n, bool key, uint64_t tag)>;
    VideoEncoder(const char *name, Out out) : name_(name), out_(std::move(out)) {}
    ~VideoEncoder();
    // nv12: w*h + w*h/2 bytes. tag: lo que vuelve con el cuadro codificado. No bloquea: si está ocupado, descarta.
    bool encode(const uint8_t *nv12, int w, int h, int fps, int bitrate, bool hevc, bool forceKey, uint64_t tag, std::shared_ptr<struct GpuFrame> gpu={});
    void requestKey() { key_ = true; }
    void setBitrate(int b);
    bool busy() const { return pending_.load() >= 2; }
    bool usingHevc() const { return hevcNow_; }
    void reset();
    struct Impl;
private:
    std::mutex lock_;
    std::string name_;
    Out out_;
    std::atomic<bool> key_{true};
    std::atomic<int> pending_{0};
    bool hevcNow_ = false;
    friend struct EncWorker;
};

bool encoderCanHevc(int w, int h, int fps, int bitrate);

// Conversión e imágenes (en el procesador, en varios hilos)
void parallelRows(int rows, const std::function<void(int y0, int y1)> &fn);
void bgraToNv12(const uint8_t *bgra, int stride, int w, int h, uint8_t *nv12, bool rgba = false);
// Del cuadro del juego (dos ojos lado a lado, ew×eh cada uno) a la imagen que se codifica (W×H, BGRA), con o sin foveated
void warpEyes(const uint8_t *src, int ew, int eh, bool rgba, const Stream &st, std::vector<uint8_t> &out);

// ---------- Escritorio, mouse y teclado ----------
void deskStart();
void deskFx(const Json &values);
bool deskRelief(const std::vector<uint8_t>&,int,int);
void deskSetOn(bool on);
bool deskOn();
void deskRequestKey();
std::string deskError();
void deskMouse(float u, float v, const Json &down, float scroll);
struct DisplayInfo { uint32_t id; std::string name; RECT r; bool primary; };
/// Una captura de monitor: la pantalla principal del Quest (main) o un monitor abierto como ventana (sid)
struct DisplayCapture {
    bool main = false;
    uint32_t sid = 0;
    VideoEncoder *enc = nullptr;
    std::function<bool()> want;          // mandar ahora
    std::function<bool()> stop;          // terminar (sin esto, espera a que want vuelva a ser sí)
    std::function<uint32_t()> target;    // el monitor (0: el principal)
};
void displayCaptureLoop(const DisplayCapture &c);
bool streamUnseen(uint32_t id);   // esa pantalla (0: la principal) no se ve en el visor: 4 cuadros por segundo
void mouseAt(const RECT &r, float u, float v, const Json &down, float scroll);   // el mouse del Quest en ese rectángulo de la pantalla

// ---------- Ventanas sueltas (windows.cpp): cada ventana o monitor de la PC en su propia pantalla del Quest ----------
Json windowForTear(HWND window);
Json windowsListJson();                                  // [{id, app, title, w, h}]
void winOpen(uint32_t sid, bool on, bool overlay=false);
void winReset();
void winRefresh();
void winControl(uint32_t sid, const std::string &cmd, int fps);
int windowRate(uint32_t sid,int fallback);
int pcVolume(float level=-1);
void liveSetting(const std::string &key, bool value);
void winMouse(uint32_t sid, float u, float v, const Json &down, float scroll);
void winResize(uint32_t sid, int qw, int qh);
void winSwap(uint32_t sid, uint32_t to);
void winSelfTest();   // (prueba: anota los monitores y ventanas que ve y si puede capturar una)
std::vector<DisplayInfo> displaysList();      // los monitores de la PC
RECT deskBoundsNow();                         // la pantalla que se ve en el visor (coordenadas del escritorio)
uint32_t deskDisplayId();                     // el que se ve en la pantalla principal del Quest
void deskSetDisplay(uint32_t id);
void typeKeys(const Json &m);
bool typingActive();

// ---------- Sonido ----------
void audioStart();

// ---------- Micrófono del visor en los juegos (mic.cpp) ----------
void micStart();
void micPush(const uint8_t *pcm, size_t n);   // lo que grabó el Quest (48 kHz, mono, 16 bits)
bool micEnabled();
void micSetEnabled(bool on);
bool micCableInstalled();                     // VB-CABLE (el micrófono virtual) está instalado
void micOnExit();

// ---------- Juegos de Steam ----------
struct GameEntry { std::string id, name, dir; bool vr = true; };
void gamesScan();
std::vector<GameEntry> gamesList();
void gamesLaunch(const std::string &id);
void gamesQuit();
std::string gamesRunningName();
std::string pendingGameDir();
void addEncoderStats(Json &o);
void startGpuTest();
int gpuTestState();
Json gamesLaunchingInfo(bool active);
std::string gamesStatus();
bool gamesBusy();

// ---------- Preparar Windows: runtime de OpenXR y OpenComposite ----------
std::wstring steamVRRoot();
void steamReady(bool on);
struct SetupState { bool runtimeOk = false; bool ocOk = false; std::string runtimeNow; std::string msg; };
SetupState setupCheck();
bool setupActivate();
bool setupRestoreSteamVR();    // deja SteamVR como estaba
void setupOnExit();

// ---------- El visor por el cable USB-C (cable.cpp, con adb) y el Modo Centinela (sentinel.cpp) ----------
void cableStart();
Json cableState();                            // {adb, state, questApp, busy}
bool cableReady();                            // Quest por cable con adb autorizado
bool cableInstallTools();
bool cableStartSentinel();
std::wstring adbPath();
std::string runCapture(const std::wstring &exe, const std::wstring &args, int timeoutMs, int *code);
bool sentinelOn();
void sentinelSet(bool on);
void closeTracking();
void configureHeadset(const std::string &model);
void syncSteamVR();
void sentinelSay(const std::string &code);
void sentinelPose();
bool sentinelFrame(const uint8_t *src, bool rgba, int ew, int eh);   // true: también va al visor
void sentinelSelfTest();

// ---------- Actualizaciones (update.cpp): VRmin Host y la app del Quest ----------
void updatesStart();
void updatesCheck(bool manual);
Json updatesState();                          // {host, hostBack, apk, apkBack, apkAction, msg, busy, beta}
bool updatesInstallHost();
bool updatesInstallQuestApp();
void updatesSetBeta(bool on);

// ---------- Grabar un video (record.cpp): la PC y, por el cable, el visor ----------
bool recording();
uint64_t recordingSince();
void recordSet(bool on);
void recordOpenFolder();

// ---------- 3D automático con IA (depth.cpp) ----------
void depthPrepare();                          // baja y carga la IA (la primera vez)
void depthSetDesktop(bool on);
void depthSetWindow(uint32_t sid, bool on);
void depthSubmit(uint32_t sid, const uint8_t *bgra, int w, int h);   // una imagen nueva de la pantalla (0) o de una ventana
bool depthEnabled();
std::string depthStatus();
void depthSelfTest();

// ---------- Portapapeles compartido con el visor (clip.cpp) ----------
void clipStart();
void clipSet(const std::string &text);

// ---------- El mouse de la PC pasa al visor por los bordes (vmouse.cpp) ----------
void vmouseStart();
void vmouseSetActive(bool on);
void vmouseMessage(const Json &m);
void vmouseCleanup();
std::string vmouseProblem();                  // (para el visor, si no se pudo)

// ---------- Monitor virtual (vmonitor.cpp, con Virtual Display Driver) ----------
static const uint32_t VMON_SID = 0x7FFF0002;   // la ventana del Quest del monitor virtual (como en la Mac)
void wideSet(double aspect);
double wideAspect();
std::string wideError();
void vmonStart();
void vmonCleanup();                           // (al cerrar) sacarlo del escritorio si lo puso VRmin
void vmonSet(bool on);
bool vmonOn();
bool vmonInstalled();
uint32_t vmonDisplayId();                     // su número de pantalla mientras está abierto (0 si no)
std::string vmonError();
void vmonFit(double aspect);                  // la forma que pidió el visor (normal, wide, ultrawide)
void vmonArrange(const std::string &side, double off);   // de qué lado de la principal está en el visor
Json vmonState();                             // {installed, on, busy}
bool vmonInstall();

// ---------- Ventana ----------
void uiRefresh();
bool uiRun(HINSTANCE inst);   // la ventana completa (WebView2); false si no se pudo abrir
