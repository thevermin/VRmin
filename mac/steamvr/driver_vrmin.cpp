// VRmin's driver for SteamVR (Windows; on the Mac it runs inside VRmin's Windows).
//
// SteamVR loads it in vrserver.exe and sees a headset and two Touch controllers that follow the Quest's (poses and
// buttons come from VRmin Host), the play area provided by the driver so SteamVR doesn't ask for room setup, and
// SteamVR's direct mode: the game's frames come to the driver (SteamVR's last drawing pass, the lens warp, doesn't run:
// inside VRmin's Windows it drew a single color) and go to VRmin Host at the headset's rate, and the games'
// vibration goes to the Quest's controllers.
//
// Log: C:\questvrbridge\driver_vrmin.log (and SteamVR's vrserver.txt)
#include <winsock2.h>
#include <openvr_driver.h>
#include <windows.h>
#include <d3d11.h>
#include <d3d11_3.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <string>
#include <vector>
#include <algorithm>

using namespace vr;

static FILE *g_log;
static void logf(const char *fmt, ...) {
  char b[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(b, sizeof b, fmt, a);
  va_end(a);
#ifdef VRMIN_WINDOWS
  if (!g_log) {
    const wchar_t *base = _wgetenv(L"LOCALAPPDATA");
    if (base) g_log = _wfopen((std::wstring(base) + L"\\VRmin\\driver_vrmin.log").c_str(), L"w");
  }
#else
  if (!g_log) g_log = fopen("C:\\questvrbridge\\driver_vrmin.log", "w");
#endif
  if (g_log) { fprintf(g_log, "%s\n", b); fflush(g_log); }
  if (VRDriverLog()) { strncat(b, "\n", sizeof b - strlen(b) - 1); VRDriverLog()->Log(b); }
}

static double now_s() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---- what the headset is like (Quest 3 defaults, until VRmin Host and the Quest's first pose say: wait_display) ----
static uint32_t EYE_W = 1832, EYE_H = 1920;
// (HZ changes while SteamVR is open when VRmin Host asks for another rate: see VRminHmd::applyRate)
static std::atomic<float> HZ{72.f};
static float IPD = 0.063f;
// The rates the Quest can show (the ones VRmin Host offers): SteamVR lists them and can switch while it's open
static const float RATES[] = {72.f, 80.f, 90.f, 120.f};
// Per eye: left, right, top, bottom, as GetProjectionRaw wants them: tangents where «top» is the lower edge (negative) and
// «bottom» the upper one (Valve's projection matrix uses y downwards: m[1][2] = (bottom + top) / (bottom - top))
static float FOV[2][4] = {{-1, 1, -1, 1}, {-1, 1, -1, 1}};
static const uint64_t UNIVERSE = 0x56526d696e;                                 // "VRmin"

// Play area: 2 x 2 m, standing at the origin
static const char *CHAPERONE_JSON = R"({
  "jsonid" : "chaperone_info",
  "universes" : [ {
    "collision_bounds" : [ [ [ -1, 0, -1 ], [ -1, 2.4, -1 ], [ -1, 2.4, 1 ], [ -1, 0, 1 ] ],
                           [ [ -1, 0, 1 ], [ -1, 2.4, 1 ], [ 1, 2.4, 1 ], [ 1, 0, 1 ] ],
                           [ [ 1, 0, 1 ], [ 1, 2.4, 1 ], [ 1, 2.4, -1 ], [ 1, 0, -1 ] ],
                           [ [ 1, 0, -1 ], [ 1, 2.4, -1 ], [ -1, 2.4, -1 ], [ -1, 0, -1 ] ] ],
    "play_area" : [ 2, 2 ],
    "seated" : { "translation" : [ 0, -1.2, 0 ], "yaw" : 0 },
    "standing" : { "translation" : [ 0, 0, 0 ], "yaw" : 0 },
    "universeID" : "370750089582"
  } ],
  "version" : 5
})";

// A pose for SteamVR from a position and a rotation (x y z w); without one, looking ahead
static DriverPose_t pose_at(double x, double y, double z, const double *q = nullptr) {
  DriverPose_t p = {};
  p.poseIsValid = true;
  p.result = TrackingResult_Running_OK;
  p.deviceIsConnected = true;
  p.qWorldFromDriverRotation.w = 1;
  p.qDriverFromHeadRotation.w = 1;
  p.qRotation.w = 1;
  if (q) {
    double m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (m > 1e-4) { p.qRotation.x = q[0] / m; p.qRotation.y = q[1] / m; p.qRotation.z = q[2] / m; p.qRotation.w = q[3] / m; }
  }
  p.vecPosition[0] = x;
  p.vecPosition[1] = y;
  p.vecPosition[2] = z;
  return p;
}

// How fast a hand moves, from the Quest's poses (each one once: between two new poses the same one is
// sent again; timed by the Quest, once per frame there, because over Wi-Fi they arrive in bunches). Games that use it: SUPERHOT VR (time moves when you move, and the strength of a punch), throwing in
// many others. Without it they saw the hands as still, however they moved.
struct Motion {
  // The last poses (time in seconds, position); the velocity is the slope of the straight line that best fits the
  // ones from the last ~80 ms. With only the last two, the Quest's tracking (it moves a millimeter or two from frame to
  // frame even with the hand still) already looked like 0.1-0.2 m/s, and SUPERHOT took it as moving and punching.
  static const int N = 6;
  uint32_t lastId = 0;
  int n = 0, head = 0;
  double t[N] = {}, p[N][3] = {}, vel[3] = {};
  double peak = 0;   // (the fastest since the last log line)
  void reset() { lastId = 0; n = 0; for (int i = 0; i < 3; i++) vel[i] = 0; }
  void update(uint32_t id, const double *pos, double now) {
    if (id == lastId) return;
    lastId = id;
    if (n && (now - t[(head + N - 1) % N] > 0.1 || now <= t[(head + N - 1) % N])) n = 0;   // (a gap: start again)
    t[head] = now; for (int i = 0; i < 3; i++) p[head][i] = pos[i];
    head = (head + 1) % N; if (n < N) n++;
    for (int i = 0; i < 3; i++) vel[i] = 0;
    if (n < 3) return;
    double mt = 0, mp[3] = {};
    for (int k = 0; k < n; k++) { int j = (head + N - 1 - k) % N; mt += t[j]; for (int i = 0; i < 3; i++) mp[i] += p[j][i]; }
    mt /= n; for (int i = 0; i < 3; i++) mp[i] /= n;
    double stt = 0, stp[3] = {};
    for (int k = 0; k < n; k++) {
      int j = (head + N - 1 - k) % N; double dt = t[j] - mt;
      stt += dt * dt; for (int i = 0; i < 3; i++) stp[i] += dt * (p[j][i] - mp[i]);
    }
    if (stt < 1e-8) return;
    for (int i = 0; i < 3; i++) vel[i] = stp[i] / stt;
    double m = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (m > 10) { for (int i = 0; i < 3; i++) vel[i] *= 10 / m; m = 10; }   // (faster than any hand: a jump in tracking)
    if (m > peak) peak = m;
  }
  // Only how fast it moves, not how fast it turns: SteamVR adds the turning to the speed of the controller's tip
  // And 0.3 m/s less: with the hand almost still the Quest's tracking still reaches 0.2-0.5 m/s now and then (from the
  // log), which SUPERHOT took as a punch; real punches are 2-5 m/s and barely change
  void apply(DriverPose_t &pose) const {
    double m = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    double k = m > 0.3 ? (m - 0.3) / m : 0;
    for (int i = 0; i < 3; i++) pose.vecVelocity[i] = vel[i] * k;
  }
};

// ---- headset ----
// Methods that return a struct (ComputeDistortion; GetPose too, but SteamVR never calls it) can't be written the normal way: SteamVR is built with
// MSVC, which passes the address for the result after «this», and mingw's g++ passes it before (vrserver crashed
// in SteamVR's distortion call). So the display component is an MSVC-shaped vtable written by hand: the same methods
// in the same order as IVRDisplayComponent, with the result address as an explicit argument after «this».
struct VRminDisplay {
  virtual void GetWindowBounds(int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) { *x = 0; *y = 0; *w = EYE_W * 2; *h = EYE_H; }
  virtual bool IsDisplayOnDesktop() { return false; }
  virtual bool IsDisplayRealDisplay() { return false; }
  virtual void GetRecommendedRenderTargetSize(uint32_t *w, uint32_t *h) { *w = EYE_W; *h = EYE_H; }
  virtual void GetEyeOutputViewport(EVREye eye, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) {
    *x = eye == Eye_Left ? 0 : EYE_W; *y = 0; *w = EYE_W; *h = EYE_H;
  }
  virtual void GetProjectionRaw(EVREye eye, float *l, float *r, float *t, float *b) {
    const float *f = FOV[eye == Eye_Left ? 0 : 1];
    *l = f[0]; *r = f[1]; *t = f[2]; *b = f[3];
  }
  // (no lens: the Quest corrects its own)
  virtual DistortionCoordinates_t *ComputeDistortion(DistortionCoordinates_t *c, EVREye, float u, float v) {
    c->rfRed[0] = c->rfGreen[0] = c->rfBlue[0] = u;
    c->rfRed[1] = c->rfGreen[1] = c->rfBlue[1] = v;
    return c;
  }
  virtual bool ComputeInverseDistortion(HmdVector2_t *r, EVREye, uint32_t, float u, float v) {
    r->v[0] = u;
    r->v[1] = v;
    return true;
  }
};

// ---- connection to VRmin Host ----
// The same protocol as VRmin's OpenXR runtime (mac/openxr): a control connection and an image connection to
// VRmin Host on port 9002. Packets are [length u32 big-endian][type][payload].
static const uint16_t HOST_PORT = 9002;

static bool send_all(SOCKET s, const void *data, int n) {
  const char *p = (const char *)data;
  while (n > 0) {
    int r = send(s, p, n, 0);
    if (r <= 0) return false;
    p += r;
    n -= r;
  }
  return true;
}

static bool send_packet(SOCKET s, uint8_t type, const void *data, uint32_t n) {
  uint32_t len = 1 + n;
  uint8_t hdr[5] = {(uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len, type};
  return send_all(s, hdr, 5) && (!n || send_all(s, data, (int)n));
}

static SOCKET host_connect() {
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(HOST_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(s, (sockaddr *)&a, sizeof a) != 0) {
    closesocket(s);
    return INVALID_SOCKET;
  }
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
  return s;
}

// ---- what the Quest sends ----
// A pose line from VRmin Host: "id":N … "xr":[77 numbers]: valid, then per eye its position, rotation (x y z w) and the
// tangents of its field of view (left, right, down, up), then per hand: valid, grip pose, aim pose and 12 inputs.
// Positions are in meters from the Quest's floor, with the same axes SteamVR uses.
enum { IN_TRIGGER, IN_SQUEEZE, IN_TX, IN_TY, IN_TCLICK, IN_A, IN_B, IN_TTOUCH, IN_THTOUCH, IN_ATOUCH, IN_BTOUCH, IN_MENU, IN_COUNT };
struct Track {
  uint32_t id = 0;
  double tms = 0;   // (the Quest's time of the pose, in ms)
  bool valid = false, handValid[2] = {};
  double eye[2][7] = {}, fov[2][4] = {}, grip[2][7] = {}, aim[2][7] = {};
  float in[2][IN_COUNT] = {};
  // With real SteamVR and a hand tracked without its controller: its 26 OpenXR joints (position, rotation x y z w),
  // "hj0"/"hj1" after "xr"
  bool hj[2] = {};
  float joint[2][26][7] = {};
};
static std::mutex g_trackLock;
#include "../display_lock.h"
static VrDisplayClock g_clock{};
static Track g_track;
static std::atomic<uint32_t> g_poseId{0};   // (frames carry it: the Quest only shows frames whose pose it knows)

// The head poses given to SteamVR, by the number of the Quest's pose: a frame says which head pose it was drawn with,
// and VRmin Host needs the Quest's number for it
struct HeadSent { uint32_t id; double pos[3], rot[9]; };
static std::mutex g_sentLock;
static HeadSent g_sent[128];
static int g_sentNext;
static void remember_head(uint32_t id, const DriverPose_t &p) {
  const HmdQuaternion_t &q = p.qRotation;
  HeadSent h = {id, {p.vecPosition[0], p.vecPosition[1], p.vecPosition[2]},
                {1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y - q.z * q.w), 2 * (q.x * q.z + q.y * q.w),
                 2 * (q.x * q.y + q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z - q.x * q.w),
                 2 * (q.x * q.z - q.y * q.w), 2 * (q.y * q.z + q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y)}};
  std::lock_guard<std::mutex> g(g_sentLock);
  g_sent[g_sentNext] = h;
  g_sentNext = (g_sentNext + 1) % 128;
}
// The Quest's pose closest to the head pose a frame was drawn with (0: none); *dist: how far it was
static uint32_t pose_for(const HmdMatrix34_t &m, double *dist) {
  std::lock_guard<std::mutex> g(g_sentLock);
  uint32_t best = 0;
  double bestD = 1e9;
  for (const HeadSent &h : g_sent) {
    if (!h.id) continue;
    double d = 0;
    for (int r = 0; r < 3; r++) {
      d += std::fabs(m.m[r][3] - h.pos[r]);
      for (int c = 0; c < 3; c++) d += std::fabs(m.m[r][c] - h.rot[r * 3 + c]);
    }
    if (d < bestD) { bestD = d; best = h.id; }
  }
  *dist = bestD;
  return best;
}
// VRmin Host's settings for the game ("config" line): size of an eye, frames per second, part of the field of view
static std::atomic<int> g_cfgEyeW{0}, g_cfgEyeH{0}, g_cfgFps{0};
static std::atomic<int> g_cfgNativeW{0}, g_cfgNativeH{0};   // (the Quest's own resolution per eye, from VRmin Host)
static std::atomic<float> g_cfgFovK{1.f};
static std::atomic<bool> g_cfgSteamVRRes{false};   // (VRmin Host: «SteamVR chooses the resolution»)
static char g_cfgCtl[16] = "quest2";   // (the Quest's controllers, from VRmin Host: quest2, plus or pro)
static std::atomic<unsigned> g_haptics{0};   // (vibrations sent to the Quest, for the log)
// SteamVR's menu (dashboard): VRmin opens games straight from Wine, not from that menu, so it stays open over a game
// that starts and you had to press «Resume». When a game starts sending frames, VRmin closes it once as the menu
// button does (a short press of the left controller's system button). Without a game SteamVR always shows its menu,
// and it doesn't tell drivers it opened then: it counts as open unless SteamVR said it closed after the game began.
static std::atomic<bool> g_dashboard{false};
static std::atomic<double> g_closeMenuFrom{0}, g_closeMenuUntil{0}, g_systemPressUntil{0};

static void parse_pose(const char *line) {
  const char *p = strstr(line, "\"xr\":");
  const char *idp = strstr(line, "\"id\":");
  if (!p || !idp || !(p = strchr(p, '['))) return;
  p++;
  double v[77];
  int n = 0;
  while (n < 77 && *p && *p != ']') {
    char *end;
    double d = strtod(p, &end);
    if (end == p) { p++; continue; }
    v[n++] = d;
    p = end;
  }
  if (n < 77) return;
  for (double d : v) if (!std::isfinite(d) || std::fabs(d) > 1000) return;
  Track t;
  int k = 0;
  t.id = (uint32_t)strtoul(idp + 5, nullptr, 10);
  if (const char *tq = strstr(line, "\"t\":")) t.tms = strtod(tq + 4, nullptr);
  t.valid = v[k++] > 0.5;
  for (int e = 0; e < 2; e++) {
    for (int i = 0; i < 7; i++) t.eye[e][i] = v[k++];
    for (int i = 0; i < 4; i++) t.fov[e][i] = v[k++];
  }
  for (int h = 0; h < 2; h++) {
    t.handValid[h] = v[k++] > 0.5;
    for (int i = 0; i < 7; i++) t.grip[h][i] = v[k++];
    for (int i = 0; i < 7; i++) t.aim[h][i] = v[k++];
    for (int i = 0; i < IN_COUNT; i++) t.in[h][i] = (float)v[k++];
  }
  for (int h = 0; h < 2; h++) {
    const char *q = strstr(line, h ? "\"hj1\":[" : "\"hj0\":[");
    if (!q) continue;
    q += 7;
    int m = 0;
    while (m < 26 * 7 && *q && *q != ']') {
      char *end;
      float d = strtof(q, &end);
      if (end == q) { q++; continue; }
      if (!std::isfinite(d) || std::fabs(d) > 1000) break;
      t.joint[h][m / 7][m % 7] = d;
      m++;
      q = end;
    }
    t.hj[h] = m == 26 * 7;
  }
  std::lock_guard<std::mutex> g(g_trackLock);
  const char *dl = strstr(line, "\"lockHz\":");
  vr_clock_pose(&g_clock, (int64_t)(now_s()*1e9), dl ? atoi(dl+9) : 0);
  g_track = t;
  g_poseId = t.id;
}

static void parse_config(const char *line) {
  const char *p;
  int eye = 0;
  if ((p = strstr(line, "\"eye\":"))) eye = atoi(p + 6);
  if (eye >= 256 && eye <= 4096) { g_cfgEyeW = eye; g_cfgEyeH = eye; }
  if ((p = strstr(line, "\"eyeH\":")) && atoi(p + 7) >= 256 && atoi(p + 7) <= 4096) g_cfgEyeH = atoi(p + 7);
  if ((p = strstr(line, "\"fovk\":")) && atof(p + 7) >= 0.6 && atof(p + 7) <= 1.0) g_cfgFovK = (float)atof(p + 7);
  if ((p = strstr(line, "\"fps\":")) && atoi(p + 6) >= 30 && atoi(p + 6) <= 144) g_cfgFps = atoi(p + 6);
  if ((p = strstr(line, "\"sres\":"))) g_cfgSteamVRRes = atoi(p + 7) == 1;
  if ((p = strstr(line, "\"ctl\":\""))) {
    const char *v = p + 7;
    if (!strncmp(v, "plus\"", 5) || !strncmp(v, "pro\"", 4) || !strncmp(v, "quest2\"", 7)) { size_t n = strcspn(v, "\""); memcpy(g_cfgCtl, v, n); g_cfgCtl[n] = 0; }
  }
  int nw = (p = strstr(line, "\"nw\":")) ? atoi(p + 5) : 0, nh = (p = strstr(line, "\"nh\":")) ? atoi(p + 5) : 0;
  if (nw >= 256 && nw <= 8192 && nh >= 256 && nh <= 8192) { g_cfgNativeW = nw; g_cfgNativeH = nh; }
}

// The display's size, rate and field of view can't change once SteamVR has the headset: before adding it, this waits
// (a little) for VRmin Host's settings and the Quest's first pose. Without them the defaults stay.
static void wait_display() {
  Track t;
  for (int i = 0; i < 150; i++) {
    { std::lock_guard<std::mutex> g(g_trackLock); t = g_track; }
    if (g_cfgFps && t.valid) break;
    Sleep(20);
  }
  // The headset's resolution is VRmin's for the game being opened (its quality and the game's own settings in VRmin
  // Host, as with OpenComposite), with the shape of the Quest's screen, and SteamVR draws it at 100 % (runtime.sh):
  // SteamVR's per-game resolution isn't used when a game is opened outside its own library, and its automatic one
  // doesn't go below the first headsets' (more than twice the pixels on a Mac). With «SteamVR chooses the resolution»
  // in VRmin Host, the Quest's own (as SteamVR's 100 % on Windows) and SteamVR's resolution setting.
  if (g_cfgFps && g_cfgEyeW) { EYE_W = g_cfgEyeW; EYE_H = g_cfgEyeH; HZ = (float)g_cfgFps; }
  if (g_cfgFps && g_cfgNativeW) {
    if (g_cfgSteamVRRes) { EYE_W = g_cfgNativeW; EYE_H = g_cfgNativeH; }
    else if (g_cfgEyeW) EYE_H = (uint32_t)(EYE_W * (double)g_cfgNativeH / g_cfgNativeW / 8 + 0.5) * 8;
  }
  if (t.valid) {
    float k = g_cfgFovK;
    for (int e = 0; e < 2; e++) {
      FOV[e][0] = (float)t.fov[e][0] * k; FOV[e][1] = (float)t.fov[e][1] * k;
      FOV[e][2] = (float)t.fov[e][2] * k; FOV[e][3] = (float)t.fov[e][3] * k;   // (the Quest's down and up)
    }
    double d[3] = {t.eye[1][0] - t.eye[0][0], t.eye[1][1] - t.eye[0][1], t.eye[1][2] - t.eye[0][2]};
    IPD = (float)std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  }
  logf("Display: %ux%u per eye, %.0f Hz, eyes %.1f mm apart, field of view %.2f %.2f %.2f %.2f / %.2f %.2f %.2f %.2f (%s)", EYE_W, EYE_H, HZ.load(),
       IPD * 1000, FOV[0][0], FOV[0][1], FOV[0][2], FOV[0][3], FOV[1][0], FOV[1][1], FOV[1][2], FOV[1][3],
       g_cfgFps && t.valid ? "from VRmin Host and the Quest" : g_cfgFps ? "no pose from the Quest: default field of view" : "VRmin Host didn't answer: defaults");
}

// Control connection: tells VRmin Host a game is running (type 9, its name) and receives its settings and the
// Quest's poses, one JSON line each.
class HostControl {
  std::mutex sendLock;
  std::atomic<bool> running{false};
  std::atomic<SOCKET> sock{INVALID_SOCKET};
  std::thread th;
public:
  void start() {
    running = true;
    th = std::thread([this] {
      static char buf[65536];
      while (running) {
        SOCKET s = host_connect();
        if (s == INVALID_SOCKET) { Sleep(1000); continue; }
        {
          std::lock_guard<std::mutex> g(sendLock);
          sock = s;
          send_packet(s, 9, "SteamVR", 7);
        }
        logf("Connected to VRmin Host");
        int used = 0, r;
        while (running && (r = recv(s, buf + used, (int)sizeof buf - 1 - used, 0)) > 0) {
          used += r;
          buf[used] = 0;
          char *start = buf, *nl;
          while ((nl = strchr(start, '\n'))) {
            *nl = 0;
            if (strstr(start, "\"xr\":")) parse_pose(start);
            else if (strstr(start, "\"config\"")) parse_config(start);
            start = nl + 1;
          }
          used = (int)(buf + used - start);
          memmove(buf, start, used);
          if (used >= (int)sizeof buf - 1) used = 0;
        }
        { std::lock_guard<std::mutex> g(sendLock); sock = INVALID_SOCKET; }
        closesocket(s);
        if (running) { logf("VRmin Host disconnected"); Sleep(1000); }
      }
    });
  }
  // Sends a packet on the control connection (if VRmin Host is connected)
  void send(uint8_t type, const void *data, uint32_t n) {
    std::lock_guard<std::mutex> g(sendLock);
    SOCKET s = sock;
    if (s != INVALID_SOCKET) send_packet(s, type, data, n);
  }
  void stop() {
    running = false;
    SOCKET s = sock;
    if (s != INVALID_SOCKET) shutdown(s, SD_BOTH);
    if (th.joinable()) th.join();
  }
};

// ---- frames to VRmin Host ----
// The compositor's frame is copied on the GPU into 3 textures shared with VRmin Host (DXMT shares them as Metal
// textures with a name VRmin Host opens), so it never leaves the GPU. A small memory-mapped file holds whose turn
// each texture is (0 free, 2 being written, 1 ready for VRmin Host, which sets it back to 0).
static const int SLOTS = 3;
static const uint32_t SHM_MAGIC = 0x31535256;                       // "VRS1"
static const uint32_t GPU_OK = 0x31555047, GPU_FAIL = 0x4c494146;   // "GPU1", "FAIL" (VRmin Host opened them or not)
// Voile runs in a separate Linux guest. Its D3D textures cannot be opened
// by DXMT on the host. Use VRmin's VRS1 pixel slots only in that build.
#if defined(VRMIN_VOILE) || defined(VRMIN_WINDOWS)
static constexpr bool guestPixels = true;
#else
static constexpr bool guestPixels = false;
#endif
static const uint32_t SHM_SLOT = guestPixels ? 2560u * 2560 * 8 : 65536;                             // (only floating panels would go there)
struct ShmHdr {
  volatile uint32_t magic, nonce, ack, nslots, slotSize;
  volatile uint32_t reserved[3];   // [0] GPU_OK / GPU_FAIL, [1] texture generation it answers
  volatile LONG state[SLOTS];
};

// D3DKMT, to learn the name DXMT gave a shared texture ("DXMT_shared_resource_…")
typedef UINT KMT_HANDLE;
struct KMT_OPENADAPTERFROMLUID { LUID luid; KMT_HANDLE hAdapter; };
struct KMT_CREATEDEVICE {
  union { KMT_HANDLE hAdapter; void *pAdapter; }; UINT Flags; KMT_HANDLE hDevice; void *pCommandBuffer; UINT CommandBufferSize;
  void *pAllocationList; UINT AllocationListSize; void *pPatchLocationList; UINT PatchLocationListSize;
};
struct KMT_QUERYRESOURCEINFO {
  KMT_HANDLE hDevice; KMT_HANDLE hGlobalShare; void *pPrivateRuntimeData; UINT PrivateRuntimeDataSize;
  UINT TotalPrivateDriverDataSize; UINT ResourcePrivateDriverDataSize; UINT NumAllocations;
};
struct KMT_OPENALLOCATIONINFO2 { KMT_HANDLE hAllocation; const void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT64 GpuVirtualAddress; ULONG_PTR Reserved[6]; };
struct KMT_OPENRESOURCE {
  KMT_HANDLE hDevice; KMT_HANDLE hGlobalShare; UINT NumAllocations; KMT_OPENALLOCATIONINFO2 *pOpenAllocationInfo2;
  void *pPrivateRuntimeData; UINT PrivateRuntimeDataSize; void *pResourcePrivateDriverData; UINT ResourcePrivateDriverDataSize;
  void *pTotalPrivateDriverDataBuffer; UINT TotalPrivateDriverDataBufferSize; KMT_HANDLE hResource;
};
struct KMT_DESTROYALLOCATION { KMT_HANDLE hDevice; KMT_HANDLE hResource; const KMT_HANDLE *phAllocationList; UINT AllocationCount; };
typedef LONG(WINAPI *kmt_fn)(void *);

static DXGI_FORMAT typeless(DXGI_FORMAT f) {
  switch (f) {
  case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
  case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
  default: return f;
  }
}

// A layer drawn over the game's image (SteamVR's own objects and panels): each eye's texture and the part of it used
struct Overlay {
  ID3D11Texture2D *tex[2];
  float rect[2][4];               // the part of each eye's texture used (u, v from - to)
  float dst[2][4] = {{0, 0, 1, 1}, {0, 0, 1, 1}};   // where in each eye it goes (x, y, width, height, as fractions)
  bool opaque = false;                               // (replaces what's there instead of blending: a flipped game image)
};

// Draws a texture over part of another (alpha blending): what SteamVR's compositor does with the layers on Windows
static const char *BLEND_HLSL = R"(
cbuffer C : register(b0) { float4 r; };
Texture2D t : register(t0);
SamplerState s : register(s0);
void vs(uint id : SV_VertexID, out float4 p : SV_Position, out float2 uv : TEXCOORD0) {
  float2 q = float2((id << 1) & 2, id & 2);
  p = float4(q * float2(2, -2) + float2(-1, 1), 0, 1);
  uv = r.xy + (r.zw - r.xy) * q;
}
float4 ps(float4 p : SV_Position, float2 uv : TEXCOORD0) : SV_Target { return t.Sample(s, uv); }
)";

static DXGI_FORMAT srgb_of(DXGI_FORMAT f) {
  return f == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : f == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : f;
}
static DXGI_FORMAT unorm_of(DXGI_FORMAT f) {
  return f == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : f == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : f;
}
static bool is_srgb(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; }

class FrameSender {
  std::mutex lock;
  ID3D11Device *dev = nullptr;
  ID3D11DeviceContext *ctx = nullptr;
  ID3D11DeviceContext3 *ctx3 = nullptr;   // (Flush1 with an event: set when the GPU finished the copy)
  // The copies the GPU hasn't finished, in order: a thread tells VRmin Host about each one when its event is set, so
  // SteamVR's compositor doesn't wait for the GPU in Present and PostPresent (waiting there, it missed frames:
  // "WaitForAcquire timed out" in vrcompositor.txt). Without Flush1, finish() waits as before.
  struct Copy { int slot; uint32_t pose, w, h, gen; bool shared; };
  std::deque<Copy> copies;
  HANDLE doneEv[SLOTS] = {};
  std::condition_variable wake;
  bool failed = false;   // (no D3D11 or no shared textures: frames aren't sent)
  // image connection
  SOCKET fs = INVALID_SOCKET;
  double retryAt = 0, askedAt = 0;
  enum { OFFER, WAIT_SHM, WAIT_GPU, ON } stage = OFFER;
  HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
  ShmHdr *shm = nullptr;
  bool winShared=false, pendingShared=false;
  bool useStaging() const {
#ifdef VRMIN_WINDOWS
    return !winShared || shm->reserved[0]!=GPU_OK || shm->reserved[1]!=gen || shm->reserved[2]!=0;
#else
    return guestPixels;
#endif
  }
  wchar_t path[64] = {};
  // shared textures
  ID3D11Texture2D *tex[SLOTS] = {}, *readback[SLOTS] = {};
  ID3D11Query *query[SLOTS] = {};
  int pending = -1;   // slot copied, waiting for the GPU
  uint32_t pendingPose = 0, pendingW = 0, pendingH = 0;   // (size of an eye of the frame in the pending slot)
  uint32_t texW = 0, texH = 0, gen = 0;
  DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN;
  KMT_HANDLE kdev = 0;
  kmt_fn kQuery = nullptr, kOpen = nullptr, kDestroy = nullptr;
public:
  std::atomic<uint64_t> sent{0}, dropped{0};

private:

  // Layer blending (made the first time a frame has layers; if it can't be made, the layers aren't drawn)
  int blendState = 0;   // 0 not made · 1 ready · -1 not available
  ID3D11VertexShader *vs = nullptr;
  ID3D11PixelShader *ps = nullptr;
  ID3D11Buffer *cb = nullptr;
  ID3D11SamplerState *sampler = nullptr;
  ID3D11BlendState *blend = nullptr, *noBlend = nullptr;
  ID3D11RasterizerState *raster = nullptr;
  bool blend_init() {
    typedef HRESULT(WINAPI * compile_fn)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    if (!m) m = LoadLibraryA("d3dcompiler_43.dll");
    compile_fn compile = m ? (compile_fn)GetProcAddress(m, "D3DCompile") : nullptr;
    if (!compile) { logf("Layers: no shader compiler (d3dcompiler_47)"); return false; }
    ID3DBlob *bv = nullptr, *bp = nullptr, *err = nullptr;
    if (FAILED(compile(BLEND_HLSL, strlen(BLEND_HLSL), "blend", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &bv, &err)) ||
        FAILED(compile(BLEND_HLSL, strlen(BLEND_HLSL), "blend", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &bp, &err))) {
      logf("Layers: the shader didn't compile: %s", err ? (const char *)err->GetBufferPointer() : "?");
      return false;
    }
    bool ok = SUCCEEDED(dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &vs)) &&
              SUCCEEDED(dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &ps));
    bv->Release();
    bp->Release();
    D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BLEND_DESC bl = {};
    D3D11_RENDER_TARGET_BLEND_DESC &rt = bl.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_SRC_ALPHA; rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE; rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb)) && SUCCEEDED(dev->CreateSamplerState(&sd, &sampler)) &&
         SUCCEEDED(dev->CreateBlendState(&bl, &blend)) && SUCCEEDED(dev->CreateRasterizerState(&rd, &raster));
    rt.BlendEnable = FALSE;
    ok = ok && SUCCEEDED(dev->CreateBlendState(&bl, &noBlend));
    if (!ok) logf("Layers: couldn't make the drawing objects");
    else logf("Layers: ready to draw SteamVR's layers over the game's image");
    return ok;
  }
  // Draws each layer over the game's image in the slot (each eye in its half)
  void draw_overlays(ID3D11Texture2D *dst, uint32_t ew, uint32_t eh, const std::vector<Overlay> &over) {
    if (over.empty()) return;
    if (!blendState) blendState = blend_init() ? 1 : -1;
    if (blendState < 0) return;
    for (const Overlay &o : over)
      for (int e = 0; e < 2; e++) {
        D3D11_TEXTURE2D_DESC sdsc;
        o.tex[e]->GetDesc(&sdsc);
        // (an sRGB layer is read as linear and written back as sRGB: blending in linear light, as the compositor does)
        D3D11_RENDER_TARGET_VIEW_DESC rv = {};
        rv.Format = is_srgb(sdsc.Format) ? srgb_of(texFmt) : unorm_of(texFmt);
        rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = sdsc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || sdsc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? unorm_of(sdsc.Format) : sdsc.Format;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        ID3D11RenderTargetView *rtv = nullptr;
        ID3D11ShaderResourceView *srv = nullptr;
        if (SUCCEEDED(dev->CreateRenderTargetView(dst, &rv, &rtv)) && SUCCEEDED(dev->CreateShaderResourceView(o.tex[e], &sv, &srv))) {
          const float *dd = o.dst[e];
          D3D11_VIEWPORT vp = {e * ew + dd[0] * ew, dd[1] * eh, dd[2] * ew, dd[3] * eh, 0, 1};
          ctx->UpdateSubresource(cb, 0, nullptr, o.rect[e], 0, 0);
          ctx->OMSetRenderTargets(1, &rtv, nullptr);
          ctx->OMSetBlendState(o.opaque ? noBlend : blend, nullptr, 0xffffffff);
          ctx->RSSetState(raster);
          ctx->RSSetViewports(1, &vp);
          ctx->IASetInputLayout(nullptr);
          ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
          ctx->VSSetShader(vs, nullptr, 0);
          ctx->VSSetConstantBuffers(0, 1, &cb);
          ctx->PSSetShader(ps, nullptr, 0);
          ctx->PSSetShaderResources(0, 1, &srv);
          ctx->PSSetSamplers(0, 1, &sampler);
          ctx->Draw(3, 0);
          ID3D11ShaderResourceView *none = nullptr;
          ctx->PSSetShaderResources(0, 1, &none);
          ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }
        if (rtv) rtv->Release();
        if (srv) srv->Release();
      }
  }

  bool init_device() {
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) { logf("Frames: no D3D11 device (%lx)", (unsigned long)hr); return false; }
#ifndef VRMIN_WINDOWS   // (Voile: no completion events in the guest)
    if (guestPixels) return true;
#endif
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext3), (void **)&ctx3))) ctx3 = nullptr;
    if (ctx3) {
      for (HANDLE &e : doneEv) e = CreateEventW(nullptr, TRUE, FALSE, nullptr);
      std::thread([this] { notify_loop(); }).detach();
    }
#ifdef VRMIN_WINDOWS
    return true;
#endif
    HMODULE gdi = LoadLibraryA("gdi32.dll");
    kmt_fn kOpenAd = (kmt_fn)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"), kCreate = (kmt_fn)GetProcAddress(gdi, "D3DKMTCreateDevice");
    kQuery = (kmt_fn)GetProcAddress(gdi, "D3DKMTQueryResourceInfo");
    kOpen = (kmt_fn)GetProcAddress(gdi, "D3DKMTOpenResource2");
    kDestroy = (kmt_fn)GetProcAddress(gdi, "D3DKMTDestroyAllocation");
    if (!kOpenAd || !kCreate || !kQuery || !kOpen || !kDestroy) { logf("Frames: this Wine has no shared resources (D3DKMT)"); return false; }
    IDXGIDevice *dd = nullptr;
    IDXGIAdapter *ad = nullptr;
    DXGI_ADAPTER_DESC desc;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&dd))) return false;
    hr = dd->GetAdapter(&ad);
    dd->Release();
    if (FAILED(hr)) return false;
    hr = ad->GetDesc(&desc);
    ad->Release();
    if (FAILED(hr)) return false;
    KMT_OPENADAPTERFROMLUID oa = {};
    oa.luid = desc.AdapterLuid;
    if (kOpenAd(&oa)) { logf("Frames: D3DKMTOpenAdapterFromLuid failed"); return false; }
    KMT_CREATEDEVICE cd = {};
    cd.hAdapter = oa.hAdapter;
    if (kCreate(&cd) || !cd.hDevice) { logf("Frames: D3DKMTCreateDevice failed"); return false; }
    kdev = cd.hDevice;
    return true;
  }

  bool shared_name(ID3D11Texture2D *t, char out[56]) {
    IDXGIResource *r = nullptr;
    HANDLE h = nullptr;
    if (FAILED(t->QueryInterface(__uuidof(IDXGIResource), (void **)&r))) return false;
    HRESULT hr = r->GetSharedHandle(&h);
    r->Release();
    if (FAILED(hr) || !h) return false;
    uint8_t data[512] = {};
    KMT_QUERYRESOURCEINFO q = {};
    q.hDevice = kdev; q.hGlobalShare = (KMT_HANDLE)(uintptr_t)h; q.pPrivateRuntimeData = data; q.PrivateRuntimeDataSize = sizeof data;
    if (kQuery(&q) || q.PrivateRuntimeDataSize < 54 || q.PrivateRuntimeDataSize > sizeof data) return false;
    KMT_OPENALLOCATIONINFO2 al = {};
    KMT_OPENRESOURCE o = {};
    o.hDevice = kdev; o.hGlobalShare = q.hGlobalShare; o.NumAllocations = 1; o.pOpenAllocationInfo2 = &al;
    o.pPrivateRuntimeData = data; o.PrivateRuntimeDataSize = q.PrivateRuntimeDataSize;
    if (kOpen(&o)) return false;
    KMT_DESTROYALLOCATION da = {};
    da.hDevice = kdev; da.hResource = o.hResource;
    kDestroy(&da);
    memcpy(out, data, 54);
    out[54] = 0;
    return !strncmp(out, "DXMT_shared_resource_", 21);
  }

  void close_connection(const char *why) {
    if (fs != INVALID_SOCKET) closesocket(fs);
    fs = INVALID_SOCKET;
    stage = OFFER;
    pending = -1;
    retryAt = now_s() + 1;
    if (why) logf("Image connection: %s", why);
  }

  // [5][nonce u32][slot size u32][file's path on the Mac]
  bool offer_shm() {
#ifdef VRMIN_WINDOWS
    char u[96];
    snprintf(u, sizeof u, "mapa:Local\\VRminSteamVR_%lu", GetCurrentProcessId());
    if (!shm) {
      uint32_t total = 64 + SHM_SLOT * SLOTS;
      map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, total, u+5);
      if (!map || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (map) CloseHandle(map);
        map = nullptr;
        logf("Frames: failed to create a unique VRS1 mapping");
        return false;
      }
      shm = (ShmHdr *)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, total);
      if (!shm) { CloseHandle(map); map = nullptr; logf("Frames: MapViewOfFile failed"); return false; }
    }
#else
    if (!shm) {
      uint32_t total = 64 + SHM_SLOT * SLOTS;
      CreateDirectoryW(L"C:\\questvrbridge", nullptr);
      swprintf(path, 64, L"C:\\questvrbridge\\cuadros_%lu.bin", GetCurrentProcessId());
      file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (file == INVALID_HANDLE_VALUE) { logf("Frames: couldn't create the shared file"); return false; }
      map = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, total, nullptr);
      shm = map ? (ShmHdr *)MapViewOfFile(map, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, total) : nullptr;
      if (!shm) { logf("Frames: couldn't map the shared file"); return false; }
    }
    char guestPath[128];
    snprintf(guestPath, sizeof guestPath, "/home/user/prefix/drive_c/questvrbridge/cuadros_%lu.bin", GetCurrentProcessId());
    typedef char *(CDECL * unix_name_fn)(LPCWSTR);
    unix_name_fn unixName = (unix_name_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "wine_get_unix_file_name");
    char *u = guestPixels ? guestPath : unixName ? unixName(path) : nullptr;
    if (!u) { logf("Frames: not running in Wine (VRmin Host on Windows isn't supported yet)"); return false; }
    #endif
    shm->magic = SHM_MAGIC; shm->nslots = SLOTS; shm->slotSize = SHM_SLOT; shm->ack = 0;
    shm->reserved[0] = shm->reserved[1] = shm->reserved[2] = 0;
    for (auto &s : shm->state) s = 0;
    uint32_t nonce = (GetTickCount() ^ (GetCurrentProcessId() << 16) ^ 0x5a5a1234u) | 1;
    MemoryBarrier();
    shm->nonce = nonce;
    uint8_t p[8 + 1024];
    uint32_t n = (uint32_t)strlen(u);
    if (n > 1024) n = 1024;
    for (int i = 0; i < 4; i++) { p[i] = (uint8_t)(nonce >> (24 - 8 * i)); p[4 + i] = (uint8_t)(SHM_SLOT >> (24 - 8 * i)); }
    memcpy(p + 8, u, n);
    if (!guestPixels) HeapFree(GetProcessHeap(), 0, u);
    return send_packet(fs, 5, p, 8 + n);
  }

  void release_textures() {
#ifdef VRMIN_WINDOWS
    if (shm && pending>=0) shm->state[pending]=0;
#endif
    for (int i = 0; i < SLOTS; i++) {
      if (readback[i]) readback[i]->Release();
      readback[i] = nullptr;
      if (tex[i]) tex[i]->Release();
      if (query[i]) query[i]->Release();
      tex[i] = nullptr;
      query[i] = nullptr;
    }
    pending = -1;
    texW = texH = 0;
  }

  // [10][generation u32][width of an eye u16][height u16][format: 0 BGRA, 1 RGBA][3 names of 56]
  // (the textures only grow, rounded up: games that change their size every few seconds, like The Lab, don't make
  //  VRmin Host open new ones each time)
  bool offer_textures(const D3D11_TEXTURE2D_DESC &sd) {
    uint32_t w = std::max(sd.Width / 2, texW / 2), h = std::max(sd.Height, texH);
    w = (w + 127) / 128 * 128; h = (h + 127) / 128 * 128;
    release_textures();
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w * 2; d.Height = h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = typeless(sd.Format); d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
#ifdef VRMIN_WINDOWS
    winShared=true;
#else
    if (guestPixels) d.MiscFlags = 0;
#endif
    D3D11_TEXTURE2D_DESC cpu = d;
    cpu.Usage = D3D11_USAGE_STAGING;
    cpu.BindFlags = 0; cpu.MiscFlags=0;
    cpu.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    uint8_t p[9 + SLOTS * 56] = {};
    D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    for (int i = 0; i < SLOTS; i++) {
#ifdef VRMIN_WINDOWS
      HRESULT hr=dev->CreateTexture2D(&d,nullptr,&tex[i]);
      if (FAILED(hr)) {
        logf("D3D11: shared texture unavailable (0x%lx)",(unsigned long)hr);
        winShared=false;
        d.MiscFlags=0;
        hr=dev->CreateTexture2D(&d,nullptr,&tex[i]);
      }
      if (FAILED(hr) || FAILED(dev->CreateQuery(&qd,&query[i])) ||
          FAILED(dev->CreateTexture2D(&cpu,nullptr,&readback[i]))) {
        release_textures(); return false;
      }
      if (winShared) {
        IDXGIResource *res=nullptr;
        HANDLE shared=nullptr;
        if (SUCCEEDED(tex[i]->QueryInterface(IID_PPV_ARGS(&res)))) {
          res->GetSharedHandle(&shared);
          res->Release();
        }
        if (!shared) { winShared=false; logf("D3D11: no DXGI handle"); }
        uint64_t value=(uintptr_t)shared;
        memcpy(p+9+i*8,&value,8);
      }
#else
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &tex[i])) || FAILED(dev->CreateQuery(&qd, &query[i])) ||
          (guestPixels ? FAILED(dev->CreateTexture2D(&cpu, nullptr, &readback[i]))
                       : !shared_name(tex[i], (char *)p + 9 + i * 56))) {
        logf("Frames: couldn't make the shared textures");
        release_textures();
        return false;
      }
    #endif
    }
    texW = d.Width; texH = d.Height; texFmt = d.Format; gen++;
    shm->reserved[0] = 0; shm->reserved[1] = gen;
    MemoryBarrier();
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(gen >> (24 - 8 * i));
    p[4] = (uint8_t)(texW / 2 >> 8); p[5] = (uint8_t)(texW / 2); p[6] = (uint8_t)(texH >> 8); p[7] = (uint8_t)texH;
    p[8] = texFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS ? 0 : 1;
    logf("Frames: shared textures offered to VRmin Host (%ux%u per eye)", texW / 2, texH);
#ifdef VRMIN_WINDOWS
    // KMT handles, little endian, valid only while the three driver textures live.
    return !winShared || send_packet(fs,15,p,9+8*SLOTS);
#else
    return guestPixels || send_packet(fs, 10, p, sizeof p);
#endif
  }

  // [11][slot][pose id u32][format][width of an eye u16][height u16]
  bool notify(int slot, uint32_t pose, uint32_t ew, uint32_t eh, bool shared) {
    uint8_t p[10] = {(uint8_t)slot, (uint8_t)(pose >> 24), (uint8_t)(pose >> 16), (uint8_t)(pose >> 8), (uint8_t)pose, (uint8_t)(texFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS ? 0 : 1),
                     (uint8_t)(ew >> 8), (uint8_t)ew, (uint8_t)(eh >> 8), (uint8_t)eh};
    return send_packet(fs, guestPixels ? (shared ? 16 : 6) : 11, p, sizeof p);
  }

  // Connects and offers the shared file and textures, one step per frame. True when frames can go.
  bool ready(const D3D11_TEXTURE2D_DESC &sd) {
    double t = now_s();
    if (fs == INVALID_SOCKET) {
      if (t < retryAt) return false;
      retryAt = t + 1;
      fs = host_connect();
      if (fs == INVALID_SOCKET) return false;
      int size = 16 << 20;
      setsockopt(fs, SOL_SOCKET, SO_SNDBUF, (const char *)&size, sizeof size);
      if (!send_packet(fs, 4, "F", 1)) { close_connection("lost"); return false; }   // "this connection is for images"
      stage = OFFER;
    }
    switch (stage) {
    case OFFER:
      if (!offer_shm()) { failed = true; close_connection(nullptr); return false; }
      stage = WAIT_SHM;
      askedAt = t;
      return false;
    case WAIT_SHM:
      if (shm->ack == shm->nonce) {
        if (!offer_textures(sd)) { failed = true; close_connection(nullptr); return false; }
        stage = guestPixels ? ON : WAIT_GPU;
        askedAt = t;
      } else if (t - askedAt > 3) close_connection("VRmin Host didn't open the shared file; trying again");
      return false;
    case WAIT_GPU:
      if (shm->reserved[1] == gen && shm->reserved[0] == GPU_OK) { stage = ON; logf("Frames: sending to VRmin Host"); return true; }
      if (shm->reserved[1] == gen && shm->reserved[0] == GPU_FAIL) close_connection("VRmin Host couldn't open the shared textures; trying again");
      else if (t - askedAt > 3) close_connection("VRmin Host didn't answer about the shared textures; trying again");
      return false;
    case ON:
      if (sd.Width > texW || sd.Height > texH || typeless(sd.Format) != texFmt) {
        if (!offer_textures(sd)) { failed = true; close_connection(nullptr); return false; }
        stage = guestPixels ? ON : WAIT_GPU;
        askedAt = t;
        return false;
      }
      return true;
    }
    return false;
  }


public:
  std::mutex &mutex() { return lock; }
  // (with mutex() held) D3D11 device of the driver, made the first time
  ID3D11Device *device() {
    if (!dev && !failed && !init_device()) failed = true;
    return failed ? nullptr : dev;
  }

  // (with mutex() held) Copies each eye's part of the game's frame next to each other into a free shared texture
  // (the GPU does it while SteamVR goes on), drawn with the Quest's pose «pose»
  void copy(ID3D11Texture2D *src[2], const D3D11_BOX box[2], DXGI_FORMAT fmt, uint32_t pose, const std::vector<Overlay> &over,
            bool drawn = false) {   // (drawn: the game's image is the first of «over», flipped, instead of copied)
    if (!device()) return;
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = (box[0].right - box[0].left) * 2; sd.Height = box[0].bottom - box[0].top; sd.Format = fmt;
    if (guestPixels && (!sd.Width || !sd.Height || sd.Width > 5120 || sd.Height > 2560 ||
        (typeless(fmt) != DXGI_FORMAT_B8G8R8A8_TYPELESS && typeless(fmt) != DXGI_FORMAT_R8G8B8A8_TYPELESS))) {
      if (!dropped++) logf("Voile: unsupported stereo frame %ux%u format %u",sd.Width,sd.Height,(unsigned)fmt);
      return;
    }
    if (!ready(sd)) return;
    if (!ctx3 && pending >= 0) finish();
    if (guestPixels && (pending >= 0 || stage != ON)) { dropped++; return; }
    int slot = -1;
    for (int i = 0; i < SLOTS && slot < 0; i++) if (shm->state[i] == 0) slot = i;
    if (slot < 0) { dropped++; return; }   // (VRmin Host is still busy with the 3)
    shm->state[slot] = 2;
    for (int e = 0; e < 2 && !drawn; e++) {
      D3D11_BOX b = box[e];
      b.right = b.left + sd.Width / 2; b.bottom = b.top + sd.Height;   // (the two eyes the same size)
      ctx->CopySubresourceRegion(tex[slot], 0, e * sd.Width / 2, 0, 0, src[e], 0, &b);
    }
    draw_overlays(tex[slot], sd.Width / 2, sd.Height, over);
    pendingShared=guestPixels && !useStaging();
    if (guestPixels && !pendingShared) {
      D3D11_BOX frame = {0, 0, 0, sd.Width, sd.Height, 1};
      ctx->CopySubresourceRegion(readback[slot], 0, 0, 0, 0, tex[slot], 0, &frame);
    }
    ctx->End(query[slot]);
    if (ctx3) {
      ResetEvent(doneEv[slot]);
      ctx3->Flush1(D3D11_CONTEXT_TYPE_ALL, doneEv[slot]);
      copies.push_back({(int)slot, pose, sd.Width / 2, sd.Height, gen, pendingShared});
      wake.notify_one();
      return;
    }
    ctx->Flush();
    pending = slot;
    pendingPose = pose;
    pendingW = sd.Width / 2;
    pendingH = sd.Height;
  }

  // (with mutex() held, once the GPU finished) The frame's pixels go into its slot of the shared memory
  bool read_pixels(int slot, uint32_t w, uint32_t h) {
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(ctx->Map(readback[slot], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return false;
    const size_t row = size_t(w) * 8;
    const bool fits = m.RowPitch >= row && row * h <= SHM_SLOT;
    auto dst = reinterpret_cast<uint8_t *>(shm) + 64 + slot * SHM_SLOT;
    for (uint32_t y = 0; fits && y < h; ++y)
      memcpy(dst + row * y, static_cast<uint8_t *>(m.pData) + size_t(m.RowPitch) * y, row);
    ctx->Unmap(readback[slot], 0);
    return fits;
  }

  // (with mutex() held) When the GPU finished the copy, VRmin Host is told
  void finish() {
    if (pending < 0 || fs == INVALID_SOCKET) return;
    BOOL done = FALSE;
    for (double until = now_s() + 0.02; ctx->GetData(query[pending], &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK;) {
      if (guestPixels || now_s() > until) return;   // (checked again with the next frame)
      Sleep(1);
    }
    int slot = pending;
    pending = -1;
    if (guestPixels && !pendingShared && !read_pixels(slot, pendingW, pendingH)) { shm->state[slot] = 0; dropped++; return; }
    MemoryBarrier();
    shm->state[slot] = 1;
    if (!notify(slot, pendingPose, pendingW, pendingH, pendingShared)) { shm->state[slot] = 0; close_connection("lost; trying again"); return; }
    sent++;
  }

  // (its thread) Tells VRmin Host about each copy when the GPU finished it; a copy whose connection or textures
  // changed meanwhile, or that the GPU didn't finish in a second, frees its slot
  void notify_loop() {
    std::unique_lock<std::mutex> g(lock);
    for (;;) {
      wake.wait(g, [this] { return !copies.empty(); });
      Copy c = copies.front();
      g.unlock();
      bool done = WaitForSingleObject(doneEv[c.slot], 1000) == WAIT_OBJECT_0;
      g.lock();
      copies.pop_front();
      if (!shm) continue;
      if (!done || stage != ON || c.gen != gen) { shm->state[c.slot] = 0; continue; }
      if (guestPixels && !c.shared && !read_pixels(c.slot, c.w, c.h)) { shm->state[c.slot] = 0; dropped++; continue; }
      MemoryBarrier();
      shm->state[c.slot] = 1;
      if (!notify(c.slot, c.pose, c.w, c.h, c.shared)) { shm->state[c.slot] = 0; close_connection("lost; trying again"); continue; }
      sent++;
    }
  }
};

// SteamVR's direct mode: SteamVR asks the driver for the textures the game's frames go into (3 per set, shared with
// SteamVR's processes), and each frame says which ones have the game's eyes (SubmitLayer) and when it's complete
// (Present). Layers after the first (SteamVR's own panels) aren't shown yet.
class VRminDirectMode : public IVRDriverDirectModeComponent {
  FrameSender frames;
  struct Set { uint32_t pid; SharedTextureHandle_t handle[3]; ID3D11Texture2D *tex[3]; bool compositor; };
  std::vector<Set> sets;
  // The layers of the frame being submitted and of the previous one: the game's image (the first layer from a game's
  // textures) and the ones after it
  struct Layer { SubmitLayerPerEye_t eye[2]; };
  std::vector<Layer> layers, prevLayers;
  uint64_t presented = 0, lastPresented = 0, lastSent = 0, gameFrames = 0;
  double t0 = now_s(), lastLog = 0, presentSum = 0, overSum = 0;


  Set *find(SharedTextureHandle_t h, int *i) {
    for (Set &st : sets)
      for (*i = 0; *i < 3; (*i)++) if (st.handle[*i] == h) return &st;
    return nullptr;
  }
  // SteamVR's own textures (vrcompositor.exe's: its room, menu and panels)
  static bool is_compositor(uint32_t pid) {
    char path[MAX_PATH] = "";
    DWORD n = MAX_PATH;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p) { QueryFullProcessImageNameA(p, 0, path, &n); CloseHandle(p); }
    return strstr(path, "vrcompositor") != nullptr;
  }

public:
  void CreateSwapTextureSet(uint32_t pid, const SwapTextureSetDesc_t *desc, SwapTextureSet_t *out) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    memset(out, 0, sizeof *out);
    ID3D11Device *dev = frames.device();
    if (!dev) return;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = desc->nWidth; d.Height = desc->nHeight; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = (DXGI_FORMAT)desc->nFormat; d.SampleDesc.Count = desc->nSampleCount ? desc->nSampleCount : 1;
    d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    Set st = {pid, {}, {}, is_compositor(pid)};
    for (int i = 0; i < 3; i++) {
      IDXGIResource *r = nullptr;
      HANDLE h = nullptr;
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &st.tex[i])) || FAILED(st.tex[i]->QueryInterface(__uuidof(IDXGIResource), (void **)&r)) ||
          FAILED(r->GetSharedHandle(&h))) {
        logf("Direct mode: couldn't make a texture for SteamVR (%ux%u, format %u)", d.Width, d.Height, desc->nFormat);
        if (r) r->Release();
        for (int j = 0; j <= i; j++) if (st.tex[j]) st.tex[j]->Release();
        return;
      }
      r->Release();
      st.handle[i] = out->rSharedTextureHandles[i] = (SharedTextureHandle_t)(uintptr_t)h;
    }
    sets.push_back(st);
    if (!st.compositor) {
      static uint32_t lastGame = 0;
      if (pid != lastGame) { lastGame = pid; g_dashboard = true; g_closeMenuFrom = now_s() + 3; g_closeMenuUntil = now_s() + 20; }
    }
    logf("Direct mode: textures for process %u%s: %ux%u, format %u, %u samples", pid, st.compositor ? " (SteamVR's)" : "", d.Width, d.Height,
         desc->nFormat, d.SampleDesc.Count);
  }
  void DestroySwapTextureSet(SharedTextureHandle_t h) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    prevLayers.clear();
    for (size_t i = 0; i < sets.size(); i++)
      for (int j = 0; j < 3; j++)
        if (sets[i].handle[j] == h) {
          for (ID3D11Texture2D *t : sets[i].tex) t->Release();
          sets.erase(sets.begin() + i);
          return;
        }
  }
  void DestroyAllSwapTextureSets(uint32_t pid) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    prevLayers.clear();
    for (size_t i = 0; i < sets.size();)
      if (sets[i].pid == pid) {
        for (ID3D11Texture2D *t : sets[i].tex) t->Release();
        sets.erase(sets.begin() + i);
      } else i++;
  }
  void GetNextSwapTextureSetIndex(SharedTextureHandle_t h[2], uint32_t (*indices)[2]) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    for (int e = 0; e < 2; e++) {
      (*indices)[e] = 0;
      for (Set &st : sets)
        for (int i = 0; i < 3; i++)
          if (st.handle[i] == h[e]) { (*indices)[e] = (i + 1) % 3; }
    }
  }
  void SubmitLayer(const SubmitLayerPerEye_t (&perEye)[2]) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    if (layers.size() < 16) layers.push_back({{perEye[0], perEye[1]}});
  }
  void Present(SharedTextureHandle_t) override {
    std::lock_guard<std::mutex> g(frames.mutex());
    double presentStart = now_s();
    uint64_t n = ++presented;
    // The game's frame is copied one frame later: nothing tells this process when the game's GPU finished drawing it
    // (in Windows SteamVR's sync texture does; in VRmin's Windows it doesn't), and copied right away it sometimes
    // still had the image from 3 frames before
    std::vector<Layer> now;
    now.swap(prevLayers);
    prevLayers.swap(layers);
    // The image: the first layer from a game's textures (SteamVR's own image under it is its background, hidden by the
    // game's), or without a game, SteamVR's own (its room and menu); the layers after it are drawn over it
    int base = -1;
    for (size_t k = 0; k < now.size() && base < 0; k++) {
      int i;
      Set *st = find(now[k].eye[0].hTexture, &i);
      if (st && !st->compositor) base = (int)k;
    }
    if (base < 0 && !now.empty()) {
      int i;
      if (find(now[0].eye[0].hTexture, &i)) base = 0;
    }
    bool go = base >= 0;
    SubmitLayerPerEye_t use[2];
    std::vector<Overlay> over;
    if (go) {
      use[0] = now[base].eye[0];
      use[1] = now[base].eye[1];
      for (size_t k = base + 1; k < now.size(); k++) {
        Overlay o;
        bool ok = true;
        for (int e = 0; e < 2; e++) {
          int i;
          Set *st = find(now[k].eye[e].hTexture, &i);
          if (!st) { ok = false; break; }
          o.tex[e] = st->tex[i];
          const VRTextureBounds_t &tb = now[k].eye[e].bounds;
          o.rect[e][0] = tb.uMin; o.rect[e][1] = tb.vMin; o.rect[e][2] = tb.uMax; o.rect[e][3] = tb.vMax;
        }
        if (ok) over.push_back(o);
      }
    }
    if (go) {
      int i0, i1;
      Set *s0 = find(use[0].hTexture, &i0), *s1 = find(use[1].hTexture, &i1);
      ID3D11Texture2D *src[2] = {s0 ? s0->tex[i0] : nullptr, s1 ? s1->tex[i1] : nullptr};
      if (src[0] && src[1]) {
        D3D11_BOX box[2];
        D3D11_TEXTURE2D_DESC d;
        for (int e = 0; e < 2; e++) {
          src[e]->GetDesc(&d);
          const VRTextureBounds_t &b = use[e].bounds;
          float v0 = std::min(b.vMin, b.vMax), v1 = std::max(b.vMin, b.vMax);
          box[e] = {(UINT)(b.uMin * d.Width + 0.5f), (UINT)(v0 * d.Height + 0.5f), 0, (UINT)(b.uMax * d.Width + 0.5f), (UINT)(v1 * d.Height + 0.5f), 1};
        }
        double dist;
        uint32_t pose = pose_for(use[0].mHmdPose, &dist);
        if (++gameFrames == 1)
          logf("Game's first frame: %ux%u per eye, bounds u %.2f-%.2f v %.2f-%.2f, format %d, Quest pose %u (difference %.4f), %zu layers over it",
               box[0].right - box[0].left, box[0].bottom - box[0].top, use[0].bounds.uMin, use[0].bounds.uMax, use[0].bounds.vMin,
               use[0].bounds.vMax, (int)d.Format, pose, dist, over.size());
        // A game image upside down (its bounds go from bottom to top, like Secret Shop's): drawn flipped by the shader
        // instead of copied
        bool flipped = use[0].bounds.vMin > use[0].bounds.vMax || use[0].bounds.uMin > use[0].bounds.uMax;
        if (flipped) {
          Overlay b;
          b.opaque = true;
          for (int e = 0; e < 2; e++) {
            b.tex[e] = src[e];
            const VRTextureBounds_t &tb = use[e].bounds;
            b.rect[e][0] = tb.uMin; b.rect[e][1] = tb.vMin; b.rect[e][2] = tb.uMax; b.rect[e][3] = tb.vMax;
          }
          over.insert(over.begin(), b);
        }
        frames.copy(src, box, typeless(d.Format), pose, over, flipped);
        overSum += over.size();
      }
    }
    double t = now_s();
    presentSum += t - presentStart;
    if (t - lastLog > 5) {
      double dt = t - (lastLog ? lastLog : t0), frames_n = (double)(n - lastPresented);
      logf("SteamVR: %.0f frames/s, %.0f sent to VRmin Host (%llu dropped so far) · driver %.2f ms per frame, %.1f layers "
           "over the game · vibrations %u", frames_n / dt, (frames.sent - lastSent) / dt,
           (unsigned long long)frames.dropped.load(), frames_n ? presentSum * 1000 / frames_n : 0.0,
           frames_n ? overSum / frames_n : 0.0, g_haptics.exchange(0));
      lastLog = t;
      lastPresented = n;
      lastSent = frames.sent;
      presentSum = 0;
      overSum = 0;
    }
  }
  // After Present: VRmin Host is told about the frame, then this waits for the headset's next vsync
  int64_t nextNs=0, lastPeriod=0;
  void PostPresent(const Throttling_t *) override {
    { std::lock_guard<std::mutex> g(frames.mutex()); frames.finish(); }
    const int64_t period = 1000000000LL / (int)HZ.load();
    int64_t now = (int64_t)(now_s()*1e9);
    VrDisplayClock clock;
    { std::lock_guard<std::mutex> g(g_trackLock); clock=g_clock; }
    if(lastPeriod!=period || now-nextNs>period*2 || !clock.period) {
      const int64_t base=(int64_t)(t0*1e9);
      nextNs=base+((now-base)/period+1)*period;
    } else {
      nextNs+=period;
      while(nextNs<=now) nextNs+=period;
    }
    lastPeriod=period;
    nextNs=vr_clock_deadline(&clock,now,nextNs,period);
    while ((now=(int64_t)(now_s()*1e9)) < nextNs)
      Sleep((DWORD)std::max<int64_t>(0,(nextNs-now)/1000000-1));
  }
};

class VRminHmd : public ITrackedDeviceServerDriver {
  VRminDisplay display;
  VRminDirectMode directMode;
  VRInputComponentHandle_t proximity = 0;
public:
  uint32_t id = k_unTrackedDeviceIndexInvalid;
  EVRInitError Activate(uint32_t objectId) override {
    id = objectId;
    PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
    VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, "VRmin");
    VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "VRmin");
    VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "vrmin");
    VRProperties()->SetStringProperty(c, Prop_RenderModelName_String, "generic_hmd");
    VRProperties()->SetFloatProperty(c, Prop_UserIpdMeters_Float, IPD);
    VRProperties()->SetFloatProperty(c, Prop_UserHeadToEyeDepthMeters_Float, 0.f);
    VRProperties()->SetFloatProperty(c, Prop_DisplayFrequency_Float, HZ.load());
    // The Quest's rates, and that the rate can change with SteamVR open (when VRmin Host asks for another one)
    VRProperties()->SetBoolProperty(c, Prop_DisplaySupportsMultipleFramerates_Bool, true);
    VRProperties()->SetBoolProperty(c, Prop_DisplaySupportsRuntimeFramerateChange_Bool, true);
    set_rates(c);
    VRProperties()->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, 0.011f);
    VRProperties()->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, UNIVERSE);
    VRProperties()->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
    VRProperties()->SetBoolProperty(c, Prop_DisplayDebugMode_Bool, false);
    VRProperties()->SetBoolProperty(c, Prop_HasDisplayComponent_Bool, true);
    VRProperties()->SetBoolProperty(c, Prop_HasDriverDirectModeComponent_Bool, true);
    VRProperties()->SetStringProperty(c, Prop_DriverProvidedChaperoneJson_String, CHAPERONE_JSON);
    VRProperties()->SetBoolProperty(c, Prop_DriverProvidedChaperoneVisibility_Bool, false);
    VRProperties()->SetInt32Property(c, Prop_ExpectedControllerCount_Int32, 2);
    // Its inputs, like a Rift's (SteamVR's own Oculus profile): without a profile the games' input didn't load (they
    // waited for the headset's inputs and gave up, and the controllers didn't work or show)
    VRProperties()->SetStringProperty(c, Prop_InputProfilePath_String, "{oculus}/input/rift_profile.json");
    // The headset is on (the Quest only sends poses while it's worn): SteamVR looks for /proximity
    VRProperties()->SetBoolProperty(c, Prop_ContainsProximitySensor_Bool, true);
    VRDriverInput()->CreateBooleanComponent(c, "/proximity", &proximity);
    VRDriverInput()->UpdateBooleanComponent(proximity, true, 0);
    logf("Headset activated (device %u): %ux%u per eye, %.0f Hz", id, EYE_W, EYE_H, HZ.load());
    return VRInitError_None;
  }
  // The rates SteamVR accepts: the Quest's, and the current one if the Quest doesn't have it (half of one, for frame
  // generation)
  static void set_rates(PropertyContainerHandle_t c) {
    std::vector<float> rates(std::begin(RATES), std::end(RATES));
    if (std::find(rates.begin(), rates.end(), HZ.load()) == rates.end()) rates.insert(rates.begin(), HZ.load());
    VRProperties()->SetProperty(c, Prop_DisplayAvailableFrameRates_Float_Array, rates.data(), (uint32_t)(rates.size() * sizeof(float)), k_unFloatPropertyTag);
  }
  // VRmin Host asked for another rate (its quality settings, or frame generation: the game draws half the frames):
  // SteamVR switches to it without closing, and the frames go to VRmin Host at that rate
  void applyRate(int fps) {
    if (id == k_unTrackedDeviceIndexInvalid || fps <= 0 || (float)fps == HZ.load()) return;
    logf("Rate: %.0f Hz -> %d Hz (asked by VRmin Host)", HZ.load(), fps);
    HZ = (float)fps;
    PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
    set_rates(c);
    VRProperties()->SetFloatProperty(c, Prop_DisplayFrequency_Float, (float)fps);
  }
  void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }
  void EnterStandby() override {}
  void *GetComponent(const char *name) override {
    if (!strcmp(name, IVRDisplayComponent_Version)) return &display;   // (see VRminDisplay)
    if (!strcmp(name, IVRDriverDirectModeComponent_Version)) return &directMode;
    return nullptr;
  }
  void DebugRequest(const char *, char *buf, uint32_t size) override { if (size) buf[0] = 0; }
  DriverPose_t GetPose() override { return pose_at(0, 1.6, 0); }
  // The head: between the two eyes, turned like them
  void update(const Track &t) {
    if (id == k_unTrackedDeviceIndexInvalid) return;
    DriverPose_t p = t.valid ? pose_at((t.eye[0][0] + t.eye[1][0]) / 2, (t.eye[0][1] + t.eye[1][1]) / 2, (t.eye[0][2] + t.eye[1][2]) / 2, t.eye[0] + 3)
                             : GetPose();
    // (without velocity: with it SteamVR moves the head ahead by itself, the frames no longer match a pose the Quest
    // sent, and the headset corrects with the wrong one: the image shakes when you move your head)
    if (t.valid) remember_head(t.id, p);
    VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof p);
  }
};

// ---- the hand's skeleton (SteamVR's 31 bones) from the Quest's 26 OpenXR joints ----
// SteamVR wants each bone relative to its parent, in its own axes for each bone (different for each hand); the wrist and
// the 5 «aux» bones relative to the device's pose. Which axes go where is ALVR's conversion (MIT, see
// mac/app/recursos/LICENCIAS_DE_TERCEROS.md).
struct Q { double x, y, z, w; };
static Q qmul(const Q &a, const Q &b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static Q qconj(const Q &a) { return {-a.x, -a.y, -a.z, a.w}; }
static void qrot(const Q &q, const double v[3], double out[3]) {
  Q r = qmul(qmul(q, {v[0], v[1], v[2], 0}), qconj(q));
  out[0] = r.x; out[1] = r.y; out[2] = r.z;
}
struct BonePose { Q q; double p[3]; };
static VRBoneTransform_t bone(const BonePose &b) {
  VRBoneTransform_t t;
  t.position = {{(float)b.p[0], (float)b.p[1], (float)b.p[2], 1.f}};
  t.orientation = {(float)b.q.w, (float)b.q.x, (float)b.q.y, (float)b.q.z};
  return t;
}
// dev: the device's pose (x y z, x y z w), as SteamVR has it
static void hand_skeleton(bool left, const double dev[7], const float j[26][7], VRBoneTransform_t out[31]) {
  BonePose g[26];
  for (int i = 0; i < 26; i++) g[i] = {{j[i][3], j[i][4], j[i][5], j[i][6]}, {j[i][0], j[i][1], j[i][2]}};
  const Q devQ = {dev[3], dev[4], dev[5], dev[6]}, devInv = qconj(devQ);
  // (rotations: ALVR's Euler angles as quaternions)
  const Q wristFix = {0.5, -0.5, 0.5, 0.5};                                   // YXZ (-90°, 90°, 0)
  const Q rootFix = left ? Q{0.7071068, 0.7071068, 0, 0} : Q{0.7071068, -0.7071068, 0, 0};   // XZY (180°, ∓90°, 0)
  const Q auxFix = left ? Q{0.5, -0.5, 0.5, 0.5} : Q{-0.5, 0.5, 0.5, 0.5};    // YXZ (∓90°, ±90°, 0)
  auto fromDevice = [&](const BonePose &b) {   // a joint relative to the device
    BonePose r;
    r.q = qmul(qmul(devInv, b.q), rootFix);
    double d[3] = {b.p[0] - dev[0], b.p[1] - dev[1], b.p[2] - dev[2]};
    qrot(devInv, d, r.p);
    return r;
  };
  auto local = [&](const BonePose &parent, const BonePose &cur) {   // a joint relative to its parent, in SteamVR's axes
    const Q pinv = qconj(parent.q), o = qmul(pinv, cur.q);
    double d[3] = {cur.p[0] - parent.p[0], cur.p[1] - parent.p[1], cur.p[2] - parent.p[2]}, p[3];
    qrot(pinv, d, p);
    BonePose r;
    if (left) { r.q = {-o.z, -o.y, -o.x, o.w}; r.p[0] = -p[2]; r.p[1] = -p[1]; r.p[2] = -p[0]; }
    else { r.q = {o.z, o.y, -o.x, o.w}; r.p[0] = p[2]; r.p[1] = p[1]; r.p[2] = -p[0]; }
    return r;
  };
  const BonePose wrist = {qmul(g[1].q, wristFix), {g[1].p[0], g[1].p[1], g[1].p[2]}};
  out[0] = bone({{0, 0, 0, 1}, {0, 0, 0}});   // (the root: the device itself)
  out[1] = bone(fromDevice(g[1]));
  // thumb (2-5) from the wrist; each other finger (index 6-10, middle 11-15, ring 16-20, little 21-25) from the wrist
  // through its metacarpal to its tip
  for (int f = 0; f < 5; f++) {
    const int first = f == 0 ? 2 : 6 + (f - 1) * 5, last = f == 0 ? 5 : first + 4;
    out[first] = bone(local(wrist, g[first]));
    for (int i = first + 1; i <= last; i++) out[i] = bone(local(g[i - 1], g[i]));
  }
  // aux bones: the last joint of each finger, relative to the device
  const int aux[5] = {4, 9, 14, 19, 24};
  for (int f = 0; f < 5; f++) {
    BonePose b = fromDevice(g[aux[f]]);
    b.q = qmul(b.q, auxFix);
    out[26 + f] = bone(b);
  }
}

// ---- controllers (Touch, so SteamVR uses Valve's Touch bindings for each game) ----
// Each hand has two devices: the Touch controller, and «the hand» (the same Touch controller, with the skeleton of
// your fingers) that takes its place while the Quest follows that hand without a controller, with real SteamVR. Only
// one of the two is connected at a time (like ALVR's separate hand trackers).
class VRminController : public ITrackedDeviceServerDriver {
  bool left, hand;
  bool handLogged = false;
  Motion motion;
  VRInputComponentHandle_t skeleton = 0;
  VRInputComponentHandle_t joyX = 0, joyY = 0, joyClick = 0, joyTouch = 0, trigger = 0, triggerClick = 0, triggerTouch = 0,
                           grip = 0, gripTouch = 0, lower = 0, lowerTouch = 0, upper = 0, upperTouch = 0, system = 0,
                           tsX = 0, tsY = 0, tsClick = 0, tsTouch = 0;
public:
  VRInputComponentHandle_t haptic = 0;
  bool isLeft() const { return left; }
  double takePeak() { double v = motion.peak; motion.peak = 0; return v; }   // (for the log)
  uint32_t id = k_unTrackedDeviceIndexInvalid;
  VRminController(bool l, bool h) : left(l), hand(h) {}
  EVRInitError Activate(uint32_t objectId) override {
    PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(objectId);
    // (like SteamVR's own Touch for Quest 2: {oculus}/input/touch_profile.json's simulation_settings, which older games
    //  that use SteamVR's legacy input read: buttons, axes, model)
    VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, left ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)");
    const char *serial = hand ? (left ? "VRMIN-HAND-LEFT" : "VRMIN-HAND-RIGHT") : (left ? "VRMIN-LEFT" : "VRMIN-RIGHT");
    VRProperties()->SetStringProperty(c, Prop_SerialNumber_String, serial);
    VRProperties()->SetStringProperty(c, Prop_RegisteredDeviceType_String, hand ? (left ? "oculus/VRMIN_Hand_Left" : "oculus/VRMIN_Hand_Right")
                                                                                : (left ? "oculus/VRMIN_Controller_Left" : "oculus/VRMIN_Controller_Right"));
    VRProperties()->SetStringProperty(c, Prop_AttachedDeviceId_String, serial);
    VRProperties()->SetUint64Property(c, Prop_SupportedButtons_Uint64, (1ull << k_EButton_System) | (1ull << k_EButton_ApplicationMenu) | (1ull << k_EButton_Grip) |
                                                                         (1ull << k_EButton_A) | (1ull << k_EButton_SteamVR_Touchpad) | (1ull << k_EButton_SteamVR_Trigger) |
                                                                         (1ull << k_EButton_Axis2));
    VRProperties()->SetInt32Property(c, Prop_Axis0Type_Int32, k_eControllerAxis_Joystick);
    VRProperties()->SetInt32Property(c, Prop_Axis1Type_Int32, k_eControllerAxis_Trigger);
    VRProperties()->SetInt32Property(c, Prop_Axis2Type_Int32, k_eControllerAxis_Trigger);
    VRProperties()->SetBoolProperty(c, Prop_DeviceIsWireless_Bool, true);
    VRProperties()->SetBoolProperty(c, Prop_DeviceProvidesBatteryStatus_Bool, false);
    VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "Oculus");
    VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "oculus");
    // (the same controllers as the Quest's, from SteamVR's own models: oculus_quest2/quest_plus/quest_pro_controller_*)
    std::string model = std::string("oculus_") + (!strcmp(g_cfgCtl, "plus") ? "quest_plus" : !strcmp(g_cfgCtl, "pro") ? "quest_pro" : "quest2") +
                        (left ? "_controller_left" : "_controller_right");
    VRProperties()->SetStringProperty(c, Prop_RenderModelName_String, model.c_str());
    VRProperties()->SetStringProperty(c, Prop_ControllerType_String, "oculus_touch");
    VRProperties()->SetStringProperty(c, Prop_InputProfilePath_String, "{oculus}/input/touch_profile.json");
    VRProperties()->SetInt32Property(c, Prop_ControllerRoleHint_Int32, left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
    VRProperties()->SetInt32Property(c, Prop_DeviceClass_Int32, TrackedDeviceClass_Controller);
    VRProperties()->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, UNIVERSE);
    // The inputs of {oculus}/input/touch_profile.json (A and B on the right, X and Y on the left)
    IVRDriverInput *in = VRDriverInput();
    in->CreateScalarComponent(c, "/input/joystick/x", &joyX, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
    in->CreateScalarComponent(c, "/input/joystick/y", &joyY, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
    in->CreateBooleanComponent(c, "/input/joystick/click", &joyClick);
    in->CreateBooleanComponent(c, "/input/joystick/touch", &joyTouch);
    // (the same stick as «thumbstick»: some games' Touch bindings use that name, like Aircar's, and their stick did nothing)
    in->CreateScalarComponent(c, "/input/thumbstick/x", &tsX, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
    in->CreateScalarComponent(c, "/input/thumbstick/y", &tsY, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
    in->CreateBooleanComponent(c, "/input/thumbstick/click", &tsClick);
    in->CreateBooleanComponent(c, "/input/thumbstick/touch", &tsTouch);
    in->CreateScalarComponent(c, "/input/trigger/value", &trigger, VRScalarType_Absolute, VRScalarUnits_NormalizedOneSided);
    in->CreateBooleanComponent(c, "/input/trigger/click", &triggerClick);
    in->CreateBooleanComponent(c, "/input/trigger/touch", &triggerTouch);
    in->CreateScalarComponent(c, "/input/grip/value", &grip, VRScalarType_Absolute, VRScalarUnits_NormalizedOneSided);
    in->CreateBooleanComponent(c, "/input/grip/touch", &gripTouch);
    in->CreateBooleanComponent(c, left ? "/input/x/click" : "/input/a/click", &lower);
    in->CreateBooleanComponent(c, left ? "/input/x/touch" : "/input/a/touch", &lowerTouch);
    in->CreateBooleanComponent(c, left ? "/input/y/click" : "/input/b/click", &upper);
    in->CreateBooleanComponent(c, left ? "/input/y/touch" : "/input/b/touch", &upperTouch);
    if (left) in->CreateBooleanComponent(c, "/input/system/click", &system);   // (the Quest's menu button)
    in->CreateHapticComponent(c, "/output/haptic", &haptic);
    // The hand: the skeleton of your fingers, relative to this device's pose (as SteamVR has it, the «raw» one)
    if (hand)
      in->CreateSkeletonComponent(c, left ? "/input/skeleton/left" : "/input/skeleton/right", left ? "/skeleton/hand/left" : "/skeleton/hand/right",
                                  "/pose/raw", VRSkeletalTracking_Full, nullptr, 0, &skeleton);
    id = objectId;   // (after its inputs: from here on the pose thread updates it)
    logf("%s %s activated (device %u)", left ? "Left" : "Right", hand ? "hand (fingers)" : "controller", id);
    return VRInitError_None;
  }
  void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }
  void EnterStandby() override {}
  void *GetComponent(const char *) override { return nullptr; }
  void DebugRequest(const char *, char *buf, uint32_t size) override { if (size) buf[0] = 0; }
  DriverPose_t GetPose() override { return pose_at(left ? -0.2 : 0.2, 1.2, -0.3); }
  // The controller where the Quest's is, and its buttons. SteamVR wants the controller's own origin, as Oculus's
  // driver gives it: games find the hand from there with the render model's components. The Quest gives its grip
  // pose, which in SteamVR's Quest 2 model is the component «openxr_grip»: 20.6° about x and (±0.007, -0.0018,
  // 0.1019) m from the origin. So origin = grip × (that)⁻¹.
  static void raw_from_grip(const double *g, bool left, double out[7]) {
    const double a = -20.6 * 3.14159265358979 / 180 / 2, cx = std::sin(a), cw = std::cos(a);   // (rotation about x, inverted)
    const double qx = g[3], qy = g[4], qz = g[5], qw = g[6];
    // raw rotation = grip rotation × inverse(local rotation)
    double rx = qw * cx + qx * cw, ry = qy * cw + qz * cx, rz = qz * cw - qy * cx, rw = qw * cw - qx * cx;
    // raw position = grip position - raw rotation applied to the local offset
    const double o[3] = {left ? 0.007 : -0.007, -0.00182941, 0.1019482};
    double tx = 2 * (ry * o[2] - rz * o[1]), ty = 2 * (rz * o[0] - rx * o[2]), tz = 2 * (rx * o[1] - ry * o[0]);
    double v[3] = {o[0] + rw * tx + (ry * tz - rz * ty), o[1] + rw * ty + (rz * tx - rx * tz), o[2] + rw * tz + (rx * ty - ry * tx)};
    out[0] = g[0] - v[0]; out[1] = g[1] - v[1]; out[2] = g[2] - v[2];
    out[3] = rx; out[4] = ry; out[5] = rz; out[6] = rw;
  }
  void update(const Track &t) {
    if (id == k_unTrackedDeviceIndexInvalid) return;
    int h = left ? 0 : 1;
    DriverPose_t p;
    double raw[7];
    // Hand followed with its fingers: the hand is connected and the controller isn't; otherwise the other way round
    const bool fingers = t.valid && t.handValid[h] && t.hj[h];
    if (hand != fingers) {
      p = GetPose(); p.poseIsValid = false; p.deviceIsConnected = false; p.result = TrackingResult_Uninitialized;
      motion.reset();
      VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof p);
      return;
    }
    if (!t.valid) p = GetPose();
    else if (t.handValid[h]) {
      raw_from_grip(t.grip[h], left, raw);
      p = pose_at(raw[0], raw[1], raw[2], raw + 3);
      motion.update(t.id, raw, t.tms > 0 ? t.tms / 1000 : now_s());
      motion.apply(p);
    }
    else { p = GetPose(); p.poseIsValid = false; p.result = TrackingResult_Running_OutOfRange; }   // (put down or out of sight)
    if (!t.valid || !t.handValid[h]) motion.reset();
    VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof p);
    if (!t.valid) return;
    if (hand) {
      VRBoneTransform_t bones[31];
      hand_skeleton(left, raw, t.joint[h], bones);
      VRDriverInput()->UpdateSkeletonComponent(skeleton, VRSkeletalMotionRange_WithController, bones, 31);
      VRDriverInput()->UpdateSkeletonComponent(skeleton, VRSkeletalMotionRange_WithoutController, bones, 31);
      if (!handLogged) { handLogged = true; logf("%s hand: fingers followed", left ? "Left" : "Right"); }
    }
    const float *v = t.in[h];
    IVRDriverInput *in = VRDriverInput();
    in->UpdateScalarComponent(joyX, v[IN_TX], 0);
    in->UpdateScalarComponent(joyY, v[IN_TY], 0);
    in->UpdateBooleanComponent(joyClick, v[IN_TCLICK] > 0.5f, 0);
    in->UpdateBooleanComponent(joyTouch, v[IN_THTOUCH] > 0.5f, 0);
    in->UpdateScalarComponent(tsX, v[IN_TX], 0);
    in->UpdateScalarComponent(tsY, v[IN_TY], 0);
    in->UpdateBooleanComponent(tsClick, v[IN_TCLICK] > 0.5f, 0);
    in->UpdateBooleanComponent(tsTouch, v[IN_THTOUCH] > 0.5f, 0);
    in->UpdateScalarComponent(trigger, v[IN_TRIGGER], 0);
    in->UpdateBooleanComponent(triggerClick, v[IN_TRIGGER] > 0.9f, 0);
    in->UpdateBooleanComponent(triggerTouch, v[IN_TTOUCH] > 0.5f || v[IN_TRIGGER] > 0.05f, 0);
    in->UpdateScalarComponent(grip, v[IN_SQUEEZE], 0);
    in->UpdateBooleanComponent(gripTouch, v[IN_SQUEEZE] > 0.05f, 0);
    in->UpdateBooleanComponent(lower, v[IN_A] > 0.5f, 0);
    in->UpdateBooleanComponent(lowerTouch, v[IN_ATOUCH] > 0.5f || v[IN_A] > 0.5f, 0);
    in->UpdateBooleanComponent(upper, v[IN_B] > 0.5f, 0);
    in->UpdateBooleanComponent(upperTouch, v[IN_BTOUCH] > 0.5f || v[IN_B] > 0.5f, 0);
    if (left) in->UpdateBooleanComponent(system, v[IN_MENU] > 0.5f || now_s() < g_systemPressUntil, 0);
  }
};

// ---- the driver ----
class VRminProvider : public IServerTrackedDeviceProvider {
  VRminHmd hmd;
  VRminController leftHand{true, false}, rightHand{false, false}, leftFingers{true, true}, rightFingers{false, true};
  HostControl host;
  std::atomic<bool> running{false};
  std::thread poses;
  bool hapticLogged = false;
#ifdef VRMIN_WINDOWS
  HANDLE exitRequest = nullptr;
#endif
public:
  EVRInitError Init(IVRDriverContext *ctx) override {
#ifdef VRMIN_WINDOWS
    HANDLE ready = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\VRminSteamVRReady");
    if (!ready) return VRInitError_Init_HmdNotFound;
    bool enabled = WaitForSingleObject(ready, 0) == WAIT_OBJECT_0;
    CloseHandle(ready);
    if (!enabled) return VRInitError_Init_HmdNotFound;
#endif
    VR_INIT_SERVER_DRIVER_CONTEXT(ctx);
    logf("VRmin driver for SteamVR starting");
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    host.start();
    wait_display();
    if (!VRServerDriverHost()->TrackedDeviceAdded("VRMIN-HMD", TrackedDeviceClass_HMD, &hmd)) logf("SteamVR didn't take the headset");
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-LEFT", TrackedDeviceClass_Controller, &leftHand);
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-RIGHT", TrackedDeviceClass_Controller, &rightHand);
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-HAND-LEFT", TrackedDeviceClass_Controller, &leftFingers);
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-HAND-RIGHT", TrackedDeviceClass_Controller, &rightFingers);
#ifdef VRMIN_WINDOWS
    exitRequest = CreateEventW(nullptr,FALSE,FALSE,L"Local\\VRminSteamVRExit");
#endif
    running = true;
    // Each new pose from the Quest goes to SteamVR (without the Quest: every 11 ms, the fixed ones)
    poses = std::thread([this] {
      uint32_t last = 0;
      double sentAt = 0, newAt = 0;
      while (running) {
        Track t;
        { std::lock_guard<std::mutex> g(g_trackLock); t = g_track; }
        double now = now_s();
        if (t.id != last || now - sentAt > 0.011) {
          if (t.id != last) {
            if (!last) logf("First pose from the Quest (%u)", t.id);
            last = t.id;
            newAt = now;
          } else if (now - newAt > 0.5) t.valid = false;   // (no poses: the Quest isn't there)
          sentAt = now;
          hmd.update(t);
          leftHand.update(t);
          rightHand.update(t);
          leftFingers.update(t);
          rightFingers.update(t);
          // (every 2 s with the hands moving: how fast they went, to check the velocity the games get)
          static double logAt = 0;
          if (now - logAt > 2) {
            logAt = now;
            double l = leftHand.takePeak(), r = rightHand.takePeak();
            if (l > 0.05 || r > 0.05) logf("Hands: fastest %.2f m/s left, %.2f m/s right", l, r);
          }
        }
        Sleep(1);
      }
    });
    return VRInitError_None;
  }
  void Cleanup() override {
    running = false;
    if (poses.joinable()) poses.join();
#ifdef VRMIN_WINDOWS
    if (exitRequest) { CloseHandle(exitRequest); exitRequest=nullptr; }
#endif
    host.stop();
    logf("VRmin driver stopping");
    VR_CLEANUP_SERVER_DRIVER_CONTEXT();
  }
  const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }
  void RunFrame() override {
#ifdef VRMIN_WINDOWS
    if (exitRequest && WaitForSingleObject(exitRequest,0)==WAIT_OBJECT_0) {
      VREvent_Data_t data{};
      VRServerDriverHost()->VendorSpecificEvent(k_unTrackedDeviceIndex_Hmd,VREvent_DriverRequestedQuit,data,0);
    }
#endif
    hmd.applyRate(g_cfgFps);
    VREvent_t e;
    while (VRServerDriverHost()->PollNextEvent(&e, sizeof e)) {
      // A game's vibration: to the Quest's controller, through VRmin Host (the same message as VRmin's OpenXR runtime)
      if (e.eventType == VREvent_Input_HapticVibration) {
        const VREvent_HapticVibration_t &h = e.data.hapticVibration;
        for (VRminController *c : {&leftHand, &rightHand, &leftFingers, &rightFingers})
          if (c->haptic && h.componentHandle == c->haptic) {
            char m[128];
            // (no duration: the shortest vibration the controller can do, as OpenXR's XR_MIN_HAPTIC_DURATION, which
            //  the Quest gets as -1; with 0 ms nothing vibrated)
            double ms = h.fDurationSeconds > 0 ? h.fDurationSeconds * 1000.0 : -1.0;
            // (SteamVR passes 1 Hz when the game doesn't say which frequency: as the Quest's own, 0 = unspecified;
            //  1 Hz is a vibration too slow to feel)
            float freq = h.fFrequency >= 40.f ? h.fFrequency : 0.f;
            int n = snprintf(m, sizeof m, "{\"type\":\"haptic\",\"hand\":%d,\"dur\":%.1f,\"amp\":%.3f,\"freq\":%.1f}", c->isLeft() ? 0 : 1,
                             ms, h.fAmplitude, freq);
            host.send(14, m, (uint32_t)n);
            if (g_haptics++ == 0 && !hapticLogged) {
              hapticLogged = true;
              logf("First vibration: %s", m);
            }
          }
        continue;
      }
      if (e.eventType == VREvent_DashboardActivated && !g_dashboard.exchange(true)) logf("SteamVR's menu opened");
      if (e.eventType == VREvent_DashboardDeactivated && g_dashboard.exchange(false)) logf("SteamVR's menu closed");
    }
    const double t = now_s();
    if (g_closeMenuFrom > 0 && t >= g_closeMenuFrom && t < g_closeMenuUntil && g_dashboard && t >= g_systemPressUntil + 1) {
      // (and again if SteamVR opens it by itself while the game starts, within its first 20 s)
      g_dashboard = false;
      g_systemPressUntil = t + 0.15;
      logf("The game started: closing SteamVR's menu (as «Resume»)");
    }
  }
  bool ShouldBlockStandbyMode() override { return false; }
  void EnterStandby() override {}
  void LeaveStandby() override {}
};

static VRminProvider g_provider;

extern "C" __declspec(dllexport) void *HmdDriverFactory(const char *interfaceName, int *returnCode) {
  if (!strcmp(interfaceName, IServerTrackedDeviceProvider_Version)) return &g_provider;
  if (returnCode) *returnCode = VRInitError_Init_InterfaceNotFound;
  return nullptr;
}
