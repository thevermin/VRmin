// Half-Life: Alyx for Linux ARM64 <-> VRmin Host.
//
// The game (alyx_host, see build.sh) shares a file with us: it reads the headset and the controllers from there and
// leaves each finished pair of eyes there. VRmin Host's renderer takes frames from any program over its game port
// (9002) and a shared file of its own (VRS1), which is what mac/steamvr/driver_vrmin.cpp does for SteamVR. This program
// is in the middle: poses one way, frames the other. No graphics API, no copies beyond one memcpy per frame.
//
//   puente <shared file of the game> <folder for the session>
//
// In the session folder it leaves «pantalla» (width height fps: the size VRmin Host wants for an eye) once VRmin Host
// answered, and «visor» once the headset's first pose arrived. vr_verantyx_tangents.txt, beside the shared file, keeps
// the headset's field of view for when the game starts before the headset.
//
// While the game loads, what you see is its own loading room with its map (and «pull the trigger»), which in SteamVR is
// drawn by another program of the game. Here VeRantyx's does it (MoltenVRBridge/loading), with the game's own files:
//   VRMIN_LOADING=<libalyxloading.dylib>  VRMIN_LOADING_GAME=<the game's hlvr folder>
//   VERANTYX_NATIVE_LOADING_FILE, VERANTYX_NATIVE_STAGE_FILE  (where the game says what to show)
// «carga», in the session folder, says it is ready. The fingers of hands without controllers go to VRMIN_FINGERS (read
// in ../steamvr/input.cpp).
#include <arpa/inet.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

// ---- the game's file (VeRantyx, NativeARM/vrruntime/vr_runtime.h) ----
#pragma pack(push, 1)
struct alignas(8) SharedFrame {
  uint32_t sequence, width, height, format;   // both eyes side by side; 28 RGBA, 87 BGRA
  float head[16];
  double stamp;                               // the one of the pose it was drawn with
};
struct alignas(8) SharedHands {
  float head[16], hand[2][16];
  uint8_t tracked[2], trigger[2];
  uint32_t rightButtons, leftButtons;
  float rightStick[2], leftStick[2], rightVelocity[3], leftVelocity[3];
  double stamp;
  float tangents[2][4];
  uint8_t grip[2], headTracked;
  float angular[2][3];
  uint8_t velocityValid;
};
#pragma pack(pop)
struct Header { volatile int32_t ready, texture, request, ack, source, poseSequence; uint32_t padding[10]; };
static_assert(sizeof(SharedFrame) == 88 && sizeof(SharedHands) == 312 && sizeof(Header) == 64, "layout");
static const size_t PIXELS = 4096ull * 4096 * 8, BLOCK = sizeof(SharedFrame) + PIXELS, HANDS = sizeof(Header) + BLOCK * 2,
                    MAP_SIZE = HANDS + sizeof(SharedHands) + 1024, EXTRAS = HANDS + 384, HAPTICS = HANDS + 400;
struct Extras { uint32_t magic; float ipd; };
struct Haptic { uint32_t sequence; float seconds, frequency, amplitude; };
enum { B_PRIMARY = 1, B_SECONDARY = 2, B_CLICK = 4, B_STICK = 8, B_MENU = 16, B_TRIGGER = 32, B_PRIMARY_T = 64, B_SECONDARY_T = 128 };

// ---- VRmin Host ----
static const uint32_t VRS1 = 0x31535256;
struct Vrs1 { volatile uint32_t magic, nonce, ack, slots, slotSize, reserved[3]; volatile int32_t state[3]; };
enum { IN_TRIGGER, IN_SQUEEZE, IN_TX, IN_TY, IN_TCLICK, IN_A, IN_B, IN_TTOUCH, IN_THTOUCH, IN_ATOUCH, IN_BTOUCH, IN_MENU, IN_COUNT };

struct Fingers { uint32_t sequence, followed[2]; float device[2][7], joint[2][26][7]; };   // (x y z, and the rotation x y z w)

static volatile sig_atomic_t g_quit;
static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static int connect_host(int port) {
  int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  sockaddr_in a = {};
  a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (s < 0 || connect(s, (sockaddr *)&a, sizeof a) != 0) { if (s >= 0) close(s); return -1; }
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  fcntl(s, F_SETFD, FD_CLOEXEC);
  return s;
}
static bool send_packet(int s, uint8_t type, const void *data, uint32_t n) {
  std::vector<uint8_t> p(5 + n);
  uint32_t len = htonl(1 + n);
  memcpy(p.data(), &len, 4); p[4] = type; memcpy(p.data() + 5, data, n);
  for (size_t at = 0; at < p.size();) {
    ssize_t r = send(s, p.data() + at, p.size() - at, 0);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return false;
    at += r;
  }
  return true;
}
static void write_file(const std::string &path, const std::string &text) {
  std::string t = path + ".new";
  if (FILE *f = fopen(t.c_str(), "w")) { fputs(text.c_str(), f); fclose(f); rename(t.c_str(), path.c_str()); }
}

struct Pose { double p[3], q[4]; };   // (rotation x y z w)
static void matrix(const Pose &a, float *m) {   // by columns
  double x = a.q[0], y = a.q[1], z = a.q[2], w = a.q[3];
  double r[16] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
                  2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
                  2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0, a.p[0], a.p[1], a.p[2], 1};
  for (int i = 0; i < 16; i++) m[i] = (float)r[i];
}

// The Quest gives the hand's grip, in the palm. Games made for SteamVR expect the controller's own origin, as Oculus's
// driver gives it, 10 cm and 20.6° away, and find the hand from there: with the grip in its place, turning the wrist
// swung the hand around a far point. (The same numbers as raw_from_grip in mac/steamvr/driver_vrmin.cpp.)
static Pose origin_from_grip(const Pose &g, bool left) {
  const double a = -20.6 * M_PI / 180 / 2, cx = std::sin(a), cw = std::cos(a), o[3] = {left ? 0.007 : -0.007, -0.00182941, 0.1019482};
  const double *q = g.q;
  Pose r = {{}, {q[3] * cx + q[0] * cw, q[1] * cw + q[2] * cx, q[2] * cw - q[1] * cx, q[3] * cw - q[0] * cx}};
  float m[16];
  matrix(r, m);
  for (int i = 0; i < 3; i++) r.p[i] = g.p[i] - (m[i] * o[0] + m[4 + i] * o[1] + m[8 + i] * o[2]);
  return r;
}

// The loading room, drawn by libalyxloading.dylib on its own thread: 24 images a second, and the Quest turns them with you
struct Loading {
  void *(*create)(const char *, const char *, const char *) = nullptr;
  void (*destroy)(void *) = nullptr;
  uint32_t (*draw)(void *, const float *, const float *, float, double, double, uint8_t *, size_t, float *, double *) = nullptr;
  int32_t (*resize)(void *, int32_t, int32_t) = nullptr;
  void *room = nullptr;
  uint32_t width = 0, height = 0, last = 0;
  bool showing = false;
  std::vector<uint8_t> pixels;

  void open(const std::string &dir) {
    const char *library = getenv("VRMIN_LOADING");
    void *l = library ? dlopen(library, RTLD_NOW | RTLD_LOCAL) : nullptr;
    if (!l) { if (library) printf("Loading room: %s\n", dlerror()); return; }
    *(void **)&create = dlsym(l, "alyx_loading_create"); *(void **)&destroy = dlsym(l, "alyx_loading_destroy");
    *(void **)&draw = dlsym(l, "alyx_loading_frame"); *(void **)&resize = dlsym(l, "alyx_loading_resize");
    if (!create || !destroy || !draw || !resize) { puts("Loading room: another version"); create = nullptr; return; }
    write_file(dir + "/carga", "1\n");
  }
  // True while it takes the place of the game's image; «fresh», if there is a new one
  bool update(int eyeW, int eyeH, const SharedHands &h, float ipd, double *stamp, bool *fresh) {
    const char *state = getenv("VERANTYX_NATIVE_LOADING_FILE"), *stage = getenv("VERANTYX_NATIVE_STAGE_FILE"), *game = getenv("VRMIN_LOADING_GAME");
    *fresh = false;
    if (!create || !state || !stage || !game || !h.stamp || !eyeW) return false;
    if (!room) {
      room = create(state, game, stage);
      width = eyeW * 2; height = eyeH; last = 0;
      if (!room || !resize(room, width, height)) { puts("Loading room: it couldn't be drawn"); create = nullptr; return false; }
      pixels.resize((size_t)width * height * 4);
    }
    float head[16];
    uint32_t n = draw(room, h.head, h.tangents[0], ipd, h.stamp, now(), pixels.data(), pixels.size(), head, stamp);
    *fresh = n && n != last;
    last = n;
    if (!n && showing) { destroy(room); room = nullptr; }   // (the game started: its models and textures, out of memory)
    if (showing != (n != 0)) puts(n ? "Loading room: on" : "Loading room: off");
    return showing = n != 0;
  }
};

struct Bridge {
  uint8_t *map = nullptr;
  Header *hdr = nullptr;
  std::string dir, tangentsFile;
  int control = -1, images = -1, port = 9002;
  double controlAt = 0, imagesAt = 0, askedAt = 0;
  std::string line;
  // VRmin Host's settings for this game
  int eyeW = 0, eyeH = 0, fps = 0;
  float fovk = 1;
  // the last poses, to know which one a frame was drawn with
  struct Sent { double stamp; uint32_t id; } sent[256] = {};
  int sentNext = 0;
  Pose last[2] = {};
  double lastT[2] = {};
  bool announced = false;
  SharedHands hands = {};
  float ipd = 0;
  Fingers *fingers = nullptr;
  Loading loading;
  double loadingStamp = 0;
  uint32_t lastFrame = 0, hapticSeen[2] = {};
  // VRS1
  Vrs1 *shm = nullptr;
  std::string shmPath;
  uint32_t slotSize = 0;
  size_t shmSize = 0;
  bool ready = false;
  // once a second, for VRmin's performance panel
  unsigned frames = 0, unknown = 0;
  unsigned copied = 0, overwritten = 0, missingPose = 0;
  double copyMs = 0;
  uint64_t copyBytes = 0;
  double second = 0, minute = 0;

  bool open_map(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0 || ftruncate(fd, MAP_SIZE) != 0) return false;
    map = (uint8_t *)mmap(nullptr, MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return false;
    hdr = (Header *)map;
    memset(map, 0, sizeof(Header));
    for (int i = 0; i < 2; i++) ((SharedFrame *)(map + sizeof(Header) + BLOCK * i))->sequence = 0;
    memset(map + HANDS, 0, MAP_SIZE - HANDS);
    std::string p = path;
    tangentsFile = p.substr(0, p.find_last_of('/') + 1) + "vr_verantyx_tangents.txt";
    return true;
  }

  void open_fingers(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return;
    void *m = ftruncate(fd, sizeof(Fingers)) == 0 ? mmap(nullptr, sizeof(Fingers), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (m != MAP_FAILED) fingers = (Fingers *)m;
  }

  // ---- from VRmin Host ----
  void config(const char *l) {
    const char *p;
    int eye = (p = strstr(l, "\"eye\":")) ? atoi(p + 6) : 0;
    if (eye >= 256 && eye <= 4096) eyeW = eyeH = eye;
    if ((p = strstr(l, "\"eyeH\":")) && atoi(p + 7) >= 256 && atoi(p + 7) <= 4096) eyeH = atoi(p + 7);
    if ((p = strstr(l, "\"fps\":")) && atoi(p + 6) >= 30 && atoi(p + 6) <= 144) fps = atoi(p + 6);
    if ((p = strstr(l, "\"fovk\":")) && atof(p + 7) >= 0.6 && atof(p + 7) <= 1) fovk = (float)atof(p + 7);
    // («pv»: these are this game's settings, the answer to our name; the line before it is everybody's)
    if (!eyeW || !fps || !strstr(l, "\"pv\":1") || access((dir + "/pantalla").c_str(), F_OK) == 0) return;
    char t[64];
    snprintf(t, sizeof t, "%d %d %d\n", eyeW, eyeH, fps);
    write_file(dir + "/pantalla", t);
    printf("VRmin Host: %dx%d per eye, %d fps, field of view %.0f %%\n", eyeW, eyeH, fps, fovk * 100);
  }

  // "id":N … "xr":[77 numbers] (see parse_pose in mac/steamvr/driver_vrmin.cpp)
  void pose(const char *l) {
    const char *p = strstr(l, "\"xr\":"), *idp = strstr(l, "\"id\":"), *tp = strstr(l, "\"t\":");
    if (!p || !idp || !(p = strchr(p, '['))) return;
    double v[77];
    int n = 0;
    for (p++; n < 77 && *p && *p != ']';) {
      char *end;
      double d = strtod(p, &end);
      if (end == p) { p++; continue; }
      if (!std::isfinite(d) || std::fabs(d) > 1000) return;
      v[n++] = d;
      p = end;
    }
    if (n < 77 || v[0] <= 0.5) return;
    const double *e[2] = {v + 1, v + 12};
    SharedHands h = {};
    Fingers f = {};
    Pose head;
    for (int i = 0; i < 3; i++) head.p[i] = (e[0][i] + e[1][i]) / 2;
    for (int i = 0; i < 4; i++) head.q[i] = e[0][3 + i];
    matrix(head, h.head);
    h.headTracked = 1;
    for (int k = 0; k < 2; k++) for (int i = 0; i < 4; i++) h.tangents[k][i] = (float)e[k][7 + i] * fovk;
    double stamp = now(), t = tp ? strtod(tp + 4, nullptr) / 1000 : stamp;   // (the Quest's own clock, for the speeds)
    for (int k = 0; k < 2; k++) {
      const double *a = v + 23 + k * 27, *in = a + 15;
      bool ok = a[0] > 0.5;
      Pose g;
      memcpy(g.p, a + 1, sizeof g.p); memcpy(g.q, a + 4, sizeof g.q);
      h.tracked[k] = ok;
      if (ok) {
        g = origin_from_grip(g, k == 0);
        matrix(g, h.hand[k]);
        speeds(k, g, t, h);
        last[k] = g;
        f.followed[k] = joints(l, k, f.joint[k]);
        for (int i = 0; i < 7; i++) f.device[k][i] = (float)(i < 3 ? g.p[i] : g.q[i - 3]);
      }
      lastT[k] = ok ? t : 0;
      auto amount = [](double d) { return (uint8_t)std::lround(std::clamp(d, 0.0, 1.0) * 255); };
      h.trigger[k] = amount(in[IN_TRIGGER]);
      h.grip[k] = amount(in[IN_SQUEEZE]);
      float *stick = k ? h.rightStick : h.leftStick;
      stick[0] = (float)in[IN_TX]; stick[1] = (float)in[IN_TY];
      uint32_t b = 0;
      static const struct { int in; uint32_t bit; } buttons[] = {{IN_A, B_PRIMARY}, {IN_B, B_SECONDARY}, {IN_TCLICK, B_CLICK}, {IN_THTOUCH, B_STICK},
        {IN_MENU, B_MENU}, {IN_TTOUCH, B_TRIGGER}, {IN_ATOUCH, B_PRIMARY_T}, {IN_BTOUCH, B_SECONDARY_T}};
      for (auto &x : buttons) if (in[x.in] > 0.5) b |= x.bit;
      (k ? h.rightButtons : h.leftButtons) = k ? b : b << 8;
    }
    h.stamp = stamp;
    sent[sentNext] = {stamp, (uint32_t)strtoul(idp + 5, nullptr, 10)};
    sentNext = (sentNext + 1) % 256;
    double d[3] = {e[1][0] - e[0][0], e[1][1] - e[0][1], e[1][2] - e[0][2]};
    Extras x = {0x44504956, (float)std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])};   // ("VIPD")
    memcpy(map + EXTRAS, &x, sizeof x);
    int32_t s = (hdr->poseSequence + 1) | 1;
    __atomic_store_n(&hdr->poseSequence, s, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    memcpy(map + HANDS, &h, sizeof h);
    __atomic_store_n(&hdr->poseSequence, s + 1, __ATOMIC_RELEASE);
    hands = h; ipd = x.ipd;
    if (fingers) {
      uint32_t n = fingers->sequence | 1;
      __atomic_store_n(&fingers->sequence, n, __ATOMIC_SEQ_CST);
      __atomic_thread_fence(__ATOMIC_SEQ_CST);
      memcpy((uint8_t *)fingers + 4, (uint8_t *)&f + 4, sizeof f - 4);
      __atomic_store_n(&fingers->sequence, n + 1, __ATOMIC_RELEASE);
    }
    if (!announced && fps) {
      announced = true;
      std::string tangents;
      for (auto &eye : h.tangents) for (float f : eye) tangents += std::to_string(f) + " ";
      write_file(tangentsFile, tangents + "\n");
      write_file(dir + "/visor", "1\n");
      printf("Headset: tracking, eyes %.1f mm apart, head at %.2f m\n", x.ipd * 1000, head.p[1]);
    }
  }
  // "hj0":[26 joints of 7 numbers]: the left hand followed without a controller ("hj1", the right)
  static bool joints(const char *l, int k, float out[26][7]) {
    const char *p = strstr(l, k ? "\"hj1\":[" : "\"hj0\":[");
    int n = 0;
    for (p = p ? p + 7 : ""; n < 26 * 7 && *p && *p != ']';) {
      char *end;
      float d = strtof(p, &end);
      if (end == p) { p++; continue; }
      if (!std::isfinite(d) || std::fabs(d) > 1000) return false;
      out[n / 7][n % 7] = d;
      n++;
      p = end;
    }
    return n == 26 * 7;
  }
  // The speeds of a hand, from its last two poses (the game throws things with them)
  void speeds(int k, const Pose &g, double t, SharedHands &h) {
    double dt = t - lastT[k];
    if (!lastT[k] || dt < 0.001 || dt > 0.1) return;
    float *v = k ? h.rightVelocity : h.leftVelocity;
    for (int i = 0; i < 3; i++) v[i] = (float)((g.p[i] - last[k].p[i]) / dt);
    const double *q = g.q, *p = last[k].q;   // q · p⁻¹
    double r[4] = {q[0] * p[3] - q[3] * p[0] - q[1] * p[2] + q[2] * p[1], q[1] * p[3] - q[3] * p[1] - q[2] * p[0] + q[0] * p[2],
                   q[2] * p[3] - q[3] * p[2] - q[0] * p[1] + q[1] * p[0], q[3] * p[3] + q[0] * p[0] + q[1] * p[1] + q[2] * p[2]};
    if (r[3] < 0) for (double &c : r) c = -c;
    double len = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]), f = len > 1e-7 ? 2 * std::atan2(len, r[3]) / (len * dt) : 2 / dt;
    for (int i = 0; i < 3; i++) h.angular[k][i] = (float)(r[i] * f);
    h.velocityValid = 1;
  }

  void read_control() {
    char buf[65536];
    ssize_t r = recv(control, buf, sizeof buf, MSG_DONTWAIT);
    if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (r <= 0) { puts("VRmin Host disconnected"); close(control); control = -1; controlAt = now() + 1; line.clear(); return; }
    line.append(buf, r);
    size_t at = 0, nl;
    while ((nl = line.find('\n', at)) != std::string::npos) {
      line[nl] = 0;
      const char *l = line.c_str() + at;
      if (strstr(l, "\"xr\":")) pose(l);
      else if (strstr(l, "\"config\"")) config(l);
      at = nl + 1;
    }
    line.erase(0, at);
    if (line.size() > 1 << 20) line.clear();
  }

  void haptics() {
    for (int k = 0; k < 2; k++) {
      Haptic h;
      uint32_t s = __atomic_load_n(&((Haptic *)(map + HAPTICS) + k)->sequence, __ATOMIC_ACQUIRE);
      if (s == hapticSeen[k]) continue;
      hapticSeen[k] = s;
      memcpy(&h, map + HAPTICS + k * sizeof h, sizeof h);
      char m[160];
      int n = snprintf(m, sizeof m, "{\"type\":\"haptic\",\"hand\":%d,\"dur\":%.1f,\"amp\":%.3f,\"freq\":%.1f}", k,
                       h.seconds > 0 ? h.seconds * 1000.0 : -1.0, h.amplitude, h.frequency >= 40 ? h.frequency : 0.f);
      if (control >= 0) send_packet(control, 14, m, n);
    }
  }

  // ---- frames to VRmin Host ----
  void drop_images(const char *why) {
    if (why) printf("Images: %s\n", why);
    if (images >= 0) close(images);
    images = -1; ready = false; imagesAt = now() + 1;
    if (shm) { munmap(shm, shmSize); shm = nullptr; }
    if (!shmPath.empty()) { unlink(shmPath.c_str()); shmPath.clear(); }
  }
  // Connects and offers the shared file, one step per frame. True when frames can go.
  bool images_ready(uint32_t bytes) {
    if (images >= 0 && bytes > slotSize) drop_images("the game's image grew");
    if (ready) return true;
    if (images < 0) {
      if (now() < imagesAt) return false;
      imagesAt = now() + 1;
      images = connect_host(port);
      if (images < 0) return false;
      if (!send_packet(images, 4, "F", 1)) { drop_images("lost"); return false; }   // "this connection is for images"
      slotSize = (bytes + bytes / 4 + 65535) & ~65535u;   // (room for a game that changes its size a little)
      shmSize = 64 + (size_t)slotSize * 3;
      static int number = 0;
      shmPath = dir + "/cuadros_" + std::to_string(getpid()) + "_" + std::to_string(number++) + ".bin";
      int fd = open(shmPath.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (fd < 0 || ftruncate(fd, shmSize) != 0) { if (fd >= 0) close(fd); drop_images("couldn't make the shared file"); return false; }
      shm = (Vrs1 *)mmap(nullptr, shmSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
      close(fd);
      if (shm == MAP_FAILED) { shm = nullptr; drop_images("couldn't map the shared file"); return false; }
      uint32_t nonce = (uint32_t)(getpid() << 12 ^ (uint32_t)(now() * 1000)) | 1;
      shm->magic = VRS1; shm->nonce = nonce; shm->slots = 3; shm->slotSize = slotSize;
      __atomic_thread_fence(__ATOMIC_SEQ_CST);
      std::string p(8, 0);
      uint32_t n = htonl(nonce), z = htonl(slotSize);
      memcpy(&p[0], &n, 4); memcpy(&p[4], &z, 4);
      p += shmPath;
      if (!send_packet(images, 5, p.data(), (uint32_t)p.size())) { drop_images("lost"); return false; }
      askedAt = now();
      return false;
    }
    if (shm->ack == shm->nonce) { ready = true; puts("Images: VRmin Host is taking the game's frames"); return true; }
    if (now() - askedAt > 3) drop_images("VRmin Host didn't open the shared file; trying again");
    return false;
  }

  uint32_t pose_of(double stamp) {
    for (auto &s : sent) if (s.id && s.stamp == stamp) return s.id;
    return 0;
  }
  // True if it went, or if it never will
  bool send_image(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t format, double stamp, const uint32_t *sequence, uint32_t expected) {
    uint32_t bytes = width * height * 4;
    if (!images_ready(bytes)) return false;
    int slot = 0;
    while (slot < 3 && __atomic_load_n(&shm->state[slot], __ATOMIC_ACQUIRE)) slot++;
    if (slot == 3) return false;   // (VRmin Host still has the three: a newer frame will be there when it gives one back)
    uint32_t id = pose_of(stamp);
    if (!id) { unknown++; missingPose++; return true; }   // (the Quest only shows frames whose pose it knows)
    shm->state[slot] = 2;
    const double began = now();
    memcpy((uint8_t *)shm + 64 + (size_t)slot * slotSize, pixels, bytes);
    copyMs += (now() - began) * 1000;
    copyBytes += bytes;
    ++copied;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (sequence && __atomic_load_n(sequence, __ATOMIC_ACQUIRE) != expected) { ++overwritten; shm->state[slot] = 0; return false; }   // (rewritten meanwhile)
    __atomic_store_n(&shm->state[slot], 1, __ATOMIC_RELEASE);
    uint32_t ew = width / 2, eh = height;
    uint8_t p[10] = {(uint8_t)slot, (uint8_t)(id >> 24), (uint8_t)(id >> 16), (uint8_t)(id >> 8), (uint8_t)id, (uint8_t)(format == 28),
                     (uint8_t)(ew >> 8), (uint8_t)ew, (uint8_t)(eh >> 8), (uint8_t)eh};
    if (!send_packet(images, 6, p, sizeof p)) drop_images("lost");
    else frames++;
    return true;
  }
  void frame() {
    double stamp;
    bool fresh;
    if (loading.update(eyeW, eyeH, hands, ipd, &stamp, &fresh)) {
      if (fresh) loadingStamp = stamp;
      if (loadingStamp && send_image(loading.pixels.data(), loading.width, loading.height, 87, loadingStamp, nullptr, 0)) loadingStamp = 0;
      return;
    }
    if (__atomic_load_n(&hdr->source, __ATOMIC_ACQUIRE) != 2) return;
    uint32_t i = (uint32_t)__atomic_load_n(&hdr->ready, __ATOMIC_ACQUIRE) & 1;
    auto *f = (SharedFrame *)(map + sizeof(Header) + BLOCK * i);
    SharedFrame c;
    memcpy(&c, f, sizeof c);
    if (!c.sequence || c.sequence == lastFrame) return;
    uint64_t bytes = (uint64_t)c.width * c.height * 4;
    if (!c.width || c.width % 2 || !c.height || bytes > PIXELS || (c.format != 28 && c.format != 87)) return;
    if (send_image((uint8_t *)f + sizeof *f, c.width, c.height, c.format, c.stamp, &f->sequence, c.sequence)) lastFrame = c.sequence;
  }

  void tick() {
    double t = now();
    if (!second) second = minute = t;
    if (t - second < 1) return;
    char m[512];
    int n = snprintf(m, sizeof m,
      "{\"backend\":\"moltenvk\",\"runtime\":\"alyx-arm64\",\"arch\":\"arm64\",\"fps\":%.1f,\"hz\":%d,"
      "\"bridgeCopies\":%u,\"bridgeCopyMs\":%.4f,\"bridgeBytes\":%llu,\"bridgeOverwrites\":%u,\"missingPose\":%u}",
      frames / (t - second), fps, copied, copyMs, (unsigned long long)copyBytes, overwritten, missingPose);
    if (control >= 0 && (frames || copied || missingPose) && n > 0 && n < (int)sizeof m)
      send_packet(control, 7, m, n);
    copied = overwritten = missingPose = 0;
    copyMs = 0;
    copyBytes = 0;
    if (t - minute >= 10) { printf("%.0f frames/s · without a known pose: %u\n", frames / (t - second), unknown); minute = t; }
    frames = 0; second = t;
  }

  int run() {
    while (!g_quit) {
      if (control < 0 && now() >= controlAt) {
        control = connect_host(port);
        if (control < 0) controlAt = now() + 1;
        else { puts("Connected to VRmin Host"); send_packet(control, 9, "Half-Life Alyx\nSteamVR", 22); }   // (the name of its folder, the key of its settings; and who has the controllers)
      }
      pollfd p = {control, POLLIN, 0};
      poll(&p, control >= 0 ? 1 : 0, 1);   // (1 ms: how late a finished frame can be seen)
      if (control >= 0 && p.revents) read_control();
      frame();
      haptics();
      tick();
    }
    drop_images(nullptr);
    if (control >= 0) close(control);
    return 0;
  }
};

int main(int argc, char **argv) {
  if (argc != 3) { fprintf(stderr, "puente <shared file> <session folder>\n"); return 2; }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, [](int) { g_quit = 1; });
  signal(SIGINT, [](int) { g_quit = 1; });
  Bridge b;
  b.dir = argv[2];
  if (const char *p = getenv("VRMIN_GAME_PORT")) b.port = atoi(p);
  if (!b.open_map(argv[1])) { perror(argv[1]); return 1; }
  if (const char *p = getenv("VRMIN_FINGERS")) b.open_fingers(p);
  b.loading.open(b.dir);
  return b.run();
}
