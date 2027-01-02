// Alyx's controllers through Valve's SteamVR (see README.md). Takes the place of the runtime's IVRInput when
// VRMIN_STEAMVR has the path of vrclient.so and its server answers.
//
// SteamVR has the last word in what each button does (the player's own bindings, or the community's) and in vibration.
// Where the hands are and their fingers come from the runtime, as before: they are tied to the frame that is being drawn,
// and going around through another process would add a delay. So each action has two handles, SteamVR's (the one the game
// knows) and the runtime's. Without controllers, while the Quest follows your hands, their fingers are the real ones, that
// the bridge leaves in VRMIN_FINGERS.
#include "gen_stubs.h"
#include "vr_runtime.h"
#include "vr_skeleton.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "client.h"
using namespace vr;
#include "hand_skeleton.h"
typedef EVRInputError R;
typedef uint64_t H;

namespace {
// (see puente.cpp)
struct Fingers { uint32_t sequence, followed[2]; float device[2][7], joint[2][26][7]; };
bool fingers(int hand, Fingers &f) {
  static const Fingers *const shared = [] {
    const char *path = getenv("VRMIN_FINGERS");
    int fd = path ? open(path, O_RDONLY) : -1;
    void *m = fd < 0 ? MAP_FAILED : mmap(nullptr, sizeof(Fingers), PROT_READ, MAP_SHARED, fd, 0);
    if (fd >= 0) close(fd);
    return m == MAP_FAILED ? nullptr : (const Fingers *)m;
  }();
  if (!shared || hand < 0) return false;
  for (int i = 0; i < 20; i++) {
    uint32_t s = __atomic_load_n(&shared->sequence, __ATOMIC_ACQUIRE);
    if (s & 1) continue;
    memcpy(&f, shared, sizeof f);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&shared->sequence, __ATOMIC_RELAXED) == s) return f.followed[hand];
  }
  return false;
}
void bones(int hand, const Fingers &f, VRBoneTransform_t *out) {
  double device[7];
  std::copy(f.device[hand], f.device[hand] + 7, device);
  hand_skeleton(hand == 0, device, f.joint[hand], out);
}
// How closed a finger is (0 thumb … 4 little), 0 to 1: how much its bones turn from one to the next
float curl(const float j[26][7], int finger) {
  const int first = finger ? 6 + (finger - 1) * 5 : 2, count = finger ? 4 : 3;
  double before[3], sum = 0;
  for (int b = 0; b < count; b++) {
    const float *p = j[first + b], *q = j[first + b + 1];
    double v[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (double &x : v) x /= n > 1e-6 ? n : 1;
    if (b) sum += std::acos(std::clamp(v[0] * before[0] + v[1] * before[1] + v[2] * before[2], -1., 1.));
    std::copy(v, v + 3, before);
  }
  return (float)std::clamp(sum / (finger ? 4.2 : 1.6), 0., 1.);   // (radians of a closed hand)
}

class Input : public Stub_IVRInput {
  IVRInput *const svr, *const own;
  std::mutex mu;
  std::unordered_map<H, H> toOwn, toSvr;
  H turn(const std::unordered_map<H, H> &m, H h) { std::lock_guard<std::mutex> l(mu); auto i = m.find(h); return i == m.end() ? 0 : i->second; }
  H mine(H h) { return h ? turn(toOwn, h) : 0; }
  template <class F> R both(const char *name, H *out, F get) {
    H a = 0, b = 0;
    R r = get(svr, name, &a);
    if (r == VRInputError_None && a && get(own, name, &b) == VRInputError_None && b) { std::lock_guard<std::mutex> l(mu); toOwn[a] = b; toSvr[b] = a; }
    if (out) *out = a;
    return r;
  }
  H sides[2] = {};   // (the runtime's handle of each hand)
  int hand(H a) {   // whose skeleton an action is
    InputSkeletalActionData_t d = {};
    if (own->GetSkeletalActionData(mine(a), &d, sizeof d) != VRInputError_None || !d.activeOrigin) return -1;
    return d.activeOrigin == sides[0] ? 0 : d.activeOrigin == sides[1] ? 1 : -1;
  }
  R pose(R r, InputPoseActionData_t *d) { if (r == VRInputError_None && d->activeOrigin) d->activeOrigin = turn(toSvr, d->activeOrigin); return r; }
public:
  Input(IVRInput *s, IVRInput *o) : svr(s), own(o) {
    H h;   // (the origins that poses give)
    for (const char *p : {"/user/hand/left", "/user/hand/right", "/user/head"}) GetInputSourceHandle(p, &h);
    own->GetInputSourceHandle("/user/hand/left", &sides[0]); own->GetInputSourceHandle("/user/hand/right", &sides[1]);
  }
  R SetActionManifestPath(const char *p) override {
    own->SetActionManifestPath(p);
    R r = svr->SetActionManifestPath(p);
    vrrt::log("SteamVR: action manifest %s: %d", p, r);
    return r;
  }
  R GetActionSetHandle(const char *n, H *h) override { return both(n, h, [](IVRInput *i, const char *n, H *h) { return i->GetActionSetHandle(n, h); }); }
  R GetActionHandle(const char *n, H *h) override { return both(n, h, [](IVRInput *i, const char *n, H *h) { return i->GetActionHandle(n, h); }); }
  R GetInputSourceHandle(const char *n, H *h) override { return both(n, h, [](IVRInput *i, const char *n, H *h) { return i->GetInputSourceHandle(n, h); }); }
  R UpdateActionState(VRActiveActionSet_t *s, uint32_t size, uint32_t n) override {
    if (s && size == sizeof *s) {
      std::vector<VRActiveActionSet_t> o(s, s + n);
      for (auto &x : o) { x.ulActionSet = mine(x.ulActionSet); x.ulRestrictedToDevice = mine(x.ulRestrictedToDevice); x.ulSecondaryActionSet = mine(x.ulSecondaryActionSet); }
      own->UpdateActionState(o.data(), size, n);
    }
    R r = svr->UpdateActionState(s, size, n);
    if (r != last) vrrt::log("SteamVR: UpdateActionState %d", last = r);
    return r;
  }
  int last = -1;
  R GetDigitalActionData(H a, InputDigitalActionData_t *d, uint32_t n, H r) override { return svr->GetDigitalActionData(a, d, n, r); }
  R GetAnalogActionData(H a, InputAnalogActionData_t *d, uint32_t n, H r) override { return svr->GetAnalogActionData(a, d, n, r); }
  R GetPoseActionDataRelativeToNow(H a, ETrackingUniverseOrigin o, float s, InputPoseActionData_t *d, uint32_t n, H r) override { return pose(own->GetPoseActionDataRelativeToNow(mine(a), o, s, d, n, mine(r)), d); }
  R GetPoseActionDataForNextFrame(H a, ETrackingUniverseOrigin o, InputPoseActionData_t *d, uint32_t n, H r) override { return pose(own->GetPoseActionDataForNextFrame(mine(a), o, d, n, mine(r)), d); }
  R GetSkeletalActionData(H a, InputSkeletalActionData_t *d, uint32_t n) override { R r = own->GetSkeletalActionData(mine(a), d, n); if (r == VRInputError_None && d->activeOrigin) d->activeOrigin = turn(toSvr, d->activeOrigin); return r; }
  R GetDominantHand(ETrackedControllerRole *h) override { return svr->GetDominantHand(h); }
  R SetDominantHand(ETrackedControllerRole h) override { return svr->SetDominantHand(h); }
  R GetBoneCount(H a, uint32_t *n) override { return own->GetBoneCount(mine(a), n); }
  R GetBoneHierarchy(H a, BoneIndex_t *p, uint32_t n) override { return own->GetBoneHierarchy(mine(a), p, n); }
  R GetBoneName(H a, BoneIndex_t i, char *b, uint32_t n) override { return own->GetBoneName(mine(a), i, b, n); }
  R GetSkeletalReferenceTransforms(H a, EVRSkeletalTransformSpace s, EVRSkeletalReferencePose p, VRBoneTransform_t *t, uint32_t n) override { return own->GetSkeletalReferenceTransforms(mine(a), s, p, t, n); }
  R GetSkeletalTrackingLevel(H a, EVRSkeletalTrackingLevel *l) override {
    Fingers f;
    if (l && fingers(hand(a), f)) { *l = VRSkeletalTracking_Full; return VRInputError_None; }
    return own->GetSkeletalTrackingLevel(mine(a), l);
  }
  R GetSkeletalBoneData(H a, EVRSkeletalTransformSpace s, EVRSkeletalMotionRange m, VRBoneTransform_t *t, uint32_t n) override {
    Fingers f;
    const int h = t && n >= 31 ? hand(a) : -1;
    if (!fingers(h, f)) return own->GetSkeletalBoneData(mine(a), s, m, t, n);
    bones(h, f, t);
    if (s == VRSkeletalTransformSpace_Model) vrrt::skeleton_to_model(t);
    static bool said; if (!said) { said = true; vrrt::log("SteamVR: fingers of a hand without a controller"); }
    return VRInputError_None;
  }
  R GetSkeletalSummaryData(H a, EVRSummaryType t, VRSkeletalSummaryData_t *d) override {
    R r = own->GetSkeletalSummaryData(mine(a), t, d);
    Fingers f;
    const int h = r == VRInputError_None ? hand(a) : -1;
    if (fingers(h, f)) for (int i = 0; i < 5; i++) d->flFingerCurl[i] = curl(f.joint[h], i);
    return r;
  }
  R GetSkeletalBoneDataCompressed(H a, EVRSkeletalMotionRange m, void *p, uint32_t n, uint32_t *q) override { return own->GetSkeletalBoneDataCompressed(mine(a), m, p, n, q); }
  R DecompressSkeletalBoneData(const void *p, uint32_t n, EVRSkeletalTransformSpace s, VRBoneTransform_t *t, uint32_t m) override { return own->DecompressSkeletalBoneData(p, n, s, t, m); }
  R TriggerHapticVibrationAction(H a, float s, float d, float f, float m, H r) override { return svr->TriggerHapticVibrationAction(a, s, d, f, m, r); }
  R GetActionOrigins(H s, H a, H *o, uint32_t n) override { return svr->GetActionOrigins(s, a, o, n); }
  R GetOriginLocalizedName(H o, char *b, uint32_t n, int32_t s) override { return svr->GetOriginLocalizedName(o, b, n, s); }
  R GetOriginTrackedDeviceInfo(H o, InputOriginInfo_t *i, uint32_t n) override { return svr->GetOriginTrackedDeviceInfo(o, i, n); }
  R GetActionBindingInfo(H a, InputBindingInfo_t *i, uint32_t s, uint32_t n, uint32_t *r) override { return svr->GetActionBindingInfo(a, i, s, n, r); }
  R ShowActionOrigins(H s, H a) override { return svr->ShowActionOrigins(s, a); }
  R ShowBindingsForActionSet(VRActiveActionSet_t *s, uint32_t z, uint32_t n, H o) override { return svr->ShowBindingsForActionSet(s, z, n, o); }
  R GetComponentStateForBinding(const char *m, const char *c, const InputBindingInfo_t *i, uint32_t s, uint32_t n, RenderModel_ComponentState_t *o) override { return svr->GetComponentStateForBinding(m, c, i, s, n, o); }
  bool IsUsingLegacyInput() override { return own->IsUsingLegacyInput(); }
  R OpenBindingUI(const char *k, H s, H d, bool b) override { return svr->OpenBindingUI(k, s, d, b); }
  R GetBindingVariant(H d, char *b, uint32_t n) override { return svr->GetBindingVariant(d, b, n); }
};
}

// own: the runtime's, which is also the answer without SteamVR
static IVRInput *svr_input(IVRInput *own) {
  static std::mutex mu;
  std::lock_guard<std::mutex> l(mu);
  static IVRInput *input;
  const char *library = getenv("VRMIN_STEAMVR");
  if (input || !library || !*library) return input ? input : own;
  input = own;
  EVRInitError e = VRInitError_None;
  IVRClientCore *core = svr_core(library);
  if (!core) return own;
  if ((e = core->Init(VRApplication_Scene, nullptr)) != VRInitError_None) { vrrt::log("SteamVR: %s", core->GetIDForVRInitError(e)); return own; }
  if (auto *svr = (IVRInput *)core->GetGenericInterface(IVRInput_Version, &e)) { vrrt::log("SteamVR: it has the controllers"); input = new Input(svr, own); }
  return input;
}
// (vr_clientcore.cpp asks here when the game wants its controllers: see build.sh)
extern vr::IVRInput *(*vrrt_input_hook)(vr::IVRInput *);
static const bool hooked = (vrrt_input_hook = svr_input);
