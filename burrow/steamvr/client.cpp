#include <cstdint>
#include <cstdio>
extern "C" {
#include "klepton.h"
}
#include "linux.h"
#include "client.h"
vr::IVRClientCore *svr_core(const char *vrclient) {
  linux_install(nullptr);
  kl_image *img = kl_load_recursive(vrclient);
  linux_remove();   // (only for what this library asks: the rest of the game has its own answers)
  if (!img) { fprintf(stderr, "  [svr] %s: %s\n", vrclient, kl_error()); return nullptr; }
  linux_report(img);
  auto factory = (void *(*)(const char *, int *))kl_sym(img, "VRClientCoreFactory");
  int e = 0;
  auto *core = factory ? (vr::IVRClientCore *)factory(vr::IVRClientCore_Version, &e) : nullptr;
  if (!core) fprintf(stderr, "  [svr] no client core (%d)\n", e);
  return core;
}
