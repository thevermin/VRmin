// What SteamVR's processes ask of Linux to find each other and that neither Klepton nor its glibc layer answer.
#ifndef VRMIN_LINUX_H
#define VRMIN_LINUX_H
#include "klepton.h"
#ifdef __cplusplus
extern "C" {
#endif
// After kl_glibc_install. libraries: the folder they are in. extra: answers of the caller's own, before these (or NULL).
void linux_install(const char *libraries, void *(*extra)(const char *name));
void linux_remove(void);   // (what was already loaded keeps them)
// Leaves in stderr what an image needs that nobody answers.
void linux_report(kl_image *img);
#ifdef __cplusplus
}
#endif
#endif
