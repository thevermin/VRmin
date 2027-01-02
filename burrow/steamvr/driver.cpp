// VRmin's driver for Valve's ARM64 SteamVR: the headset and two Touch controllers, read from the file that the bridge
// (burrow/alyx/puente.cpp) keeps for the game. SteamVR only does here what has to do with the controllers (bindings,
// settings for each game); the image goes straight from the game to VRmin, so there is no display to give.
//   VRMIN_POSES=<the bridge's file>
#include <openvr_driver.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
using namespace vr;
#ifdef VRMIN_HOST   // (in svr_host: a thread of ours that goes into code for Linux)
extern "C" void kl_thread_init(void);
#else
static void kl_thread_init() {}
#endif

// ---- the bridge's file (see puente.cpp) ----
#pragma pack(push, 1)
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
struct Haptic { uint32_t sequence; float seconds, frequency, amplitude; };
static const size_t HANDS = 64 + (88 + 4096ull * 4096 * 8) * 2, MAP_SIZE = HANDS + sizeof(SharedHands) + 1024, HAPTICS = HANDS + 400;
enum { B_PRIMARY = 1, B_SECONDARY = 2, B_CLICK = 4, B_STICK = 8, B_MENU = 16, B_TRIGGER = 32, B_PRIMARY_T = 64, B_SECONDARY_T = 128 };
static uint8_t *g_map;

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static bool read_hands(SharedHands &h) {
  int32_t *sequence = (int32_t *)(g_map + 20);
  for (int i = 0; i < 20; i++) {
    int32_t s = __atomic_load_n(sequence, __ATOMIC_ACQUIRE);
    if (!s) return false;
    if (s & 1) continue;
    memcpy(&h, g_map + HANDS, sizeof h);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(sequence, __ATOMIC_RELAXED) == s) return true;
  }
  return false;
}

static DriverPose_t pose_from(const float *m, bool ok, double age) {   // (m: by columns)
  DriverPose_t p = {};
  p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
  p.poseIsValid = ok; p.deviceIsConnected = true;
  p.result = ok ? TrackingResult_Running_OK : TrackingResult_Running_OutOfRange;
  p.poseTimeOffset = -age;
  if (!ok) return p;
  for (int i = 0; i < 3; i++) p.vecPosition[i] = m[12 + i];
  double w = std::sqrt(std::fmax(0, 1 + m[0] + m[5] + m[10])) / 2, x = std::sqrt(std::fmax(0, 1 + m[0] - m[5] - m[10])) / 2,
         y = std::sqrt(std::fmax(0, 1 - m[0] + m[5] - m[10])) / 2, z = std::sqrt(std::fmax(0, 1 - m[0] - m[5] + m[10])) / 2;
  p.qRotation = {w, std::copysign(x, m[6] - m[9]), std::copysign(y, m[8] - m[2]), std::copysign(z, m[1] - m[4])};
  return p;
}

struct Display : IVRDisplayComponent {
  void GetWindowBounds(int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) override { *x = *y = 0; *w = 2880; *h = 1440; }
  bool IsDisplayOnDesktop() override { return false; }
  bool IsDisplayRealDisplay() override { return false; }
  void GetRecommendedRenderTargetSize(uint32_t *w, uint32_t *h) override { *w = *h = 1440; }
  void GetEyeOutputViewport(EVREye eye, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) override { *x = eye ? 1440 : 0; *y = 0; *w = *h = 1440; }
  void GetProjectionRaw(EVREye eye, float *l, float *r, float *t, float *b) override {
    SharedHands h = {};
    if (read_hands(h) && h.tangents[eye][1] > 0) { *l = h.tangents[eye][0]; *r = h.tangents[eye][1]; *t = h.tangents[eye][2]; *b = h.tangents[eye][3]; }
    else { *l = *t = -1; *r = *b = 1; }
  }
  DistortionCoordinates_t ComputeDistortion(EVREye, float u, float v) override { return {{u, v}, {u, v}, {u, v}}; }
  bool ComputeInverseDistortion(HmdVector2_t *, EVREye, uint32_t, float, float) override { return false; }
};

struct Device : ITrackedDeviceServerDriver {
  uint32_t id = k_unTrackedDeviceIndexInvalid;
  void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }
  void EnterStandby() override {}
  void *GetComponent(const char *) override { return nullptr; }
  void DebugRequest(const char *, char *b, uint32_t n) override { if (n) *b = 0; }
  DriverPose_t GetPose() override { static const float I[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; return pose_from(I, false, 0); }
  void send(const DriverPose_t &p) { VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof p); }
};

struct Headset : Device {
  Display display;
  VRInputComponentHandle_t worn = 0;
  EVRInitError Activate(uint32_t n) override {
    auto *P = VRProperties(); auto c = P->TrackedDeviceToPropertyContainer(n);
    P->SetStringProperty(c, Prop_ModelNumber_String, "VRmin");
    P->SetStringProperty(c, Prop_ManufacturerName_String, "VRmin");
    P->SetStringProperty(c, Prop_TrackingSystemName_String, "vrmin");
    P->SetFloatProperty(c, Prop_DisplayFrequency_Float, 72);
    P->SetFloatProperty(c, Prop_UserIpdMeters_Float, .063f);
    P->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, .011f);
    P->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 2);
    P->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
    P->SetInt32Property(c, Prop_ExpectedControllerCount_Int32, 2);
    P->SetBoolProperty(c, Prop_ContainsProximitySensor_Bool, true);
    VRDriverInput()->CreateBooleanComponent(c, "/proximity", &worn);
    VRDriverInput()->UpdateBooleanComponent(worn, true, 0);
    id = n;
    return VRInitError_None;
  }
  void *GetComponent(const char *name) override { return strcmp(name, IVRDisplayComponent_Version) ? nullptr : &display; }
};

struct Controller : Device {
  const bool left;
  VRInputComponentHandle_t haptic = 0, sx, sy, sc, st, tv, tc, tt, gv, gt, lc, lt, uc, ut, menu = 0;
  explicit Controller(bool l) : left(l) {}
  EVRInitError Activate(uint32_t n) override {
    auto *P = VRProperties(); auto c = P->TrackedDeviceToPropertyContainer(n);
    P->SetStringProperty(c, Prop_ModelNumber_String, left ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)");
    P->SetStringProperty(c, Prop_ManufacturerName_String, "Oculus");
    P->SetStringProperty(c, Prop_TrackingSystemName_String, "oculus");
    P->SetStringProperty(c, Prop_RenderModelName_String, left ? "oculus_quest2_controller_left" : "oculus_quest2_controller_right");
    P->SetStringProperty(c, Prop_ControllerType_String, "oculus_touch");
    P->SetStringProperty(c, Prop_InputProfilePath_String, "{oculus}/input/touch_profile.json");
    P->SetInt32Property(c, Prop_ControllerRoleHint_Int32, left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
    P->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 2);
    auto *in = VRDriverInput();
    auto button = [&](const char *name, VRInputComponentHandle_t *h) { in->CreateBooleanComponent(c, name, h); };
    auto amount = [&](const char *name, VRInputComponentHandle_t *h, bool two) {
      in->CreateScalarComponent(c, name, h, VRScalarType_Absolute, two ? VRScalarUnits_NormalizedTwoSided : VRScalarUnits_NormalizedOneSided); };
    amount("/input/joystick/x", &sx, true); amount("/input/joystick/y", &sy, true);
    button("/input/joystick/click", &sc); button("/input/joystick/touch", &st);
    amount("/input/trigger/value", &tv, false); button("/input/trigger/click", &tc); button("/input/trigger/touch", &tt);
    amount("/input/grip/value", &gv, false); button("/input/grip/touch", &gt);
    button(left ? "/input/x/click" : "/input/a/click", &lc); button(left ? "/input/x/touch" : "/input/a/touch", &lt);
    button(left ? "/input/y/click" : "/input/b/click", &uc); button(left ? "/input/y/touch" : "/input/b/touch", &ut);
    if (left) button("/input/system/click", &menu);
    in->CreateHapticComponent(c, "/output/haptic", &haptic);
    id = n;
    return VRInitError_None;
  }
  void update(const SharedHands &h, double age) {
    const int k = !left;
    DriverPose_t p = pose_from(h.hand[k], h.tracked[k], age);
    const float *v = left ? h.leftVelocity : h.rightVelocity;
    if (h.velocityValid && p.poseIsValid) for (int i = 0; i < 3; i++) { p.vecVelocity[i] = v[i]; p.vecAngularVelocity[i] = h.angular[k][i]; }
    send(p);
    const uint32_t b = left ? h.leftButtons >> 8 : h.rightButtons;
    const float *s = left ? h.leftStick : h.rightStick, t = h.trigger[k] / 255.f, g = h.grip[k] / 255.f;
    auto *in = VRDriverInput();
    auto set = [&](VRInputComponentHandle_t c, bool on) { in->UpdateBooleanComponent(c, on, -age); };
    in->UpdateScalarComponent(sx, s[0], -age); in->UpdateScalarComponent(sy, s[1], -age);
    set(sc, b & B_CLICK); set(st, b & B_STICK);
    in->UpdateScalarComponent(tv, t, -age); set(tc, t > .9f); set(tt, b & B_TRIGGER || t > .05f);
    in->UpdateScalarComponent(gv, g, -age); set(gt, g > .05f);
    set(lc, b & B_PRIMARY); set(lt, b & (B_PRIMARY | B_PRIMARY_T)); set(uc, b & B_SECONDARY); set(ut, b & (B_SECONDARY | B_SECONDARY_T));
    if (left) set(menu, b & B_MENU);
  }
  void vibrate(const VREvent_HapticVibration_t &v) {
    Haptic *h = (Haptic *)(g_map + HAPTICS) + !left;
    h->seconds = v.fDurationSeconds; h->frequency = v.fFrequency; h->amplitude = v.fAmplitude;
    __atomic_add_fetch(&h->sequence, 1, __ATOMIC_RELEASE);
  }
};

struct Driver : IServerTrackedDeviceProvider {
  Headset head;
  Controller hands[2] = {Controller(true), Controller(false)};
  std::thread thread;
  std::atomic<bool> quit{false};
  EVRInitError Init(IVRDriverContext *context) override {
    VR_INIT_SERVER_DRIVER_CONTEXT(context);
    const char *path = getenv("VRMIN_POSES");
    int fd = path ? open(path, O_RDWR) : -1;
    if (fd < 0) { VRDriverLog()->Log("VRmin: no VRMIN_POSES\n"); return VRInitError_Init_HmdNotFound; }
    void *m = mmap(nullptr, MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return VRInitError_Init_HmdNotFound;
    g_map = (uint8_t *)m;
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-HEAD", TrackedDeviceClass_HMD, &head);
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-LEFT", TrackedDeviceClass_Controller, &hands[0]);
    VRServerDriverHost()->TrackedDeviceAdded("VRMIN-RIGHT", TrackedDeviceClass_Controller, &hands[1]);
    thread = std::thread([this] { follow(); });
    return VRInitError_None;
  }
  void follow() {
    kl_thread_init();
    int32_t seen = 0;
    for (; !quit; usleep(1000)) {
      int32_t s = __atomic_load_n((int32_t *)(g_map + 20), __ATOMIC_ACQUIRE);
      SharedHands h;
      if (s == seen || head.id == k_unTrackedDeviceIndexInvalid || !read_hands(h)) continue;
      seen = s;
      const double age = std::fmin(std::fmax(now() - h.stamp, 0), .1);
      head.send(pose_from(h.head, h.headTracked, age));
      for (auto &c : hands) if (c.id != k_unTrackedDeviceIndexInvalid) c.update(h, age);
    }
  }
  void Cleanup() override { quit = true; if (thread.joinable()) thread.join(); VR_CLEANUP_SERVER_DRIVER_CONTEXT(); }
  const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }
  void RunFrame() override {
    VREvent_t e;
    while (VRServerDriverHost()->PollNextEvent(&e, sizeof e))
      if (e.eventType == VREvent_Input_HapticVibration)
        for (auto &c : hands) if (c.haptic && c.haptic == e.data.hapticVibration.componentHandle) c.vibrate(e.data.hapticVibration);
  }
  bool ShouldBlockStandbyMode() override { return false; }
  void EnterStandby() override {}
  void LeaveStandby() override {}
};
static Driver g_driver;
extern "C" __attribute__((visibility("default"))) void *HmdDriverFactory(const char *name, int *error) {
  if (!strcmp(name, IServerTrackedDeviceProvider_Version)) return &g_driver;
  if (error) *error = VRInitError_Init_InterfaceNotFound;
  return nullptr;
}
