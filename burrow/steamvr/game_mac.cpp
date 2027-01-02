// tests/game.cpp in a Mac process, with Valve's client library loaded as Alyx's loader loads it:
//   svr_game --libdir DIR <actions.json> <kind of app> <seconds>
#include <openvr.h>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
extern "C" {
#include "klepton.h"
#include "kl_fault.h"
void kl_glibc_install(const char *);
void kl_glibc_set_exe_path(const char *);
void kl_glibc_set_cmdline(int, char **);
}
#include "linux.h"
namespace vr {
class IVRClientCore {
public:
  virtual EVRInitError Init(EVRApplicationType type, const char *startup) = 0;
  virtual void Cleanup() = 0;
  virtual EVRInitError IsInterfaceVersionValid(const char *) = 0;
  virtual void *GetGenericInterface(const char *, EVRInitError *) = 0;
  virtual bool BIsHmdPresent() = 0;
  virtual const char *GetEnglishStringForHmdError(EVRInitError) = 0;
  virtual const char *GetIDForVRInitError(EVRInitError) = 0;
};
}
static vr::IVRClientCore *g_core;
static uint32_t g_token;
namespace vr {
uint32_t VR_InitInternal2(EVRInitError *e, EVRApplicationType type, const char *startup) { *e = g_core->Init(type, startup); return *e ? 0 : ++g_token; }
void VR_ShutdownInternal() { g_core->Cleanup(); }
void *VR_GetGenericInterface(const char *name, EVRInitError *e) { return g_core->GetGenericInterface(name, e); }
bool VR_IsInterfaceVersionValid(const char *name) { return g_core->IsInterfaceVersionValid(name) == VRInitError_None; }
uint32_t VR_GetInitToken() { return g_token; }
const char *VR_GetVRInitErrorAsEnglishDescription(EVRInitError e) { return g_core->GetEnglishStringForHmdError(e); }
}
#define main game
#include "tests/game.cpp"
#undef main
int main(int argc, char **argv) {
  setenv("KL_TLS_REWRITE_FORCE", "1", 0);
  static char libs[PATH_MAX], exe[PATH_MAX], file[PATH_MAX + 32];
  if (argc < 6 || !realpath(argv[2], libs) || !realpath(argv[0], exe)) return 2;
  kl_glibc_install(exe);
  linux_install(nullptr);
  kl_glibc_set_exe_path(exe);
  kl_glibc_set_cmdline(argc, argv);
  kl_set_library_path(libs);
  kl_thread_init();
  kl_fault_install();
  snprintf(file, sizeof file, "%s/vrclient.so", libs);
  kl_image *img = kl_load_recursive(file);
  if (!img) { fprintf(stderr, "%s\n", kl_error()); return 1; }
  linux_report(img);
  auto factory = (void *(*)(const char *, int *))kl_sym(img, "VRClientCoreFactory");
  int e = 0;
  g_core = factory ? (vr::IVRClientCore *)factory("IVRClientCore_003", &e) : nullptr;
  if (!g_core) { fprintf(stderr, "no client core: %d\n", e); return 1; }
  return game(argc - 2, argv + 2);
}
