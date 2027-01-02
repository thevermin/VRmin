// Alyx's controllers through Valve's SteamVR (see README.md). Takes the place of the runtime's IVRInput when
// VRMIN_STEAMVR has the path of vrclient.so and its server answers.
//
// SteamVR has the last word in what each button does (the player's own bindings, or the community's) and in vibration.
// Where the hands are and their fingers come from the runtime, as before: they are tied to the frame that is being drawn,
// and going around through another process would add a delay. So each action has two handles, SteamVR's (the one the game
// knows) and the runtime's.
#include "gen_stubs.h"
#include "vr_runtime.h"
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "client.h"
using namespace vr;
typedef EVRInputError R;
typedef uint64_t H;

namespace {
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
  R pose(R r, InputPoseActionData_t *d) { if (r == VRInputError_None && d->activeOrigin) d->activeOrigin = turn(toSvr, d->activeOrigin); return r; }
public:
  Input(IVRInput *s, IVRInput *o) : svr(s), own(o) {
    H h;   // (the origins that poses give)
    for (const char *p : {"/user/hand/left", "/user/hand/right", "/user/head"}) GetInputSourceHandle(p, &h);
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
  R GetSkeletalTrackingLevel(H a, EVRSkeletalTrackingLevel *l) override { return own->GetSkeletalTrackingLevel(mine(a), l); }
  R GetSkeletalBoneData(H a, EVRSkeletalTransformSpace s, EVRSkeletalMotionRange m, VRBoneTransform_t *t, uint32_t n) override { return own->GetSkeletalBoneData(mine(a), s, m, t, n); }
  R GetSkeletalSummaryData(H a, EVRSummaryType t, VRSkeletalSummaryData_t *d) override { return own->GetSkeletalSummaryData(mine(a), t, d); }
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
