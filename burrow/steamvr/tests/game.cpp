// A made-up game that asks SteamVR for its controllers: game <actions.json> <kind of app> <seconds>
#include <openvr.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
using namespace vr;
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
  int was = -1, n = atoi(v[3]) * 90;
  for (int i = 0; i < n; i++, usleep(11111)) {
    VREvent_t ev; while (VRSystem()->PollNextEvent(&ev, sizeof ev)) printf("game: event %s\n", VRSystem()->GetEventTypeNameFromEnum((EVREventType)ev.eventType));
    EVRInputError u = in->UpdateActionState(&active, sizeof active, 1);
    InputDigitalActionData_t d = {}; InputAnalogActionData_t a = {}; InputPoseActionData_t p = {};
    EVRInputError de = in->GetDigitalActionData(fire, &d, sizeof d, 0), ae = in->GetAnalogActionData(move, &a, sizeof a, 0);
    EVRInputError pe = in->GetPoseActionDataRelativeToNow(hand, TrackingUniverseStanding, 0, &p, sizeof p, 0);
    int now = u * 100000 + d.bActive * 8 + d.bState * 4 + a.bActive * 2 + (p.bActive && p.pose.bPoseIsValid);
    if (now != was || i % 180 == 0) { was = now;
      printf("game: %.1f update %d fire %d/%d/%d move %d/%d %.2f %.2f hand %d/%d %.2f %.2f %.2f\n", i / 90., u, de, d.bActive, d.bState, ae, a.bActive, a.x, a.y, pe, p.bActive,
             p.pose.mDeviceToAbsoluteTracking.m[0][3], p.pose.mDeviceToAbsoluteTracking.m[1][3], p.pose.mDeviceToAbsoluteTracking.m[2][3]); }
    if (i % 200 == 100) printf("game: buzz %d\n", in->TriggerHapticVibrationAction(buzz, 0, .1f, 80, .5f, 0));
  }
  VR_Shutdown();
  puts("game: bye");
}
