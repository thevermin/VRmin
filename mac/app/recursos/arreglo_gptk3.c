// Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
// Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
// VRmin: GPTK 3 only. Loaded by wine.sh with the GPTK 3 engine (entorno.sh), never with DXMT.
// Makes pthread_setname_np a no-op for the GPTK 3 Wine processes, so the names of their threads are not set.
#ifdef __x86_64__   // solo Wine (Intel por Rosetta)
#include <pthread.h>
#define DYLD_INTERPOSE(_r, _o) \
  __attribute__((used)) static struct { const void* r; const void* o; } _interpose_##_o \
  __attribute__((section("__DATA,__interpose"))) = { (const void*)(unsigned long)&_r, (const void*)(unsigned long)&_o };
static int vrmin_pthread_setname_np(const char* name) { (void)name; return 0; }
DYLD_INTERPOSE(vrmin_pthread_setname_np, pthread_setname_np)
#endif
