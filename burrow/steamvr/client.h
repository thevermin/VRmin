// Valve's SteamVR client library (vrclient.so, for Linux ARM64) inside the Mac process of a game that Klepton loads.
#pragma once
#include "openvr/openvr.h"
#include "openvr/ivrclientcore.h"
// The library itself, not started yet; null if it can't be loaded
vr::IVRClientCore *svr_core(const char *vrclient);
