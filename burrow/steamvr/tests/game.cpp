// A made-up game that asks SteamVR for its controllers: game <actions.json> <kind of app> <seconds>
#include <openvr.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
using namespace vr;
static double ms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec * 1e-6; }
struct Time { double sum = 0, most = 0; void add(double d) { sum += d; if (d > most) most = d; } };
int main(int, char **v) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  EVRInitError e = VRInitError_None;
  VR_Init(&e, (EVRApplicationType)atoi(v[2]));
  printf("game: VR_Init(%s) %d %s\n", v[2], e, VR_GetVRInitErrorAsEnglishDescription(e));
  if (e) return 1;
  printf("game: headset %d, left %u, right %u\n", VRSystem()->IsTrackedDeviceConnected(0), VRSystem()->GetTrackedDeviceIndexForControllerRole(TrackedControllerRole_LeftHand),
         VRSystem()->GetTrackedDeviceIndexForControllerRole(TrackedControllerRole_RightHand));
  auto *in = VRInput();
  printf("game: manifest %d\n", in->SetActionManifestPath(v[1]));
  VRActionSetHandle_t set; VRActionHandle_t fire, move, hand, buzz;
  printf("game: handles %d %d %d %d %d\n", in->GetActionSetHandle("/actions/main", &set), in->GetActionHandle("/actions/main/in/fire", &fire),
         in->GetActionHandle("/actions/main/in/move", &move), in->GetActionHandle("/actions/main/in/hand", &hand), in->GetActionHandle("/actions/main/out/buzz", &buzz));
  VRActiveActionSet_t active = {set, k_ulInvalidInputValueHandle, 0, 0, 0};
  Time all, update, rest, sleep;
  double start = ms();
  int events = 0, was = -1, n = atoi(v[3]) * 90;
  for (int i = 0; i < n; i++) {
    double a0 = ms(); usleep(11111); sleep.add(ms() - a0); a0 = ms();
    VREvent_t ev; while (VRSystem()->PollNextEvent(&ev, sizeof ev)) events++;
    double a1 = ms();
    EVRInputError u = in->UpdateActionState(&active, sizeof active, 1);
    double a2 = ms(); update.add(a2 - a1);
    InputDigitalActionData_t d = {}; InputAnalogActionData_t a = {}; InputPoseActionData_t p = {};
    EVRInputError de = in->GetDigitalActionData(fire, &d, sizeof d, 0), ae = in->GetAnalogActionData(move, &a, sizeof a, 0);
    EVRInputError pe = in->GetPoseActionDataRelativeToNow(hand, TrackingUniverseStanding, 0, &p, sizeof p, 0);
    rest.add(ms() - a2); all.add(ms() - a0);
    int now = u * 100000 + d.bActive * 8 + d.bState * 4 + a.bActive * 2 + (p.bActive && p.pose.bPoseIsValid);
    if (now != was || i % 180 == 0) { was = now;
      printf("game: %.1f update %d fire %d/%d/%d move %d/%d %.2f %.2f hand %d/%d %.2f %.2f %.2f\n", i / 90., u, de, d.bActive, d.bState, ae, a.bActive, a.x, a.y, pe, p.bActive,
             p.pose.mDeviceToAbsoluteTracking.m[0][3], p.pose.mDeviceToAbsoluteTracking.m[1][3], p.pose.mDeviceToAbsoluteTracking.m[2][3]); }
    if (i % 200 == 100) printf("game: buzz %d\n", in->TriggerHapticVibrationAction(buzz, 0, .1f, 80, .5f, 0));
  }
  printf("game: %d events, %d frames in %.1f s; ms on average and at most: update %.3f %.2f, reading %.3f %.2f, all %.3f %.2f, asleep %.2f %.2f\n", events, n, (ms() - start) / 1e3,
         update.sum / n, update.most, rest.sum / n, rest.most, all.sum / n, all.most, sleep.sum / n, sleep.most);
  VR_Shutdown();
  puts("game: bye");
}
